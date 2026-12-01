#include "UiTheme.h"
// Vision UI adapter. Worker and domain ownership stays in dedicated services.
#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include <QtWidgets>
#include "SoftwareManager.h"
#include "CameraSelectionDialog.h"
#include "PhoneCameraDialog.h"
#include "CameraCalibration.h"
#include "CameraCalibrationStore.h"
#include "MultiCameraVisionWorkspace.h"
#include "VisionScriptBridge.h"
#include "VisionCameraSession.h"
#include "PluginManager.h"
#include "SettingsManager.h"
#include "ModernDialog.h"
#include "UnityTool.h"
#include <QDesktopServices>
#include <QProcessEnvironment>
#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include <cmath>

void RobotWindow::InitSocketConnection()
{
    // ---------- Server ---------

    // Select the configured external-input interface; web access is managed separately.
    QSettings networkSettings;
    const bool allowLanControl = networkSettings.value(
        QStringLiteral("Network/AllowLanControl"), false).toBool();
    QString localIP = allowLanControl
        ? networkSettings.value(QStringLiteral("Network/ListenAddress"),
                                SocketConnectionManager::printLocalIpAddresses()).toString()
        : QStringLiteral("127.0.0.1");
    ConnectionManager = new SocketConnectionManager(localIP, 8844);
    ConnectionManager->ProjectName = ProjectName;
    ConnectionManager->setIndexFileName(QStringLiteral("Jogging.html"));

    QThread* thread = new QThread(this);

    ConnectionManager->moveToThread(thread);
    thread->setObjectName("Cell external input");
    m_workerThreads.add(thread, WorkerThreadGroup::Stage::Input, ConnectionManager,
        [worker = ConnectionManager] { worker->shutdown(); });

    connect(ConnectionManager->thread(), &QThread::finished, ConnectionManager, &QObject::deleteLater);

    thread->start();

    connect(ConnectionManager, &SocketConnectionManager::eventReceived, this, &RobotWindow::ActiveWidgetByName);
    connect(ConnectionManager, &SocketConnectionManager::remoteControlRejected,
            this, [this](const QString& operation, const QString& reason) {
        SoftwareLog(tr("Remote control rejected [%1]: %2").arg(operation, reason));
    });

    const auto endpoint = ConnectionManager->endpoint();
    const QString address = endpoint.visionPort
        ? (endpoint.host.contains(':') ? "[" + endpoint.host + "]" : endpoint.host)
            + ":" + QString::number(endpoint.visionPort)
        : tr("Unavailable");
    ui->lbVisionEndpoint->setText(address);
    ui->lbVisionEndpoint->setToolTip(endpoint.visionPort
        ? tr("External TCP socket: %1. Phone access is managed in Web Control.").arg(address)
        : tr("The TCP socket server could not start."));
    ui->tbCopyVisionEndpoint->setEnabled(endpoint.visionPort != 0);
    connect(ui->tbCopyVisionEndpoint, &QToolButton::clicked, this, [this] {
        QApplication::clipboard()->setText(ui->lbVisionEndpoint->text());
    });

    ui->pbOpenWebControl->setToolTip(tr("Show the phone QR code. Use a trusted local network."));
    connect(ui->pbOpenWebControl, &QPushButton::clicked,
            ConnectionManager, &SocketConnectionManager::openWebControlPairing, Qt::QueuedConnection);
    connect(ConnectionManager, &SocketConnectionManager::webControlReady, this,
            [this](const QUrl& url, const QString& error) {
        showWebControlAccess(url,error);
    });
}

void RobotWindow::InitObjectDetectingModule()
{
    // ---------- Image Processing Thread ---------

    ImageProcessingInstance = new ImageProcessing();
    ImageProcessingInstance->ProjectName = ProjectName;

    // --------- Init Task Node --------

    ImageProcessingInstance->CreateTaskNode("GetImageNode", TaskNode::GET_IMAGE_NODE);
    ImageProcessingInstance->CreateTaskNode("ResizeImageNode", TaskNode::RESIZE_IMAGE_NODE, "GetImageNode");
    ImageProcessingInstance->CreateTaskNode("GetPerspectiveNode", TaskNode::GET_PERSPECTIVE_NODE);
    ImageProcessingInstance->CreateTaskNode("WarpImageNode", TaskNode::WARP_IMAGE_NODE, "ResizeImageNode|GetPerspectiveNode");
    ImageProcessingInstance->CreateTaskNode("CropImageNode", TaskNode::CROP_IMAGE_NODE, "WarpImageNode");

    ImageProcessingInstance->CreateTaskNode("MappingMatrixNode", TaskNode::MAPPING_MATRIX_NODE);
    ImageProcessingInstance->CreateTaskNode("ColorFilterNode", TaskNode::COLOR_FILTER_NODE, "CropImageNode");
    ImageProcessingInstance->CreateTaskNode("GetObjectsNode", TaskNode::GET_OBJECTS_NODE, "ColorFilterNode");
    ImageProcessingInstance->CreateTaskNode("FindCirclesNode", TaskNode::FIND_CIRCLES_NODE, "ColorFilterNode");
    ImageProcessingInstance->CreateTaskNode("VisibleObjectsNode", TaskNode::VISIBLE_OBJECTS_NODE, "GetObjectsNode|FindCirclesNode|MappingMatrixNode");

    ImageProcessingInstance->CreateTaskNode("DisplayImageNode", TaskNode::DISPLAY_IMAGE_NODE, "CropImageNode");

    // Initialize pipeline controller after nodes are ready
    m_imagePipelineController = new ImagePipelineController(ImageProcessingInstance, this);
    connect(m_imagePipelineController, &ImagePipelineController::mappingMatrixUpdated,
            this, &RobotWindow::onMappingMatrixUpdated);
    connect(m_imagePipelineController, &ImagePipelineController::mappingValidityChanged,
            this, [this](bool valid, const QString& reason) {
        QString detectingKey = ui->cbSelectedDetecting->currentText();
        if (detectingKey.isEmpty())
            detectingKey = QStringLiteral("tracking0");
        if (!valid) {
            m_mappingMatrices.remove(detectingKey);
            VariableManager::instance().updateVarScoped(
                ProjectName, detectingKey + QStringLiteral(".Calibration.Mapping.IsValid"), false);
            statusBar()->showMessage(reason, 7000);
            SoftwareLog(QStringLiteral("Camera mapping invalidated: ") + reason);
        }
    });
    m_imagePipelineController->configureWarpCrop(false, false);
    CameraCalibration::Profile intrinsicProfile;
    if (CameraCalibration::loadFromVariables(ProjectName, QStringLiteral("Camera.Intrinsic"),
                                             intrinsicProfile)) {
        m_imagePipelineController->setIntrinsicCalibration(intrinsicProfile);
    }
    QString initialDetectingKey = ui->cbSelectedDetecting->currentText();
    if (initialDetectingKey.isEmpty())
        initialDetectingKey = QStringLiteral("tracking0");
    const QString initialMatrixKey = initialDetectingKey + QStringLiteral(".ImageToRealWorldMatrix");
    if (VariableManager::instance().containsFullKeyScoped(ProjectName, initialMatrixKey)) {
        const QMatrix savedMatrix = VariableManager::instance()
            .getVarScoped(ProjectName, initialMatrixKey).value<QMatrix>();
        m_imagePipelineController->inputMappingMatrix(savedMatrix);
    }
    if (m_imagePipelineController) {
        connect(CameraInstance, &Camera::FrameCaptured,
                m_imagePipelineController, &ImagePipelineController::inputFrame);
        connect(m_imagePipelineController, &ImagePipelineController::externalFrameReady,
                ConnectionManager, &SocketConnectionManager::sendVisionFrame);
    } else {
        connect(CameraInstance, SIGNAL(GotImage(cv::Mat)), ImageProcessingInstance->GetNode("GetImageNode"), SLOT(Input(cv::Mat)));
    }
    connect(CameraInstance, &Camera::FrameCaptured, this, [this](const VisionFrame& frame) {
        if (m_shutdownStarted || frame.source != m_cameraSource) return;
        m_cameraFrame = frame.image.clone();
        m_cameraSize = QSize(frame.image.cols, frame.image.rows);
        updateCameraInfoDisplay();
    });
    connect(CameraInstance, &Camera::openedDimensions, this, [this](int width, int height, int requestId) {
        if (!isCameraOpenPending || requestId != cameraOpenRequestId) return;
        m_cameraSize = QSize(width, height);
        updateCameraInfoDisplay();
    });
//    connect(CameraInstance, SIGNAL(GotImage(cv::Mat)), ImageProcessingInstance, SLOT(GotImage(cv::Mat)));
//    connect(this, SIGNAL(GotResizePara(cv::Size)), ImageProcessingInstance, SLOT(GotResizeValue(cv::Size)));
//    connect(ImageProcessingInstance->GetNode("GetPerspectiveNode"), SIGNAL(HadOutput(cv::Mat)), ImageProcessingInstance, SLOT(GotPerspectiveMatrix(cv::Mat)));



    // ---------- Blob Filter Window---------
    ParameterPanel = new FilterWindow(this, ProjectName);

    // ---------- Main UI -------

    connect(ui->pbLoadCamera, SIGNAL(clicked(bool)), this, SLOT(LoadWebcam()));
    connect(ui->pbLoadTestImage, SIGNAL(clicked(bool)), this, SLOT(LoadImages()));
    if (QPushButton* intrinsicButton = findChild<QPushButton*>(QStringLiteral("pbIntrinsicCalibration"))) {
        connect(intrinsicButton, &QPushButton::clicked,
                this, &RobotWindow::CalibrateCameraIntrinsics);
    }
    connect(ui->cbDetectingAlgorithm, SIGNAL(currentIndexChanged(int)), this, SLOT(SelectObjectDetectingAlgorithm(int)));

    connect(ui->cbSendingImageMethod, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged), [=](int index){
        QMetaObject::invokeMethod(ConnectionManager, "setImageSendingMethod", Qt::QueuedConnection, Q_ARG(int, index));
    });

    InitExternalVisionUI();

    ui->cbDetectingAlgorithm->setCurrentIndex(0);
    SelectObjectDetectingAlgorithm(0);

    ui->gvImageViewer->ProjectName = ProjectName;

    connect(ui->pbGetSizeTool, &QPushButton::toggled,  [=](bool checked)
    {
        if (checked == true)
        {
            ui->pbMappingPointTool->setChecked(false);

            ui->gvImageViewer->SelectRectTool();

            ui->pbCapture->clicked();
        }
        else
        {
            ui->gvImageViewer->SelectNoTool();
        }
    });
    connect(ui->pbMappingPointTool, &QPushButton::clicked, [=](bool checked)
    {
        if (checked == true)
        {
            ui->pbGetSizeTool->setChecked(false);

            ui->gvImageViewer->SelectMappingTool();
        }
        else
        {
            ui->gvImageViewer->SelectNoTool();
        }

    });
    connect(ui->pbCropTool, &QPushButton::clicked, [=](bool checked)
    {
        EditImage(ui->pbWarpTool->isChecked(), ui->pbCropTool->isChecked());

    });

    connect(ui->pbWarpTool, &QPushButton::clicked, [=](bool checked)
    {
        EditImage(ui->pbWarpTool->isChecked(), ui->pbCropTool->isChecked());
    });

    connect(ui->pbFilterTool, SIGNAL(clicked(bool)), this, SLOT(OpenColorFilterWindow()));

    connect(ui->pbClearDetectObjects, &QPushButton::clicked, this, &RobotWindow::ClearDetectObjects);

    connect(ui->gvImageViewer, &ImageViewer::selectedNoTool, this, &RobotWindow::UnselectToolButtons);

    connect(ui->gvImageViewer, &ImageViewer::changedRect, this, &RobotWindow::GetObjectSizeFromImage);
    connect(ui->gvImageViewer, &ImageViewer::changedMappingPoint, this, &RobotWindow::GetMappingPointFromImage);

    auto applyThresholdsToCurrentTracking = [=]()
    {
        if (!TrackingManagerInstance)
            return;
        int index = ui->cbSelectedTracking->currentIndex();
        if (index < 0 || index >= TrackingManagerInstance->Trackings.count())
            return;
        QMetaObject::invokeMethod(
            TrackingManagerInstance->Trackings.at(index),
            "SetAssociationThresholds", Qt::QueuedConnection,
            Q_ARG(float, ui->leIoUThreshold->text().toFloat()),
            Q_ARG(float, ui->leDistanceThreshold->text().toFloat()));
    };

    connect(ui->leIoUThreshold, &QLineEdit::returnPressed, this, [=](){ applyThresholdsToCurrentTracking(); });
    connect(ui->leDistanceThreshold, &QLineEdit::returnPressed, this, [=](){ applyThresholdsToCurrentTracking(); });

    connect(ui->pbZoomInCameraView, &QPushButton::clicked, [=](bool checked)
    {
        ui->gvImageViewer->ZoomIn(2);
        updateCameraInfoDisplay(); // Update ratio display
//        ui->graphicsView->ZoomIn(2);
    });
    connect(ui->pbZoomOutCameraView, &QPushButton::clicked, [=](bool checked)
    {
        ui->gvImageViewer->ZoomOut(2);
        updateCameraInfoDisplay(); // Update ratio display
//        ui->graphicsView->ZoomOut(2);
    });

    const auto applyTrackingBounds = [this]() {
        if (!TrackingManagerInstance || TrackingManagerInstance->Trackings.isEmpty())
            return;
        QMetaObject::invokeMethod(
            TrackingManagerInstance->Trackings.at(0),
            "SetTrackingBounds", Qt::QueuedConnection,
            Q_ARG(float, ui->leLimitMinX->text().toFloat()),
            Q_ARG(float, ui->leLimitMaxX->text().toFloat()),
            Q_ARG(float, ui->leLimitMinY->text().toFloat()),
            Q_ARG(float, ui->leLimitMaxY->text().toFloat()));
    };
    connect(ui->leLimitMinX, &QLineEdit::returnPressed, this, applyTrackingBounds);
    connect(ui->leLimitMaxX, &QLineEdit::returnPressed, this, applyTrackingBounds);
    connect(ui->leLimitMinY, &QLineEdit::returnPressed, this, applyTrackingBounds);
    connect(ui->leLimitMaxY, &QLineEdit::returnPressed, this, applyTrackingBounds);


    // ---------- Image Provider -------

    connect(ui->pbCapture, &QPushButton::clicked, CameraInstance, &Camera::GeneralCapture);
    connect(ui->pbStartAcquisition, &QPushButton::clicked, this, &RobotWindow::StartContinuousCapture);
    connect(ui->leCaptureInterval, &QLineEdit::returnPressed, this, [this]() {
        bool valid = false;
        const int interval = ui->leCaptureInterval->text().trimmed().toInt(&valid);
        if (!valid || interval < 10 || interval > 10000)
        {
            SoftwareLog("Capture interval must be between 10 and 10000 ms");
            statusBar()->showMessage(tr("Enter a capture interval from 10 to 10000 ms."), 5000);
            ui->leCaptureInterval->selectAll();
            return;
        }

        ui->leCaptureInterval->setText(QString::number(interval));
        const QString prefix = ProjectName + "." +
                               ui->cbSelectedDetecting->currentText() + ".";
        UpdateVariable(prefix + "WebcamInterval", interval);

        if (CameraTimer.isActive())
            CameraTimer.setInterval(interval);

        const double requestedFps = 1000.0 / interval;
        const QString state = CameraTimer.isActive()
                                  ? tr("applied now")
                                  : tr("saved for the next acquisition");
        const QString message = tr("Capture interval: %1 ms (~%2 FPS), %3.")
                                    .arg(interval)
                                    .arg(requestedFps, 0, 'f', 1)
                                    .arg(state);
        SoftwareLog(message);
        statusBar()->showMessage(message, 5000);
    });

    connect(ui->pbSaveImage, &QPushButton::clicked, [=](bool checked)
    {
        ui->fCapturingImages->setVisible(true);
        ui->lwImageList->setVisible(true);

        QString absolutePath = checkAndCreateDir(ui->leImageFolder->text());

        if (!m_cameraFrame.empty()) {
        saveImageWithUniqueName(m_cameraFrame, absolutePath);
        }
    });

    connect(ui->tbOpenSaveFolder, &QPushButton::clicked, [=](bool checked)
    {
        QString absolutePath = checkAndCreateDir(ui->leImageFolder->text());
        QDesktopServices::openUrl(QUrl::fromLocalFile(absolutePath));
    });

    connect(ui->pbRefreshImageFolder, &QPushButton::clicked, [=](bool checked)
    {
        ui->fCapturingImages->setVisible(true);
        ui->lwImageList->setVisible(true);

        QString absolutePath = checkAndCreateDir(ui->leImageFolder->text());
        loadImages(absolutePath, ui->lwImageList);
    });

    connect(ui->lwImageList, &QListWidget::itemClicked, this, &RobotWindow::onImageItemClicked);

    if (m_imagePipelineController) {
        connect(this, SIGNAL(GotResizePara(cv::Size)), m_imagePipelineController, SLOT(inputResize(cv::Size)));
        connect(ui->gvImageViewer, SIGNAL(changedQuadrangle(QPolygonF)), m_imagePipelineController, SLOT(inputPerspectiveQuadrangle(QPolygonF)));
        connect(ui->gvImageViewer, SIGNAL(changedArea(QRectF)), m_imagePipelineController, SLOT(inputCropArea(QRectF)));
    }

    connect(ui->leImageWidth, &QLineEdit::returnPressed,
    [=] (){
        int newW = ui->leImageWidth->text().toInt();

       int imgW = 0;
       int imgH = 0;
       if (m_imagePipelineController) {
           FrameSnapshot snap = m_imagePipelineController->currentFrameSnapshot();
           imgW = snap.width;
           imgH = snap.height;
       }

        int newH = ImageTool::Map(newW, imgW, imgH);

        ui->leImageHeight->setText(QString::number(newH));

        emit GotResizePara(cv::Size(newW, newH));

        SaveDetectingUI();
    });

    connect(ui->leImageHeight, &QLineEdit::returnPressed,
    [=] (){
        int newH = ui->leImageHeight->text().toInt();

       int imgW = 0;
       int imgH = 0;
       if (m_imagePipelineController) {
           FrameSnapshot snap = m_imagePipelineController->currentFrameSnapshot();
           imgW = snap.width;
           imgH = snap.height;
       }

        int newW = ImageTool::Map(newH, imgH, imgW);

        ui->leImageWidth->setText(QString::number(newW));

        emit GotResizePara(cv::Size(newW, newH));

        SaveDetectingUI();
    });

    connect(ui->tbAutoResizeImage, &QToolButton::toggled, [=](bool checked)
    {
        if (m_imagePipelineController) {
            m_imagePipelineController->configureAutoResize(checked);
        } else {
            TaskNode* resizeImageNode = ImageProcessingInstance->GetNode("ResizeImageNode");
            if (resizeImageNode) {
                QMetaObject::invokeMethod(resizeImageNode,
                                          [resizeImageNode, checked]() {
                                              resizeImageNode->SetPassThrough(!checked);
                                          },
                                          Qt::QueuedConnection);
            }
        }
    });

    // Discard late detector output while showing a separate remote preview.
    connect(ImageProcessingInstance->GetNode("DisplayImageNode"),
            qOverload<QPixmap>(&TaskNode::HadOutput), this, [this](const QPixmap& image) {
        if (ui->cbSourceForImageProvider->currentText() != "Orange Pi Camera")
            ui->gvImageViewer->SetImage(image);
    });

    connect(ParameterPanel, SIGNAL(ColorFilterValueChanged(QList<int>)), m_imagePipelineController, SLOT(inputColorFilterValues(QList<int>)));
    connect(ParameterPanel, SIGNAL(BlurSizeChanged(int)), m_imagePipelineController, SLOT(inputColorFilterBlur(int)));
    connect(ParameterPanel, SIGNAL(ColorInverted(bool)), m_imagePipelineController, SLOT(inputColorFilterInvert(bool)));

    connect(this, SIGNAL(GotObjects(QVector<Object>)), m_imagePipelineController, SLOT(inputVisibleObjects(QVector<Object>)));
    connect(this, &RobotWindow::GotMappingMatrix,
            m_imagePipelineController, &ImagePipelineController::inputMappingMatrix);
    connect(this, SIGNAL(GotOjectFilterInfo(Object)), m_imagePipelineController, SLOT(inputObjectFilter(Object)));
    m_imagePipelineController->setOverlayTarget(ui->gvImageViewer);
    // VisibleObjects forwarding handled by controller via pipeline

    connect(ui->leDetectingObjectListName, &QLineEdit::returnPressed, this, [=]()
    {
        QMetaObject::invokeMethod(
            ImageProcessingInstance, "SetObjectsName", Qt::QueuedConnection,
            Q_ARG(QString, ui->leDetectingObjectListName->text()));
    });

    // ========== CIRCLE DETECTION PARAMETERS ==========
    connect(ui->leEdgeThreshold, &QLineEdit::returnPressed, this, &RobotWindow::UpdateCircleParameters);
    connect(ui->leCenterThreshold, &QLineEdit::returnPressed, this, &RobotWindow::UpdateCircleParameters);
    connect(ui->leMinRadius, &QLineEdit::returnPressed, this, &RobotWindow::UpdateCircleParameters);
    connect(ui->leMaxRadius, &QLineEdit::returnPressed, this, &RobotWindow::UpdateCircleParameters);

    // Load default circle parameters
    ui->leEdgeThreshold->setText("100");
    ui->leCenterThreshold->setText("30");
    ui->leMinRadius->setText("10");
    ui->leMaxRadius->setText("100");


    // Khai b�o v� kh?i t?o lu?ng
    QThread* thread = new QThread(this);
    ImageProcessingInstance->moveToThread(thread);
    thread->setObjectName("Cell image processing");
    m_workerThreads.add(thread, WorkerThreadGroup::Stage::Processing, ImageProcessingInstance,
        [worker = ImageProcessingInstance] { worker->shutdown(); });

    // K?t n?i d? d?m b?o s? s?ch s?
    connect(thread, &QThread::finished, ImageProcessingInstance, &QObject::deleteLater);

    // B?t d?u lu?ng
    thread->start();

//    qDebug() << "Main Thread id: " << QThread::currentThreadId();

    ParameterPanel->RequestValue();

    // ----------- init para ----------
    emit GotResizePara(cv::Size(ui->leImageWidth->text().toInt(), ui->leImageHeight->text().toInt()));

    // --------- init gcode script -----
}

void RobotWindow::InitExternalVisionUI()
{
    ui->cbSendingImageMethod->clear();
    ui->cbSendingImageMethod->addItem(QStringLiteral("DXV1 JSON + JPEG/Base64 (required)"));
    ui->cbSendingImageMethod->setEnabled(false);
    ui->cbSendingImageMethod->setToolTip(
        tr("External Vision tracking always uses the correlated DXV1 protocol."));
    ui->pbExternalScriptHelp->setToolTip(tr("Open the External Vision setup and protocol guide"));
    ui->pbOpenScriptExample->setToolTip(tr("Open the supplied DXV1 Python examples"));
    ui->pbRunExternalScript->setToolTip(tr("Start or stop the selected Python detector"));
    ui->pbExternalScriptOpen->setToolTip(tr("Select a Python detector script"));

    if (QGridLayout* layout = qobject_cast<QGridLayout*>(ui->fExternalScriptPanel->layout())) {
        QLabel* statusTitle = new QLabel(tr("Detector status"), ui->fExternalScriptPanel);
        externalVisionStatusLabel = new QLabel(ui->fExternalScriptPanel);
        externalVisionStatusLabel->setWordWrap(true);
        externalVisionMetricsLabel = new QLabel(ui->fExternalScriptPanel);
        externalVisionMetricsLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        UiTheme::setStatusRole(externalVisionMetricsLabel, QStringLiteral("muted"));
        layout->addWidget(statusTitle, 8, 0);
        layout->addWidget(externalVisionStatusLabel, 8, 1, 1, 4);
        layout->addWidget(new QLabel(tr("Activity"), ui->fExternalScriptPanel), 9, 0);
        layout->addWidget(externalVisionMetricsLabel, 9, 1, 1, 4);

        externalVisionPythonEdit = new QLineEdit(ui->fExternalScriptPanel);
        externalVisionPythonEdit->setText(
            QSettings().value(QStringLiteral("ExternalVision/PythonExecutable"),
                              SettingsManager::instance().getGeneralSettings().pythonPath).toString());
        externalVisionPythonEdit->setToolTip(
            tr("Python executable name or full path used by the Play button"));
        QPushButton* pythonBrowse = new QPushButton(QStringLiteral("..."),
                                                    ui->fExternalScriptPanel);
        pythonBrowse->setMaximumWidth(32);
        layout->addWidget(new QLabel(tr("Python executable"), ui->fExternalScriptPanel), 10, 0);
        layout->addWidget(externalVisionPythonEdit, 10, 1, 1, 3);
        layout->addWidget(pythonBrowse, 10, 4);
        connect(externalVisionPythonEdit, &QLineEdit::editingFinished, this, [this]() {
            QSettings().setValue(QStringLiteral("ExternalVision/PythonExecutable"),
                                 externalVisionPythonEdit->text().trimmed());
        });
        connect(pythonBrowse, &QPushButton::clicked, this, [this]() {
            const QString executable = QFileDialog::getOpenFileName(
                this, tr("Select Python executable"), QString(),
#ifdef Q_OS_WIN
                tr("Executable (*.exe);;All files (*)"));
#else
                tr("All files (*)"));
#endif
            if (!executable.isEmpty()) {
                externalVisionPythonEdit->setText(QDir::toNativeSeparators(executable));
                QSettings().setValue(QStringLiteral("ExternalVision/PythonExecutable"),
                                     executable);
            }
        });
    }

    const auto endpoint = ConnectionManager->endpoint();
    const quint16 serverPort = endpoint.visionPort;
    setExternalVisionStatus(
        QStringLiteral("NOT CONNECTED"),
        tr("Listening at %1:%2").arg(endpoint.host).arg(serverPort),
        QStringLiteral("#e0a030"));
    if (externalVisionMetricsLabel)
        externalVisionMetricsLabel->setText(tr("Frames sent: 0 | Results: 0 | Last latency: --"));

    connect(ConnectionManager, &SocketConnectionManager::externalVisionStatusChanged,
            this, [this](bool connected, const QString& peer) {
        if (connected) {
            setExternalVisionStatus(QStringLiteral("CONNECTED"), peer,
                                    QStringLiteral("#4caf50"));
        } else {
            setExternalVisionStatus(QStringLiteral("NOT CONNECTED"),
                                    tr("Detector disconnected: %1").arg(peer),
                                    QStringLiteral("#e0a030"));
        }
    });
    connect(ConnectionManager, &SocketConnectionManager::externalVisionFrameSent,
            this, [this](quint64 frameId, quint64 requestId, int trackingId, qint64 payloadBytes) {
        ++externalVisionFramesSent;
        QHash<QString, QVariant> values;
        values.insert(QStringLiteral("ExternalVision.FramesSent"),
                      QVariant::fromValue<qulonglong>(externalVisionFramesSent));
        values.insert(QStringLiteral("ExternalVision.LastFrameId"),
                      QVariant::fromValue<qulonglong>(frameId));
        values.insert(QStringLiteral("ExternalVision.LastRequestId"),
                      QVariant::fromValue<qulonglong>(requestId));
        values.insert(QStringLiteral("ExternalVision.LastTrackingId"), trackingId);
        values.insert(QStringLiteral("ExternalVision.LastPayloadBytes"), payloadBytes);
        VariableManager::instance().updateBatchScoped(
            ProjectName, values, VariableManager::Persistence::Runtime);
        if (externalVisionMetricsLabel) {
            externalVisionMetricsLabel->setText(
                tr("Frames sent: %1 | Results: %2 | Last TX: F%3/R%4/T%5 (%6 KB)")
                    .arg(externalVisionFramesSent).arg(externalVisionResultsReceived)
                    .arg(frameId).arg(requestId).arg(trackingId)
                    .arg(payloadBytes / 1024.0, 0, 'f', 1));
        }
    });
    connect(ConnectionManager, &SocketConnectionManager::externalVisionResultReceived,
            this, [this](quint64 frameId, quint64 requestId, int trackingId,
                         int objectCount, qint64 latencyMs) {
        ++externalVisionResultsReceived;
        QHash<QString, QVariant> values;
        values.insert(QStringLiteral("ExternalVision.ResultsReceived"),
                      QVariant::fromValue<qulonglong>(externalVisionResultsReceived));
        values.insert(QStringLiteral("ExternalVision.LastFrameId"),
                      QVariant::fromValue<qulonglong>(frameId));
        values.insert(QStringLiteral("ExternalVision.LastRequestId"),
                      QVariant::fromValue<qulonglong>(requestId));
        values.insert(QStringLiteral("ExternalVision.LastTrackingId"), trackingId);
        values.insert(QStringLiteral("ExternalVision.LastObjectCount"), objectCount);
        values.insert(QStringLiteral("ExternalVision.LastLatencyMs"), latencyMs);
        VariableManager::instance().updateBatchScoped(
            ProjectName, values, VariableManager::Persistence::Runtime);
        setExternalVisionStatus(
            QStringLiteral("CONNECTED"),
            tr("Last result: %1 object(s), frame %2").arg(objectCount).arg(frameId),
            QStringLiteral("#4caf50"));
        if (externalVisionMetricsLabel) {
            const QString latency = latencyMs >= 0 ? tr("%1 ms").arg(latencyMs)
                                                   : QStringLiteral("--");
            externalVisionMetricsLabel->setText(
                tr("Frames sent: %1 | Results: %2 | Last: F%3/R%4/T%5 | Latency: %6")
                    .arg(externalVisionFramesSent).arg(externalVisionResultsReceived)
                    .arg(frameId).arg(requestId).arg(trackingId).arg(latency));
        }
    });
    connect(ConnectionManager, &SocketConnectionManager::externalVisionProtocolError,
            this, [this](const QString& peer, const QString& message) {
        setExternalVisionStatus(QStringLiteral("PROTOCOL ERROR"),
                                tr("%1: %2").arg(peer, message),
                                QStringLiteral("#ef5350"));
        SoftwareLog(QStringLiteral("External Vision error: %1: %2").arg(peer, message));
    });
    if (m_imagePipelineController) {
        connect(m_imagePipelineController, &ImagePipelineController::externalResponseIgnored,
                this, [this](quint64 frameId, quint64 requestId, int trackingId,
                             const QString& reason) {
            setExternalVisionStatus(
                QStringLiteral("STALE RESULT IGNORED"),
                tr("F%1/R%2/T%3: %4").arg(frameId).arg(requestId).arg(trackingId).arg(reason),
                QStringLiteral("#ff9800"));
        });
    }

    connect(ui->lePythonUrl, &QLineEdit::editingFinished, this, [this]() {
        QString detectingKey = ui->cbSelectedDetecting->currentText();
        if (detectingKey.isEmpty())
            detectingKey = QStringLiteral("tracking0");
        VariableManager::instance().updateVarScoped(
            ProjectName, detectingKey + QStringLiteral(".ExternalVision.Script"),
            ui->lePythonUrl->text().trimmed());
    });
}

void RobotWindow::setExternalVisionStatus(const QString& state, const QString& detail,
                                           const QString& color)
{
    QHash<QString, QVariant> values;
    values.insert(QStringLiteral("ExternalVision.State"), state);
    values.insert(QStringLiteral("ExternalVision.Detail"), detail);
    values.insert(QStringLiteral("ExternalVision.Connected"), state == QStringLiteral("CONNECTED"));
    values.insert(QStringLiteral("ExternalVision.UpdatedAt"),
                  QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    VariableManager::instance().updateBatchScoped(
        ProjectName, values, VariableManager::Persistence::Runtime);

    if (!externalVisionStatusLabel)
        return;
    externalVisionStatusLabel->setText(
        detail.isEmpty() ? state : QStringLiteral("%1 — %2").arg(state, detail));
    QString statusRole = QStringLiteral("info");
    const QString normalizedColor = color.toLower();
    if (normalizedColor.contains(QStringLiteral("4caf50")) ||
        normalizedColor.contains(QStringLiteral("69d18b")))
        statusRole = QStringLiteral("success");
    else if (normalizedColor.contains(QStringLiteral("ff6b6b")) ||
             normalizedColor.contains(QStringLiteral("f44336")))
        statusRole = QStringLiteral("danger");
    else if (normalizedColor.contains(QStringLiteral("e0a030")) ||
             normalizedColor.contains(QStringLiteral("f0b24a")))
        statusRole = QStringLiteral("warning");
    UiTheme::setStatusRole(externalVisionStatusLabel, statusRole);
}

void RobotWindow::SelectImageProviderOption(int option)
{
    ui->fImageSource->setHidden(true);
    ui->fWebcamSource->setHidden(true);

    QString text = ui->cbSourceForImageProvider->itemText(option);

    // Release the old source before queuing a source change. In particular a
    // phone session must not leave acquisition running against a closed server.
    const QString previousSource = m_cameraSource;
    if(previousSource!=text && (isCameraLoaded || isCameraOpenPending || CameraTimer.isActive()))
        StopCapture();

    QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";
    UpdateVariable(prefix + "ImageSource", text);
//    VariableManager::instance().updateVar(prefix + "ImageSource",text);

    QString cameraSource = QStringLiteral("Other");
    if (text == "Webcam" || text == "Phone Camera" || text == "Orange Pi Camera")
    {
        ui->fWebcamSource->setHidden(false);
        cameraSource = text;
    }
    else if (text == "Industrial Camera")
    {
        ui->fWebcamSource->setHidden(true);
        if (industrialCameraBackendAvailable) {
            cameraSource = QStringLiteral("Industrial Camera");
        } else {
            cameraSource = QStringLiteral("Unavailable");
            const QString reason = industrialCameraBackendStatus.isEmpty()
                ? QStringLiteral("Industrial camera runtime is unavailable")
                : industrialCameraBackendStatus;
            SoftwareLog(QStringLiteral("Industrial camera disabled: %1").arg(reason));
            if (statusBar())
                statusBar()->showMessage(reason, 8000);
        }
    }
    else if (text == "Images")
    {
        ui->fImageSource->setHidden(false);
        ui->fWebcamSource->setHidden(true);
        cameraSource = QStringLiteral("Images");

    }
    else
    {
        ui->fImageSource->setHidden(true);
        ui->fWebcamSource->setHidden(true);
    }
    const bool remotePreview = text == "Orange Pi Camera";
    ui->leImageWidth->setEnabled(!remotePreview);
    ui->leImageHeight->setEnabled(!remotePreview);
    ui->pbLoadCamera->setToolTip(remotePreview
        ? QStringLiteral("Read cached original images from Orange Pi. View only; no detection or robot tracking.") : QString());
    if (remotePreview) {
        ui->gvImageViewer->DrawObjects({});
        ui->gvImageViewer->SetPreviewImage(QPixmap());
        statusBar()->showMessage(QStringLiteral("Orange Pi Camera: view only. Click Load Camera to enter the server address."));
    }
    else if (previousSource == "Orange Pi Camera")
        statusBar()->clearMessage();
    m_cameraSource = cameraSource;
    m_cameraFrame.release();
    m_cameraSize = QSize(0, 0);
    updateCameraInfoDisplay();
    QMetaObject::invokeMethod(CameraInstance, [camera = CameraInstance, cameraSource]() {
        camera->SetSource(cameraSource);
    }, Qt::QueuedConnection);
}

void RobotWindow::StartContinuousCapture(bool isCheck)
{
    try {
        QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";

    if (isCheck == true)
    {
            // Check if camera is loaded first
            if ((m_cameraSource == "Webcam" && !isCameraLoaded) ||
                ((ui->cbSourceForImageProvider->currentText()=="Phone Camera" ||
                  ui->cbSourceForImageProvider->currentText()=="Orange Pi Camera") && !isCameraLoaded))
            {
                SoftwareLog("Warning: No camera loaded. Please load a camera first.");
                ui->pbStartAcquisition->setChecked(false);
                return;
            }

            // Start continuous capture
        ui->lbCameraState->setEnabled(true);
        QMetaObject::invokeMethod(CameraInstance, "SetPaused", Qt::QueuedConnection, Q_ARG(bool, false));

            // Validate capture interval
            int interval = ui->leCaptureInterval->text().toInt();
            if (interval < 10 || interval > 10000)
            {
                interval = 500; // Default to 500ms
                ui->leCaptureInterval->setText("500");
                SoftwareLog("Invalid capture interval, reset to 500ms");
            }

            CameraTimer.start(interval);
        UpdateVariable(prefix + "IsOpen", true);
            SoftwareLog(QString("Continuous capture started with %1ms interval").arg(interval));
    }
    else
    {
            // Stop continuous capture
        QMetaObject::invokeMethod(CameraInstance, "SetPaused", Qt::QueuedConnection, Q_ARG(bool, true));
        CameraTimer.stop();
        UpdateVariable(prefix + "IsOpen", false);
            SoftwareLog("Continuous capture stopped");
        }

    } catch (const std::exception& e) {
        SoftwareLog(QString("Error in StartContinuousCapture: %1").arg(e.what()));
        ui->pbStartAcquisition->setChecked(false);
    } catch (...) {
        SoftwareLog("Unknown error in StartContinuousCapture");
        ui->pbStartAcquisition->setChecked(false);
    }
}

void RobotWindow::ChangeOutputDisplay(QString outputName)
{
    if (outputName == "Detecting")
    {
        ui->gvImageViewer->TurnOnTool(false);
//        ui->gvImageViewer->TurnOnObjects(true);
    }

    if (outputName == "Original")
    {
        ui->gvImageViewer->TurnOnTool(false);
//        ui->gvImageViewer->TurnOnObjects(false);
    }
}

void RobotWindow::LoadWebcam()
{
    if (ui->cbSourceForImageProvider->currentText() == "Orange Pi Camera") {
        if (isCameraLoaded || isCameraOpenPending) {
            StopCapture();
            CloseLoadingPopup();
            return;
        }
        bool accepted = false;
        QSettings settings;
        const QString address = QInputDialog::getText(this, QStringLiteral("Orange Pi Camera"),
            QStringLiteral("Server address (cached original images, view only):"), QLineEdit::Normal,
            settings.value(QStringLiteral("OrangePiCamera/Endpoint"), QStringLiteral("http://192.168.50.69:54321")).toString(), &accepted).trimmed();
        ui->pbLoadCamera->setChecked(false);
        if (!accepted) return;
        const QUrl endpoint(address);
        if (!OrangePiCameraClient::validEndpoint(endpoint)) {
            QMessageBox::warning(this, QStringLiteral("Invalid camera address"),
                QStringLiteral("Enter an HTTP(S) server address without a path, for example http://192.168.50.69:54321"));
            return;
        }
        settings.setValue(QStringLiteral("OrangePiCamera/Endpoint"), address);
        isCameraOpenPending = true;
        const int requestId = ++cameraOpenRequestId;
        ui->pbLoadCamera->setText(QStringLiteral("Cancel Connection"));
        OpenLoadingPopup();
        CameraOpenTimeoutTimer.start(10000);
        QMetaObject::invokeMethod(CameraInstance, [camera = CameraInstance, endpoint, requestId] {
            camera->OpenRemoteCamera(endpoint, requestId);
        }, Qt::QueuedConnection);
        return;
    }
    if(ui->cbSourceForImageProvider->currentText()=="Phone Camera" && !isCameraLoaded){
        PhoneCameraDialog dialog(CameraInstance->phoneServer,this);
        if(dialog.exec()!=QDialog::Accepted){ui->pbLoadCamera->setChecked(false);return;}
        isCameraOpenPending = true;
        const int requestId = ++cameraOpenRequestId;
        CameraOpenTimeoutTimer.start(8000);
        QMetaObject::invokeMethod(CameraInstance, "PreparePhoneCamera", Qt::QueuedConnection, Q_ARG(int, requestId));
        return;
    }
    // Debug: Log current button state
    SoftwareLog(QString("LoadWebcam called - Button text: '%1', Checked: %2, isCameraLoaded: %3")
                .arg(ui->pbLoadCamera->text())
                .arg(ui->pbLoadCamera->isChecked() ? "true" : "false")
                .arg(isCameraLoaded ? "true" : "false"));

    // Check if camera is currently loaded using internal flag
    if (isCameraLoaded)
    {
        // Stop camera
        SoftwareLog("Stopping camera...");

        if (CameraTimer.isActive())
        {
            SoftwareLog("Stopping active camera capture...");
        }

        // Call the improved StopCapture function
        StopCapture();
    }
    else
    {
        // Load camera
        SoftwareLog("Loading camera...");

        bool ok;
        int cameraID = CameraSelectionDialog::getCameraID(this, &ok);

        if (ok && cameraID >= 0)
        {
            SoftwareLog(QString("Loading camera %1...").arg(cameraID));

            const int width = ui->leImageWidth->text().toInt();
            const int height = ui->leImageHeight->text().toInt();
            isCameraOpenPending = true;
            cameraOpenRequestId++;

            OpenLoadingPopup();
            CameraOpenTimeoutTimer.start(8000);
            QMetaObject::invokeMethod(CameraInstance, "OpenCameraWithResolution", Qt::QueuedConnection,
                                      Q_ARG(int, cameraID), Q_ARG(int, width), Q_ARG(int, height),
                                      Q_ARG(int, cameraOpenRequestId));

            QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";
            UpdateVariable(prefix + "CameraID", cameraID);
        }
        else
        {
            // User cancelled or invalid camera
            CameraOpenTimeoutTimer.stop();
            isCameraOpenPending = false;
            ui->pbLoadCamera->setChecked(false);
            QMetaObject::invokeMethod(CameraInstance, "SetPaused", Qt::QueuedConnection, Q_ARG(bool, false));
            StopCapture();
            isCameraLoaded = false;  // Reset internal flag

            if (!ok)
            {
                SoftwareLog("Camera selection cancelled");
    }
    else
    {
                SoftwareLog("Invalid camera ID selected");
            }
        }
    }
}

void RobotWindow::LoadImages()
{
    QStringList imageNames;
    imageNames = QFileDialog::getOpenFileNames(this, tr("Open Image/Video"), "", tr("Image Files (*.png *.jpg *.bmp *.avi *.mp4)"));

    if (imageNames.empty())
        return;

    if (imageNames.at(0).contains(".avi") || imageNames.at(0).contains(".mp4"))
    {
        StopCapture();
        m_cameraSource = QStringLiteral("Video");
        isCameraOpenPending = true;
        const int requestId = ++cameraOpenRequestId;
        CameraOpenTimeoutTimer.start(8000);
        OpenLoadingPopup();
        const QString videoPath = imageNames.first();
        const int width = ui->leImageWidth->text().toInt();
        const int height = ui->leImageHeight->text().toInt();
        QMetaObject::invokeMethod(CameraInstance, "OpenVideoAsync", Qt::QueuedConnection,
                                  Q_ARG(QString, videoPath), Q_ARG(int, width), Q_ARG(int, height), Q_ARG(int, requestId));
    }
    else
    {
//        if (imageName.isEmpty())
//        {
//            qDebug() << "Kh�ng ch?n ?nh";
//            return;
//        }

        // Add safety check for CameraInstance
        if (!CameraInstance) {
            qDebug() << "Warning: CameraInstance is null, cannot load images";
            return;
        }

        QList<cv::Mat> loadedImages;
        for (const QString &imageName : imageNames) {
            QImage qImage(imageName);
            if (!qImage.isNull()) {
                try {
                    cv::Mat convertedMat = ImageTool::QImageToCvMat(qImage, true);
                    if (!convertedMat.empty()) {
                        loadedImages.append(convertedMat.clone());
                    }
                } catch (...) {
                    qDebug() << "Warning: Failed to convert image:" << imageName;
                    continue;
                }
            }
        }

        if (!loadedImages.isEmpty()) {
            StopCapture();
            m_cameraSource = QStringLiteral("Images");
            QMetaObject::invokeMethod(CameraInstance,
                                      [camera = CameraInstance, loadedImages]() {
                camera->SetImages(loadedImages);
            }, Qt::QueuedConnection);
        } else {
            qDebug() << "Warning: No valid images loaded, CaptureImage remains empty";
            return;
        }

//        QImage qImage(imageName);

//        if (qImage.isNull())
//        {
//            qDebug() << "Kh�ng th? d?c ?nh";
//            return;
//        }

        ui->pbCapture->clicked();
        ui->pbStartAcquisition->setChecked(true);
        ui->pbStartAcquisition->clicked(true);
    }
}

void RobotWindow::StopCapture()
{
    if (m_shutdownStarted) return;
    try {
        CameraOpenTimeoutTimer.stop();
        isCameraOpenPending = false;

        // Stop camera timer first
        CameraTimer.stop();
        m_cameraFrame.release();
        m_cameraSize = QSize(0, 0);
        updateCameraInfoDisplay();

        // Update UI state
    ui->lbCameraState->setEnabled(false);
    ui->pbLoadCamera->setText("Load Camera");
    ui->pbLoadCamera->setChecked(false);
    ui->pbStartAcquisition->setChecked(false);

        // Camera state is owned by its worker. A slow driver must not block
        // the GUI; source changes queue behind this release on the same loop.
        QMetaObject::invokeMethod(CameraInstance, [camera = CameraInstance] {
            camera->ReleaseCamera();
        }, Qt::QueuedConnection);
        if (industrialCameraPlugin)
            QMetaObject::invokeMethod(industrialCameraPlugin, "StopCapture", Qt::QueuedConnection);
        ++cameraOpenRequestId;
        if (ui->cbSourceForImageProvider->currentText() == "Orange Pi Camera") {
            ui->gvImageViewer->DrawObjects({});
            ui->gvImageViewer->SetPreviewImage(QPixmap());
            statusBar()->showMessage(QStringLiteral("Orange Pi preview stopped. Click Load Camera to reconnect."));
        }
        isCameraLoaded = false;  // Reset internal flag

        QHash<QString, QVariant> cameraState;
        cameraState.insert(QStringLiteral("Camera.Connected"), false);
        cameraState.insert(QStringLiteral("Camera.State"), QStringLiteral("STOPPED"));
        cameraState.insert(QStringLiteral("Camera.UpdatedAt"),
                           QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        VariableManager::instance().updateBatchScoped(
            ProjectName, cameraState, VariableManager::Persistence::Runtime);

        // Update settings
    QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";
    UpdateVariable(prefix + "IsOpen", false);
        UpdateVariable(prefix + "CameraID", -1);

        // Log the action
        SoftwareLog("Camera stopped successfully");

    } catch (const std::exception& e) {
        SoftwareLog(QString("Error stopping camera: %1").arg(e.what()));
    } catch (...) {
        SoftwareLog("Unknown error occurred while stopping camera");
    }
}

void RobotWindow::OpenColorFilterWindow()
{
    if (m_imagePipelineController) {
        connect(m_imagePipelineController, &ImagePipelineController::colorFilterInputReady,
                ParameterPanel, &FilterWindow::SetImage,
                Qt::UniqueConnection);
        m_imagePipelineController->requestColorFilterInput();
    } else {
        ParameterPanel->SetImage(ImageProcessingInstance->GetNode("ColorFilterNode")->GetInputImage());
    }
    ParameterPanel->show();
}

void RobotWindow::onMappingMatrixUpdated(QMatrix matrix)
{
    QString detectingKey = ui->cbSelectedDetecting->currentText();
    if (detectingKey.isEmpty())
        detectingKey = "tracking0";

    m_mappingMatrices[detectingKey] = matrix;

    // Persist to VariableManager for external uses
    QString prefix = ProjectName + "." + detectingKey + ".";
    VariableManager::instance().updateVar(prefix + "ImageToRealWorldMatrix", matrix);
    VariableManager::instance().updateVar(prefix + "ImageToRealWorldMatrixString",
                                          QString("%1,%2,%3,%4,%5,%6")
                                          .arg(matrix.m11())
                                          .arg(matrix.m12())
                                          .arg(matrix.m21())
                                          .arg(matrix.m22())
                                          .arg(matrix.dx())
                                          .arg(matrix.dy()));
    VariableManager::instance().updateVar(
        prefix + QStringLiteral("Calibration.Mapping.IsValid"), true);

    SoftwareLog(QString("Mapping matrix updated for %1").arg(detectingKey));
}

void RobotWindow::SelectObjectDetectingAlgorithm(int algorithm)
{
    ui->fBlobPanel->setHidden(true);
    ui->fExternalScriptPanel->setHidden(true);
    ui->fCirclePanel->setHidden(true);

    QString text = ui->cbDetectingAlgorithm->itemText(algorithm);

    QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";
    VariableManager::instance().updateVar(prefix + "DetectAlgorithm",text);

    if (m_imagePipelineController)
    {
        m_imagePipelineController->configureAlgorithm(text, ConnectionManager);
    }

    if (text == "Find Blobs")
    {
        ui->fBlobPanel->setHidden(false);
    }
    if (text == "Find Circles")
    {
        ui->fCirclePanel->setHidden(false);

        // Apply current circle parameters
        UpdateCircleParameters();
    }
    if (text == "External Script")
    {
        ui->fExternalScriptPanel->setHidden(false);
    }
}

void RobotWindow::UpdateCircleParameters()
{
    if (!ImageProcessingInstance || !ImageProcessingInstance->GetNode("FindCirclesNode"))
        return;

    int edgeThreshold = ui->leEdgeThreshold->text().toInt();
    int centerThreshold = ui->leCenterThreshold->text().toInt();
    int minRadius = ui->leMinRadius->text().toInt();
    int maxRadius = ui->leMaxRadius->text().toInt();

    // Validate parameters
    if (edgeThreshold <= 0) edgeThreshold = 100;
    if (centerThreshold <= 0) centerThreshold = 30;
    if (minRadius <= 0) minRadius = 10;
    if (maxRadius <= minRadius) maxRadius = minRadius + 50;

    // Apply parameters to FindCirclesNode
    TaskNode* findCirclesNode = ImageProcessingInstance->GetNode("FindCirclesNode");
    QMetaObject::invokeMethod(findCirclesNode,
                              [findCirclesNode, edgeThreshold, centerThreshold, minRadius, maxRadius]() {
                                  findCirclesNode->Input(edgeThreshold, centerThreshold, minRadius, maxRadius);
                              },
                              Qt::QueuedConnection);

    // Save parameters to variables
    QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";
    VariableManager::instance().updateVar(prefix + "EdgeThreshold", edgeThreshold);
    VariableManager::instance().updateVar(prefix + "CenterThreshold", centerThreshold);
    VariableManager::instance().updateVar(prefix + "MinRadius", minRadius);
    VariableManager::instance().updateVar(prefix + "MaxRadius", maxRadius);
}

void RobotWindow::GetObjectSizeFromImage(QRectF rect)
{
    Object obj;

    int length = rect.height();
    int width = rect.width();

    if (rect.height() < rect.width())
    {
        length = rect.height();
        width = rect.width();
    }

    ui->leWRec->setText(QString::number(width));
    ui->leLRec->setText(QString::number(length));

    obj.RangeLength.Min.Image = length * ui->leMinLRec->text().toFloat();
    obj.RangeLength.Max.Image = length * ui->leMaxLRec->text().toFloat();
    obj.RangeWidth.Min.Image = width * ui->leMinWRec->text().toFloat();
    obj.RangeWidth.Max.Image = width * ui->leMaxWRec->text().toFloat();

    emit GotOjectFilterInfo(obj);
}

void RobotWindow::GetMappingPointFromImage(QPointF point)
{
    point.setY(0 - point.y());

    QString detectingKey = ui->cbSelectedDetecting->currentText();
    QMatrix matrix;
    bool hasMatrix = m_mappingMatrices.contains(detectingKey);
    if (hasMatrix)
        matrix = m_mappingMatrices.value(detectingKey);
    if (!hasMatrix && m_imagePipelineController && m_imagePipelineController->hasValidMapping()) {
        matrix = m_imagePipelineController->currentMappingMatrix();
        hasMatrix = true;
    }

    // Fallback: load from VariableManager if runtime cache is empty
    const QString scopedMatrixKey = detectingKey + ".ImageToRealWorldMatrix";
    const bool calibrationMarkedValid = VariableManager::instance().getVarScoped(
        ProjectName, detectingKey + QStringLiteral(".Calibration.Mapping.IsValid"), false).toBool();
    if (!hasMatrix && calibrationMarkedValid &&
        VariableManager::instance().containsFullKeyScoped(ProjectName, scopedMatrixKey)) {
        matrix = VariableManager::instance().getVarScoped(ProjectName, scopedMatrixKey).value<QMatrix>();
        hasMatrix = !qFuzzyIsNull(matrix.determinant());
    }

    // If we do not have a valid mapping matrix, warn and stop
    if (!hasMatrix || qFuzzyIsNull(matrix.determinant())) {
        SoftwareLog("Mapping matrix is not available for this detecting. Please calculate calibration matrix first.");
        return;
    }
    QPointF realPoint = matrix.map(point);

    //L�m tr�n realPoint d?n 2 ch? s? th?p ph�n
    realPoint.setX(((float)((int)(realPoint.x() * 100))) / 100);
    realPoint.setY(((float)((int)(realPoint.y() * 100))) / 100);

    UpdateVariable("#Test_Point.X", realPoint.x());
    UpdateVariable("#Test_Point.Y", realPoint.y());

    ui->gvImageViewer->SetMappingPointTitle(QString("X=%1,Y=%2").arg(realPoint.x()).arg(realPoint.y()));

    QString text = QString("%1, %2, %3").arg(QString::number(realPoint.x())).arg(QString::number(realPoint.y())).arg(QString::number(0));
    QClipboard *clipboard = QApplication::clipboard();
    clipboard->setText(text);
}

void RobotWindow::GetNewImageSize()
{
    QLineEdit *leSender = qobject_cast<QLineEdit*>(sender());

    if (leSender == ui->leImageWidth)
    {
        int newW = ui->leImageWidth->text().toInt();

        QSize imageSize = ImageProcessingInstance->GetNode("GetImageNode")->GetImageSize();

        int newH = ImageTool::Map(newW, imageSize.width(), imageSize.height());

        ui->leImageHeight->setText(QString::number(newH));

        emit GotResizePara(cv::Size(newW, newH));
    }
    else
    {
        int newH = ui->leImageHeight->text().toInt();

        QSize imageSize = ImageProcessingInstance->GetNode("GetImageNode")->GetImageSize();

        int newW = ImageTool::Map(newH, imageSize.height(), imageSize.width());

        ui->leImageWidth->setText(QString::number(newW));

        emit GotResizePara(cv::Size(newW, newH));
    }
}

void RobotWindow::UnselectToolButtons()
{
    ui->pbGetSizeTool->setChecked(false);
    ui->pbMappingPointTool->setChecked(false);
}

//void RobotWindow::UpdateObjectsToImageViewer(QList<Object> objects)
//{
//    QList<QPolygonF> polys;
//    QMap<QString, QPointF> texts;

//    try
//    {
//        int counter = 0;

//        foreach(Object obj, objects)
//        {
//            counter++;
//            if (counter > 100)
//                return;
//            polys.append(obj.ToPolygon());
//            texts.insert(QString::number(counter - 1), QPointF(obj.X.Image, obj.Y.Image));
//        }
//    }
//    catch(const std::exception& e)
//    {
//        std::cerr << e.what() << '\n';
//    }

//    ui->gvImageViewer->DrawPolygons(polys);
//    ui->gvImageViewer->DrawTexts(texts);
//}

//void RobotWindow::UpdateObjectsToImageViewer(QList<QSharedPointer<Object>> objects)
//{
//    QList<QPolygonF> polys;
//    QMap<QString, QPointF> texts;

//    try
//    {
//        int counter = 0;

//        foreach(const QSharedPointer<Object>& obj, objects) {
//            counter++;
//            if (counter > 100)
//                return;
//            polys.append(obj->ToPolygon());
//            texts.insert(QString::number(counter - 1), QPointF(obj->X.Image, obj->Y.Image));
//        }
//    }
//    catch(const std::exception& e)
//    {
//        std::cerr << e.what() << '\n';
//    }

//    ui->gvImageViewer->DrawPolygons(polys);
//    ui->gvImageViewer->DrawTexts(texts);
//}

//void RobotWindow::UpdateObjectsToImageViewer(QList<QPolygonF> polys)
//{
//    QList<QPolygonF> pls;
//    QMap<QString, QPointF> texts;

//    try
//    {
//        int counter = 0;

//        foreach(QPolygonF poly, polys) {
//            counter++;
//            if (counter > 100)
//                return;
//            pls.append(poly);
//            // T�m t�m c?a poly
//            QPointF center = PointTool::GetCenterOfPolygon(poly);
//            texts.insert(QString::number(counter - 1), QPointF(center.x(), center.y()));
//        }
//    }
//    catch(const std::exception& e)
//    {
//        std::cerr << e.what() << '\n';
//    }

//    ui->gvImageViewer->DrawPolygons(pls);
//    ui->gvImageViewer->DrawTexts(texts);
//}

void RobotWindow::EditImage(bool isWarp, bool isCropTool)
{
    QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";

    VariableManager::instance().updateVar(prefix + "WarpEnable", isWarp);
    VariableManager::instance().updateVar(prefix + "CropEnable", isCropTool);

    TaskNode* cropImageNode = ImageProcessingInstance->GetNode("CropImageNode");
    TaskNode* warpImageNode = ImageProcessingInstance->GetNode("WarpImageNode");

    if (m_imagePipelineController)
    {
        m_imagePipelineController->configureWarpCrop(isWarp, isCropTool);
    }
    else
    {
        // Fallback to previous behaviour if controller is unavailable
        if (isWarp == false && isCropTool == true)
        {
            if (warpImageNode) QMetaObject::invokeMethod(warpImageNode, [warpImageNode]() { warpImageNode->SetPassThrough(true); }, Qt::QueuedConnection);
            if (cropImageNode) QMetaObject::invokeMethod(cropImageNode, [cropImageNode]() { cropImageNode->SetPassThrough(false); }, Qt::QueuedConnection);
        }
        else if (isWarp == true && isCropTool == true)
        {
            if (warpImageNode) QMetaObject::invokeMethod(warpImageNode, [warpImageNode]() { warpImageNode->SetPassThrough(false); }, Qt::QueuedConnection);
            if (cropImageNode) QMetaObject::invokeMethod(cropImageNode, [cropImageNode]() { cropImageNode->SetPassThrough(false); }, Qt::QueuedConnection);
        }
        else if (isWarp == false && isCropTool == false)
        {
            if (warpImageNode) QMetaObject::invokeMethod(warpImageNode, [warpImageNode]() { warpImageNode->SetPassThrough(true); }, Qt::QueuedConnection);
            if (cropImageNode) QMetaObject::invokeMethod(cropImageNode, [cropImageNode]() { cropImageNode->SetPassThrough(true); }, Qt::QueuedConnection);
        }
        else if (isWarp == true && isCropTool == false)
        {
            if (warpImageNode) QMetaObject::invokeMethod(warpImageNode, [warpImageNode]() { warpImageNode->SetPassThrough(false); }, Qt::QueuedConnection);
            if (cropImageNode) QMetaObject::invokeMethod(cropImageNode, [cropImageNode]() { cropImageNode->SetPassThrough(true); }, Qt::QueuedConnection);
        }
    }

    if (isWarp == false && isCropTool == true)
    {
        ui->gvImageViewer->SelectNoTool();
        ui->gvImageViewer->TurnOnObjects(true);
    }
    else if (isWarp == true && isCropTool == true)
    {
        ui->gvImageViewer->SelectNoTool();
        ui->gvImageViewer->TurnOnObjects(true);
    }
    else if (isWarp == false && isCropTool == false)
    {
        UnselectToolButtons();
        ui->gvImageViewer->SelectAreaTool();

        ui->gvImageViewer->TurnOnObjects(false);
    }
    else if (isWarp == true && isCropTool == false)
    {
        UnselectToolButtons();
        ui->gvImageViewer->SelectAreaTool();

        ui->gvImageViewer->TurnOnObjects(false);
    }

    ui->pbCapture->clicked();
}

void RobotWindow::SendImageToExternalScript(cv::Mat input)
{
    if (ui->cbDetectingAlgorithm->currentText() != "External Script" || input.empty()) return;
    QMetaObject::invokeMethod(ConnectionManager, "sendImageToExternalScript", Qt::QueuedConnection,
                              Q_ARG(cv::Mat, input.clone()));
}

void RobotWindow::CalibrateCameraIntrinsics()
{
    if (!CameraInstance || !m_imagePipelineController) {
        QMessageBox::warning(this, tr("Lens calibration"), tr("Camera pipeline is not available."));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Camera lens calibration"));
    dialog.setMinimumWidth(560);
    QVBoxLayout* root = new QVBoxLayout(&dialog);
    QLabel* instructions = new QLabel(
        tr("Use a flat chessboard. Columns and rows are INNER corners, not squares. "
           "Capture at least 8 diverse views: center, all corners, different distances and tilts."),
        &dialog);
    instructions->setWordWrap(true);
    root->addWidget(instructions);

    QFormLayout* settings = new QFormLayout;
    QSpinBox* columns = new QSpinBox(&dialog);
    columns->setRange(3, 30);
    columns->setValue(9);
    QSpinBox* rows = new QSpinBox(&dialog);
    rows->setRange(3, 30);
    rows->setValue(6);
    QDoubleSpinBox* squareSize = new QDoubleSpinBox(&dialog);
    squareSize->setRange(0.001, 1000.0);
    squareSize->setDecimals(3);
    squareSize->setValue(25.0);
    squareSize->setSuffix(tr(" mm"));
    settings->addRow(tr("Inner corner columns"), columns);
    settings->addRow(tr("Inner corner rows"), rows);
    settings->addRow(tr("Square size"), squareSize);
    root->addLayout(settings);

    QLabel* liveStatus = new QLabel(tr("Waiting for a camera frame..."), &dialog);
    QLabel* sampleStatus = new QLabel(tr("Accepted samples: 0 / 8 minimum"), &dialog);
    QLabel* profileStatus = new QLabel(&dialog);
    CameraCalibration::Profile existingProfile;
    if (CameraCalibration::loadFromVariables(ProjectName, QStringLiteral("Camera.Intrinsic"),
                                             existingProfile)) {
        profileStatus->setText(
            tr("Current profile: READY — %1x%2, RMS %3 px, %4 samples")
                .arg(existingProfile.imageSize.width()).arg(existingProfile.imageSize.height())
                .arg(existingProfile.rmsErrorPx, 0, 'f', 3).arg(existingProfile.sampleCount));
        UiTheme::setStatusRole(profileStatus, QStringLiteral("success"));
    } else {
        profileStatus->setText(tr("Current profile: NOT CALIBRATED"));
        UiTheme::setStatusRole(profileStatus, QStringLiteral("warning"));
    }
    root->addWidget(liveStatus);
    root->addWidget(sampleStatus);
    root->addWidget(profileStatus);

    QHBoxLayout* actions = new QHBoxLayout;
    QPushButton* capture = new QPushButton(tr("Capture sample"), &dialog);
    QPushButton* removeLast = new QPushButton(tr("Remove last"), &dialog);
    QPushButton* clear = new QPushButton(tr("Clear samples"), &dialog);
    QPushButton* calculate = new QPushButton(tr("Calculate and apply"), &dialog);
    calculate->setEnabled(false);
    removeLast->setEnabled(false);
    clear->setEnabled(false);
    actions->addWidget(capture);
    actions->addWidget(removeLast);
    actions->addWidget(clear);
    actions->addStretch();
    actions->addWidget(calculate);
    root->addLayout(actions);

    QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    root->addWidget(buttons);

    cv::Mat latestFrame;
    QList<cv::Mat> calibrationImages;
    QVector<QVector3D> viewDescriptors;
    const QMetaObject::Connection frameConnection = connect(
        CameraInstance, &Camera::FrameCaptured, &dialog,
        [&latestFrame, liveStatus](const VisionFrame& frame) {
        latestFrame = frame.image.clone();
        liveStatus->setText(QObject::tr("Live frame: %1 x %2")
                                .arg(latestFrame.cols).arg(latestFrame.rows));
        UiTheme::setStatusRole(liveStatus, QStringLiteral("info"));
    });
    if (!m_cameraFrame.empty()) {
        latestFrame = m_cameraFrame.clone();
        liveStatus->setText(tr("Current frame: %1 x %2").arg(latestFrame.cols).arg(latestFrame.rows));
    }

    auto refreshSampleState = [=, &calibrationImages]() {
        sampleStatus->setText(QObject::tr("Accepted samples: %1 / 8 minimum")
                                  .arg(calibrationImages.size()));
        const bool hasSamples = !calibrationImages.isEmpty();
        removeLast->setEnabled(hasSamples);
        clear->setEnabled(hasSamples);
        calculate->setEnabled(calibrationImages.size() >= 8);
        columns->setEnabled(!hasSamples);
        rows->setEnabled(!hasSamples);
        squareSize->setEnabled(!hasSamples);
    };

    connect(capture, &QPushButton::clicked, &dialog,
            [&, refreshSampleState]() {
        if (latestFrame.empty()) {
            QMessageBox::warning(&dialog, tr("Lens calibration"),
                                 tr("No camera frame is available. Start camera capture first."));
            return;
        }
        cv::Mat gray;
        if (latestFrame.channels() == 1)
            gray = latestFrame;
        else if (latestFrame.channels() == 4)
            cv::cvtColor(latestFrame, gray, cv::COLOR_BGRA2GRAY);
        else
            cv::cvtColor(latestFrame, gray, cv::COLOR_BGR2GRAY);
        std::vector<cv::Point2f> corners;
        const cv::Size board(columns->value(), rows->value());
        const bool found = cv::findChessboardCorners(
            gray, board, corners,
            cv::CALIB_CB_ADAPTIVE_THRESH | cv::CALIB_CB_NORMALIZE_IMAGE | cv::CALIB_CB_FAST_CHECK);
        if (!found) {
            liveStatus->setText(tr("Chessboard not found — improve lighting/focus and show the full board"));
            UiTheme::setStatusRole(liveStatus, QStringLiteral("danger"));
            return;
        }

        const cv::Rect bounds = cv::boundingRect(corners);
        const QVector3D descriptor(
            (bounds.x + bounds.width * 0.5f) / latestFrame.cols,
            (bounds.y + bounds.height * 0.5f) / latestFrame.rows,
            static_cast<float>(bounds.area()) / (latestFrame.cols * latestFrame.rows));
        for (const QVector3D& existing : viewDescriptors) {
            if ((existing - descriptor).length() < 0.015f) {
                liveStatus->setText(tr("View is too similar to an existing sample — move or tilt the board"));
                UiTheme::setStatusRole(liveStatus, QStringLiteral("warning"));
                return;
            }
        }
        calibrationImages.append(latestFrame.clone());
        viewDescriptors.append(descriptor);
        liveStatus->setText(tr("Chessboard accepted (%1 corners)")
                                .arg(static_cast<qulonglong>(corners.size())));
        UiTheme::setStatusRole(liveStatus, QStringLiteral("success"));
        refreshSampleState();
    });
    connect(removeLast, &QPushButton::clicked, &dialog, [&, refreshSampleState]() {
        if (!calibrationImages.isEmpty()) {
            calibrationImages.removeLast();
            viewDescriptors.removeLast();
            refreshSampleState();
        }
    });
    connect(clear, &QPushButton::clicked, &dialog, [&, refreshSampleState]() {
        calibrationImages.clear();
        viewDescriptors.clear();
        refreshSampleState();
    });
    connect(calculate, &QPushButton::clicked, &dialog, [&]() {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const CameraCalibration::Result result = CameraCalibration::calibrate(
            calibrationImages, QSize(columns->value(), rows->value()), squareSize->value());
        QApplication::restoreOverrideCursor();
        if (!result.isValid) {
            QMessageBox::warning(&dialog, tr("Lens calibration"), result.errorMessage);
            return;
        }
        if (!CameraCalibration::saveToVariables(ProjectName, QStringLiteral("Camera.Intrinsic"),
                                                result.profile)) {
            QMessageBox::critical(&dialog, tr("Lens calibration"),
                                  tr("Calibration succeeded but the profile could not be saved."));
            return;
        }
        m_imagePipelineController->setIntrinsicCalibration(result.profile);
        VariableManager::instance().updateVarScoped(
            ProjectName, QStringLiteral("Camera.IntrinsicStatus.IsValid"), true);
        VariableManager::instance().updateVarScoped(
            ProjectName, QStringLiteral("Camera.IntrinsicStatus.RmsErrorPx"), result.profile.rmsErrorPx);
        VariableManager::instance().updateVarScoped(
            ProjectName, QStringLiteral("Camera.IntrinsicStatus.MaximumViewErrorPx"),
            result.profile.maximumViewErrorPx);
        dialog.accept();
        QMessageBox::information(
            this, tr("Lens calibration"),
            tr("Profile applied successfully. RMS: %1 px; worst view: %2 px.\n\n"
               "Image-to-world mapping is now invalid and must be calibrated again.")
                .arg(result.profile.rmsErrorPx, 0, 'f', 3)
                .arg(result.profile.maximumViewErrorPx, 0, 'f', 3));
    });

    dialog.exec();
    disconnect(frameConnection);
}

void RobotWindow::RunExternalScript()
{
    // Ki?m tra button state d? quy?t d?nh action
    if (ui->pbRunExternalScript->isChecked()) {
        // Button du?c check - start Python script
        QString pythonPath = ui->lePythonUrl->text();

        if (pythonPath.isEmpty()) {
            // Kh�ng c� path, uncheck button
            ui->pbRunExternalScript->setChecked(false);
            qDebug() << "No Python script path specified";
            return;
        }

        runPythonFile(pythonPath);
    } else {
        QPointer<QProcess> runningProcess(process);
        if (runningProcess && runningProcess->state() == QProcess::Running) {
            setExternalVisionStatus(QStringLiteral("STOPPING SCRIPT"), QString(),
                                    QStringLiteral("#e0a030"));
            runningProcess->terminate();
            if (runningProcess && !runningProcess->waitForFinished(3000)) {
                runningProcess->kill();
                runningProcess->waitForFinished(1000);
            }
        }
    }
}

void RobotWindow::OpenExternalScriptFolder()
{
    QString current = ui->lePythonUrl->text().trimmed();
    const QString resolved = resolveExternalVisionFile(current);
    if (!resolved.isEmpty())
        current = resolved;
    const QString selected = QFileDialog::getOpenFileName(
        this, tr("Select External Vision detector script"),
        QFileInfo(current).absolutePath(),
        tr("Python scripts (*.py);;All files (*)"));
    if (selected.isEmpty())
        return;
    ui->lePythonUrl->setText(QDir::toNativeSeparators(selected));
    QString detectingKey = ui->cbSelectedDetecting->currentText();
    if (detectingKey.isEmpty())
        detectingKey = QStringLiteral("tracking0");
    VariableManager::instance().updateVarScoped(
        ProjectName, detectingKey + QStringLiteral(".ExternalVision.Script"), selected);
}

QString RobotWindow::resolveExternalVisionFile(const QString& relativePath) const
{
    const QFileInfo provided(relativePath);
    if (provided.isAbsolute() && provided.exists())
        return provided.absoluteFilePath();

    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        QDir::current().absoluteFilePath(relativePath),
        QDir(appDir).absoluteFilePath(relativePath),
        QDir(appDir).absoluteFilePath(QStringLiteral("../") + relativePath),
        QDir(appDir).absoluteFilePath(QStringLiteral("../Resources/") + relativePath),
        QDir(appDir).absoluteFilePath(QStringLiteral("../../") + relativePath),
        QDir(appDir).absoluteFilePath(QStringLiteral("../../../") + relativePath)
    };
    for (const QString& candidate : candidates) {
        const QFileInfo info(QDir::cleanPath(candidate));
        if (info.exists())
            return info.absoluteFilePath();
    }
    return QString();
}

void RobotWindow::OpenExternalVisionGuide()
{
    QFile guide(QStringLiteral(":/docs/external-vision.md"));
    if (!guide.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::warning(this, tr("External Vision"),
                             tr("The embedded External Vision guide is unavailable."));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("External Vision — Setup and DXV1 protocol"));
    dialog.resize(920, 720);
    QVBoxLayout* layout = new QVBoxLayout(&dialog);
    QTextBrowser* browser = new QTextBrowser(&dialog);
    browser->setOpenExternalLinks(true);
    browser->setMarkdown(QString::fromUtf8(guide.readAll()));
    layout->addWidget(browser);

    QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    QPushButton* examplesButton = buttons->addButton(tr("Open examples"),
                                                      QDialogButtonBox::ActionRole);
    connect(examplesButton, &QPushButton::clicked,
            this, &RobotWindow::OpenExternalVisionExample);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}

void RobotWindow::OpenExternalVisionExample()
{
    const QString example = resolveExternalVisionFile(
        QStringLiteral("script-example/receive_image_json.py"));
    if (example.isEmpty()) {
        QMessageBox::warning(
            this, tr("External Vision"),
            tr("The DXV1 example folder was not found. Reinstall the script-example component."));
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(example).absolutePath()));
}

void RobotWindow::UpdateCameraConnectedState(bool isOpen, int requestId)
{
    if (!isCameraOpenPending || requestId != cameraOpenRequestId)
    {
        SoftwareLog(QString("Ignoring stale camera open result for request %1").arg(requestId));
        return;
    }

    isCameraOpenPending = false;
    CameraOpenTimeoutTimer.stop();

    QHash<QString, QVariant> cameraState;
    cameraState.insert(QStringLiteral("Camera.Connected"), isOpen);
    cameraState.insert(QStringLiteral("Camera.State"),
                       isOpen ? QStringLiteral("READY") : QStringLiteral("OPEN_FAILED"));
    cameraState.insert(QStringLiteral("Camera.Width"), m_cameraSize.width());
    cameraState.insert(QStringLiteral("Camera.Height"), m_cameraSize.height());
    cameraState.insert(QStringLiteral("Camera.UpdatedAt"),
                       QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    VariableManager::instance().updateBatchScoped(
        ProjectName, cameraState, VariableManager::Persistence::Runtime);

    if (isOpen == true)
    {
        ui->pbLoadCamera->setText("Stop Camera");
        ui->pbLoadCamera->setChecked(true);  // Set button to checked state
        isCameraLoaded = true;  // Set internal flag

        // ui->leImageWidth->setText(QString::number(m_cameraSize.width()));
        // ui->leImageHeight->setText(QString::number(m_cameraSize.height()));

        if (ui->cbSourceForImageProvider->currentText() != "Phone Camera"
            && ui->cbSourceForImageProvider->currentText() != "Orange Pi Camera")
            QTimer::singleShot(2000, this, [this, requestId]() {
                if (isCameraLoaded && requestId == cameraOpenRequestId
                    && ui->cbSourceForImageProvider->currentText() != "Orange Pi Camera")
                    ui->leImageWidth->returnPressed();
            });

        // Log the resolution being used
        SoftwareLog(QString("Camera resolution set to: %1x%2").arg(m_cameraSize.width()).arg(m_cameraSize.height()));

        ui->pbStartAcquisition->setChecked(true);
        ui->pbStartAcquisition->clicked(true);

        SoftwareLog("Camera connected and ready to capture");
    }
    else
    {
        // Camera failed to connect
        ui->pbLoadCamera->setText("Load Camera");
        ui->pbLoadCamera->setChecked(false);
        isCameraLoaded = false;  // Reset internal flag

        SoftwareLog("Camera connection failed");
    }
    CloseLoadingPopup();
}

void RobotWindow::HandleCameraOpenTimeout()
{
    if (!isCameraOpenPending)
        return;

    if (ui->cbSourceForImageProvider->currentText() == "Orange Pi Camera") {
        StopCapture();
        CloseLoadingPopup();
        statusBar()->showMessage(QStringLiteral("Orange Pi connection timed out. Click Load Camera to retry."));
        return;
    }
    isCameraOpenPending = false;
    SoftwareLog("Camera open timed out. Resetting camera state.");

    ui->pbLoadCamera->setText("Load Camera");
    ui->pbLoadCamera->setChecked(false);
    ui->lbCameraState->setEnabled(false);
    ui->pbStartAcquisition->setChecked(false);
    isCameraLoaded = false;
    QMetaObject::invokeMethod(CameraInstance, "SetPaused", Qt::QueuedConnection, Q_ARG(bool, false));


    QHash<QString, QVariant> cameraState;
    cameraState.insert(QStringLiteral("Camera.Connected"), false);
    cameraState.insert(QStringLiteral("Camera.State"), QStringLiteral("OPEN_TIMEOUT"));
    cameraState.insert(QStringLiteral("Camera.UpdatedAt"),
                       QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    VariableManager::instance().updateBatchScoped(
        ProjectName, cameraState, VariableManager::Persistence::Runtime);

    QString prefix = ProjectName + "." + ui->cbSelectedDetecting->currentText() + ".";
    UpdateVariable(prefix + "IsOpen", false);

    CameraTimer.stop();
    ++cameraOpenRequestId;
    QMetaObject::invokeMethod(CameraInstance, [camera = CameraInstance] {
        camera->ReleaseCamera();
    }, Qt::QueuedConnection);

    CloseLoadingPopup();
}

void RobotWindow::runPythonFile(QString filePath)
{
    filePath = filePath.trimmed();
    if (!QFileInfo(filePath).isAbsolute())
        filePath = resolveExternalVisionFile(filePath);
    const QFileInfo fileInfo(filePath);
    if (filePath.isEmpty() || !fileInfo.isFile()) {
        ui->pbRunExternalScript->setChecked(false);
        setExternalVisionStatus(QStringLiteral("SCRIPT NOT FOUND"),
                                ui->lePythonUrl->text().trimmed(),
                                QStringLiteral("#ef5350"));
        QMessageBox::warning(this, tr("External Vision"),
                             tr("Detector script not found:\n%1")
                                 .arg(ui->lePythonUrl->text().trimmed()));
        return;
    }

    const QString pythonExePath = externalVisionPythonEdit
        ? externalVisionPythonEdit->text().trimmed()
        : QSettings().value(QStringLiteral("ExternalVision/PythonExecutable"),
                            SettingsManager::instance().getGeneralSettings().pythonPath).toString();
    const auto endpoint = ConnectionManager->endpoint();
    const QString host = endpoint.host;
    const QString port = QString::number(endpoint.visionPort);
    const QStringList arguments = {
        fileInfo.absoluteFilePath(),
        QStringLiteral("--host"), host,
        QStringLiteral("--port"), port
    };

    // N?u qu� tr�nh ch?y file python d� t?n t?i th� t?t n�
    QPointer<QProcess> previousProcess(process);
    if (previousProcess && previousProcess->state() == QProcess::Running) {
        previousProcess->terminate();
        if (previousProcess && !previousProcess->waitForFinished(3000)) {
            previousProcess->kill();
            previousProcess->waitForFinished(1000);
        }
    }

    if (process != nullptr && process->state() == QProcess::NotRunning) {
        process->deleteLater();
        process = nullptr;
    }

    process = new QProcess(this);
    QProcess* launchedProcess = process;
    launchedProcess->setWorkingDirectory(fileInfo.absolutePath());
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("DELTAX_PROJECT"), ProjectName);
    environment.insert(QStringLiteral("DELTAX_IMAGE_SOURCE"), ui->cbImageSource->currentText());
    environment.insert(QStringLiteral("DELTAX_MODEL_PATH"), getModelPath());
    environment.insert(QStringLiteral("DELTAX_OBJECT_WIDTH"), ui->leWRec->text());
    environment.insert(QStringLiteral("DELTAX_OBJECT_HEIGHT"), ui->leLRec->text());
    launchedProcess->setProcessEnvironment(environment);

    connect(launchedProcess, &QProcess::started, this, [this, fileInfo]() {
        setExternalVisionStatus(QStringLiteral("SCRIPT RUNNING"), fileInfo.fileName(),
                                QStringLiteral("#42a5f5"));
        SoftwareLog(QStringLiteral("External Vision script started: ") +
                    fileInfo.absoluteFilePath());
    });
    connect(launchedProcess, &QProcess::readyReadStandardOutput, this,
            [launchedProcess]() {
        const QString output = QString::fromUtf8(launchedProcess->readAllStandardOutput()).trimmed();
        if (!output.isEmpty())
            SoftwareLog(QStringLiteral("External Vision: ") + output);
    });
    connect(launchedProcess, &QProcess::readyReadStandardError, this,
            [launchedProcess]() {
        const QString output = QString::fromUtf8(launchedProcess->readAllStandardError()).trimmed();
        if (!output.isEmpty())
            SoftwareLog(QStringLiteral("External Vision stderr: ") + output);
    });
    connect(launchedProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, launchedProcess](int exitCode, QProcess::ExitStatus exitStatus) {
        const QString detail = tr("Exit code %1 (%2)")
            .arg(exitCode)
            .arg(exitStatus == QProcess::NormalExit ? tr("normal") : tr("crashed"));
        setExternalVisionStatus(QStringLiteral("SCRIPT STOPPED"), detail,
                                exitCode == 0 ? QStringLiteral("#e0a030")
                                              : QStringLiteral("#ef5350"));
        ui->pbRunExternalScript->setChecked(false);
        if (process == launchedProcess)
            process = nullptr;
        launchedProcess->deleteLater();
    });
    connect(launchedProcess, &QProcess::errorOccurred, this,
            [this, launchedProcess](QProcess::ProcessError processError) {
        setExternalVisionStatus(QStringLiteral("SCRIPT ERROR"),
                                launchedProcess->errorString(),
                                QStringLiteral("#ef5350"));
        ui->pbRunExternalScript->setChecked(false);
        if (processError == QProcess::FailedToStart) {
            if (process == launchedProcess)
                process = nullptr;
            launchedProcess->deleteLater();
        }
    });

    setExternalVisionStatus(QStringLiteral("STARTING SCRIPT"), fileInfo.fileName(),
                            QStringLiteral("#42a5f5"));
    launchedProcess->start(pythonExePath, arguments);
}

void RobotWindow::updateCameraInfoDisplay()
{
    const int width = qMax(0, m_cameraSize.width());
    const int height = qMax(0, m_cameraSize.height());

    float ratio = ui->gvImageViewer->GetRatio() * 100;
    ui->lbMatSize->setText(QString("Original: %1x%2").arg(width).arg(height));
    ui->lbDisplayRatio->setText(QString("Ratio: %1%").arg(ratio));
}



void RobotWindow::SaveDetectingUI()
{
    QString prefix = getSelectedDevicePrefix("Detecting");
    QHash<QString, QVariant> updates;
    updates["ResizeWidth"] = ui->leImageWidth->text();
    updates["ResizeHeight"] = ui->leImageHeight->text();

    batchUpdateVariables(prefix, updates);
}

void RobotWindow::updateIndustrialCameraAvailability()
{
    industrialCameraBackendAvailable = false;
    industrialCameraBackendStatus = QStringLiteral(
        "GigE/USB3 Vision unavailable: industrial camera plugin is not installed");

    if (industrialCameraPlugin) {
        const QVariant availableProperty =
            industrialCameraPlugin->property("cameraBackendAvailable");
        industrialCameraBackendAvailable = availableProperty.isValid()
            ? availableProperty.toBool() : true;
        const QString pluginStatus =
            industrialCameraPlugin->property("cameraBackendStatus").toString();
        if (!pluginStatus.isEmpty())
            industrialCameraBackendStatus = pluginStatus;
        else if (industrialCameraBackendAvailable)
            industrialCameraBackendStatus = QStringLiteral(
                "GigE/USB3 Vision backend is ready");
    }

    const int industrialIndex =
        ui->cbSourceForImageProvider->findText(QStringLiteral("Industrial Camera"));
    const int webcamIndex =
        ui->cbSourceForImageProvider->findText(QStringLiteral("Webcam"));
    if (webcamIndex >= 0) {
        ui->cbSourceForImageProvider->setItemData(
            webcamIndex,
            QStringLiteral("USB/USB3 UVC camera via Media Foundation/DirectShow; no vendor SDK required"),
            Qt::ToolTipRole);
    }
    if (industrialIndex >= 0) {
        ui->cbSourceForImageProvider->setItemData(
            industrialIndex, industrialCameraBackendStatus, Qt::ToolTipRole);
        if (auto* model = qobject_cast<QStandardItemModel*>(
                ui->cbSourceForImageProvider->model())) {
            if (QStandardItem* item = model->item(industrialIndex))
                item->setEnabled(industrialCameraBackendAvailable);
        }

        if (!industrialCameraBackendAvailable &&
            ui->cbSourceForImageProvider->currentIndex() == industrialIndex) {
            if (webcamIndex >= 0)
                ui->cbSourceForImageProvider->setCurrentIndex(webcamIndex);
        }
    }

    QHash<QString, QVariant> backendState;
    backendState.insert(QStringLiteral("Camera.Backends.UvcUsb.Available"), true);
    backendState.insert(QStringLiteral("Camera.Backends.Industrial.Available"),
                        industrialCameraBackendAvailable);
    backendState.insert(QStringLiteral("Camera.Backends.Industrial.Status"),
                        industrialCameraBackendStatus);
    VariableManager::instance().updateBatchScoped(ProjectName, backendState);

    SoftwareLog(QStringLiteral("Camera backend: %1")
                    .arg(industrialCameraBackendStatus));
}
