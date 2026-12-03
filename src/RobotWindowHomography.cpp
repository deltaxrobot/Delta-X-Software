#include "RobotWindow.h"

#include "CalibrationMath.h"
#include "CellCalibration.h"
#include "GeometryCheck.h"
#include "HomographyImageView.h"
#include "ImagePipelineController.h"
#include "UiTheme.h"
#include "ui_RobotWindow.h"

#include <QButtonGroup>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QLocale>
#include <QSignalBlocker>
#include <QSplitter>
#include <QToolButton>
#include <array>
#include <utility>

namespace {
std::optional<QPointF> readRobotXY(const QLineEdit* x, const QLineEdit* y)
{
    const auto number = [](const QLineEdit* field, bool& ok) {
        const auto text = field->text().trimmed();
        const double standard = text.toDouble(&ok);
        if (ok) return standard;
        auto locale = field->locale();
        locale.setNumberOptions(locale.numberOptions() | QLocale::RejectGroupSeparator);
        return locale.toDouble(text, &ok);
    };
    bool okX = false, okY = false;
    const double robotX = number(x, okX), robotY = number(y, okY);
    const QPointF point(robotX, robotY);
    return okX && okY && GeometryCheck::finitePoint(point) ? std::optional<QPointF>(point) : std::nullopt;
}
}

class RobotWindow::HomographyEditorState : public QObject
{
public:
    using QObject::QObject;
    QComboBox* method = nullptr;
    QDialog* quickDialog = nullptr;
    QLineEdit* name = nullptr;
    QString targetKey;
    quint64 targetEpoch = 0;
    bool isQuick() const { return quickDialog != nullptr; }
    bool similarity() const { return method->currentIndex() == 1; }
    int referenceCount() const { return similarity() ? 2 : 4; }
    HomographyImageView* image = nullptr;
    QPushButton* capture = nullptr;
    QToolButton* verify = nullptr;
    QToolButton* clear = nullptr;
    QLabel* source = nullptr;
    QLabel* status = nullptr;
    QPushButton* save = nullptr;
    QPushButton* apply = nullptr;
    QCheckBox* flip = nullptr;
    QLabel* mapped = nullptr;
    QLabel* error = nullptr;
    QLabel* matrix = nullptr;
    QLineEdit *actualX = nullptr, *actualY = nullptr;
    QDoubleSpinBox* tolerance = nullptr;
    QString sourceKey, savedName, errorText;
    bool waiting = false, resumePreview = false, solved = false, applied = false;
    quint64 ticket = 0, epoch = 0, revision = 0, captureRevision = 0;
    int selected = 0;
    QTransform transform;
    std::optional<QPointF> checkPixel;
    GeometryCheck::Result check;
    std::array<QToolButton*, 4> rows{};
    std::array<QLabel*, 4> pixels{};
    std::array<QLineEdit*, 4> x{}, y{};
};

void RobotWindow::setupHomographyEditor()
{
    if (m_homographyEditor) return;
    auto* pane = new QWidget(ui->gbCameraObject_3);
    ui->gbCameraObject_3->setTitle(tr("Camera-to-Robot Mapping"));
    ui->gbCameraObject_3->setChecked(true);
    ui->gbCameraObject_3->setCheckable(false);
    ui->verticalLayout_65->removeWidget(ui->frame_20);
    ui->frame_20->hide();
    ui->verticalLayout_65->addWidget(pane);
    auto* editor = m_homographyEditor = createHomographyEditor(pane, m_geometryMethod);
    const auto maybeCapture = [this, editor] {
        if (ui->twModule->currentWidget() != ui->tPointTool || m_geometryPages->currentIndex() != 2 ||
            m_geometryMethod->currentIndex() >= 2)
            return;
        refreshMappingEditor(editor);
        if (!mappingFrameIsCurrent(editor))
            captureGeometryImage(editor);
    };
    connect(ui->twModule, &QTabWidget::currentChanged, editor, maybeCapture);
    connect(m_geometryPages, &QStackedWidget::currentChanged, editor, maybeCapture);
    connect(m_geometryMethod, qOverload<int>(&QComboBox::currentIndexChanged), editor, maybeCapture);
}

void RobotWindow::openDetectorXYCalibration()
{
    if (m_detectorXYEditor || !CameraInstance || !m_imagePipelineController ||
        sceneVisionKey().isEmpty() || m_detectorBackend.isEmpty() || m_detectorBackend == "Offline" ||
        !cameraEditsAllowed() || m_detectorTracking)
        return;

    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("detectorXYCalibration"));
    dialog.setWindowTitle(tr("Calibrate XY"));
    dialog.resize(900, 610);
    auto* root = new QVBoxLayout(&dialog);
    auto* toolbar = new QHBoxLayout;
    auto* method = new QComboBox(&dialog);
    method->setObjectName(QStringLiteral("detectorXYMethod"));
    method->addItems({tr("4-Point Planar"), tr("2-Point Similarity")});
    const auto& vars = VariableManager::instance();
    const auto savedKind = vars.getVarScoped(ProjectName, sceneVisionKey() + ".MappingKind").toString();
    method->setCurrentIndex(m_imagePipelineController->hasValidMapping() && savedKind == "similarity" ? 1 : 0);
    auto* label = new QLabel(tr("Method"), &dialog);
    label->setBuddy(method);
    toolbar->addWidget(label);
    toolbar->addWidget(method);
    toolbar->addStretch();
    root->addLayout(toolbar);
    auto* pane = new QWidget(&dialog);
    root->addWidget(pane, 1);
    const auto* active = m_detectorXYEditor = createHomographyEditor(pane, method, &dialog);
    if (active->similarity())
        active->flip->setChecked(vars.getVarScoped(ProjectName, active->targetKey + ".SimilarityFlipY", true).toBool());
    for (auto* button : dialog.findChildren<QPushButton*>()) button->setAutoDefault(false);
    UiTheme::polishWidgetTree(&dialog);
    QTimer::singleShot(0, &dialog, [this] { captureGeometryImage(m_detectorXYEditor); });
    dialog.exec();
    auto* editor = std::exchange(m_detectorXYEditor, nullptr);
    restoreCalibrationPreview(editor);
}

RobotWindow::HomographyEditorState* RobotWindow::createHomographyEditor(
    QWidget* pane, QComboBox* method, QDialog* quickDialog)
{
    auto* editor = new HomographyEditorState(pane);
    editor->method = method;
    editor->quickDialog = quickDialog;
    if (editor->isQuick()) {
        editor->targetKey = sceneVisionKey();
        editor->targetEpoch = m_cameraInputEpoch;
        for (int i = 0; i < 4; ++i) {
            editor->x[i] = new QLineEdit(pane);
            editor->y[i] = new QLineEdit(pane);
        }
    } else {
        editor->x = {ui->lePerspectiveDestinationPoint1X, ui->lePerspectiveDestinationPoint2X,
                     ui->lePerspectiveDestinationPoint3X, ui->lePerspectiveDestinationPoint4X};
        editor->y = {ui->lePerspectiveDestinationPoint1Y, ui->lePerspectiveDestinationPoint2Y,
                     ui->lePerspectiveDestinationPoint3Y, ui->lePerspectiveDestinationPoint4Y};
    }
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(0, 0, 0, 0);
    editor->source = new QLabel(pane);
    editor->source->setTextFormat(Qt::PlainText);
    editor->source->setWordWrap(true);
    layout->addWidget(editor->source);

    auto* splitter = new QSplitter(Qt::Horizontal, pane);
    splitter->setChildrenCollapsible(false);
    auto* preview = new QWidget(splitter);
    auto* previewLayout = new QVBoxLayout(preview);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    auto* toolbar = new QHBoxLayout;
    editor->capture = new QPushButton(tr("Capture image"), preview);
    editor->capture->setObjectName("homographyCaptureImage");
    editor->capture->setToolTip(tr("Freeze an image without updating detection or tracking."));
    auto* fit = new QToolButton(preview);
    fit->setText(tr("Fit"));
    editor->clear = new QToolButton(preview);
    editor->clear->setText(tr("Clear points"));
    editor->clear->setToolTip(tr("Clear draft points; keep the mapping used by the Detector."));
    toolbar->addWidget(editor->capture);
    toolbar->addWidget(fit);
    toolbar->addWidget(editor->clear);
    toolbar->addStretch();
    previewLayout->addLayout(toolbar);
    editor->image = new HomographyImageView(preview);
    editor->image->setObjectName("homographyImage");
    editor->image->setMinimumWidth(240);
    editor->image->setReferenceOutlineVisible(true);
    previewLayout->addWidget(editor->image, 1);

    auto* inspector = new QWidget(splitter);
    inspector->setMinimumWidth(240);
    auto* options = new QVBoxLayout(inspector);
    options->setContentsMargins(7, 0, 0, 0);
    auto* pairs = new QGridLayout;
    auto* group = new QButtonGroup(pane);
    pairs->addWidget(new QLabel(tr("Point"), pane), 0, 0);
    pairs->addWidget(new QLabel(tr("Image px"), pane), 0, 1);
    pairs->addWidget(new QLabel(tr("X mm"), pane), 0, 2);
    pairs->addWidget(new QLabel(tr("Y mm"), pane), 0, 3);
    for (int i = 0; i < 4; ++i) {
        auto* point = new QToolButton(pane);
        point->setText(QString::number(i + 1));
        point->setAccessibleName(tr("Reference %1").arg(i + 1));
        point->setObjectName(QStringLiteral("homographyReference%1").arg(i + 1));
        point->setCheckable(true);
        point->setMinimumWidth(28);
        group->addButton(point, i);
        editor->rows[i] = point;
        editor->pixels[i] = new QLabel(QStringLiteral("—"), pane);
        pairs->addWidget(point, i + 1, 0);
        pairs->addWidget(editor->pixels[i], i + 1, 1);
        pairs->addWidget(editor->x[i], i + 1, 2);
        pairs->addWidget(editor->y[i], i + 1, 3);
        for (auto* field : {editor->x[i], editor->y[i]}) {
            field->setMinimumWidth(42);
            field->setMaximumWidth(100);
            field->show();
            connect(field, &QLineEdit::textChanged, editor, [this, editor] { solveGeometryDraft(editor); });
        }
        editor->x[i]->setAccessibleName(tr("Reference %1 robot X in millimeters").arg(i + 1));
        editor->y[i]->setAccessibleName(tr("Reference %1 robot Y in millimeters").arg(i + 1));
        connect(point, &QToolButton::clicked, editor, [this, editor, i] { selectHomographyReference(editor, i); });
    }
    options->addLayout(pairs);
    editor->flip = new QCheckBox(tr("Flip image Y"), inspector);
    editor->flip->setToolTip(tr("Use the independent check to determine the correct handedness."));
    options->addWidget(editor->flip);
    editor->verify = new QToolButton(inspector);
    editor->verify->setText(tr("Verify point"));
    editor->verify->setObjectName("homographyVerify");
    editor->verify->setCheckable(true);
    editor->verify->setToolTip(tr("Pick an independent mark on the image, then enter its measured XY."));
    options->addWidget(editor->verify, 0, Qt::AlignLeft);

    auto* check = new QGridLayout;
    editor->mapped = new QLabel(inspector);
    editor->mapped->setWordWrap(true);
    check->addWidget(editor->mapped, 0, 0, 1, 2);
    editor->actualX = new QLineEdit(inspector);
    editor->actualY = new QLineEdit(inspector);
    for (auto* field : {editor->actualX, editor->actualY}) field->setMinimumWidth(62);
    editor->actualX->setPlaceholderText(tr("Measured X"));
    editor->actualY->setPlaceholderText(tr("Measured Y"));
    editor->actualX->setAccessibleName(tr("Independent point measured X (mm)"));
    editor->actualY->setAccessibleName(tr("Independent point measured Y (mm)"));
    check->addWidget(editor->actualX, 1, 0);
    check->addWidget(editor->actualY, 1, 1);
    auto* toleranceLabel = new QLabel(tr("Max. error"), inspector);
    editor->tolerance = new QDoubleSpinBox(inspector);
    editor->tolerance->setDecimals(2);
    editor->tolerance->setRange(0.01, 100.);
    editor->tolerance->setValue(1.);
    editor->tolerance->setSuffix(tr(" mm"));
    editor->tolerance->setKeyboardTracking(false);
    editor->tolerance->setAccessibleName(tr("Maximum XY verification error in millimeters"));
    toleranceLabel->setBuddy(editor->tolerance);
    check->addWidget(toleranceLabel, 2, 0);
    check->addWidget(editor->tolerance, 2, 1);
    editor->error = new QLabel(inspector);
    editor->error->setWordWrap(true);
    check->addWidget(editor->error, 3, 0, 1, 2);
    options->addLayout(check);

    if (!editor->isQuick()) {
        auto* matrixButton = new QToolButton(inspector);
        matrixButton->setCheckable(true);
        matrixButton->setText(tr("Matrix"));
        options->addWidget(matrixButton, 0, Qt::AlignLeft);
        editor->matrix = new QLabel(inspector);
        editor->matrix->setTextInteractionFlags(Qt::TextSelectableByMouse);
        editor->matrix->setWordWrap(true);
        editor->matrix->hide();
        options->addWidget(editor->matrix);
        connect(matrixButton, &QToolButton::toggled, editor->matrix, &QLabel::setVisible);
    }
    options->addStretch();
    splitter->addWidget(preview);
    splitter->addWidget(inspector);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 1);
    layout->addWidget(splitter, 1);

    editor->status = new QLabel(pane);
    editor->status->setWordWrap(true);
    editor->status->setObjectName("homographyStatus");
    layout->addWidget(editor->status);
    if (editor->isQuick()) {
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, pane);
        editor->apply = buttons->addButton(tr("Apply mapping"), QDialogButtonBox::ApplyRole);
        editor->apply->setObjectName("detectorXYApplyMapping");
        editor->apply->setToolTip(tr("Apply the verified XY mapping to the selected camera and job."));
        connect(buttons, &QDialogButtonBox::rejected, quickDialog, &QDialog::reject);
        layout->addWidget(buttons);
    } else {
        auto* actions = new QGridLayout;
        actions->addWidget(new QLabel(tr("Transform name"), pane), 0, 0);
        editor->name = ui->lePointMatrixName;
        editor->name->setText(QStringLiteral("CameraToRobot"));
        editor->name->setMaxLength(48);
        actions->addWidget(editor->name, 0, 1);
        editor->name->show();
        actions->setColumnStretch(1, 1);
        editor->save = new QPushButton(tr("Save as variable"), pane);
        editor->save->setObjectName("geometrySaveTransform");
        editor->save->setToolTip(tr("Write a Geometry.Transforms variable without changing the Detector."));
        editor->apply = new QPushButton(tr("Use in Vision"), pane);
        editor->apply->setObjectName("geometryUseInDetector");
        editor->apply->setToolTip(tr("Use the saved, verified mapping for this camera and job."));
        actions->addWidget(editor->save, 1, 0);
        actions->addWidget(editor->apply, 1, 1, Qt::AlignLeft);
        layout->addLayout(actions);
        connect(editor->name, &QLineEdit::textChanged, editor, [this, editor] { refreshMappingEditor(editor); });
        connect(editor->save, &QPushButton::clicked, editor, [this, editor] {
            const auto name = editor->name->text().trimmed();
            const auto transform = editor->transform;
            if (!editor->solved || !mappingFrameIsCurrent(editor) ||
                !saveGeometryVariable("Transforms", name, QVariant::fromValue(transform)))
                return;
            if (!editor->solved || editor->transform != transform || !mappingFrameIsCurrent(editor)) return;
            editor->savedName = name;
            ui->leTestMatrixName->setText(QStringLiteral("Geometry.Transforms.") + name);
            refreshMappingEditor(editor);
        });
    }
    UiTheme::setControlRole(editor->apply, QStringLiteral("primary"));

    connect(fit, &QToolButton::clicked, editor->image, &HomographyImageView::fitFrame);
    connect(editor->clear, &QToolButton::clicked, editor, [this, editor] { resetHomographyDraft(editor); });
    connect(editor->capture, &QPushButton::clicked, editor, [this, editor] { captureGeometryImage(editor); });
    connect(editor->flip, &QCheckBox::toggled, editor, [this, editor] { solveGeometryDraft(editor); });
    connect(editor->verify, &QToolButton::toggled, editor, [this, editor](bool checked) {
        editor->image->setVerificationMode(checked);
        if (checked) {
            editor->checkPixel.reset();
            refreshGeometryCheck(editor);
        }
        refreshMappingEditor(editor);
    });
    const auto refreshCheck = [this, editor] { refreshGeometryCheck(editor); };
    connect(editor->actualX, &QLineEdit::textChanged, editor, refreshCheck);
    connect(editor->actualY, &QLineEdit::textChanged, editor, refreshCheck);
    connect(editor->tolerance, qOverload<double>(&QDoubleSpinBox::valueChanged), editor, refreshCheck);
    connect(editor->image, &HomographyImageView::verificationPicked, editor,
            [this, editor](const QPointF& pixel) { showHomographyVerification(editor, pixel); });
    connect(editor->image, &HomographyImageView::referenceSelected, editor,
            [this, editor](int index) { selectHomographyReference(editor, index); });
    connect(editor->image, &HomographyImageView::referencePicked, editor,
            [this, editor](int i, const QPointF& pixel) {
        const bool firstPlacement = editor->pixels[i]->text() == QStringLiteral("—");
        editor->pixels[i]->setText(tr("%1, %2").arg(pixel.x(), 0, 'f', 0).arg(pixel.y(), 0, 'f', 0));
        if (firstPlacement) {
            const int count = editor->referenceCount();
            for (int offset = 1; offset < count; ++offset) {
                const int next = (i + offset) % count;
                if (!editor->image->reference(next)) {
                    selectHomographyReference(editor, next);
                    break;
                }
            }
            editor->x[i]->setFocus();
        }
        solveGeometryDraft(editor);
    });
    connect(editor->apply, &QPushButton::clicked, editor, [this, editor] { applyGeometryMapping(editor); });
    connect(method, qOverload<int>(&QComboBox::currentIndexChanged), editor, [this, editor](int index) {
        if (index < 2) resetHomographyDraft(editor);
    });
    const auto refresh = [this, editor] { refreshMappingEditor(editor); };
    connect(m_cellSupervisor, &CellSupervisor::ActiveOwnersChanged, editor, refresh);
    connect(m_imagePipelineController, &ImagePipelineController::detectorViewInvalidated,
            editor, refresh);

    const auto failed = [this, editor](quint64 ticket, const QString& reason) {
        if (!editor->waiting || editor->ticket != ticket) return;
        editor->waiting = false;
        restoreCalibrationPreview(editor);
        refreshMappingEditor(editor);
        editor->status->setText(reason);
    };
    connect(CameraInstance, &Camera::CaptureFailed, editor, [failed](int target, quint64 ticket, const QString& reason) {
        if (target == VisionFrame::CalibrationSnapshot) failed(ticket, reason);
    });
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageFailed, editor, failed);
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageReady, editor,
            [this, editor, failed](quint64 ticket, const QPixmap& frame) {
        if (!editor->waiting || editor->ticket != ticket) return;
        if (!mappingInputAvailable(editor) || editor->epoch != m_cameraInputEpoch || editor->sourceKey != sceneVisionKey() ||
            editor->captureRevision != m_imagePipelineController->revision() || frame.isNull()) {
            failed(ticket, tr("Detector input changed. Capture a new image."));
            return;
        }
        editor->waiting = false;
        editor->revision = editor->captureRevision;
        editor->image->setFrame(frame);
        resetHomographyDraft(editor);
        restoreCalibrationPreview(editor);
    });
    resetHomographyDraft(editor);
    return editor;
}

bool RobotWindow::mappingInputAvailable(const HomographyEditorState* editor) const
{
    const auto key = sceneVisionKey();
    return CameraInstance && m_imagePipelineController && !key.isEmpty() && !m_detectorBackend.isEmpty() &&
        m_detectorBackend != QStringLiteral("Offline") && cameraEditsAllowed() && !m_detectorTracking &&
        (!editor->isQuick() || (editor->targetKey == key && editor->targetEpoch == m_cameraInputEpoch));
}

bool RobotWindow::mappingFrameIsCurrent(const HomographyEditorState* editor) const
{
    return m_imagePipelineController && editor->image->hasFrame() && editor->sourceKey == sceneVisionKey() &&
        editor->epoch == m_cameraInputEpoch && editor->revision == m_imagePipelineController->revision();
}

void RobotWindow::restoreCalibrationPreview(HomographyEditorState* editor)
{
    if (editor && std::exchange(editor->resumePreview, false) && editor->epoch == m_cameraInputEpoch &&
        editor->sourceKey == sceneVisionKey() && mappingInputAvailable(editor))
        StartContinuousCapture(true);
}

void RobotWindow::captureGeometryImage(HomographyEditorState* editor)
{
    if (!editor || editor->waiting || !mappingInputAvailable(editor))
        return;
    const auto* other = editor->isQuick() ? m_homographyEditor : m_detectorXYEditor;
    if (other && other->waiting) {
        editor->status->setText(tr("Another image capture is finishing. Try Capture image again."));
        return;
    }
    editor->resumePreview = CameraTimer.isActive();
    if (editor->resumePreview) StartContinuousCapture(false);
    editor->waiting = true;
    editor->sourceKey = sceneVisionKey();
    editor->epoch = m_cameraInputEpoch;
    editor->captureRevision = m_imagePipelineController->revision();
    const auto ticket = editor->ticket = nextVisionSnapshotRequest();
    refreshMappingEditor(editor);
    QMetaObject::invokeMethod(CameraInstance, [camera = CameraInstance, ticket] {
        camera->CaptureCalibration(ticket);
    }, Qt::QueuedConnection);
    QTimer::singleShot(6500, editor, [this, editor, ticket] {
        if (!editor->waiting || editor->ticket != ticket) return;
        editor->waiting = false;
        restoreCalibrationPreview(editor);
        refreshMappingEditor(editor);
        editor->status->setText(tr("No image received. Try Capture image again."));
    });
}

void RobotWindow::refreshHomographyEditor()
{
    refreshMappingEditor(m_homographyEditor);
    refreshMappingEditor(m_detectorXYEditor);
}

void RobotWindow::refreshMappingEditor(HomographyEditorState* editor)
{
    if (!editor || !m_imagePipelineController) return;
    const bool editable = cameraEditsAllowed() && !m_detectorTracking;
    const bool targetChanged = editor->isQuick() &&
        (editor->targetKey != sceneVisionKey() || editor->targetEpoch != m_cameraInputEpoch);
    const bool available = mappingInputAvailable(editor);
    const bool currentFrame = mappingFrameIsCurrent(editor);
    const bool ready = available && currentFrame && !editor->waiting;
    const QString name = editor->name ? editor->name->text().trimmed() : QString();
    const bool saved = !editor->savedName.isEmpty() && name == editor->savedName;
    if (!targetChanged)
        editor->source->setText(tr("%1 · %2 → Robot 1 · Work XY").arg(
            m_detectorCamera ? m_detectorCamera->currentText() : tr("No camera"), ui->cbSelectedDetecting->currentText()));
    for (int i = 0; i < 4; ++i) {
        for (auto* field : QList<QWidget*>{editor->rows[i], editor->pixels[i], editor->x[i], editor->y[i]}) {
            field->setVisible(i < editor->referenceCount());
            field->setEnabled(ready);
        }
    }
    editor->flip->setVisible(editor->similarity());
    editor->flip->setEnabled(ready);
    editor->capture->setEnabled(editable && available && !editor->waiting);
    editor->clear->setEnabled(ready);
    editor->image->setPickingEnabled(ready);
    editor->verify->setEnabled(ready && editor->solved);
    editor->actualX->setEnabled(ready && editor->checkPixel.has_value());
    editor->actualY->setEnabled(ready && editor->checkPixel.has_value());
    if (editor->save) editor->save->setEnabled(ready && editor->solved && !name.isEmpty());
    const auto workflow = editor->isQuick() ? GeometryCheck::Workflow::QuickCalibration : GeometryCheck::Workflow::NamedTransform;
    editor->apply->setEnabled(ready && editor->solved && !editor->applied &&
        GeometryCheck::canApply(editor->check, workflow, saved));
    if (targetChanged)
        editor->status->setText(tr("Detector input changed. Close and reopen Calibrate XY."));
    else if (!editable)
        editor->status->setText(tr("Stop tracking or the running program before changing the mapping."));
    else if (editor->waiting)
        editor->status->setText(tr("Capturing image…"));
    else if (!currentFrame)
        editor->status->setText(available ? tr("Capture an image for this detector input.") : tr("Select an available source in Vision."));
    else if (editor->applied)
        editor->status->setText(tr("Active in this Detector."));
    else if (editor->verify->isChecked() && !editor->checkPixel)
        editor->status->setText(tr("Click a mark not used to solve the transform."));
    else if (!editor->errorText.isEmpty())
        editor->status->setText(editor->errorText);
    else if (editor->isQuick() && editor->check.passes)
        editor->status->setText(tr("Verification passed. Apply the mapping to this detector."));
    else if (editor->isQuick() && editor->check.error)
        editor->status->setText(tr("Check the measured XY and reference marks before applying."));
    else if (editor->isQuick() && editor->checkPixel && editor->check.mapped && !editor->check.error)
        editor->status->setText(tr("Enter the measured robot XY of the check point."));
    else if (editor->solved)
        editor->status->setText(saved ? tr("Saved as a variable. Detector unchanged.")
                                      : tr("Draft transform. Verify it on an independent mark."));
    else if (!editor->image->reference(editor->selected))
        editor->status->setText(tr("Click reference %1 on the image.").arg(editor->selected + 1));
    else
        editor->status->setText(tr("Enter the measured robot XY for each reference."));
}

void RobotWindow::selectHomographyReference(HomographyEditorState* editor, int index)
{
    if (index < 0 || index >= editor->referenceCount()) return;
    editor->verify->setChecked(false);
    editor->selected = index;
    editor->rows[index]->setChecked(true);
    editor->image->selectReference(index);
    refreshMappingEditor(editor);
}

void RobotWindow::resetHomographyDraft(HomographyEditorState* editor)
{
    editor->image->clearReferences();
    for (int i = 0; i < 4; ++i) {
        const QSignalBlocker bx(editor->x[i]), by(editor->y[i]);
        editor->x[i]->clear();
        editor->y[i]->clear();
        editor->pixels[i]->setText(QStringLiteral("—"));
    }
    selectHomographyReference(editor, 0);
    solveGeometryDraft(editor);
}

void RobotWindow::clearHomographyImage()
{
    for (auto* editor : {m_homographyEditor, m_detectorXYEditor}) {
        if (!editor) continue;
        const auto key = editor->sourceKey;
        const auto epoch = editor->epoch;
        // Routing may clear the frame just before advancing the epoch. Resume
        // preview only after routing finishes and if the paused source survived.
        if (std::exchange(editor->resumePreview, false))
            QTimer::singleShot(0, this, [this, key, epoch] {
                if (!m_detectorTracking && cameraEditsAllowed() && !key.isEmpty() &&
                    key == sceneVisionKey() && epoch == m_cameraInputEpoch && m_detectorBackend != "Offline")
                    StartContinuousCapture(true);
            });
        editor->waiting = false;
        editor->ticket = 0;
        editor->sourceKey.clear();
        editor->image->setFrame({});
        resetHomographyDraft(editor);
    }
}

void RobotWindow::solveGeometryDraft(HomographyEditorState* editor)
{
    editor->solved = editor->applied = false;
    editor->savedName.clear();
    editor->errorText.clear();
    editor->checkPixel.reset();
    editor->verify->setChecked(false);
    editor->actualX->clear();
    editor->actualY->clear();
    if (editor->matrix) editor->matrix->clear();
    const int count = editor->referenceCount();
    QVector<QPointF> pixels, robot;
    for (int i = 0; i < count; ++i) {
        const auto pixel = editor->image->reference(i);
        const auto measured = readRobotXY(editor->x[i], editor->y[i]);
        if (!pixel || !measured) break;
        pixels << *pixel;
        robot << *measured;
    }
    if (pixels.size() == count) {
        if (editor->similarity()) {
            const auto result = CalibrationMath::calculateImageSimilarity(pixels[0], pixels[1], robot[0], robot[1], editor->flip->isChecked());
            editor->solved = result.isValid;
            editor->transform = result.transform;
            editor->errorText = result.errorMessage;
        } else {
            const auto result = CalibrationMath::calculateHomography(pixels, robot);
            editor->solved = result.isValid;
            editor->transform = result.transform;
            editor->errorText = result.errorMessage;
        }
        if (editor->solved && CellCalibration::footprint(editor->transform, editor->image->frameSize(), false).isEmpty()) {
            editor->solved = false;
            editor->errorText = tr("This transform is not valid over the captured image.");
        }
        if (editor->solved && editor->matrix) {
            const auto& t = editor->transform;
            editor->matrix->setText(QStringLiteral("%1   %2   %3\n%4   %5   %6\n%7   %8   %9")
                .arg(t.m11(),0,'g',4).arg(t.m21(),0,'g',4).arg(t.m31(),0,'g',4)
                .arg(t.m12(),0,'g',4).arg(t.m22(),0,'g',4).arg(t.m32(),0,'g',4)
                .arg(t.m13(),0,'g',4).arg(t.m23(),0,'g',4).arg(t.m33(),0,'g',4));
        }
    }
    refreshGeometryCheck(editor);
}

void RobotWindow::showHomographyVerification(HomographyEditorState* editor, const QPointF& pixel)
{
    if (!editor->solved || !editor->verify->isChecked()) return;
    const QSignalBlocker blockX(editor->actualX), blockY(editor->actualY);
    editor->actualX->clear();
    editor->actualY->clear();
    editor->checkPixel = pixel;
    refreshGeometryCheck(editor);
    if (editor->error->text().isEmpty()) editor->actualX->setFocus();
}

void RobotWindow::refreshGeometryCheck(HomographyEditorState* editor)
{
    editor->check = {};
    editor->mapped->clear();
    editor->error->clear();
    if (editor->solved && editor->checkPixel) {
        QVector<QPointF> references;
        for (int i = 0; i < 4; ++i)
            if (auto pixel = editor->image->reference(i)) references << *pixel;
        const auto measured = readRobotXY(editor->actualX, editor->actualY);
        editor->check = GeometryCheck::verify(editor->transform, references, *editor->checkPixel, measured,
                                               editor->tolerance->value());
        if (editor->check.mapped) {
            editor->mapped->setText(tr("Mapped XY: %1, %2 mm")
                .arg(editor->check.mapped->x(),0,'f',3).arg(editor->check.mapped->y(),0,'f',3));
            if (editor->check.error)
                editor->error->setText(tr("XY error: %1 mm · %2").arg(*editor->check.error,0,'f',3)
                    .arg(editor->check.passes ? tr("within limit") : tr("above limit")));
        } else {
            editor->error->setText(tr("Choose a valid mark away from the reference points."));
        }
    }
    refreshMappingEditor(editor);
}

void RobotWindow::applyGeometryMapping(HomographyEditorState* editor)
{
    refreshMappingEditor(editor);
    if (!editor->apply->isEnabled())
        return;
    auto& vars = VariableManager::instance();
    QString namedKey;
    if (!editor->isQuick()) {
        namedKey = QStringLiteral("Geometry.Transforms.") + editor->savedName;
        const auto saved = vars.getVarScoped(ProjectName, namedKey);
        if (!saved.canConvert<QTransform>() || saved.value<QTransform>() != editor->transform) {
            editor->savedName.clear();
            refreshMappingEditor(editor);
            editor->status->setText(tr("The saved variable changed. Save the draft again before applying."));
            return;
        }
    }
    const auto size = editor->image->frameSize();
    const bool similarity = editor->similarity();
    const auto kind = similarity ? SceneMappingKind::Similarity : SceneMappingKind::Homography;
    const auto method = similarity ? tr("2-point similarity") : tr("4-point planar homography");
    const auto previousSize = m_sceneImageSize;
    m_sceneImageSize = size;
    if (!storeSceneVision(editor->transform, false, method, kind, editor->flip->isChecked()) ||
        !m_imagePipelineController->setProjectiveMapping(editor->transform, false, size)) {
        m_sceneImageSize = previousSize;
        editor->status->setText(tr("Mapping not applied. Check the calibration pairs."));
        return;
    }
    const auto prefix = ui->cbSelectedDetecting->currentText() + ".Calibration.Mapping.";
    QHash<QString, QVariant> values{{prefix + "IsValid", true}, {prefix + "Method", method},
        {prefix + "PointCount", editor->referenceCount()}, {prefix + "Variable", namedKey},
        {prefix + "VerificationErrorMm", *editor->check.error},
        {prefix + "UpdatedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
    if (similarity) {
        values.insert("MappingTransform", QVariant::fromValue(editor->transform));
        const auto& t = editor->transform;
        values.insert("MappingMatrix", QVariant::fromValue(QMatrix(t.m11(),t.m12(),t.m21(),t.m22(),t.dx(),t.dy())));
    } else {
        values.insert("PerspectiveTransform", QVariant::fromValue(editor->transform));
        const auto& t = editor->transform;
        // Built element by element: the Mat_ comma initializer does not compile with OpenCV 5.
        cv::Mat matrix(3, 3, CV_64F);
        const double cells[9] = {t.m11(), t.m21(), t.m31(), t.m12(), t.m22(), t.m32(), t.m13(), t.m23(), t.m33()};
        for (int i = 0; i < 9; ++i)
            matrix.at<double>(i / 3, i % 3) = cells[i];
        values.insert("PerspectiveMatrix", QVariant::fromValue(matrix));
    }
    vars.updateBatchScoped(ProjectName, values);
    vars.scheduleSave();
    editor->revision = m_imagePipelineController->revision();
    editor->applied = true;
    refreshMappingEditor(editor);
    if (editor->isQuick()) {
        statusBar()->showMessage(tr("XY mapping applied to this detector and camera."), 5000);
        editor->quickDialog->accept();
    }
}
