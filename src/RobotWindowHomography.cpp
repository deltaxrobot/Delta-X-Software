#include "RobotWindow.h"

#include "DeviceCommandBroker.h"
#include "ImagePipelineController.h"
#include "UiTheme.h"
#include "XYCalibrationEditor.h"
#include "ui_RobotWindow.h"
#include "VisionPage.h"
#include "ui_VisionPage.h"
#include "RobotPage.h"
#include "ui_RobotPage.h"

#include <utility>

void RobotWindow::openDetectorXYCalibration()
{
    if (m_detectorXYEditor || !CameraInstance || !m_imagePipelineController ||
        sceneVisionKey().isEmpty() || !m_visionPage->ui->pbCalibrateImageMapping->isEnabled() ||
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
    XYCalibrationEditor::Host host;
    host.project = [this] { return ProjectName; };
    host.sourceKey = [this] { return sceneVisionKey(); };
    host.inputEpoch = [this] { return m_cameraInputEpoch; };
    host.editable = [this] { return cameraEditsAllowed() && !m_detectorTracking; };
    host.inputReady = [this] {
        return CameraInstance && m_imagePipelineController && !m_detectorBackend.isEmpty() &&
            m_detectorBackend != QStringLiteral("Offline") && cameraEditsAllowed() && !m_detectorTracking;
    };
    host.pipelineRevision = [this] { return m_imagePipelineController->revision(); };
    host.previewRunning = [this] { return CameraTimer.isActive(); };
    host.setPreview = [this](bool run) { StartContinuousCapture(run); };
    host.captureImage = [this] {
        const quint64 ticket = nextVisionSnapshotRequest();
        QMetaObject::invokeMethod(CameraInstance, [camera = CameraInstance, ticket] {
            camera->CaptureCalibration(ticket);
        }, Qt::QueuedConnection);
        return ticket;
    };
    host.robotSelected = [this] {
        return selectedDeviceName(DeviceManager::ROBOT) == "robot0" && m_selectedRobotConnected;
    };
    host.robotIdle = [this] {
        return m_deviceCommandBroker->cellState() == "Ready" && m_localJogDevice != "robot0" &&
            !m_deviceCommandBroker->needsReconnect("robot0") && !m_deviceCommandBroker->pendingCommandCount("robot0");
    };
    host.readPosition = [this] {
        return m_deviceCommandBroker->Submit(XYCalibrationEditor::PositionOwner, "robot0", "PositionOffset",
                                             DeviceCommandBroker::Origin::Manual, true, 3000);
    };
    host.cameraName = [this] { return m_detectorCamera ? m_detectorCamera->currentText() : tr("No camera"); };
    host.profile = [this] { return m_visionPage->ui->cbSelectedDetecting->currentText(); };
    host.applyMapping = [this](const QTransform& transform, bool similarity, const QString& method, bool flip,
                               QSize size) {
        const auto kind = similarity ? SceneMappingKind::Similarity : SceneMappingKind::Homography;
        const auto previousSize = m_sceneImageSize;
        m_sceneImageSize = size;
        if (!storeSceneVision(transform, false, method, kind, flip) ||
            !m_imagePipelineController->setProjectiveMapping(transform, false, size)) {
            m_sceneImageSize = previousSize;
            return false;
        }
        return true;
    };
    host.showMessage = [this](const QString& text) { statusBar()->showMessage(text, 5000); };
    host.close = [this] { closeDetectorXYCalibration(); };
    auto* editor = m_detectorXYEditor = new XYCalibrationEditor(pane, method, host);
    connect(m_cellSupervisor, &CellSupervisor::ActiveOwnersChanged, editor, &XYCalibrationEditor::refresh);
    connect(m_robotPage->ui->cbSelectedRobot, &QComboBox::currentIndexChanged, editor,
            &XYCalibrationEditor::robotSelectionChanged);
    connect(m_deviceCommandBroker, &DeviceCommandBroker::QueueDepthChanged, editor,
            [editor](const QString& device) { if (device == "robot0") editor->refresh(); });
    // Queue delivery so even a synchronous provider is matched to the returned ticket.
    connect(m_deviceCommandBroker, &DeviceCommandBroker::ResponseForOwner, editor,
            &XYCalibrationEditor::positionReply, Qt::QueuedConnection);
    connect(m_imagePipelineController, &ImagePipelineController::detectorViewInvalidated, editor,
            &XYCalibrationEditor::refresh);
    connect(CameraInstance, &Camera::CaptureFailed, editor,
            [editor](int target, quint64 ticket, const QString& reason) {
        if (target == VisionFrame::CalibrationSnapshot) editor->imageFailed(ticket, reason);
    });
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageFailed, editor,
            &XYCalibrationEditor::imageFailed);
    connect(m_imagePipelineController, &ImagePipelineController::calibrationImageReady, editor,
            &XYCalibrationEditor::imageReady);
    UiTheme::polishWidgetTree(page);
    m_visionWorkspace->addWidget(page);
    m_visionWorkspace->setCurrentWidget(page);
    editor->captureImage();
}

void RobotWindow::closeDetectorXYCalibration()
{
    auto* editor = std::exchange(m_detectorXYEditor, nullptr);
    if (!editor) return;
    editor->shutDown();
    auto* page = m_visionWorkspace->currentWidget();
    m_visionWorkspace->setCurrentIndex(0);
    m_visionWorkspace->removeWidget(page);
    page->hide();
    page->setObjectName({});
    page->deleteLater();
}

void RobotWindow::refreshHomographyEditor()
{
    if (m_detectorXYEditor && m_imagePipelineController) m_detectorXYEditor->refresh();
}

void RobotWindow::clearHomographyImage()
{
    if (auto* editor = m_detectorXYEditor) {
        const auto key = editor->frameSourceKey();
        const auto epoch = editor->frameEpoch();
        // Routing may clear the frame just before advancing the epoch. Resume
        // preview only after routing finishes and if the paused source survived.
        if (editor->takeResumePreview())
            QTimer::singleShot(0, this, [this, key, epoch] {
                if (!m_detectorTracking && cameraEditsAllowed() && !key.isEmpty() &&
                    key == sceneVisionKey() && epoch == m_cameraInputEpoch && m_detectorBackend != "Offline")
                    StartContinuousCapture(true);
            });
        editor->clearImage();
    }
}
