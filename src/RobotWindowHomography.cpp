#include "RobotWindow.h"

#include "CellCalibration.h"
#include "HomographyImageView.h"
#include "ImagePipelineController.h"
#include "PointToolController.h"
#include "UiTheme.h"
#include "ui_RobotWindow.h"

#include <QButtonGroup>
#include <QGridLayout>
#include <QSignalBlocker>
#include <QToolButton>
#include <array>

class RobotWindow::HomographyEditorState : public QObject
{
public:
    using QObject::QObject;
    HomographyImageView* image = nullptr;
    QPushButton* capture = nullptr;
    QToolButton* verify = nullptr;
    QToolButton* clear = nullptr;
    QLabel* status = nullptr;
    QPixmap latest;
    QString sourceKey;
    bool waiting = false;
    bool solved = false;
    quint64 ticket = 0;
    int selected = 0;
    std::array<QToolButton*, 4> rows{};
    std::array<QLabel*, 4> pixels{};
    std::array<QLineEdit*, 4> u{}, v{}, x{}, y{};
};

void RobotWindow::setupHomographyEditor()
{
    if (m_homographyEditor)
        return;

    auto* pane = new QWidget(ui->gbCameraObject_3);
    auto* editor = new HomographyEditorState(pane);
    m_homographyEditor = editor;
    editor->u = {ui->lePerspectiveSourcePoint1X, ui->lePerspectiveSourcePoint2X,
                 ui->lePerspectiveSourcePoint3X, ui->lePerspectiveSourcePoint4X};
    editor->v = {ui->lePerspectiveSourcePoint1Y, ui->lePerspectiveSourcePoint2Y,
                 ui->lePerspectiveSourcePoint3Y, ui->lePerspectiveSourcePoint4Y};
    editor->x = {ui->lePerspectiveDestinationPoint1X, ui->lePerspectiveDestinationPoint2X,
                 ui->lePerspectiveDestinationPoint3X, ui->lePerspectiveDestinationPoint4X};
    editor->y = {ui->lePerspectiveDestinationPoint1Y, ui->lePerspectiveDestinationPoint2Y,
                 ui->lePerspectiveDestinationPoint3Y, ui->lePerspectiveDestinationPoint4Y};

    // Keep solver inputs and their object names, but replace the split manual
    // pixel/mm grids with a single correspondence editor.
    ui->verticalLayout_65->removeWidget(ui->frame_20);
    ui->frame_20->hide();
    ui->verticalLayout_65->addWidget(pane);
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(0, 0, 0, 0);

    auto* toolbar = new QHBoxLayout;
    editor->capture = new QPushButton(tr("Capture image"), pane);
    editor->capture->setObjectName("homographyCaptureImage");
    editor->capture->setToolTip(tr("Freeze a detector preview frame without reading the encoder."));
    auto* fit = new QToolButton(pane);
    fit->setText(tr("Fit"));
    fit->setToolTip(tr("Fit the entire calibration image"));
    editor->clear = new QToolButton(pane);
    editor->clear->setText(tr("Clear points"));
    editor->clear->setToolTip(tr("Clear the draft reference pairs without removing the saved calibration"));
    toolbar->addWidget(editor->capture);
    toolbar->addWidget(fit);
    toolbar->addWidget(editor->clear);
    toolbar->addStretch(1);
    layout->addLayout(toolbar);

    editor->image = new HomographyImageView(pane);
    editor->image->setObjectName("homographyImage");
    layout->addWidget(editor->image);

    auto* pairs = new QGridLayout;
    auto* group = new QButtonGroup(pane);
    pairs->addWidget(new QLabel(tr("Point"), pane), 0, 0);
    pairs->addWidget(new QLabel(tr("Image (px)"), pane), 0, 1);
    pairs->addWidget(new QLabel(tr("Robot X (mm)"), pane), 0, 2);
    pairs->addWidget(new QLabel(tr("Robot Y (mm)"), pane), 0, 3);
    pairs->setColumnStretch(1, 1);
    pairs->setColumnStretch(2, 2);
    pairs->setColumnStretch(3, 2);
    for (int i = 0; i < 4; ++i) {
        auto* point = new QToolButton(pane);
        point->setText(QString::number(i + 1));
        point->setAccessibleName(tr("Reference %1").arg(i + 1));
        point->setObjectName(QStringLiteral("homographyReference%1").arg(i + 1));
        point->setCheckable(true);
        point->setMinimumWidth(32);
        group->addButton(point, i);
        editor->rows[i] = point;
        editor->pixels[i] = new QLabel(QStringLiteral("—"), pane);
        pairs->addWidget(point, i + 1, 0);
        pairs->addWidget(editor->pixels[i], i + 1, 1);
        pairs->addWidget(editor->x[i], i + 1, 2);
        pairs->addWidget(editor->y[i], i + 1, 3);
        editor->x[i]->setAccessibleName(tr("Reference %1 robot X").arg(i + 1));
        editor->y[i]->setAccessibleName(tr("Reference %1 robot Y").arg(i + 1));
        editor->x[i]->show();
        editor->y[i]->show();
        connect(point, &QToolButton::clicked, this, [this, i] { selectHomographyReference(i); });
        for (auto* field : {editor->x[i], editor->y[i]}) {
            connect(field, &QLineEdit::textChanged, this, [this, editor] {
                editor->solved = false;
                editor->verify->setChecked(false);
                refreshHomographyEditor();
            });
        }
    }
    layout->addLayout(pairs);
    auto* actions = new QHBoxLayout;
    ui->pbCalculatePointMatrixTool->setText(tr("Solve and apply"));
    UiTheme::setControlRole(ui->pbCalculatePointMatrixTool, QStringLiteral("primary"));
    actions->addWidget(ui->pbCalculatePointMatrixTool);
    ui->pbCalculatePointMatrixTool->show();
    editor->verify = new QToolButton(pane);
    editor->verify->setText(tr("Verify point"));
    editor->verify->setObjectName("homographyVerify");
    editor->verify->setCheckable(true);
    editor->verify->setToolTip(tr("Click a point not used in calibration to read its mapped coordinates."));
    actions->addWidget(editor->verify);
    actions->addStretch(1);
    layout->addLayout(actions);
    editor->status = new QLabel(pane);
    editor->status->setWordWrap(true);
    editor->status->setObjectName("homographyStatus");
    layout->addWidget(editor->status);

    connect(fit, &QToolButton::clicked, editor->image, &HomographyImageView::fitFrame);
    connect(editor->clear, &QToolButton::clicked, this, &RobotWindow::resetHomographyDraft);
    connect(editor->verify, &QToolButton::toggled, this, [this, editor](bool checked) {
        editor->image->setVerificationMode(checked);
        refreshHomographyEditor();
    });
    connect(editor->image, &HomographyImageView::verificationPicked,
            this, &RobotWindow::showHomographyVerification);
    connect(editor->image, &HomographyImageView::referenceSelected,
            this, &RobotWindow::selectHomographyReference);
    connect(editor->image, &HomographyImageView::referencePicked, this,
            [this, editor](int i, const QPointF& pixel) {
        const bool firstPlacement = editor->u[i]->text().isEmpty();
        editor->u[i]->setText(QString::number(pixel.x(), 'f', 2));
        editor->v[i]->setText(QString::number(pixel.y(), 'f', 2));
        editor->pixels[i]->setText(tr("%1, %2").arg(pixel.x(), 0, 'f', 1).arg(pixel.y(), 0, 'f', 1));
        editor->solved = false;
        if (firstPlacement) {
            for (int offset = 1; offset < 4; ++offset) {
                const int next = (i + offset) % 4;
                if (!editor->image->reference(next)) {
                    selectHomographyReference(next);
                    return;
                }
            }
        }
        refreshHomographyEditor();
    });
    connect(ui->gbCameraObject_3, &QGroupBox::toggled, this, [this, editor](bool open) {
        if (open && !editor->image->hasFrame() && !editor->latest.isNull())
            acceptHomographyImage(editor->latest);
        if (open) {
            QTimer::singleShot(0, editor->image, &HomographyImageView::fitFrame);
            refreshHomographyEditor();
        }
    });
    connect(m_cellSupervisor, &CellSupervisor::ActiveOwnersChanged,
            this, [this] { refreshHomographyEditor(); });
    connect(editor->capture, &QPushButton::clicked, this, [this, editor] {
        if (!cameraEditsAllowed() || m_detectorTracking || !detectorHasLiveInput() || editor->waiting)
            return;
        if (CameraTimer.isActive())
            StartContinuousCapture(false);
        m_imagePipelineController->resetFrameJobs(tr("Capturing a calibration image"));
        editor->waiting = true;
        const auto ticket = ++editor->ticket;
        refreshHomographyEditor();
        QMetaObject::invokeMethod(CameraInstance, &Camera::GeneralCapture, Qt::QueuedConnection);
        QTimer::singleShot(5500, editor, [this, editor, ticket] {
            if (editor->waiting && editor->ticket == ticket) {
                editor->waiting = false;
                refreshHomographyEditor();
                editor->status->setText(tr("No image received. Check the camera and try again."));
            }
        });
    });
    resetHomographyDraft();
}

void RobotWindow::refreshHomographyEditor()
{
    auto* editor = m_homographyEditor;
    if (!editor || !editor->status)
        return;
    const bool canEdit = cameraEditsAllowed() && !m_detectorTracking;
    const bool live = detectorHasLiveInput();
    const bool hasImage = editor->image->hasFrame() &&
                          editor->sourceKey == sceneVisionKey();
    bool allPairs = true;
    for (int i = 0; i < 4; ++i) {
        bool validX = false, validY = false;
        const auto x = editor->x[i]->text().toDouble(&validX);
        const auto y = editor->y[i]->text().toDouble(&validY);
        allPairs &= editor->image->reference(i).has_value() && validX && validY &&
                    qIsFinite(x) && qIsFinite(y);
        editor->rows[i]->setEnabled(hasImage && canEdit && !editor->waiting);
        editor->x[i]->setEnabled(hasImage && canEdit && !editor->waiting);
        editor->y[i]->setEnabled(hasImage && canEdit && !editor->waiting);
    }
    editor->capture->setEnabled(canEdit && live && !editor->waiting);
    editor->clear->setEnabled(hasImage && canEdit && !editor->waiting);
    editor->image->setPickingEnabled(hasImage && canEdit && !editor->waiting);
    editor->verify->setEnabled(hasImage && canEdit && editor->solved && !editor->waiting);
    ui->pbCalculatePointMatrixTool->setEnabled(hasImage && canEdit && allPairs && !editor->waiting);
    if (!canEdit)
        editor->status->setText(tr("Stop tracking or the running program before calibrating."));
    else if (editor->waiting)
        editor->status->setText(tr("Capturing image…"));
    else if (!hasImage)
        editor->status->setText(live ? tr("Capture a frame from the selected camera.")
                                     : tr("Connect and select a live camera first."));
    else if (editor->verify->isChecked())
        editor->status->setText(tr("Click an independent point to read robot XY."));
    else if (editor->solved)
        editor->status->setText(tr("Applied to the detector and Cell 3D. Verify an independent point."));
    else if (allPairs)
        editor->status->setText(tr("Ready to solve."));
    else if (!editor->image->reference(editor->selected))
        editor->status->setText(tr("Click reference %1 on the image.").arg(editor->selected + 1));
    else
        editor->status->setText(tr("Enter the robot XY for each reference."));
}

void RobotWindow::selectHomographyReference(int index)
{
    auto* editor = m_homographyEditor;
    editor->verify->setChecked(false);
    editor->selected = index;
    editor->rows[index]->setChecked(true);
    editor->image->selectReference(index);
    refreshHomographyEditor();
}

void RobotWindow::resetHomographyDraft()
{
    auto* editor = m_homographyEditor;
    editor->solved = false;
    editor->image->clearReferences();
    for (int i = 0; i < 4; ++i) {
        const QSignalBlocker blockX(editor->x[i]), blockY(editor->y[i]);
        editor->u[i]->clear();
        editor->v[i]->clear();
        editor->x[i]->clear();
        editor->y[i]->clear();
        editor->pixels[i]->setText(QStringLiteral("—"));
    }
    selectHomographyReference(0);
}

void RobotWindow::clearHomographyImage()
{
    auto* editor = m_homographyEditor;
    if (!editor)
        return;
    ++editor->ticket;
    editor->waiting = false;
    editor->latest = {};
    editor->sourceKey.clear();
    editor->image->setFrame({});
    resetHomographyDraft();
}

void RobotWindow::acceptHomographyImage(const QPixmap& image)
{
    auto* editor = m_homographyEditor;
    if (!editor || image.isNull() || !detectorHasLiveInput() || sceneVisionKey().isEmpty())
        return;
    editor->latest = image;
    if (editor->waiting || (ui->gbCameraObject_3->isChecked() && !editor->image->hasFrame())) {
        editor->waiting = false;
        editor->sourceKey = sceneVisionKey();
        editor->image->setFrame(image);
        resetHomographyDraft();
    }
}

void RobotWindow::showHomographyVerification(const QPointF& pixel)
{
    auto* editor = m_homographyEditor;
    if (!editor->solved || editor->sourceKey != sceneVisionKey())
        return;
    QPointF robot;
    if (!m_imagePipelineController->mapImagePoint(pixel, robot)) {
        editor->status->setText(tr("This point is outside the valid mapping."));
        return;
    }
    editor->status->setText(tr("Robot X %1 mm · Y %2 mm").arg(robot.x(), 0, 'f', 2).arg(robot.y(), 0, 'f', 2));
}

void RobotWindow::CalculatePointMatrixTool()
{
    auto* editor = m_homographyEditor;
    if (!editor || !cameraEditsAllowed() || m_detectorTracking || !detectorHasLiveInput() ||
        editor->waiting || !editor->image->hasFrame() || editor->sourceKey != sceneVisionKey() ||
        editor->image->frameSize() != m_sceneImageSize || !m_pointToolController)
        return;
    for (int i = 0; i < 4; ++i)
        if (!editor->image->reference(i))
            return;
    if (!m_pointToolController->calculatePerspectiveMatrix())
        return;
    const auto matrix = VariableManager::instance().getVarScoped(ProjectName,
        QStringLiteral("PerspectiveTransform")).value<QTransform>();
    // Points clicked on the processed image use top-left origin and positive
    // pixel Y down. Save and use exactly the same transform for both consumers.
    if (!storeSceneVision(matrix, false, tr("4-point planar homography"), SceneMappingKind::Homography) ||
        !m_imagePipelineController->setProjectiveMapping(matrix, false, m_sceneImageSize)) {
        editor->status->setText(tr("Calibration not applied. Check the four point pairs."));
        return;
    }
    VariableManager::instance().updateVarScoped(ProjectName,
        ui->cbSelectedDetecting->currentText() + ".Calibration.Mapping.IsValid", true);
    editor->solved = true;
    refreshHomographyEditor();
}
