#include "ActivityLog.h"
#include "YoloDetectorPanel.h"
#include "CameraCalibration.h"
#include "CameraSelectionDialog.h"
#include "CellCalibration.h"
#include "CellScene.h"
#include "PhoneCameraDialog.h"
#include "RobotWindow.h"
#include "UiTheme.h"
#include "ui_RobotWindow.h"
#include "GeometryPage.h"
#include "ui_GeometryPage.h"
#include "VisionPage.h"
#include "ui_VisionPage.h"

#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QPermissions>
#endif
#include <utility>

namespace
{
const QString images = QStringLiteral("media");
const QString industrialSetup = QStringLiteral("industrialSetup");
const QString usb = QStringLiteral("Webcam");
const QString phone = QStringLiteral("Phone Camera");
const QString industrial = QStringLiteral("Industrial Camera");
const QString lastOpenUsb = QStringLiteral("Camera.LastOpenUsb");
const QString reopenAtStartup = QStringLiteral(".ReopenAtStartup");

class UsbDevicePreview final : public QLabel
{
public:
    explicit UsbDevicePreview(QWidget* parent) : QLabel(parent)
    {
        setObjectName("usbDevicePreview");
        setAccessibleName(tr("Live camera preview"));
        setAlignment(Qt::AlignCenter);
        setMinimumHeight(112);
        setMaximumHeight(260);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
        setFrameShape(QFrame::StyledPanel);
        timer.setInterval(125);
    }

    QTimer timer;
    bool pending = false;

protected:
    void showEvent(QShowEvent* event) override
    {
        QLabel::showEvent(event);
        setText(tr("Waiting for image…"));
        timer.start();
    }

    void hideEvent(QHideEvent* event) override
    {
        timer.stop();
        clear();
        QLabel::hideEvent(event);
    }
};
QString usbIdentity(int index, const QString& nativeId)
{
    return nativeId.isEmpty() ? QStringLiteral("webcam-index:%1").arg(index)
                              : QStringLiteral("webcam:") + nativeId;
}

void setFieldVisible(QFormLayout* layout, QWidget* field, bool show)
{
    field->setVisible(show);
    if (auto* label = layout->labelForField(field))
        label->setVisible(show);
}
} // namespace

bool RobotWindow::cameraEditsAllowed() const
{
    return !m_cellSupervisor || m_cellSupervisor->activeOwners().isEmpty();
}

QString RobotWindow::detectorInput() const
{
    return m_detectorCamera ? m_detectorCamera->currentData().toString() : QString();
}

bool RobotWindow::selectDetectorSource(const QString& id)
{
    if (!cameraEditsAllowed() || m_detectorTracking ||
        (!id.isEmpty() && id != images && CellScene::cameraIdentity(ProjectName,id).isEmpty()))
        return false;
    auto& vars = VariableManager::instance();
    vars.updateVarScoped(ProjectName,m_visionPage->ui->cbSelectedDetecting->currentText() + ".CameraSourceId",id);
    vars.scheduleSave();
    refreshCameraDevices();
    refreshDetectorCameraRouting();
    return true;
}

void RobotWindow::selectFirstCameraIfUnset(const QString& id)
{
    if (id.isEmpty() || !m_detectorCamera || !detectorInput().isEmpty())
        return;
    const auto cameras = CellScene::cameras(ProjectName, {});
    if (cameras.size() == 1 && cameras.first().id == id)
        selectDetectorSource(id);
}

int RobotWindow::detectorTrackingTarget() const
{
    bool valid = false;
    const int id = m_visionPage->ui->cbTrackingThreadForCamera->currentData().toInt(&valid);
    return valid && TrackingManagerInstance && id >= 0 &&
                   id < TrackingManagerInstance->Trackings.size() ? id : -1;
}

bool RobotWindow::detectorHasLiveInput() const
{
    return detectorInput().startsWith("camera") && m_detectorBackend != "Offline" &&
           !m_detectorBackend.isEmpty();
}

void RobotWindow::refreshDetectorTrackingTargets()
{
    if (!m_detectorStatus || !TrackingManagerInstance)
        return;
    auto* target = m_visionPage->ui->cbTrackingThreadForCamera;
    const QSignalBlocker blocker(target);
    const int saved = VariableManager::instance().getVarScoped(ProjectName,
        m_visionPage->ui->cbSelectedDetecting->currentText() + ".TrackingTarget", 0).toInt();
    target->clear();
    target->addItem(tr("None"), -1);
    for (auto* tracking : TrackingManagerInstance->Trackings)
        target->addItem(tr("Tracking %1").arg(tracking->ID + 1), tracking->ID);
    target->setCurrentIndex(qMax(0, target->findData(saved)));
    if (const int id = detectorTrackingTarget(); id >= 0) {
        const auto* tracking = TrackingManagerInstance->Trackings.at(id);
        m_visionPage->ui->leDetectingObjectListName->setText(tracking->GetListName());
        const auto bounds = tracking->TrackingBounds();
        m_visionPage->ui->leLimitMinX->setText(QString::number(bounds.left()));
        m_visionPage->ui->leLimitMaxX->setText(QString::number(bounds.right()));
        m_visionPage->ui->leLimitMinY->setText(QString::number(bounds.top()));
        m_visionPage->ui->leLimitMaxY->setText(QString::number(bounds.bottom()));
    } else {
        m_visionPage->ui->leDetectingObjectListName->clear();
    }
    UpdateObjectsToView();
    refreshDetectorControls();
}

void RobotWindow::refreshDetectorControls()
{
    if (!m_detectorStatus)
        return;
    const auto inputs = visionInputs();
    m_visionState = VisionWorkflow::evaluate(inputs);
    const QString& blocked = m_visionState.blocked;
    const bool ready = inputs.sourceReady;
    const int target = inputs.trackingTarget;
    // A blocked button stays clickable when a step can fix the problem: the
    // click opens that step instead of starting.
    const int fix = m_visionState.blockedStep;
    m_detectorTrackingButton->setEnabled(m_detectorTracking || blocked.isEmpty() || fix >= 0);
    m_detectorTrackingButton->setToolTip(blocked.isEmpty()
        ? tr("Send detections to the selected tracking list.")
        : fix >= 0 ? tr("%1. Click to open the %2 step.").arg(blocked, VisionWorkflow::title(fix))
                   : blocked);
    const bool opensSetup = !m_detectorTracking && !blocked.isEmpty() && fix >= 0;
    m_detectorTrackingButton->setText(m_detectorTracking ? tr("Stop tracking") :
        opensSetup ? tr("Open %1").arg(VisionWorkflow::title(fix)) : tr("Start tracking"));
    UiTheme::setControlRole(m_detectorTrackingButton, m_detectorTracking ? QStringLiteral("danger") :
        opensSetup ? QStringLiteral("primary") : QStringLiteral("success"));
    m_visionPage->ui->cbTrackingThreadForCamera->setEnabled(!m_detectorTracking && cameraEditsAllowed());
    m_visionPage->ui->pbClearDetectObjects->setEnabled(target >= 0 && ObjectModel->rowCount() > 0 &&
                                         !m_detectorTracking && cameraEditsAllowed());
    m_visionPage->ui->cbDetectingAlgorithm->setEnabled(!m_detectorTracking && cameraEditsAllowed());
    for (auto* widget : {static_cast<QWidget*>(m_visionPage->ui->tbAutoResizeImage), static_cast<QWidget*>(m_visionPage->ui->leImageWidth),
         static_cast<QWidget*>(m_visionPage->ui->leImageHeight), static_cast<QWidget*>(m_visionPage->ui->pbWarpTool),
         static_cast<QWidget*>(m_visionPage->ui->pbCropTool)})
        widget->setEnabled(!m_detectorTracking && cameraEditsAllowed());
    const bool multiTool = m_visionPage->ui->cbDetectingAlgorithm->currentText() == QLatin1String(DetectorTools::Mode);
    m_visionPage->ui->gbCameraObject->setVisible(!multiTool);
    if (m_yoloPanel) m_yoloPanel->setEditingAllowed(!m_detectorTracking && cameraEditsAllowed());
    const QString filterLabel = multiTool ? tr("Tools…") : tr("Filter");
    m_visionPage->ui->pbFilterTool->setAccessibleName(filterLabel);
    m_visionPage->ui->pbFilterTool->setText(m_compactDetectorTools ? QString() : filterLabel);
    m_visionPage->ui->pbFilterTool->setToolTip(multiTool ? tr("Configure the tools in this job.")
                                          : tr("Box one object to sample its color and size."));
    m_visionPage->ui->pbFilterTool->setEnabled(ready && !m_detectorTracking && cameraEditsAllowed() &&
        !usesExternalVision(m_visionPage->ui->cbDetectingAlgorithm->currentText()));
    m_visionPage->ui->pbGetSizeTool->setVisible(!multiTool);
    m_visionPage->ui->pbGetSizeTool->setEnabled(ready && !multiTool && !m_detectorTracking && cameraEditsAllowed());
    const bool savedMapping = !ready && !sceneVisionKey().isEmpty() &&
        VariableManager::instance().containsFullKeyScoped(ProjectName, sceneVisionKey() + ".MappingKind");
    m_visionPage->ui->pbCalibrateImageMapping->setEnabled((ready || savedMapping) && !m_detectorTracking && cameraEditsAllowed());
    const bool trackingReady = inputs.trackingReady;
    const QString status = m_visionState.steps[VisionWorkflow::Run].summary;
    const QString detail = m_visionState.runDetail;
    m_detectorStatus->setText(m_detectorFault.isEmpty() ? status : tr("Camera issue"));
    m_detectorStatus->setToolTip(m_detectorFault.isEmpty() ? detail : m_detectorFault);
    UiTheme::setStatusRole(m_detectorStatus, trackingReady && m_detectorFault.isEmpty()
        ? QStringLiteral("success")
        : !m_detectorFault.isEmpty() || m_detectorTracking ? QStringLiteral("warning") : QStringLiteral("muted"));
    updateDetectedObjectsStatus();
    refreshReadXYAvailability();
    refreshBeltTrackingControls();
    refreshCameraMotionReadout();
    refreshHomographyEditor();
}

void RobotWindow::startDetectorTracking(bool start)
{
    if (!start) {
        stopDetectorTracking();
        if (detectorHasLiveInput())
            CameraTimer.start(qBound(10, m_visionPage->ui->leCaptureInterval->text().toInt(), 10000));
        refreshDetectorControls();
        return;
    }
    const int target = detectorTrackingTarget();
    if (!cameraEditsAllowed() || !detectorHasLiveInput() || target < 0 || needsBeltCalibration(target) ||
        !m_imagePipelineController->hasValidMapping())
        return;
    CameraTimer.stop();
    CameraInstance->cancelPeriodicCaptures();
    m_imagePipelineController->resetFrameJobs(tr("Tracking started"));
    m_detectorFault.clear();
    m_detectorTrackingHealth.clear();
    m_detectorTracking = true;
    m_runningDetectorTrackingId = target;
    // Show the Run page, but leave a settings panel the user has hidden alone.
    if (m_visionPages)
        m_visionPages->setCurrentIndex(VisionWorkflow::Run);
    showTrackedObjectList(true);
    CameraTimer.start(usesCameraMotion(target) ? qRound(1000.0 / detectorCameraMotionFps(target))
                                             : qBound(10, m_visionPage->ui->leCaptureInterval->text().toInt(), 10000));
    VariableManager::instance().updateVarScoped(ProjectName,
        m_visionPage->ui->cbSelectedDetecting->currentText() + ".IsOpen", true, VariableManager::Persistence::Runtime);
    refreshDetectorControls();
}

void RobotWindow::stopDetectorTracking()
{
    if (!m_detectorTracking)
        return;
    m_detectorTracking = false;
    m_detectorTrackingHealth.clear();
    const int target = std::exchange(m_runningDetectorTrackingId, -1);
    CameraTimer.stop();
    CameraInstance->cancelPeriodicCaptures();
    m_imagePipelineController->resetFrameJobs(tr("Tracking stopped"));
    if (target >= 0 && TrackingManagerInstance && target < TrackingManagerInstance->Trackings.size())
        QMetaObject::invokeMethod(TrackingManagerInstance->Trackings[target],
                                  &Tracking::CancelPeriodicVisionFrames, Qt::QueuedConnection);
    const QString profile = m_chosenDetectorInput.section('.', 0, 0);
    if (!profile.isEmpty())
        VariableManager::instance().updateVarScoped(ProjectName, profile + ".IsOpen", false,
                                                     VariableManager::Persistence::Runtime);
    refreshDetectorControls();
}

void RobotWindow::detectorCaptureTick()
{
    if (m_imagePipelineController && !m_imagePipelineController->busy())
        CameraInstance->queuePeriodicCapture(m_detectorTracking ? m_runningDetectorTrackingId : -1,
                                             m_cameraInputEpoch);
}

QString RobotWindow::cameraBackend(const QString& id) const
{
    const auto identity = CellScene::cameraIdentity(ProjectName, id);
    if (identity.startsWith("phone:"))
        return phone;
    if (identity.startsWith("industrial:"))
        return industrial;
    if (identity.startsWith("webcam:") || identity.startsWith("webcam-index:"))
        return usb;
    return {};
}

QString RobotWindow::calibrationLensKey() const
{
    return detectorInput().isEmpty() || detectorInput() == images ? QString()
                                                                  : detectorInput() + ".Intrinsic";
}

void RobotWindow::setupCameraDevices(QMenu* menu)
{
    menu->addSeparator();
    menu->addAction(
        tr("USB camera"), this,
        [this]
        {
            if (!cameraEditsAllowed())
                return;
            if (cameraBackend(m_liveVisionCamera) == usb || isCameraOpenPending)
            {
                statusBar()->showMessage(tr("Disconnect the active USB camera before scanning."),
                                         5000);
                return;
            }
            bool accepted = false;
            QString identity, name;
            int backend = cv::CAP_ANY;
            const int index = CameraSelectionDialog::getCameraID(this, &accepted, &identity, &name,
                                                                 &backend, {}, true);
            if (!accepted || index < 0 || !cameraEditsAllowed())
                return;
            const QString id =
                CellScene::rememberCamera(ProjectName, usbIdentity(index, identity), name, true);
            refreshDeviceInventory();
            selectFirstCameraIfUnset(id);
            selectInventoryDevice(id);
            if (!id.isEmpty() && m_liveVisionCamera.isEmpty() && !isCameraOpenPending)
                openUsbCamera(id, index, backend, identity, false);
        });
    menu->addAction(tr("GigE / USB3 Vision camera"), this,
                    [this] { selectInventoryDevice(industrialSetup); });
    menu->addAction(tr("Phone camera"), this,
                    [this]
                    {
                        if (!cameraEditsAllowed())
                            return;
                        const auto id = CellScene::rememberCamera(ProjectName, "phone:station",
                                                                  tr("Phone camera"), true);
                        refreshDeviceInventory();
                        selectFirstCameraIfUnset(id);
                        selectInventoryDevice(id);
                    });

    m_cameraDevicePage = new QWidget(m_deviceNavigation);
    m_cameraDevicePage->setObjectName("cameraDevicePage");
    auto* root = new QVBoxLayout(m_cameraDevicePage);
    root->setContentsMargins(10, 6, 10, 8);
    auto* connection = new QHBoxLayout;
    m_cameraDeviceState = new QLabel(m_cameraDevicePage);
    m_cameraDeviceState->setWordWrap(true);
    connection->addWidget(m_cameraDeviceState, 1);
    m_cameraDeviceAction = new QPushButton(tr("Connect"), m_cameraDevicePage);
    m_cameraDeviceAction->setObjectName("cameraDeviceConnect");
    UiTheme::setControlRole(m_cameraDeviceAction, QStringLiteral("primary"));
    connection->addWidget(m_cameraDeviceAction);
    root->addLayout(connection);

    auto* preview = new UsbDevicePreview(m_cameraDevicePage);
    m_usbDevicePreview = preview;
    root->addWidget(preview, 2);
    preview->hide();
    connect(&preview->timer, &QTimer::timeout, preview, [this, preview] {
        if (preview->pending || m_cameraDeviceId != m_liveVisionCamera)
            return;
        const QSize bounds = preview->contentsRect().size();
        if (bounds.isEmpty())
            return;
        const bool share = detectorInput() == m_liveVisionCamera && CameraTimer.isActive();
        preview->pending = QMetaObject::invokeMethod(CameraInstance,
            [camera = CameraInstance, id = cameraOpenRequestId, bounds, share] {
                camera->readUsbPreview(id, bounds, share);
            }, Qt::QueuedConnection);
    });
    connect(CameraInstance, &Camera::usbPreviewReady, preview, [this, preview](int id, const QImage& image) {
        preview->pending = false;
        if (id != cameraOpenRequestId || !preview->isVisible() || m_cameraDeviceId != m_liveVisionCamera)
            return;
        if (image.isNull())
            preview->setText(tr("Waiting for image…"));
        else
            preview->setPixmap(QPixmap::fromImage(image));
    });

    auto* form = new QFormLayout;
    form->setObjectName("cameraCaptureForm");
    m_cameraWidth = new QSpinBox(m_cameraDevicePage);
    m_cameraHeight = new QSpinBox(m_cameraDevicePage);
    m_cameraWidth->setObjectName("cameraCaptureWidth");
    m_cameraHeight->setObjectName("cameraCaptureHeight");
    for (auto* size : {m_cameraWidth, m_cameraHeight})
    {
        size->setRange(0, 16384);
        size->setSpecialValueText(tr("Auto"));
        size->setKeyboardTracking(false);
        connect(size, &QSpinBox::editingFinished, this, &RobotWindow::updateCameraProfile);
    }
    auto* resolution = new QWidget(m_cameraDevicePage);
    auto* dims = new QHBoxLayout(resolution);
    dims->setContentsMargins(0, 0, 0, 0);
    dims->addWidget(m_cameraWidth);
    dims->addWidget(new QLabel(QStringLiteral("×"), resolution));
    dims->addWidget(m_cameraHeight);
    form->addRow(tr("Capture size"), resolution);
    m_cameraFps = new QDoubleSpinBox(m_cameraDevicePage);
    m_cameraFps->setObjectName("cameraCaptureFps");
    m_cameraFps->setRange(.1, 100);
    m_cameraFps->setDecimals(1);
    m_cameraFps->setSuffix(tr(" FPS"));
    m_cameraFps->setKeyboardTracking(false);
    m_cameraFps->setToolTip(
        tr("Requested acquisition rate; actual FPS depends on the camera and backend."));
    connect(m_cameraFps, &QDoubleSpinBox::editingFinished, this, &RobotWindow::updateCameraProfile);
    form->addRow(tr("Target rate"), m_cameraFps);
    m_cameraReopenOnStartup = new QCheckBox(tr("Reopen at startup"), m_cameraDevicePage);
    m_cameraReopenOnStartup->setObjectName(QStringLiteral("cameraReopenAtStartup"));
    m_cameraReopenOnStartup->setToolTip(tr("Reopen this USB camera after restarting if it was connected."));
    connect(m_cameraReopenOnStartup, &QCheckBox::clicked, this, [this](bool reopen) {
        auto& vars = VariableManager::instance();
        vars.updateVarScoped(ProjectName, m_cameraDeviceId + reopenAtStartup, reopen);
        vars.scheduleSave();
    });
    form->addRow(m_cameraReopenOnStartup);
    root->addLayout(form);
    m_cameraUseInDetector = new QPushButton(tr("Use in Vision"), m_cameraDevicePage);
    connect(m_cameraDeviceAction, &QPushButton::clicked, this, &RobotWindow::connectCameraDevice);
    connect(m_cameraUseInDetector, &QPushButton::clicked, this,
            [this]
            {
                if (!cameraEditsAllowed())
                    return;
                const int item = m_detectorCamera->findData(m_cameraDeviceId);
                if (item >= 0)
                {
                    m_detectorCamera->setCurrentIndex(item);
                    ui->twModule->setCurrentWidget(ui->tObjectDetecting);
                }
            });
    auto* actions = new QHBoxLayout;
    actions->addWidget(m_cameraUseInDetector);
    actions->addStretch();
    if (m_industrialCameraPanel) {
        // The provider owns its scrolling. A second resizable viewport here
        // can recursively resize the same layout when this page becomes visible.
        root->addWidget(m_industrialCameraPanel, 1);
        m_industrialCameraPanel->hide();
    }
    root->addLayout(actions);
    auto* localSpacer = new QWidget(m_cameraDevicePage);
    localSpacer->setObjectName("cameraLocalSpacer");
    root->addWidget(localSpacer, 1);

    m_visionPage->ui->cbSourceForImageProvider->hide();
    m_visionPage->ui->fWebcamSource->hide();
    m_visionPage->ui->leCaptureInterval->hide();
    m_visionPage->ui->label_73->hide();
    m_visionPage->ui->label_128->hide();
    m_visionPage->ui->tbAutoResizeImage->setToolTip(tr("Resize the processing image, not the camera capture."));
    auto* runControls = new QWidget(ui->tObjectDetecting);
    runControls->setObjectName(QStringLiteral("detectorToolbar"));
    runControls->setAttribute(Qt::WA_StyledBackground);
    m_detectorCamera = new QComboBox(runControls);
    m_detectorCamera->setObjectName("detectorCamera");
    m_detectorCamera->setAccessibleName(tr("Vision camera"));
    m_detectorCamera->setToolTip(tr("Choose the camera or media used for detection."));
    m_detectorCamera->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_detectorCamera->setMinimumContentsLength(10);
    m_detectorCamera->setMaximumWidth(340);
    m_visionPage->ui->label_6->setText(tr("Send to"));
    m_visionPage->ui->cbTrackingThreadForCamera->setToolTip(tr("Tracking list fed only while tracking is active."));
    m_visionPage->ui->frame_13->hide();
    m_visionPage->ui->label_126->setText(tr("Algorithm"));
    m_visionPage->ui->horizontalLayout_17->insertWidget(2, m_visionPage->ui->label_126);
    m_visionPage->ui->horizontalLayout_17->insertWidget(3, m_visionPage->ui->cbDetectingAlgorithm);
    m_visionPage->ui->label_126->show();
    m_visionPage->ui->cbDetectingAlgorithm->show();
    m_visionPage->ui->pbCapture->setAccessibleName(tr("Capture frame"));
    m_visionPage->ui->pbCapture->setToolTip(tr("Capture one preview frame without updating tracking."));
    m_visionPage->ui->pbCapture->setProperty("iconOnly", true);
    auto* runRow = new QHBoxLayout(runControls);
    runRow->setContentsMargins(7, 5, 7, 5);
    m_detectorTrackingButton = new QPushButton(tr("Start tracking"), runControls);
    m_detectorTrackingButton->setObjectName("detectorTrackingAction");
    m_detectorStatus = new QLabel(runControls);
    m_detectorStatus->setObjectName("detectorRunStatus");
    runRow->addWidget(m_detectorCamera, 1);
    m_visionPage->ui->pbCapture->hide();
    runRow->addWidget(m_detectorTrackingButton);
    runRow->addStretch();
    connect(m_detectorTrackingButton, &QPushButton::clicked, this, [this] {
        // While something is missing, the button leads to the step that fixes it.
        if (!m_detectorTracking && !m_visionState.blocked.isEmpty()) {
            if (m_visionState.blockedStep >= 0)
                selectVisionStep(m_visionState.blockedStep);
            statusBar()->showMessage(m_visionState.blocked, 5000);
            return;
        }
        startDetectorTracking(!m_detectorTracking);
    });
    connect(m_visionPage->ui->cbTrackingThreadForCamera, &QComboBox::currentIndexChanged, this, [this] {
        if (!cameraEditsAllowed() || m_detectorTracking)
            return;
        auto& vars = VariableManager::instance();
        vars.updateVarScoped(ProjectName, m_visionPage->ui->cbSelectedDetecting->currentText() + ".TrackingTarget",
                             detectorTrackingTarget());
        vars.scheduleSave();
        refreshDetectorTrackingTargets();
    });
    auto* calibrationRow = new QHBoxLayout;
    m_calibrationCamera = new QLabel(m_geometryPage->ui->fPointTool);
    m_calibrationCamera->setObjectName("calibrationCamera");
    calibrationRow->addWidget(m_calibrationCamera, 1);
    calibrationRow->addWidget(m_visionPage->ui->pbIntrinsicCalibration);
    m_visionPage->ui->pbIntrinsicCalibration->setText(tr("Lens calibration"));
    qobject_cast<QVBoxLayout*>(m_geometryPage->ui->fPointTool->layout())->insertLayout(1, calibrationRow);
    setupDetectorWorkspace(runControls);
    connect(m_detectorCamera, &QComboBox::currentIndexChanged, this,
            [this]
            {
                if (!selectDetectorSource(detectorInput()))
                    refreshCameraDevices();
            });
    connect(m_visionPage->ui->cbSelectedDetecting, &QComboBox::currentTextChanged, this,
            [this](const QString& profile)
            {
                if (profile.startsWith(QStringLiteral("detect"))) {
                    auto& vars = VariableManager::instance();
                    vars.updateVarScoped(ProjectName, QStringLiteral("Camera.DetectorProfile"), profile);
                    vars.scheduleSave();
                }
                refreshCameraDevices();
                refreshDetectorTrackingTargets();
                LoadObjectDetectorSetting();
                refreshDetectorCameraRouting();
            });
    connect(m_cellSupervisor, &CellSupervisor::ActiveOwnersChanged, this,
            [this] { refreshCameraDevices(); refreshDetectorControls(); });
    refreshDetectorTrackingTargets();
}

void RobotWindow::showCameraDevice(const QString& id)
{
    m_cameraDeviceId = id;
    m_deviceNavigation->setCurrentWidget(m_cameraDevicePage);
    refreshCameraDevices();
    if ((cameraBackend(id) == industrial || id == industrialSetup) && m_industrialCameraPanel)
    {
        const auto name =
            id == industrialSetup ? QString() : VariableManager::instance().getVarScoped(ProjectName, id + ".DisplayName").toString();
        if (industrialCameraPlugin->metaObject()->indexOfMethod("SelectCameraByName(QString)") >= 0)
            QMetaObject::invokeMethod(industrialCameraPlugin, "SelectCameraByName",
                                      Q_ARG(QString, name));
    }
}

void RobotWindow::refreshCameraDevices()
{
    if (!m_detectorCamera)
        return;
    const QSignalBlocker block(m_detectorCamera);
    auto& vars = VariableManager::instance();
    const auto profile = m_visionPage->ui->cbSelectedDetecting->currentText();
    auto saved = vars.getVarScoped(ProjectName, profile + ".CameraSourceId");
    if (!saved.isValid())
    {
        const auto source = vars.getVarScoped(ProjectName, profile + ".ImageSource").toString();
        if (source == "Images")
            saved = images;
        else
        {
            const int legacyIndex = m_visionPage->ui->cbSourceForImageProvider->findText(source);
            if (legacyIndex >= 0)
            {
                const auto old =
                    vars.getVarScoped(ProjectName, QStringLiteral("Cell.Vision.%1.%2.LastCamera")
                                                       .arg(profile)
                                                       .arg(legacyIndex))
                        .toString();
                if (!cameraBackend(old).isEmpty())
                    saved = old;
            }
        }
    }
    const auto selected = saved.toString();
    const auto devices =
        CellScene::cameras(ProjectName, {m_liveVisionCamera, m_liveIndustrialCamera});
    m_detectorCamera->clear();
    m_detectorCamera->addItem(tr("No camera"), QString());
    for (const auto& camera : devices)
        m_detectorCamera->addItem(
            camera.name + (camera.status == tr("Connected") ? QString() : tr(" (offline)")),
            camera.id);
    m_detectorCamera->addItem(tr("Images / video file"), images);
    m_detectorCamera->setCurrentIndex(qMax(0, m_detectorCamera->findData(selected)));
    m_detectorCamera->setEnabled(cameraEditsAllowed());
    m_visionPage->ui->cbSelectedDetecting->setEnabled(cameraEditsAllowed());
    if (m_industrialCameraPanel)
        m_industrialCameraPanel->setEnabled(cameraEditsAllowed());
    m_calibrationCamera->setText(tr("Source: %1").arg(m_detectorCamera->currentText()));
    m_visionPage->ui->pbIntrinsicCalibration->setEnabled(
        cameraEditsAllowed() && !calibrationLensKey().isEmpty() &&
        (detectorInput() == m_liveVisionCamera || detectorInput() == m_liveIndustrialCamera));
    if (m_cameraDeviceId.isEmpty())
        return;
    const QString id = m_cameraDeviceId;
    const auto backend = cameraBackend(id);
    const bool vendor = backend == industrial || id == industrialSetup;
    const bool local = !vendor;
    if (auto* spacer = m_cameraDevicePage->findChild<QWidget*>("cameraLocalSpacer"))
        spacer->setVisible(local);
    const bool connected = id == m_liveVisionCamera || id == m_liveIndustrialCamera;
    m_usbDevicePreview->setVisible(backend == usb && id == m_liveVisionCamera);
    const bool otherIndustrial = vendor && !m_liveIndustrialCamera.isEmpty() && id != m_liveIndustrialCamera;
    m_cameraDeviceState->setVisible(local || !industrialCameraBackendAvailable || otherIndustrial);
    const bool busy = local && ((isCameraOpenPending && id != m_pendingCameraDevice) ||
                                (!m_liveVisionCamera.isEmpty() && !connected));
    if (vendor && !industrialCameraBackendAvailable)
        m_cameraDeviceState->setText(industrialCameraBackendStatus);
    else if (otherIndustrial)
        m_cameraDeviceState->setText(tr("Another industrial camera is connected."));
    else
    {
        const int w = vars.getVarScoped(ProjectName, id + ".Capture.ActualWidth").toInt();
        const int h = vars.getVarScoped(ProjectName, id + ".Capture.ActualHeight").toInt();
        m_cameraDeviceState->setText(
            connected ? (w > 0 && h > 0 ? tr("Connected · %1 × %2").arg(w).arg(h) : tr("Connected"))
            : busy    ? tr("Disconnect the other USB or phone camera first.")
            : (isCameraOpenPending && id == m_pendingCameraDevice) ? tr("Connecting…")
            : m_cameraConnectionErrors.value(id, tr("Offline")));
    }
    if (auto* params = m_cameraDevicePage->findChild<QFormLayout*>("cameraCaptureForm"))
    {
        setFieldVisible(params, m_cameraWidth->parentWidget(), backend == usb);
        setFieldVisible(params, m_cameraFps, local);
        setFieldVisible(params, m_cameraReopenOnStartup, backend == usb);
    }
    const QSignalBlocker bw(m_cameraWidth), bh(m_cameraHeight), bf(m_cameraFps);
    m_cameraWidth->setValue(vars.getVarScoped(ProjectName, id + ".Capture.Width", 0).toInt());
    m_cameraHeight->setValue(vars.getVarScoped(ProjectName, id + ".Capture.Height", 0).toInt());
    m_cameraFps->setValue(vars.getVarScoped(ProjectName, id + ".Capture.Fps", Camera::DefaultCaptureFps).toDouble());
    m_cameraReopenOnStartup->setChecked(vars.getVarScoped(ProjectName, id + reopenAtStartup, true).toBool());
    for (auto* field : {static_cast<QWidget*>(m_cameraWidth), static_cast<QWidget*>(m_cameraHeight),
                        static_cast<QWidget*>(m_cameraFps)})
        field->setEnabled(cameraEditsAllowed() && !isCameraOpenPending);
    m_cameraDeviceAction->setText(connected ? tr("Disconnect") : tr("Connect"));
    m_cameraDeviceAction->setVisible(local);
    m_cameraDeviceAction->setEnabled(cameraEditsAllowed() && !busy && !isCameraOpenPending);
    m_cameraUseInDetector->setVisible(connected && id != industrialSetup);
    m_cameraUseInDetector->setEnabled(cameraEditsAllowed() && connected);
    if (connected && detectorInput() != id)
        m_cameraDeviceState->setText(m_cameraDeviceState->text() + tr(" · Not selected in Detector"));
    if (m_industrialCameraPanel)
        m_industrialCameraPanel->setVisible(vendor && !otherIndustrial && industrialCameraBackendAvailable);
}

void RobotWindow::refreshDetectorCameraRouting()
{
    if (!m_detectorCamera)
        return;
    const QString id = detectorInput();
    const QString backend =
        id == images ? (m_detectorUsesVideo ? QStringLiteral("Video") : QStringLiteral("Images"))
        : (id.isEmpty())                                             ? QStringLiteral("Offline")
        : (id == m_liveVisionCamera || id == m_liveIndustrialCamera) ? cameraBackend(id)
                                                                     : QStringLiteral("Offline");
    const QString binding = m_visionPage->ui->cbSelectedDetecting->currentText() + "." + id;
    const bool changed = binding != m_chosenDetectorInput || backend != m_detectorBackend;
    if (!changed)
        return;
    const bool wasOn = CameraTimer.isActive() && !m_detectorTracking;
    m_holdingDetectorView = false;
    stopDetectorTracking();
    CameraTimer.stop();
    CameraInstance->cancelPeriodicCaptures();
    m_detectorFault.clear();
    m_chosenDetectorInput = binding;
    m_detectorBackend = backend;
    m_sceneImageSize = QSize();
    m_calibrationFrame.release();
    clearHomographyImage();
    m_visionPage->ui->gvImageViewer->SetImage(QPixmap());
    m_visionPage->ui->gvImageViewer->DrawObjects(QList<QPolygonF>());
    m_visionPage->ui->fImageSource->setVisible(id == images);
    m_visionPage->ui->pbCapture->setEnabled(backend != "Offline");
    const auto epoch = ++m_cameraInputEpoch;
    m_imagePipelineController->setInputEpoch(epoch);
    QMetaObject::invokeMethod(
        CameraInstance, [camera = CameraInstance, backend, epoch]
        { camera->SetDetectorInput(backend, epoch); }, Qt::QueuedConnection);

    auto& vars = VariableManager::instance();
    {
        QScopedValueRollback<bool> restoring(m_restoringCameraMapping, true);
        CameraCalibration::Profile lens;
        const auto lensKey = calibrationLensKey();
        if (!lensKey.isEmpty() && CameraCalibration::loadFromVariables(ProjectName, lensKey, lens))
            m_imagePipelineController->setIntrinsicCalibration(lens);
        else
            m_imagePipelineController->clearIntrinsicCalibration();
        const auto key = sceneVisionKey();
        const bool perspectiveOk = restorePerspectiveTool();
        if (!key.isEmpty())
            migrateDetectorCalibration(key, id);
        if (!perspectiveOk) {
            m_imagePipelineController->invalidateMapping(tr("Reapply or turn off Perspective before calibrating."));
        } else if (!key.isEmpty() && vars.getVarScoped(ProjectName, key + ".MappingValid").toBool()) {
            const auto kind = vars.getVarScoped(ProjectName, key + ".MappingKind").toString();
            if (kind == "projective" || kind == "similarity") {
                const auto size = vars.getVarScoped(ProjectName, key + ".Size").toList();
                const auto matrix = vars.getVarScoped(ProjectName,
                    key + (kind == "similarity" ? ".Mapping" : ".ProjectiveMapping")).value<QTransform>();
                if (size.size() != 2 || !m_imagePipelineController->setProjectiveMapping(matrix,
                        vars.getVarScoped(ProjectName, key + ".NegativeY", false).toBool(),
                        QSize(size[0].toInt(), size[1].toInt())))
                    m_imagePipelineController->invalidateMapping(tr("Stored camera mapping is invalid"));
            } else {
                m_imagePipelineController->inputMappingMatrix(
                    vars.getVarScoped(ProjectName, key + ".Mapping").value<QMatrix>());
            }
        } else
            m_imagePipelineController->invalidateMapping(
                tr("Calibrate the selected camera input."));
    }
    const int interval =
        id == images
            ? qBound(10, m_visionPage->ui->leCaptureInterval->text().toInt(), 10000)
            : qRound(1000. /
                     qBound(.1, vars.getVarScoped(ProjectName, id + ".Capture.Fps", Camera::DefaultCaptureFps).toDouble(),
                            100.));
    m_visionPage->ui->leCaptureInterval->setText(QString::number(interval));
    if (detectorHasLiveInput() || (wasOn && id == images))
        CameraTimer.start(interval);
    vars.updateVarScoped(ProjectName, "Camera.Connected",
                         !id.isEmpty() && id != images && backend != "Offline",
                         VariableManager::Persistence::Runtime);
    refreshSceneVision();
    refreshDetectorControls();
}

void RobotWindow::migrateDetectorCalibration(const QString& key, const QString& id)
{
    auto& vars = VariableManager::instance();
    if (vars.containsFullKeyScoped(ProjectName, key + ".Valid"))
        return;
    const QString profile = m_visionPage->ui->cbSelectedDetecting->currentText();
    const QString type = id == images ? QStringLiteral("Images") : cameraBackend(id);
    const int legacyIndex = m_visionPage->ui->cbSourceForImageProvider->findText(type);
    if (legacyIndex < 0)
        return;
    const QString old = QStringLiteral("Cell.Vision.%1.%2.%3")
                            .arg(profile)
                            .arg(legacyIndex)
                            .arg(id == images ? QStringLiteral("frame") : id);
    if (!vars.getVarScoped(ProjectName, old + ".Valid").toBool())
        return;
    const auto points = vars.getVarScoped(ProjectName, old + ".Points");
    const auto dims = vars.getVarScoped(ProjectName, old + ".Size").toList();
    if (dims.size() != 2 || points.value<QPolygonF>().size() != 4)
        return;
    QHash<QString, QVariant> migrated{
        {key + ".Valid", true},
        {key + ".Points", points},
        {key + ".Size", dims},
        {key + ".Method", vars.getVarScoped(ProjectName, old + ".Method")}};
    const auto matrix = vars.getVarScoped(ProjectName, profile + ".ImageToRealWorldMatrix");
    if (matrix.isValid())
    {
        const auto projection = CellCalibration::footprint(
            matrix.value<QMatrix>(), QSize(dims[0].toInt(), dims[1].toInt()), true);
        // The old transform was shared by every input. Only migrate it when
        // its projection proves that it belongs to this exact camera's record.
        const auto polygon = points.value<QPolygonF>();
        bool matches = projection.size() == polygon.size();
        for (int i = 0; matches && i < projection.size(); ++i)
            matches = QLineF(projection[i], polygon[i]).length() < .001;
        if (matches)
        {
            migrated.insert(key + ".Mapping", matrix);
            migrated.insert(key + ".MappingValid", true);
        }
    }
    vars.updateBatchScoped(ProjectName, migrated);
    vars.scheduleSave();
}

void RobotWindow::updateCameraProfile()
{
    if (!cameraEditsAllowed() || cameraBackend(m_cameraDeviceId).isEmpty())
        return;
    auto& vars = VariableManager::instance();
    const auto id = m_cameraDeviceId;
    const int width = m_cameraWidth->value(), height = m_cameraHeight->value();
    const bool resized =
        width != vars.getVarScoped(ProjectName, id + ".Capture.Width", 0).toInt() ||
        height != vars.getVarScoped(ProjectName, id + ".Capture.Height", 0).toInt();
    const double fps = m_cameraFps->value();
    vars.updateBatchScoped(ProjectName, {{id + ".Capture.Width", width},
                                         {id + ".Capture.Height", height},
                                         {id + ".Capture.Fps", fps}});
    vars.scheduleSave();
    if (id == detectorInput())
    {
        const int interval = qRound(1000. / fps);
        m_visionPage->ui->leCaptureInterval->setText(QString::number(interval));
        if (CameraTimer.isActive() && !(m_detectorTracking && usesCameraMotion(m_runningDetectorTrackingId)))
            CameraTimer.setInterval(interval);
    }
    if (resized && id == m_liveVisionCamera && cameraBackend(id) == usb)
    {
        QMetaObject::invokeMethod(CameraInstance, "ApplyUsbResolution", Qt::QueuedConnection,
                                  Q_ARG(int, width), Q_ARG(int, height));
        if (id == detectorInput())
        {
            m_imagePipelineController->invalidateMapping(
                tr("Camera capture size changed. Recalibrate the detector input."));
            m_detectorBackend.clear();
            refreshDetectorCameraRouting();
        }
    }
}

void RobotWindow::connectCameraDevice()
{
    if (!cameraEditsAllowed() || isCameraOpenPending)
        return;
    const auto id = m_cameraDeviceId;
    if (id.isEmpty())
        return;
    if (id == m_liveVisionCamera)
    {
        disconnectLocalCamera();
        return;
    }
    if (!m_liveVisionCamera.isEmpty())
        return;
    const auto backend = cameraBackend(id);
    if (backend == phone)
    {
        PhoneCameraDialog dialog(CameraInstance->phoneServer, this);
        if (dialog.exec() != QDialog::Accepted)
            return;
        m_pendingCameraDevice = id;
        isCameraOpenPending = true;
        UpdateCameraConnectedState(true, ++cameraOpenRequestId);
    }
    else if (backend == usb)
    {
        const QString saved = CellScene::cameraIdentity(ProjectName, id);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        if (saved.startsWith(QStringLiteral("webcam:")) && saved.size() > 7) {
            connectSavedUsbCamera(id, saved.mid(7), false);
            return;
        }
#endif
        bool ok = false;
        QString native;
        int captureBackend = cv::CAP_ANY;
        const int index = CameraSelectionDialog::getCameraID(this, &ok, &native, nullptr,
                                                              &captureBackend, saved);
        if (!ok || index < 0)
            return;
        openUsbCamera(id, index, captureBackend, native, false);
        return;
    }
    refreshCameraDevices();
}

void RobotWindow::disconnectLocalCamera()
{
    const auto id = m_liveVisionCamera;
    auto& vars = VariableManager::instance();
    if (cameraBackend(id) == usb) {
        vars.updateVarScoped(ProjectName, lastOpenUsb, QString());
        vars.scheduleSave();
    }
    m_liveVisionCamera.clear();
    isCameraLoaded = false;
    if (id == detectorInput())
        refreshDetectorCameraRouting();
    QMetaObject::invokeMethod(CameraInstance, "ReleaseLocalDevices", Qt::QueuedConnection);
    if (!id.isEmpty())
        vars.updateVarScoped(ProjectName, id + ".Connected", false,
                             VariableManager::Persistence::Runtime);
    refreshDeviceInventory();
}

void RobotWindow::restoreLastUsbCamera()
{
    if (isCameraOpenPending || !m_liveVisionCamera.isEmpty() || !cameraEditsAllowed())
        return;
    const auto& vars = VariableManager::instance();
    // Older projects only saved the detector's camera binding.
    const QString id = vars.getVarScoped(ProjectName, lastOpenUsb, detectorInput()).toString();
    const QString identity = CellScene::cameraIdentity(ProjectName, id);
    if (!identity.startsWith(QStringLiteral("webcam:")) || identity.size() <= 7 ||
        !vars.getVarScoped(ProjectName, id + reopenAtStartup, true).toBool())
        return;

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    connectSavedUsbCamera(id, identity.mid(7), true);
#endif
}

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
void RobotWindow::connectSavedUsbCamera(const QString& id, const QString& native, bool restoring)
{
#ifdef Q_OS_MACOS
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    auto* app = QCoreApplication::instance();
    const auto permission = app->checkPermission(QCameraPermission());
    if (permission == Qt::PermissionStatus::Undetermined && !restoring) {
        app->requestPermission(QCameraPermission(), this, [this, id, native](const QPermission& result) {
            if (m_cameraDeviceId != id || !cameraEditsAllowed() || isCameraOpenPending ||
                !m_liveVisionCamera.isEmpty() || CellScene::cameraIdentity(ProjectName, id) != "webcam:" + native)
                return;
            if (result.status() == Qt::PermissionStatus::Granted)
                openUsbCamera(id, -1, cv::CAP_ANY, native, false);
            else
                reportCameraConnectionError(id, tr("Allow camera access in System Settings > Privacy & Security > Camera."));
        });
        return;
    }
    if (permission != Qt::PermissionStatus::Granted) {
        reportCameraConnectionError(id, permission == Qt::PermissionStatus::Undetermined
            ? tr("Select Connect to allow camera access.")
            : tr("Allow camera access in System Settings > Privacy & Security > Camera, then select Connect."));
        return;
    }
#endif
    openUsbCamera(id, -1, cv::CAP_ANY, native, restoring);
#else
    openUsbCamera(id, -1, cv::CAP_MSMF, native, restoring);
#endif
}
#endif

void RobotWindow::openUsbCamera(const QString& id, int index, int backend, const QString& native,
                                bool restoring)
{
    const auto& vars = VariableManager::instance();
    const int width = vars.getVarScoped(ProjectName, id + ".Capture.Width", 0).toInt();
    const int height = vars.getVarScoped(ProjectName, id + ".Capture.Height", 0).toInt();
    m_cameraConnectionErrors.remove(id);
    m_pendingCameraDevice = id;
    isCameraOpenPending = true;
    ++cameraOpenRequestId;
    m_cameraLoadingPopupOpen = !restoring;
    if (m_cameraLoadingPopupOpen)
        OpenLoadingPopup();
    CameraOpenTimeoutTimer.start(8000);
    QMetaObject::invokeMethod(CameraInstance, "OpenVerifiedUsbCamera", Qt::QueuedConnection,
                              Q_ARG(int, index), Q_ARG(int, backend), Q_ARG(QString, native),
                              Q_ARG(int, width), Q_ARG(int, height), Q_ARG(int, cameraOpenRequestId));
    refreshDeviceInventory();
}

void RobotWindow::reportCameraConnectionError(const QString& id, const QString& reason)
{
    recordDeviceError(id, reason);
    m_cameraConnectionErrors.insert(id, reason);
    if (detectorInput() == id)
        m_detectorFault = reason;
    statusBar()->showMessage(reason, 7000);
    refreshDeviceInventory();
    refreshDetectorControls();
}

void RobotWindow::UpdateCameraConnectedState(bool isOpen, int requestId)
{
    if (!isCameraOpenPending || requestId != cameraOpenRequestId)
        return;
    isCameraOpenPending = false;
    CameraOpenTimeoutTimer.stop();
    if (std::exchange(m_cameraLoadingPopupOpen, false))
        CloseLoadingPopup();
    const auto id = std::exchange(m_pendingCameraDevice, QString());
    isCameraLoaded = isOpen;
    if (!isOpen) {
        reportCameraConnectionError(id, tr("Camera could not be opened. Check the connection, then select Connect."));
        return;
    }

    auto& vars = VariableManager::instance();
    m_liveVisionCamera = id;
    emit ActivityLog::instance().resolved(ProjectName, id, -1);
    recordActivity({tr("Camera connected"), ProjectName, id});
    m_cameraConnectionErrors.remove(id);
    vars.updateVarScoped(ProjectName, id + ".Connected", true, VariableManager::Persistence::Runtime);
    if (cameraBackend(id) == usb) {
        vars.updateVarScoped(ProjectName, lastOpenUsb, id);
        vars.scheduleSave();
    }
    refreshDeviceInventory();
    refreshDetectorCameraRouting();
}

void RobotWindow::HandleCameraOpenTimeout()
{
    if (!isCameraOpenPending)
        return;
    isCameraOpenPending = false;
    ++cameraOpenRequestId;
    const auto id = std::exchange(m_pendingCameraDevice, QString());
    QMetaObject::invokeMethod(CameraInstance, "ReleaseLocalDevices", Qt::QueuedConnection);
    if (std::exchange(m_cameraLoadingPopupOpen, false))
        CloseLoadingPopup();
    reportCameraConnectionError(id, tr("Camera connection timed out."));
}
