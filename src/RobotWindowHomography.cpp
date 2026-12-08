#include "RobotWindow.h"

#include "CalibrationMath.h"
#include "CellCalibration.h"
#include "DeviceCommandBroker.h"
#include "DeviceReplies.h"
#include "GeometryCheck.h"
#include "HomographyImageView.h"
#include "ImagePipelineController.h"
#include "UiTheme.h"
#include "ui_RobotWindow.h"

#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QLocale>
#include <QSignalBlocker>
#include <QSplitter>
#include <QScrollArea>
#include <QToolButton>
#include <array>
#include <utility>

namespace {
QString matrixText(const QTransform& t)
{
    return QStringLiteral("%1   %2   %3\n%4   %5   %6\n%7   %8   %9")
        .arg(t.m11(),0,'g',8).arg(t.m21(),0,'g',8).arg(t.m31(),0,'g',8)
        .arg(t.m12(),0,'g',8).arg(t.m22(),0,'g',8).arg(t.m32(),0,'g',8)
        .arg(t.m13(),0,'g',8).arg(t.m23(),0,'g',8).arg(t.m33(),0,'g',8);
}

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
    QPushButton* record = nullptr;
    QLabel* position = nullptr;
    quint64 positionRequest = 0, editGeneration = 0, requestedGeneration = 0;
    QString targetKey;
    quint64 targetEpoch = 0;
    bool similarity() const { return method->currentIndex() == 1; }
    int referenceCount() const { return similarity() ? 2 : 4; }
    HomographyImageView* image = nullptr;
    QPushButton* capture = nullptr;
    QToolButton* verify = nullptr;
    QToolButton* clear = nullptr;
    QLabel* source = nullptr;
    QLabel* status = nullptr;
    QPushButton* apply = nullptr;
    QCheckBox* flip = nullptr;
    QLabel* mapped = nullptr;
    QLabel* error = nullptr;
    QLabel* matrix = nullptr;
    QLineEdit *actualX = nullptr, *actualY = nullptr;
    QDoubleSpinBox* tolerance = nullptr;
    QString sourceKey, errorText;
    QVariantMap savedInputs;
    QString savedMatrix;
    bool restoredCheck = false;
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

void RobotWindow::openDetectorXYCalibration()
{
    if (m_detectorXYEditor || !CameraInstance || !m_imagePipelineController ||
        sceneVisionKey().isEmpty() || !ui->pbCalibrateImageMapping->isEnabled() ||
        !cameraEditsAllowed() || m_detectorTracking)
        return;

    setDeviceDockVisible(true, true);
    selectInventoryDevice(QStringLiteral("robot0"));
    if (auto* tabs = ui->tRobot->findChild<QTabWidget*>("robotControlTabs"))
        tabs->setCurrentIndex(0);
    auto* page = new QWidget(m_visionWorkspace);
    page->setObjectName(QStringLiteral("detectorXYCalibration"));
    auto* root = new QVBoxLayout(page);
    root->setContentsMargins(0, 0, 0, 0);
    auto* toolbar = new QHBoxLayout;
    auto* title = new QLabel(tr("Calibrate XY"), page);
    auto font = title->font();
    font.setBold(true);
    title->setFont(font);
    toolbar->addWidget(title);
    toolbar->addStretch();
    auto* method = new QComboBox(page);
    method->setObjectName(QStringLiteral("detectorXYMethod"));
    method->addItems({tr("4-Point Planar"), tr("2-Point Similarity")});
    const auto& vars = VariableManager::instance();
    const auto savedKind = vars.getVarScoped(ProjectName, sceneVisionKey() + ".MappingKind").toString();
    method->setCurrentIndex(savedKind == "similarity" ? 1 : 0);
    auto* label = new QLabel(tr("Method"), page);
    label->setBuddy(method);
    toolbar->addWidget(label);
    toolbar->addWidget(method);
    root->addLayout(toolbar);
    auto* pane = new QWidget(page);
    root->addWidget(pane, 1);
    m_detectorXYEditor = createHomographyEditor(pane, method);
    UiTheme::polishWidgetTree(page);
    m_visionWorkspace->addWidget(page);
    m_visionWorkspace->setCurrentWidget(page);
    captureGeometryImage(m_detectorXYEditor);
}

void RobotWindow::closeDetectorXYCalibration()
{
    auto* editor = std::exchange(m_detectorXYEditor, nullptr);
    if (!editor) return;
    editor->waiting = false;
    editor->positionRequest = 0;
    restoreCalibrationPreview(editor);
    auto* page = m_visionWorkspace->currentWidget();
    m_visionWorkspace->setCurrentIndex(0);
    m_visionWorkspace->removeWidget(page);
    page->hide();
    page->setObjectName({});
    page->deleteLater();
}

RobotWindow::HomographyEditorState* RobotWindow::createHomographyEditor(
    QWidget* pane, QComboBox* method)
{
    auto* editor = new HomographyEditorState(pane);
    editor->method = method;
    editor->targetKey = sceneVisionKey();
    editor->targetEpoch = m_cameraInputEpoch;
    const auto& vars = VariableManager::instance();
    const auto kind = vars.getVarScoped(ProjectName, editor->targetKey + ".MappingKind").toString();
    const auto stored = vars.getVarScoped(ProjectName, editor->targetKey +
        (kind == "projective" ? ".ProjectiveMapping" : ".Mapping"));
    if (stored.canConvert<QTransform>())
        editor->savedMatrix = matrixText(stored.value<QTransform>());
    if (kind == "similarity" || kind == "projective")
        editor->savedInputs = vars.getVarScoped(ProjectName, editor->targetKey + ".MappingInputs").toMap();
    for (int i = 0; i < 4; ++i) {
        editor->x[i] = new QLineEdit(pane);
        editor->y[i] = new QLineEdit(pane);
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
    auto* canvas = new QFrame(preview);
    canvas->setFrameShape(QFrame::StyledPanel);
    auto* canvasLayout = new QVBoxLayout(canvas);
    canvasLayout->setContentsMargins(1, 1, 1, 1);
    canvasLayout->setSpacing(0);
    editor->status = new QLabel(canvas);
    editor->status->setWordWrap(true);
    editor->status->setTextFormat(Qt::PlainText);
    editor->status->setObjectName("homographyStatus");
    editor->status->setMargin(6);
    canvasLayout->addWidget(editor->status);
    editor->image = new HomographyImageView(canvas);
    editor->image->setObjectName("homographyImage");
    editor->image->setMinimumWidth(240);
    editor->image->setReferenceOutlineVisible(true);
    editor->image->setFrameShape(QFrame::NoFrame);
    canvasLayout->addWidget(editor->image, 1);
    previewLayout->addWidget(canvas, 1);

    auto* scroll = new QScrollArea(splitter);
    scroll->setWidgetResizable(true);
    scroll->setMinimumWidth(230);
    auto* inspector = new QWidget;
    scroll->setWidget(inspector);
    auto* options = new QVBoxLayout(inspector);
    options->setContentsMargins(7, 0, 0, 0);
    auto* pairs = new QGridLayout;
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
    editor->position = new QLabel(inspector);
    editor->position->setWordWrap(true);
    options->addWidget(editor->position);
    editor->record = new QPushButton(inspector);
    editor->record->setObjectName("recordCalibrationXY");
    editor->record->setToolTip(tr("Read Robot 1 work coordinates into the selected point. Does not move the robot."));
    options->addWidget(editor->record);
    editor->flip = new QCheckBox(tr("Flip image Y"), inspector);
    editor->flip->setChecked(editor->similarity() &&
        vars.getVarScoped(ProjectName, editor->targetKey + ".SimilarityFlipY", true).toBool());
    editor->flip->setToolTip(tr("Use the independent check to determine the correct handedness."));
    options->addWidget(editor->flip);
    editor->verify = new QToolButton(inspector);
    editor->verify->setText(tr("Check point"));
    editor->verify->setObjectName("homographyVerify");
    editor->verify->setCheckable(true);
    editor->verify->setToolTip(tr("Optional. Pick an independent mark and enter its measured XY. Turn off to apply without a check."));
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

    {
        if (!editor->savedMatrix.isEmpty()) {
            auto* saved = new QLabel(editor->savedInputs.isEmpty()
                ? tr("Previous calibration: matrix only. New points are saved with Apply mapping.")
                : tr("Saved calibration for this camera and job."), inspector);
            saved->setWordWrap(true);
            options->addWidget(saved);
        }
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
        matrixButton->setChecked(!editor->savedMatrix.isEmpty() && editor->savedInputs.isEmpty());
    }
    options->addStretch();
    splitter->addWidget(preview);
    splitter->addWidget(scroll);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 1);
    layout->addWidget(splitter, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, pane);
    editor->apply = buttons->addButton(tr("Apply mapping"), QDialogButtonBox::ApplyRole);
    editor->apply->setObjectName("detectorXYApplyMapping");
    editor->apply->setToolTip(tr("Apply the XY mapping to the selected camera and job."));
    connect(buttons, &QDialogButtonBox::rejected, this, &RobotWindow::closeDetectorXYCalibration);
    layout->addWidget(buttons);
    UiTheme::setControlRole(editor->apply, QStringLiteral("primary"));

    connect(fit, &QToolButton::clicked, editor->image, &HomographyImageView::fitFrame);
    connect(editor->clear, &QToolButton::clicked, editor, [this, editor] { resetHomographyDraft(editor); });
    connect(editor->capture, &QPushButton::clicked, editor, [this, editor] { captureGeometryImage(editor); });
    connect(editor->flip, &QCheckBox::toggled, editor, [this, editor] { solveGeometryDraft(editor); });
    connect(editor->verify, &QToolButton::toggled, editor, [this, editor](bool checked) {
        ++editor->editGeneration;
        editor->image->setVerificationMode(checked);
        editor->rows[editor->selected]->setChecked(!checked);
        editor->checkPixel.reset();
        editor->restoredCheck = false;
        const QSignalBlocker bx(editor->actualX), by(editor->actualY);
        editor->actualX->clear();
        editor->actualY->clear();
        refreshGeometryCheck(editor);
    });
    const auto refreshCheck = [this, editor] { ++editor->editGeneration; refreshGeometryCheck(editor); };
    connect(editor->actualX, &QLineEdit::textChanged, editor, refreshCheck);
    connect(editor->actualY, &QLineEdit::textChanged, editor, refreshCheck);
    connect(editor->tolerance, qOverload<double>(&QDoubleSpinBox::valueChanged), editor, refreshCheck);
    connect(editor->image, &HomographyImageView::verificationPicked, editor,
            [this, editor](const QPointF& pixel) { showHomographyVerification(editor, pixel); });
    connect(editor->image, &HomographyImageView::referenceSelected, editor,
            [this, editor](int index) { selectHomographyReference(editor, index); });
    connect(editor->image, &HomographyImageView::referencePicked, editor,
            [this, editor](int i, const QPointF& pixel) {
        editor->pixels[i]->setText(tr("%1, %2").arg(pixel.x(), 0, 'f', 0).arg(pixel.y(), 0, 'f', 0));
        selectHomographyReference(editor, i);
        solveGeometryDraft(editor);
    });
    connect(editor->apply, &QPushButton::clicked, editor, [this, editor] { applyGeometryMapping(editor); });
    connect(method, qOverload<int>(&QComboBox::currentIndexChanged), editor, [this, editor](int index) {
        if (index < 2) resetHomographyDraft(editor);
    });
    const auto refresh = [this, editor] { refreshMappingEditor(editor); };
    connect(m_cellSupervisor, &CellSupervisor::ActiveOwnersChanged, editor, refresh);
    connect(ui->cbSelectedRobot, &QComboBox::currentIndexChanged, editor, [editor, refresh] {
        ++editor->editGeneration;
        refresh();
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::QueueDepthChanged, editor,
            [refresh](const QString& device) { if (device == "robot0") refresh(); });
    connect(editor->record, &QPushButton::clicked, editor, [this, editor] {
        refreshMappingEditor(editor);
        if (m_detectorXYEditor != editor || !editor->record->isEnabled()) return;
        editor->requestedGeneration = editor->editGeneration;
        editor->positionRequest = m_deviceCommandBroker->Submit("manual/calibrate-xy", "robot0",
            "PositionOffset", DeviceCommandBroker::Origin::Manual, true, 3000);
        refreshMappingEditor(editor);
    });
    // Queue delivery so even a synchronous provider is matched to the returned ticket.
    connect(m_deviceCommandBroker, &DeviceCommandBroker::ResponseForOwner, editor,
        [this, editor](const QString& owner, const QString& device, const QString& reply, quint64 id) {
        if (m_detectorXYEditor != editor || owner != "manual/calibrate-xy" || device != "robot0" ||
            !id || id != editor->positionRequest) return;
        editor->positionRequest = 0;
        refreshMappingEditor(editor);
        if (editor->requestedGeneration != editor->editGeneration || !editor->record->isEnabled() ||
            !editor->record->isVisible() || !DeviceReplies::position(reply)) {
            statusBar()->showMessage(tr("XY was not recorded. Select the point and read again."), 5000);
            return;
        }
        const bool check = editor->verify->isChecked();
        auto* x = check ? editor->actualX : editor->x[editor->selected];
        auto* y = check ? editor->actualY : editor->y[editor->selected];
        const auto axes = reply.split(',');
        const QSignalBlocker bx(x), by(y);
        x->setText(axes[0].trimmed());
        y->setText(axes[1].trimmed());
        if (check) refreshGeometryCheck(editor);
        else solveGeometryDraft(editor);
    }, Qt::QueuedConnection);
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
        const bool first = !editor->image->hasFrame();
        const bool sameSize = !first && editor->image->frameSize() == frame.size();
        std::array<std::optional<QPointF>, 4> references;
        for (int i = 0; i < editor->referenceCount(); ++i)
            references[i] = editor->image->reference(i);
        editor->image->setFrame(frame);
        if (sameSize) {
            for (int i = 0; i < editor->referenceCount(); ++i)
                if (references[i]) editor->image->setReference(i, *references[i]);
            selectHomographyReference(editor, editor->selected);
            solveGeometryDraft(editor);
        } else {
            resetHomographyDraft(editor);
            if (first && !restoreGeometryInputs(editor) && !editor->savedInputs.isEmpty()) {
                editor->errorText = tr("Saved points do not match this frame or method. Pick new references.");
                refreshMappingEditor(editor);
            }
        }
        restoreCalibrationPreview(editor);
    });
    resetHomographyDraft(editor);
    restoreGeometryInputs(editor);
    return editor;
}

bool RobotWindow::mappingInputAvailable(const HomographyEditorState* editor) const
{
    const auto key = sceneVisionKey();
    return CameraInstance && m_imagePipelineController && !key.isEmpty() && !m_detectorBackend.isEmpty() &&
        m_detectorBackend != QStringLiteral("Offline") && cameraEditsAllowed() && !m_detectorTracking &&
        editor->targetKey == key && editor->targetEpoch == m_cameraInputEpoch;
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
    editor->resumePreview = CameraTimer.isActive();
    ++editor->editGeneration;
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
    refreshMappingEditor(m_detectorXYEditor);
}

void RobotWindow::refreshMappingEditor(HomographyEditorState* editor)
{
    if (!editor || !m_imagePipelineController) return;
    const bool editable = cameraEditsAllowed() && !m_detectorTracking;
    const bool targetChanged = editor->targetKey != sceneVisionKey() || editor->targetEpoch != m_cameraInputEpoch;
    const bool available = mappingInputAvailable(editor);
    const bool currentFrame = mappingFrameIsCurrent(editor);
    const bool ready = available && currentFrame && !editor->waiting;
    const bool robot = selectedDeviceName(DeviceManager::ROBOT) == "robot0" && m_selectedRobotConnected;
    const bool check = editor->verify->isChecked();
    const QString target = check ? tr("Check") : tr("P%1").arg(editor->selected + 1);
    editor->record->setText(editor->positionRequest ? tr("Reading XY…") : tr("Record XY → %1").arg(target));
    editor->record->setEnabled(ready && robot && !editor->positionRequest &&
        (check ? editor->check.mapped.has_value() : editor->image->reference(editor->selected).has_value()) &&
        m_deviceCommandBroker->cellState() == "Ready" && m_localJogDevice != "robot0" &&
        !m_deviceCommandBroker->needsReconnect("robot0") && !m_deviceCommandBroker->pendingCommandCount("robot0"));
    const auto& vars = VariableManager::instance();
    editor->position->setText(robot ? tr("Robot 1 · X %1   Y %2 mm").arg(
        vars.getVarScoped(ProjectName, "robot0.Position.X").toString(),
        vars.getVarScoped(ProjectName, "robot0.Position.Y").toString())
                                    : tr("Robot 1 · Select and connect to record XY"));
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
    editor->actualX->setEnabled(ready && editor->check.mapped.has_value());
    editor->actualY->setEnabled(ready && editor->check.mapped.has_value());
    const bool checkReady = !check || (!editor->restoredCheck &&
        GeometryCheck::canApply(editor->check, GeometryCheck::Workflow::QuickCalibration, false));
    editor->apply->setEnabled(ready && !editor->positionRequest && editor->solved && !editor->applied && checkReady);
    if (targetChanged)
        editor->status->setText(tr("Detector input changed. Close and reopen Calibrate XY."));
    else if (!editable)
        editor->status->setText(tr("Stop tracking or the running program before changing the mapping."));
    else if (editor->waiting)
        editor->status->setText(tr("Capturing image…"));
    else if (!available || !currentFrame)
        editor->status->setText(available ? tr("Capture an image for this detector input.") :
            tr("Connect this camera to edit and verify the mapping."));
    else if (editor->applied)
        editor->status->setText(tr("Active in this Detector."));
    else if (editor->positionRequest)
        editor->status->setText(tr("Reading robot XY for %1…").arg(target));
    else if (!editor->errorText.isEmpty())
        editor->status->setText(editor->errorText);
    else if (editor->restoredCheck)
        editor->status->setText(tr("Saved check shown. Pick a new mark or turn off Check point to apply without checking."));
    else if (check && editor->apply->isEnabled() && editor->check.error)
        editor->status->setText(tr("Check passed (%1 mm within %2 mm). Click Apply mapping to use this calibration.")
            .arg(*editor->check.error, 0, 'f', 3).arg(editor->tolerance->value(), 0, 'f', 2));
    else if (editor->check.error)
        editor->status->setText(tr("Error %1 mm exceeds %2 mm. Recheck the mark and measured XY before applying.")
            .arg(*editor->check.error, 0, 'f', 3).arg(editor->tolerance->value(), 0, 'f', 2));
    else if (check && editor->checkPixel && !editor->check.mapped)
        editor->status->setText(tr("Invalid check point. Click a different mark away from the reference points."));
    else if (check && editor->check.mapped)
        editor->status->setText(!robot ? tr("Enter the measured X and Y of this mark, or connect Robot 1 to record XY.")
            : editor->record->isEnabled() ? tr("Jog Robot 1 to this mark, stop, then click Record XY → Check.")
            : tr("Wait for Robot 1 to be ready and stationary to record XY, or enter measured X and Y."));
    else if (check && editor->solved)
        editor->status->setText(tr("References complete. Click a different mark on this image for the check point."));
    else if (editor->solved)
        editor->status->setText(tr("Ready to apply. Check point is optional."));
    else if (!editor->image->reference(editor->selected))
        editor->status->setText(tr("Click reference %1 on the image.").arg(editor->selected + 1));
    else if (!readRobotXY(editor->x[editor->selected], editor->y[editor->selected]))
        editor->status->setText(robot ? tr("Jog to %1, stop, then click Record XY → %1 or enter its measured X and Y.").arg(target)
                                      : tr("Enter the measured X and Y for %1.").arg(target));
    else {
        for (int i = 0; i < editor->referenceCount(); ++i) {
            if (!editor->image->reference(i) || !readRobotXY(editor->x[i], editor->y[i])) {
                editor->status->setText(tr("Select P%1 to complete its image point and measured XY.").arg(i + 1));
                break;
            }
        }
    }
}

void RobotWindow::selectHomographyReference(HomographyEditorState* editor, int index)
{
    if (index < 0 || index >= editor->referenceCount()) return;
    ++editor->editGeneration;
    editor->verify->setChecked(false);
    editor->selected = index;
    for (int i = 0; i < editor->referenceCount(); ++i)
        editor->rows[i]->setChecked(i == index);
    editor->image->selectReference(index);
    refreshMappingEditor(editor);
}

void RobotWindow::resetHomographyDraft(HomographyEditorState* editor)
{
    editor->actualX->clear();
    editor->actualY->clear();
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

bool RobotWindow::restoreGeometryInputs(HomographyEditorState* editor)
{
    const auto& data = editor->savedInputs;
    const QSize size(data.value("width").toInt(), data.value("height").toInt());
    const auto rows = data.value("references").toList();
    const int count = editor->referenceCount();
    if (data.value("kind").toString() != (editor->similarity() ? "similarity" : "projective") ||
        size.isEmpty() || (editor->image->hasFrame() && editor->image->frameSize() != size) ||
        rows.size() != count)
        return false;
    // Validate all rows, including the independent mark, before changing the form.
    auto pairs = rows;
    const bool hasCheck = data.contains("verification");
    if (hasCheck) pairs.append(data.value("verification"));
    QVector<QPointF> pixels, measured;
    for (const auto& pair : pairs) {
        const auto values = pair.toList();
        if (values.size() != 4) return false;
        std::array<double, 4> coordinates;
        for (int i = 0; i < 4; ++i) {
            bool ok = false;
            coordinates[i] = values[i].toDouble(&ok);
            if (!ok || !qIsFinite(coordinates[i])) return false;
        }
        if (coordinates[0] < 0 || coordinates[0] >= size.width() ||
            coordinates[1] < 0 || coordinates[1] >= size.height()) return false;
        pixels.append(QPointF(coordinates[0], coordinates[1]));
        measured.append(QPointF(coordinates[2], coordinates[3]));
    }
    bool ok = false;
    const double tolerance = data.value("tolerance").toDouble(&ok);
    if (!ok || !qIsFinite(tolerance) || tolerance < editor->tolerance->minimum() ||
        tolerance > editor->tolerance->maximum()) return false;
    const auto fill = [](QLineEdit* x, QLineEdit* y, QPointF value) {
        const QSignalBlocker bx(x), by(y);
        x->setText(QString::number(value.x(), 'g', 16));
        y->setText(QString::number(value.y(), 'g', 16));
    };
    for (int i = 0; i < count; ++i) {
        editor->image->setReference(i, pixels[i]);
        editor->pixels[i]->setText(tr("%1, %2").arg(pixels[i].x(), 0, 'f', 1).arg(pixels[i].y(), 0, 'f', 1));
        fill(editor->x[i], editor->y[i], measured[i]);
    }
    editor->tolerance->setValue(tolerance);
    solveGeometryDraft(editor);
    if (hasCheck) {
        editor->verify->setChecked(true);
        editor->checkPixel = pixels.last();
        editor->image->setVerificationPoint(pixels.last());
        fill(editor->actualX, editor->actualY, measured.last());
        editor->restoredCheck = true;
        refreshGeometryCheck(editor);
    }
    return true;
}

void RobotWindow::clearHomographyImage()
{
    if (auto* editor = m_detectorXYEditor) {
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
    ++editor->editGeneration;
    editor->solved = editor->applied = false;
    editor->restoredCheck = false;
    editor->errorText.clear();
    editor->checkPixel.reset();
    editor->verify->setChecked(false);
    editor->image->setVerificationMode(false);
    if (editor->matrix) editor->matrix->setText(editor->savedMatrix.isEmpty() ? QString() :
        tr("Saved matrix:\n%1").arg(editor->savedMatrix));
    const int count = editor->referenceCount();
    QVector<QPointF> pixels, robot;
    for (int i = 0; i < count; ++i) {
        const auto pixel = editor->image->reference(i);
        const auto measured = readRobotXY(editor->x[i], editor->y[i]);
        if (!pixel || !measured) break;
        pixels << *pixel;
        robot << *measured;
    }
    if (pixels.size() == count && editor->image->hasFrame()) {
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
            editor->matrix->setText(matrixText(editor->transform));
        }
    }
    refreshGeometryCheck(editor);
}

void RobotWindow::showHomographyVerification(HomographyEditorState* editor, const QPointF& pixel)
{
    if (!editor->solved || !editor->verify->isChecked()) return;
    ++editor->editGeneration;
    const QSignalBlocker blockX(editor->actualX), blockY(editor->actualY);
    editor->actualX->clear();
    editor->actualY->clear();
    editor->checkPixel = pixel;
    editor->restoredCheck = false;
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
        {prefix + "PointCount", editor->referenceCount()}, {prefix + "Variable", QString()},
        {prefix + "UpdatedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
    const auto pair = [](QPointF pixel, QPointF measured) {
        return QVariantList{pixel.x(), pixel.y(), measured.x(), measured.y()};
    };
    QVariantList references;
    for (int i = 0; i < editor->referenceCount(); ++i)
        references.append(QVariant(pair(*editor->image->reference(i), *readRobotXY(editor->x[i], editor->y[i]))));
    QVariantMap inputs{
        {"kind", similarity ? "similarity" : "projective"}, {"width", size.width()}, {"height", size.height()},
        {"references", references}, {"tolerance", editor->tolerance->value()}};
    if (editor->verify->isChecked()) {
        inputs.insert("verification", pair(*editor->checkPixel, *readRobotXY(editor->actualX, editor->actualY)));
        values.insert(prefix + "VerificationErrorMm", *editor->check.error);
    } else {
        vars.removeVarScoped(ProjectName, prefix + "VerificationErrorMm");
    }
    values.insert(editor->targetKey + ".MappingInputs", inputs);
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
    statusBar()->showMessage(tr("XY mapping applied to this detector and camera."), 5000);
    closeDetectorXYCalibration();
}
