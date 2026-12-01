#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include "SoftwareManager.h"
#include "MainWindow.h"
#include "ModernDialog.h"
#include "CameraSelectionDialog.h"
#include "PhoneCameraDialog.h"
#include "CameraCalibration.h"
#include "CameraCalibrationStore.h"
#include "GScriptEditorSupport.h"
#include "AutomationSetupDialog.h"
#include "FeederTrayDialog.h"
#include "AutomationCalibration.h"
#include "PluginManager.h"
#include "PluginManagerWidget.h"
#include "PluginExtensionRegistry.h"
#include "UiTheme.h"
#include "SettingsManager.h"
#include "RunJournal.h"
#include "CellRecovery.h"
#include <QDesktopServices>
#include <QSaveFile>
#include "RobotPanelLayout.h"
#include "MouseJogDialog.h"
#include "MultiCameraVisionWorkspace.h"
#include "VisionScriptBridge.h"
#include "VisionCameraSession.h"
#include "sdk/DeltaXPanelProvider.h"
#include "UnityTool.h"  // ? For SoftwareLog function
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QTextStream>
#include <QCoreApplication>
#include <QRegularExpression>
#include <cmath>      // ? For Z-plane calculations
#include <algorithm>
#include <functional>
#include <QInputDialog>  // ? For test input dialog
#include <QtMath>      // ? For qAbs function
#include <random>      // For random number generation
#include <QElapsedTimer> // For performance timing
#include <QMessageBox>  // For dialog boxes
#include <QDebug>       // For debug logging
#include <QDateTime>
#include <QFont>
#include <QVector3D>
#include <QDialog>
#include <QLineEdit>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QLabel>
#include <QStatusBar>
#include <QScrollBar>
#include <QFormLayout>
#include <QGroupBox>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTextBrowser>
#include <QTabWidget>
#include <QTabBar>
#include <QStackedWidget>
#include <QSplitter>
#include <QEvent>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QToolButton>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QThread>
#include <QSignalBlocker>
#include <QScopeGuard>
#include <QString>
#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include "sdk/DeltaXVersion.h"

namespace
{
int manualCommandTimeoutMs(const QString& deviceId, const QString& command)
{
    const QString opcode = command.simplified()
                               .section(QLatin1Char(' '), 0, 0)
                               .toUpper();
    if (deviceId.startsWith(QStringLiteral("robot")) &&
        opcode == QStringLiteral("G28")) {
        return 120000;
    }
    return 5000;
}
}

RobotWindow::RobotWindow(QWidget *parent, QString projectName) :
    QMainWindow(parent),
    ui(new Ui::RobotWindow),
    ProjectName(projectName),
    m_variableManager(&VariableManager::instance()),
    m_batchUpdateTimer(new QTimer(this))
{
    ui->setupUi(this);
    // Shared controls are styled globally by UiTheme. Clear the legacy
    // Designer presentation rules as well as the window-level stylesheet.
    // Preserve only domain canvases; jogging uses its own shared-theme rules.
    const QList<QWidget*> preservedVisualRoots = {
        ui->wConveyorCanvas,
        ui->ImageFrame,
        ui->lbImageForDrawing,
        ui->lbDrawingArea,
    };
    UiTheme::prepareForm(this, preservedVisualRoots);
    // Only XYZ continuous jogging is implemented. The old rotary placeholders
    // all carried Shift+W and conflicted with the actual Y+ step shortcut.
    for (QToolButton* unused : {ui->pbContinuous4Plus, ui->pbContinuous4Sub,
                               ui->pbContinuous5Plus, ui->pbContinuous5Sub,
                               ui->pbContinuous6Plus, ui->pbContinuous6Sub}) {
        unused->setShortcut(QKeySequence());
        unused->hide();
    }
    const QList<QPair<QToolButton*, QString>> holdControls = {
        {ui->pbContinuousLeft, tr("Hold to jog X− (Left arrow)")},
        {ui->pbContinuousRight, tr("Hold to jog X+ (Right arrow)")},
        {ui->pbContinuousForward, tr("Hold to jog Y+ (Up arrow)")},
        {ui->pbContinuousBackward, tr("Hold to jog Y− (Down arrow)")},
        {ui->pbContinuousUp, tr("Hold to jog Z+ (Page Up)")},
        {ui->pbContinuousDown, tr("Hold to jog Z− (Page Down)")},
    };
    for (const auto& control : holdControls) {
        control.first->setToolTip(control.second);
        control.first->setAccessibleName(control.second);
    }
    ui->twModule->tabBar()->setUsesScrollButtons(true);
    setupResponsiveShell();
    updateModuleTabLabels();
    setWindowTitle(tr("Delta X Software - Version %1")
                       .arg(QString::fromLatin1(DeltaXVersion::Application)));

    m_cellController = new CellController(this);
    m_deviceCommandBroker = m_cellController->broker();
    m_cellSupervisor = m_cellController->supervisor();
    m_recovery = std::make_shared<CellRecovery>(ProjectName);
    m_deviceCommandBroker->setOperationGuard([this](DeviceCommandBroker::Origin origin) {
        if (!m_recovery->required()) return QString();
        if (origin == DeviceCommandBroker::Origin::Manual && m_cellSupervisor->state() == CellSupervisor::State::Recovering && m_recovery->snapshot()["ownsCell"].toBool()) return QString();
        return tr("Choose Review recovery before operating this cell.");
    });

    SoftwareLog("Load project: " + ProjectName);

    // Initialize batch update timer
    m_batchUpdateTimer->setSingleShot(true);
    m_batchUpdateTimer->setInterval(50); // 50ms batching window
    connect(m_batchUpdateTimer, &QTimer::timeout, this, &RobotWindow::processBatchUpdates);

    InitVariables();
    InitOtherThreadObjects();
    InitEvents();

    LoadSettings();
    RestoreRobotMotionLimits();
    if (m_recovery->required()) m_cellSupervisor->ReportFault(tr("Interrupted operation. Choose Review recovery."));
    InitDefaultValue();

    if (m_imagePipelineController) {
        QString detectingKey = ui->cbSelectedDetecting->currentText();
        if (detectingKey.isEmpty())
            detectingKey = QStringLiteral("tracking0");
        const QString matrixKey = detectingKey + QStringLiteral(".ImageToRealWorldMatrix");
        if (VariableManager::instance().containsFullKeyScoped(ProjectName, matrixKey)) {
            m_imagePipelineController->inputMappingMatrix(
                VariableManager::instance().getVarScoped(ProjectName, matrixKey).value<QMatrix>());
        }
    }

    // Initialize interpolated multi-point mapping after all other objects are ready.
    if (m_pointToolController) {
        m_pointToolController->initializeUI(ui->tPointTool);
    }
    setupProgressiveDisclosure();
    auto* visionStack = new QStackedWidget(ui->tObjectDetecting);
    visionStack->setObjectName(QStringLiteral("visionWorkspaceStack"));
    ui->verticalLayout_25->removeWidget(ui->saObjectDetecting);
    m_multiCameraVision = new MultiCameraVisionWorkspace(ProjectName, visionStack);
    ui->twDevices->insertTab(1, m_multiCameraVision->deviceWidget(), tr("Cameras"));
    connect(m_multiCameraVision, &MultiCameraVisionWorkspace::guideRequested,
            this, &RobotWindow::objectDetectorGuideRequested);
    connect(m_multiCameraVision->scriptBridge(), &VisionScriptBridge::cycleEvent, this,
            [this](const QJsonObject& record) {
                if (!RunJournal::append(ProjectName, "vision.cycle", record))
                    qWarning("Could not write Object Detector cycle journal");
            });
    for (auto* script : GcodeScripts)
        ConnectDetectorScript(script);
    for (auto* tracking : TrackingManagerInstance->Trackings)
        ConnectDetectorEncoder(tracking);
    visionStack->addWidget(m_multiCameraVision);
    auto* cameraSetup = m_multiCameraVision->setupWidget();
    visionStack->addWidget(cameraSetup);
    InitCameraPositionRead();
    auto* sharedSource = new QWidget(visionStack);
    auto* sharedLayout = new QVBoxLayout(sharedSource);
    auto* backToCameraSetup = new QPushButton(tr("‹ Camera setup"), sharedSource);
    sharedLayout->addWidget(backToCameraSetup, 0, Qt::AlignLeft);
    sharedLayout->addWidget(ui->saObjectDetecting, 1);
    visionStack->addWidget(sharedSource);
    connect(backToCameraSetup, &QPushButton::clicked, visionStack,
            [visionStack, cameraSetup] { visionStack->setCurrentWidget(cameraSetup); });
    const auto showDetector = [this](int index) {
        if (ui->twModule->widget(index) == ui->tObjectDetecting)
            openCustomerSetup("cameras");
    };
    connect(ui->twModule, &QTabWidget::currentChanged, this, showDetector);
    connect(ui->twModule, &QTabWidget::tabBarClicked, this, showDetector);
    connect(m_multiCameraVision, &MultiCameraVisionWorkspace::setupRequested, this,
            [this, visionStack, cameraSetup] {
                ui->twModule->setCurrentWidget(ui->tObjectDetecting);
                visionStack->setCurrentWidget(cameraSetup);
                if (width() < 1380)
                    setDeviceDockVisible(false);
            });
    connect(m_multiCameraVision, &MultiCameraVisionWorkspace::devicesRequested, this,
            [this] { openCustomerSetup("camera-devices"); });
    connect(m_multiCameraVision, &MultiCameraVisionWorkspace::detectorRequested, this,
            [this] { openCustomerSetup("cameras"); });
    connect(m_multiCameraVision, &MultiCameraVisionWorkspace::legacySetupRequested, visionStack,
            [visionStack, sharedSource] { visionStack->setCurrentWidget(sharedSource); });
    ui->verticalLayout_25->addWidget(visionStack);
    // Bounded mailbox: the producer never queues full images to the workspace UI.
    connect(CameraInstance, &Camera::FrameCaptured, m_multiCameraVision,
            [workspace = m_multiCameraVision](const VisionFrame& frame) {
        QElapsedTimer clock;
        clock.start();
        workspace->inputFrame(frame.image, clock.msecsSinceReference());
    }, Qt::DirectConnection);
    initLayoutTab();
    RobotPanelLayout::setup(*ui);
    initStartupConnectionControl();
    updateHomeAvailability();
    connect(findChild<QPushButton*>(QStringLiteral("pbRobotStopCell")), &QPushButton::clicked,
            this, &RobotWindow::stopCustomerCell);
    connect(findChild<QPushButton*>(QStringLiteral("pbRobotMotionLimits")), &QPushButton::clicked,
            this, &RobotWindow::ShowRobotMotionLimits);
    connect(findChild<QPushButton*>(QStringLiteral("pbMouseRobotControl")), &QPushButton::clicked,
            this, [this]() {
        if (!m_selectedRobotConnected || !m_deviceCommandBroker ||
            m_deviceCommandBroker->cellState() != QStringLiteral("Ready")) {
            QMessageBox::information(this, tr("Mouse control"),
                                     tr("Connect the selected robot and put the cell in Ready first."));
            return;
        }
        MouseJogDialog dialog(m_deviceCommandBroker, selectedDeviceName(DeviceManager::ROBOT), this);
        dialog.exec();
    });
    const QList<QWidget*> primaryActions = {
        ui->pbExecuteGcodes, ui->pbSaveGcode, ui->pbRunExternalScript,
        ui->pbSaveTrackingManager, ui->pbConnectRobot,
        ui->pbConveyorConnect, ui->pbConnectEncoder, ui->pbSlidingConnect
    };
    for (QWidget* action : primaryActions)
        UiTheme::setControlRole(action, QStringLiteral("primary"));

    const QList<QWidget*> startActions = {
        ui->pbStartAcquisition, ui->pbStartScheduledEncoder,
        ui->pbStartCustomConveyor1, ui->pbStartCustomConveyor2,
        ui->pbStartCustomConveyor3
    };
    for (QWidget* action : startActions)
        UiTheme::setControlRole(action, QStringLiteral("success"));

    const QList<QWidget*> stopOrDestructiveActions = {
        ui->pbStopConveyor, ui->pbStopCustomConveyor1,
        ui->pbStopCustomConveyor2, ui->pbStopCustomConveyor3,
        ui->tbDeleteGcodeFile, ui->pbClearAllObjects,
        ui->pbClearDetectObjects, ui->pbClearCalibrationPoints
    };
    for (QWidget* action : stopOrDestructiveActions)
        UiTheme::setControlRole(action, QStringLiteral("danger"));

    UiTheme::setControlRole(ui->tbDisableRobot, QStringLiteral("warning"));
    UiTheme::setControlRole(ui->pbResetEncoder, QStringLiteral("warning"));
    UiTheme::polishWidgetTree(this);
    InitWebControl();
    InitSocketApi();
    QTimer::singleShot(0, this, &RobotWindow::updateResponsiveLayout);
}

void RobotWindow::InitVariables()
{
    //--------- Register ----------
    qRegisterMetaType< QList<QStringList>>("QList<QStringList>");
    qRegisterMetaType< QVector<ObjectInfo> >("QVector<ObjectInfo>");
    qRegisterMetaType< cv::Mat >("cv::Mat");
    qRegisterMetaType< cv::Size >("cv::Size");
    qRegisterMetaType< Object >("Object");
    qRegisterMetaType< QVector<Object>* >("QVector<Object>*");
    qRegisterMetaType< QVector<Object> >("QVector<Object>&");
    qRegisterMetaType< QVector<Object>* >("QVector<Object>");
    qRegisterMetaType< QVector<QSharedPointer<Object>> >("QVector<QSharedPointer<Object>>");
    qRegisterMetaType< QList<QPolygonF> >("QList<QPolygonF>");
    qRegisterMetaType< QVector<ObjectInfo> >("QVector<ObjectInfo>");
    qRegisterMetaType< QList<int> >("QList<int>");

    //---------- Connection -----------
    InitSocketConnection();

    //--------- Init Dialog -------------
    CloseDialog = new SmartDialog(this);
    CloseDialog->SetType(CloseDialog->CLOSE_DIALOG);

    // ---- Init UI ----

    VarViewModel.setHorizontalHeaderLabels(QStringList() << "Name" << "Value");
    ui->tvCurrentVariable->setModel(&VarViewModel);

    connect(ui->cbVariableDisplayOption, static_cast<void (QComboBox::*)(int)>(&QComboBox::currentIndexChanged), [=](int index){
        if (index == 1)
        {
            ui->tvCurrentVariable->setModel(&SoftwareManager::GetInstance()->SoftwarePointer->VariableTreeModel);
        }
        else
        {
            ui->tvCurrentVariable->setModel(&VarViewModel);
        }
    });

    ObjectModel = new ObjectInfoModel(this);
    ui->tvObjectTable->setModel(ObjectModel);

    // Initialize context menu for object table
    initObjectTableContextMenu();

    performanceTimer.start();


    //---- Init pointer --------
    initInputValueLabels();
    connect(ui->pbAddPositionVariable, &QPushButton::clicked,
            this, &RobotWindow::openPositionVariableDialog);

#ifdef Q_OS_WIN
    #ifdef JOY_STICK
        //------Joystick-----
        joystick = QJoysticks::getInstance();
        joystick->setVirtualJoystickRange(ui->leJoystickRange->text().toDouble());
        joystick->setVirtualJoystickAxisSensibility(ui->leJoystickSensibility->text().toDouble());
//        qDebug() << "joystick device: " << joystick->deviceNames();
        ui->cbJoystickDevice->addItems(joystick->deviceNames());
    #endif
#endif

    // ------- Log and Debug -----
    Debugs.push_back(ui->teDebug);
    QFont debugFont = ui->teDebug->document()->defaultFont();
    if (debugFont.pointSize() <= 0)
        debugFont.setPointSize(11);
    debugFont.setPointSize(14); // ensure debug console is readable
    ui->teDebug->document()->setDefaultFont(debugFont);
    ui->teDebug->setFont(debugFont);

    //-------- Jogging -------

    connect(ui->jogStepGroup, &QButtonGroup::buttonToggled, this,
            [this](QAbstractButton* button, bool checked) {
        if (checked && isRobotParametersValid())
            RobotParameters[RbID].Step = button->text().toFloat();
    });

    //-------- 2Drawing Module ------------

    DeltaDrawingExporter = new DrawingExporter(this);
    DeltaDrawingExporter->SetDrawingParameterPointer(ui->lbImageForDrawing, ui->lbImageWidth, ui->lbImageHeight, ui->leHeightScale, ui->leWidthScale, ui->leSpace, ui->leDrawingThreshold, ui->hsDrawingThreshold, ui->cbReverseDrawing, ui->cbDrawMethod, ui->cbConversionTool);
    DeltaDrawingExporter->SetDrawingAreaWidget(ui->lbDrawingArea);
    DeltaDrawingExporter->SetGcodeEditor(ui->pteGcodeArea);
    DeltaDrawingExporter->SetEffector(ui->cbDrawingEffector);
    DeltaDrawingExporter->SetGcodeExportParameterPointer(ui->leSafeZHeight, ui->leTravelSpeed, ui->leDrawingSpeed, ui->leDrawingAcceleration);
    DeltaDrawingExporter->SetDrawingPointInPlane(ui->leADrawingPoint, ui->leBDrawingPoint, ui->leCDrawingPoint);
    DeltaDrawingExporter->SetupPanel(ui->tDrawing);
    connect(DeltaDrawingExporter, &DrawingExporter::parametersChanged, this, [this] {
        VariableManager::instance().updateVarScoped(ProjectName, "Drawing.Parameters",
                                                    DeltaDrawingExporter->parameters());
    });

    // --------- UI Update -------

    InitUIController();

    //--------------Timer-------------

    UIEvent = new QTimer(this);
    connect(UIEvent, SIGNAL(timeout()), this, SLOT(ProcessUIEvent()));
    UIEvent->start(500);

    ShortcutKeyTimer = new QTimer(this);
    connect(ShortcutKeyTimer, SIGNAL(timeout()), this, SLOT(ProcessShortcutKey()));
    ShortcutKeyTimer->start(100);

    //------------ Loading Popup ------------
    lbLoadingPopup = new QLabel();
    mvLoadingPopup = new QMovie(":/icon/deltax-loading.gif");

    lbLoadingPopup->setMovie(mvLoadingPopup);
    lbLoadingPopup->setMinimumHeight(120);
    lbLoadingPopup->setMinimumWidth(200);
    lbLoadingPopup->setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
    lbLoadingPopup->setObjectName(QStringLiteral("loadingPopup"));
    CameraOpenTimeoutTimer.setSingleShot(true);
    connect(&CameraOpenTimeoutTimer, &QTimer::timeout, this, &RobotWindow::HandleCameraOpenTimeout);

    //---------- Object Detector Init -------------

//    TrackingObjectTable = new ObjectVariableTable(this);

    connect(ui->pbUpdateObjectToView, &QPushButton::clicked, this, &RobotWindow::UpdateObjectsToView);

//    ui->gbCameraCalibration->setChecked(false);
//    ui->gbCameraObject->setChecked(false);
//    ui->gbCameraVariable->setChecked(false);

    // Initialize Point Tool Controller
    m_pointToolController = new PointToolController(this);
}

void RobotWindow::InitOtherThreadObjects()
{
    //------ Device Managers ----------
    DeviceManagerInstance = new DeviceManager(ProjectName);
    DeviceManagerInstance->ProjectName = ProjectName;

    QThread* thread = new QThread(this);
    DeviceManagerInstance->moveToThread(thread);
    thread->setObjectName("Cell devices");
    m_workerThreads.add(thread, WorkerThreadGroup::Stage::Devices, DeviceManagerInstance,
        [worker = DeviceManagerInstance] { worker->shutdown(); });
    connect(thread, &QThread::finished, DeviceManagerInstance, &QObject::deleteLater);
    thread->start();

    connect(DeviceManagerInstance, SIGNAL(GotDeviceInfo(QString)), this, SLOT(GetDeviceInfo(QString)));
    connect(this, SIGNAL(ChangeDeviceState(QString,bool,QString)), DeviceManagerInstance, SLOT(SetDeviceState(QString,bool,QString)));
    connect(DeviceManagerInstance, SIGNAL(Log(QString,QString,int)), this, SLOT(UpdateTermite(QString,QString,int)));
    connect(DeviceManagerInstance, SIGNAL(DeviceResponded(QString,QString)), this, SLOT(GetDeviceResponse(QString,QString)));

    for (int i = 0; i < 3; i++)
    {
        RobotPara robotPara;
        RobotParameters.append(robotPara);
    }

    //------------ Devices --------

        //-------- Camera --------
    CameraInstance = new Camera();
    CameraInstance->ProjectName = ProjectName;
    CameraThread = new QThread(this);
    CameraInstance->moveToThread(CameraThread);
    CameraThread->setObjectName("Cell camera");
    m_workerThreads.add(CameraThread, WorkerThreadGroup::Stage::Camera, CameraInstance,
        [worker = CameraInstance] { worker->ReleaseCamera(); });
    connect(CameraThread, &QThread::finished, CameraInstance, &QObject::deleteLater);
    connect(CameraInstance, &Camera::StopCameraRequest, this, &RobotWindow::StopCapture);

    CameraThread->start();

    if(ui->cbSourceForImageProvider->findText("Phone Camera")<0)
        ui->cbSourceForImageProvider->addItem("Phone Camera");
    connect(CameraInstance->phoneServer,&PhoneCameraServer::pairedChanged,this,[this](bool paired){
        if(!paired && isCameraLoaded && ui->cbSourceForImageProvider->currentText()=="Phone Camera")
            StopCapture();
    });
    connect(CameraInstance->phoneServer,&PhoneCameraServer::frameReady,this,[this](const QImage& image,quint64,int){
        if(!isCameraLoaded || ui->cbSourceForImageProvider->currentText()!="Phone Camera") return;
        QHash<QString,QVariant> dimensions;
        dimensions.insert(QStringLiteral("Camera.Width"),image.width());
        dimensions.insert(QStringLiteral("Camera.Height"),image.height());
        VariableManager::instance().updateBatchScoped(ProjectName,dimensions,VariableManager::Persistence::Runtime);
    });

    if (ui->cbSourceForImageProvider->findText("Orange Pi Camera") < 0)
        ui->cbSourceForImageProvider->addItem("Orange Pi Camera");
    connect(CameraInstance, &Camera::RemotePreviewReady, this, [this](const QImage& image, int requestId) {
        if (!isCameraLoaded || requestId != cameraOpenRequestId
            || ui->cbSourceForImageProvider->currentText() != "Orange Pi Camera") return;
        ui->gvImageViewer->DrawObjects({});
        ui->gvImageViewer->SetPreviewImage(QPixmap::fromImage(image));
        QHash<QString, QVariant> state;
        state.insert(QStringLiteral("Camera.Width"), image.width());
        state.insert(QStringLiteral("Camera.Height"), image.height());
        state.insert(QStringLiteral("Camera.State"), QStringLiteral("PREVIEW_ONLY"));
        state.insert(QStringLiteral("Camera.UpdatedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        VariableManager::instance().updateBatchScoped(ProjectName, state, VariableManager::Persistence::Runtime);
        statusBar()->showMessage(QStringLiteral("Orange Pi: cached original %1 x %2 - view only; exposure time unknown")
                                    .arg(image.width()).arg(image.height()));
    });
    connect(CameraInstance, &Camera::RemoteCameraFailed, this, [this](const QString& reason, int requestId) {
        if (requestId != cameraOpenRequestId
            || ui->cbSourceForImageProvider->currentText() != "Orange Pi Camera") return;
        StopCapture();
        CloseLoadingPopup();
        SoftwareLog(reason);
        statusBar()->showMessage(reason + QStringLiteral(". Click Load Camera to reconnect."));
    });

    InitControlPlane();

    connect(CameraInstance, &Camera::connectedResult, this, &RobotWindow::UpdateCameraConnectedState);
    connect(CameraInstance, &Camera::connectedResult, this, [this](bool, int) {
        updateCameraInfoDisplay();
    });

    connect(&CameraTimer, SIGNAL(timeout()), CameraInstance, SLOT(GeneralCapture()));
//    SelectImageProviderOption(0);

//    connect(ui->cbTrackingThreadForCamera, SIGNAL(currentIndexChanged(int)), CameraInstance, SLOT(setTracking(int)));

    //------- New image processing thread --------
    InitObjectDetectingModule();

        //-------- Robot ---------
    connect(ui->pbConnectRobot, SIGNAL(clicked(bool)), this, SLOT(ConnectRobot()));
    connect(ui->cbSelectedRobot, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeSelectedRobot(int)));
    connect(ui->tbDisableRobot, SIGNAL(clicked(bool)), this, SLOT(SetRobotState(bool)));
    connect(ui->tbRequestPosition, SIGNAL(clicked(bool)), this, SLOT(RequestPosition()));
    connect(ui->cbRobotDOF, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeRobotDOF(int)));
    connect(ui->cbRobotModel, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeRobotModel(int)));

        //-------- Conveyor --------
    connect(ui->cbSelectedConveyor, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeSelectedConveyor(int)));
    connect(ui->pbConveyorConnect, SIGNAL(clicked(bool)), this, SLOT(ConnectConveyor()));
    connect(ui->cbConveyorMode, SIGNAL(currentIndexChanged(int)), this, SLOT(SetConveyorMode(int)));
    connect(ui->pbSetConveyorMode, &QPushButton::clicked, [=](bool checked)
    {
        SetConveyorMode(ui->cbConveyorMode->currentIndex());
    });

    connect(ui->leConveyorXPosition, SIGNAL(returnPressed()), this, SLOT(SetConveyorPosition()));
    connect(ui->pbMoveConveyorByDistance, SIGNAL(clicked(bool)), this, SLOT(SetConveyorPosition()));
    connect(ui->leConveyorXAbsolutePosition, SIGNAL(returnPressed()), this, SLOT(SetConveyorAbsolutePosition()));
    connect(ui->pbMoveConveyorPosition, SIGNAL(clicked(bool)), this, SLOT(SetConveyorAbsolutePosition()));
    connect(ui->leConveyorXSpeed, &QLineEdit::returnPressed, ui->pbSetConveyorSpeed, &QPushButton::click);
    connect(ui->pbSetConveyorSpeed, SIGNAL(clicked(bool)), this, SLOT(SetConveyorSpeed()));
    connect(ui->pbStopConveyor, SIGNAL(clicked(bool)), this, SLOT(StopConveyor()));
    connect(ui->cbConveyorType, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeConveyorType(int)));
    ChangeConveyorType(0);
    connect(ui->pbForwardConveyor, SIGNAL(pressed()), this, SLOT(ForwardConveyor()));
    connect(ui->pbForwardConveyor, SIGNAL(released()), this, SLOT(StopConveyor()));
    connect(ui->pbBackwardConveyor, SIGNAL(pressed()), this, SLOT(BackwardConveyor()));
    connect(ui->pbBackwardConveyor, SIGNAL(released()), this, SLOT(StopConveyor()));

    connect(ui->leSubConveyor1Speed, SIGNAL(returnPressed()), this, SLOT(SetConveyorSpeed()));
    connect(ui->leSubConveyor2Speed, SIGNAL(returnPressed()), this, SLOT(SetConveyorSpeed()));
    connect(ui->leSubConveyor3Speed, SIGNAL(returnPressed()), this, SLOT(SetConveyorSpeed()));

    connect(ui->leSubConveyor1Position, SIGNAL(returnPressed()), this, SLOT(SetConveyorPosition()));
    connect(ui->leSubConveyor2Position, SIGNAL(returnPressed()), this, SLOT(SetConveyorPosition()));
    connect(ui->leSubConveyor3Position, SIGNAL(returnPressed()), this, SLOT(SetConveyorPosition()));

    connect(ui->cbSubConveyor1Mode, SIGNAL(currentIndexChanged(int)), this, SLOT(SetConveyorMovingMode(int)));
    connect(ui->cbSubConveyor2Mode, SIGNAL(currentIndexChanged(int)), this, SLOT(SetConveyorMovingMode(int)));
    connect(ui->cbSubConveyor3Mode, SIGNAL(currentIndexChanged(int)), this, SLOT(SetConveyorMovingMode(int)));

    connect(ui->pbStartCustomConveyor1, SIGNAL(clicked(bool)), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStartCustomConveyor1Command, SIGNAL(returnPressed()), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStartCustomConveyor2, SIGNAL(clicked(bool)), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStartCustomConveyor2Command, SIGNAL(returnPressed()), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStartCustomConveyor3, SIGNAL(clicked(bool)), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStartCustomConveyor3Command, SIGNAL(returnPressed()), this, SLOT(TriggedCustomConveyor()));

    connect(ui->pbStopCustomConveyor1, SIGNAL(clicked(bool)), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStopCustomConveyor1Command, SIGNAL(returnPressed()), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStopCustomConveyor2, SIGNAL(clicked(bool)), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStopCustomConveyor2Command, SIGNAL(returnPressed()), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStopCustomConveyor3, SIGNAL(clicked(bool)), this, SLOT(TriggedCustomConveyor()));
    connect(ui->pbStopCustomConveyor3Command, SIGNAL(returnPressed()), this, SLOT(TriggedCustomConveyor()));



        //-------- Encoder --------
    connect(ui->pbConnectEncoder, SIGNAL(clicked(bool)), this, SLOT(ConnectEncoder()));
    connect(ui->cbSelectedEncoder, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int id) {
        QMetaObject::invokeMethod(DeviceManagerInstance, "SetSelectedDevice",
                                  Qt::QueuedConnection,
                                  Q_ARG(int, DeviceManager::ENCODER), Q_ARG(int, id));
    });

    connect(ui->pbReadEncoder, SIGNAL(clicked(bool)), this, SLOT(ReadEncoder()));
    connect(ui->pbSetEncoderInterval, SIGNAL(clicked(bool)), this, SLOT(SetEncoderAutoRead()));
    connect(ui->pbResetEncoder, SIGNAL(clicked(bool)), this, SLOT(ResetEncoderPosition()));
    connect(ui->pbSetEncoderVelocity, SIGNAL(clicked(bool)), this, SLOT(SetEncoderVelocity()));
    if (QPushButton* calibrateEncoderButton = findChild<QPushButton*>(QStringLiteral("pbCalibrateEncoder"))) {
        connect(calibrateEncoderButton, &QPushButton::clicked, this, &RobotWindow::CalibrateEncoder);
    }

    connect(ui->cbEncoderType, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeEncoderType(int)));
    connect(ui->cbLinkToConveyorX, SIGNAL(stateChanged(int)), this, SLOT(ChangeConveyorLinkToEncoder(int)));

    connect(ui->pbStartScheduledEncoder, SIGNAL(clicked(bool)), this, SLOT(StartScheduledEncoder()));

    //-------- Slider --------

    connect(ui->pbSlidingConnect, SIGNAL(clicked(bool)), this, SLOT(ConnectSliding()));
    connect(ui->cbSelectedSlider, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int id) {
        QMetaObject::invokeMethod(DeviceManagerInstance, "SetSelectedDevice",
                                  Qt::QueuedConnection,
                                  Q_ARG(int, DeviceManager::SLIDER), Q_ARG(int, id));
    });
    connect(ui->pbSlidingHome, SIGNAL(clicked(bool)), this, SLOT(GoHomeSliding()));
    connect(ui->pbSlidingDisable, SIGNAL(clicked(bool)), this, SLOT(DisableSliding()));
    connect(ui->leSlidingSpeed, SIGNAL(returnPressed()), this, SLOT(SetSlidingSpeed()));
    connect(ui->leSlidingPosition, SIGNAL(returnPressed()), this, SLOT(SetSlidingPosition()));

        //-------- MCU --------
    connect(ui->pbExternalControllerConnect, SIGNAL(clicked(bool)), this, SLOT(ConnectExternalMCU()));
    connect(ui->cbSelectedDevice, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int id) {
        QMetaObject::invokeMethod(DeviceManagerInstance, "SetSelectedDevice",
                                  Qt::QueuedConnection,
                                  Q_ARG(int, DeviceManager::DEVICE), Q_ARG(int, id));
    });
    connect(ui->leTransmitToMCU, SIGNAL(returnPressed()), this, SLOT(TransmitTextToExternalMCU()));

    //----- Tracking -----
    InitTrackingThread();
    connect(ui->cbSelectedTracking, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeSelectedTracking(int)));
    connect(ui->cbTrackingEncoderSource, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeSelectedTrackingEncoder(int)));

    // Setup visualizations AFTER TrackingManager is initialized
    setupConveyorVisualization();

    //----- Gcode Programing----------

    InitGcodeEditorModule();

    //----- Plugin ------
    LoadPlugin();
}

void RobotWindow::InitControlPlane()
{
    if (!m_deviceCommandBroker || !m_cellSupervisor || !DeviceManagerInstance)
        return;

    connect(m_deviceCommandBroker, &DeviceCommandBroker::DispatchCommand,
            this, [this](const QString& deviceId, const QString& command) {
        if (!DeviceManagerInstance->simulation() && !qApp->property("deltaTraining").toBool() && PluginExtensionRegistry::instance().hasDevice(deviceId))
            return;
        QMetaObject::invokeMethod(
            DeviceManagerInstance, "SendGcode", Qt::QueuedConnection,
            Q_ARG(QString, deviceId), Q_ARG(QString, command));
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::CommandDispatched,
            this, [this](quint64 requestId, const QString&, const QString& deviceId,
                         const QString& command, DeviceCommandBroker::Origin) {
        PluginExtensionRegistry& registry = PluginExtensionRegistry::instance();
        if(DeviceManagerInstance->simulation() || qApp->property("deltaTraining").toBool())return;
        if (!registry.hasDevice(deviceId))
            return;
        QString error;
        if (!registry.dispatchDeviceCommand(deviceId, command, requestId, &error)) {
            m_deviceCommandBroker->HandleDeviceResponse(
                deviceId, QStringLiteral("error: plugin device rejected command: %1")
                              .arg(error));
        }
    });
    connect(DeviceManagerInstance, &DeviceManager::DeviceResponded,
            m_deviceCommandBroker, &DeviceCommandBroker::HandleDeviceResponse,
            Qt::QueuedConnection);
    connect(DeviceManagerInstance, &DeviceManager::DeviceNotAvailable,
            m_deviceCommandBroker, &DeviceCommandBroker::HandleDeviceUnavailable,
            Qt::QueuedConnection);
    connect(DeviceManagerInstance, &DeviceManager::DeviceNotAvailable, this,
            [this](const QString& device, const QString& reason) {
        finishStartupConnection(device, reason);
        if (m_robotConnectionTimers.contains(device)) finishRobotConnection(device, reason);
    }, Qt::QueuedConnection);

    auto updateBeltSpeedButton = [this] {
        const int mode = ui->cbConveyorMode->currentIndex();
        const auto device = selectedDeviceName(DeviceManager::CONVEYOR);
        const bool pending = m_deviceCommandBroker->pendingCommandCount(device) > 0;
        ui->pbSetConveyorSpeed->setEnabled(!pending && (mode == 1 || mode == 2));
        ui->pbSetConveyorSpeed->setText(pending ? tr("Wait…") : tr("Set speed"));
        ui->pbSetConveyorSpeed->setToolTip(pending ? tr("Waiting for the conveyor to reply")
            : mode == 1 || mode == 2 ? tr("Apply the entered belt speed")
                                     : tr("Choose Velocity Control or Position Control first"));
    };
    connect(m_deviceCommandBroker, &DeviceCommandBroker::QueueDepthChanged, this,
            [this, updateBeltSpeedButton](const QString& device, int) {
                if (device == selectedDeviceName(DeviceManager::CONVEYOR)) updateBeltSpeedButton();
            });
    connect(ui->cbSelectedConveyor, &QComboBox::currentIndexChanged, this, updateBeltSpeedButton);
    connect(ui->cbConveyorMode, &QComboBox::currentIndexChanged, this, updateBeltSpeedButton);
    updateBeltSpeedButton();
    const auto panelMessage = [this](const QString& device, const QString& message) {
        if (auto* shell = qobject_cast<QMainWindow*>(window()))
            shell->statusBar()->showMessage(tr("%1 · %2").arg(device, message), 10000);
    };
    connect(m_deviceCommandBroker, &DeviceCommandBroker::ResponseForOwner, this,
            [panelMessage](const QString& owner, const QString& device, const QString& reply, quint64) {
        if (owner != "manual/home" && owner != "manual/position") return;
        const auto axes = reply.trimmed().split(',');
        bool valid = axes.size() >= 3 && axes.size() <= 6;
        for (const auto& axis : axes) {
            bool ok = false;
            const double value = axis.toDouble(&ok);
            valid = valid && ok && std::isfinite(value);
        }
        if (valid)
            panelMessage(device, owner == "manual/home" ? tr("Home complete") : tr("Position updated"));
        else
            panelMessage(device, tr("Unexpected controller reply: %1").arg(reply.left(160)));
    });
    connect(this, &RobotWindow::Send, this,
            [this, panelMessage](int deviceType, const QString& command) {
        if (!m_deviceCommandBroker)
            return;
        const QString device = selectedDeviceName(deviceType);
        QString owner = QStringLiteral("manual/ui");
        if (deviceType == DeviceManager::ROBOT && command == "G28") {
            owner = QStringLiteral("manual/home");
            panelMessage(device, tr("Homing…"));
        } else if (deviceType == DeviceManager::ROBOT && command == "Position") {
            owner = QStringLiteral("manual/position");
            panelMessage(device, tr("Reading position…"));
        }
        m_deviceCommandBroker->Submit(owner, device, command,
                                      DeviceCommandBroker::Origin::Manual, true,
                                      manualCommandTimeoutMs(device, command));
    });

    connect(m_cellSupervisor, &CellSupervisor::StateChanged, this,
            [this](CellSupervisor::State state, const QString& stateName,
                   const QString& reason) {
        RunJournal::append(ProjectName, "cell.state", {{"state", stateName}, {"reason", reason.left(2000)}});
        updateCellStateUi(state, stateName, reason);
        updateHomeAvailability();

        QHash<QString, QVariant> values;
        values.insert(QStringLiteral("Cell.State"), stateName);
        values.insert(QStringLiteral("Cell.FaultReason"),
                      state == CellSupervisor::State::Faulted ? reason : QString());
        values.insert(QStringLiteral("Cell.UpdatedAt"),
                      QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        VariableManager::instance().updateBatchScoped(
            ProjectName, values, VariableManager::Persistence::Runtime);
    });
    connect(m_cellSupervisor, &CellSupervisor::ActiveOwnersChanged, this,
            [this](const QStringList& owners) {
        QHash<QString, QVariant> values;
        values.insert(QStringLiteral("Cell.ActiveWorkers"), owners);
        values.insert(QStringLiteral("Cell.ActiveWorkerCount"), owners.size());
        VariableManager::instance().updateBatchScoped(
            ProjectName, values, VariableManager::Persistence::Runtime);
        refreshCellRestartAction();
    });
    connect(m_cellSupervisor, &CellSupervisor::ControlledStopRequested,
            this, &RobotWindow::performControlledCellStop);

    connect(m_deviceCommandBroker, &DeviceCommandBroker::CommandRejected, this,
            [this, panelMessage](const QString& owner, const QString& device,
                   const QString& command, const QString& reason) {
        if (owner.startsWith("manual/")) panelMessage(device, reason);
        const QString message = tr("Command rejected [%1 → %2]: %3 (%4)")
                                    .arg(owner, device, command, reason);
        RunJournal::append(ProjectName, "command.rejected", {{"owner", owner}, {"device", device}, {"reason", reason.left(2000)}});
        SoftwareLog(message);
        QHash<QString, QVariant> values;
        values.insert(QStringLiteral("Cell.LastRejectedCommand"), command);
        values.insert(QStringLiteral("Cell.LastRejectedDevice"), device);
        values.insert(QStringLiteral("Cell.LastRejectedOwner"), owner);
        values.insert(QStringLiteral("Cell.LastRejectedReason"), reason);
        VariableManager::instance().updateBatchScoped(
            ProjectName, values, VariableManager::Persistence::Runtime);
        if (owner.startsWith(QStringLiteral("plugin/"))) {
            PluginExtensionRegistry::instance().publishEvent(
                QStringLiteral("host"), QStringLiteral("devices.rejected"),
                {{QStringLiteral("owner"), owner},
                 {QStringLiteral("deviceId"), device},
                 {QStringLiteral("command"), command},
                 {QStringLiteral("reason"), reason}});
        }
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::ResponseForOwner, this,
            [](const QString& owner, const QString& device,
               const QString& response, quint64 requestId) {
        if (!owner.startsWith(QStringLiteral("plugin/")))
            return;
        PluginExtensionRegistry::instance().publishEvent(
            QStringLiteral("host"), QStringLiteral("devices.response"),
            {{QStringLiteral("owner"), owner},
             {QStringLiteral("deviceId"), device},
             {QStringLiteral("response"), response},
             {QStringLiteral("requestId"), QVariant::fromValue(requestId)}});
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::CommandTimedOut, this,
            [this, panelMessage](quint64, const QString& owner, const QString& device,
                   const QString& command) {
        if (owner == "manual/home" || owner == "manual/position")
            panelMessage(device, tr("Controller response timed out"));
        const QString fault = tr("Command broker timeout [%1 → %2]: %3")
                                  .arg(owner, device, command);
        SoftwareLog(fault);
        if (owner.startsWith(QStringLiteral("plugin/"))) {
            PluginExtensionRegistry::instance().publishEvent(
                QStringLiteral("host"), QStringLiteral("devices.timeout"),
                {{QStringLiteral("owner"), owner},
                 {QStringLiteral("deviceId"), device},
                 {QStringLiteral("command"), command}});
        }

    });

    for (int index = 0; index < 3; ++index) {
        m_deviceCommandBroker->RegisterDevice(QString("robot%1").arg(index));
        m_deviceCommandBroker->RegisterDevice(QString("conveyor%1").arg(index));
        m_deviceCommandBroker->RegisterDevice(QString("slider%1").arg(index));
        m_deviceCommandBroker->RegisterDevice(QString("encoder%1").arg(index));
        m_deviceCommandBroker->RegisterDevice(QString("device%1").arg(index));
    }

    m_deviceCommandBroker->SetCellState(m_cellSupervisor->stateName());
    updateCellStateUi(m_cellSupervisor->state(), m_cellSupervisor->stateName(), QString());
    updateHomeAvailability();
    QHash<QString, QVariant> initialState;
    initialState.insert(QStringLiteral("Cell.State"), m_cellSupervisor->stateName());
    initialState.insert(QStringLiteral("Cell.ActiveWorkerCount"), 0);
    initialState.insert(QStringLiteral("Cell.FaultReason"), QString());
    VariableManager::instance().updateBatchScoped(
        ProjectName, initialState, VariableManager::Persistence::Runtime);
}

QString RobotWindow::selectedDeviceName(int deviceType) const
{
    QString prefix;
    QComboBox* combo = nullptr;
    switch (deviceType) {
    case DeviceManager::ROBOT:
        prefix = QStringLiteral("robot");
        combo = ui->cbSelectedRobot;
        break;
    case DeviceManager::CONVEYOR:
        prefix = QStringLiteral("conveyor");
        combo = ui->cbSelectedConveyor;
        break;
    case DeviceManager::ENCODER:
        prefix = QStringLiteral("encoder");
        combo = ui->cbSelectedEncoder;
        break;
    case DeviceManager::SLIDER:
        prefix = QStringLiteral("slider");
        combo = ui->cbSelectedSlider;
        break;
    case DeviceManager::DEVICE:
        prefix = QStringLiteral("device");
        combo = ui->cbSelectedDevice;
        break;
    default:
        return QString();
    }

    const QString selected = combo ? combo->currentText().trimmed().toLower() : QString();
    const QRegularExpression exact(QStringLiteral("^%1\\d+$")
                                       .arg(QRegularExpression::escape(prefix)),
                                   QRegularExpression::CaseInsensitiveOption);
    if (exact.match(selected).hasMatch())
        return selected;
    const int index = combo ? qMax(0, combo->currentIndex()) : 0;
    return prefix + QString::number(index);
}

void RobotWindow::updateHomeAvailability()
{
    if (!ui || !ui->pbHome)
        return;

    const bool cellReady = m_cellSupervisor &&
        (m_cellSupervisor->state() == CellSupervisor::State::Ready || m_cellSupervisor->state() == CellSupervisor::State::Recovering);
    const bool robotAvailable = m_selectedRobotConnected || (DeviceManagerInstance &&
        DeviceManagerInstance->simulation() && !DeviceManagerInstance->simulation()->customScene() && ui->cbSelectedRobot->currentIndex() == 0);
    ui->pbHome->setEnabled(robotAvailable && cellReady);
    ui->tbRequestPosition->setEnabled(robotAvailable && cellReady);
    ui->tbRequestPosition->setToolTip(!robotAvailable ? tr("Connect the robot to read its position")
        : !cellReady ? tr("Position read unavailable in the current cell state")
                     : tr("Read the current position from the robot controller"));

    if (!robotAvailable) {
        ui->pbHome->setToolTip(tr("Connect the selected robot before homing"));
    } else if (!cellReady) {
        ui->pbHome->setToolTip(tr("Homing is unavailable while the cell is %1")
                                   .arg(m_cellSupervisor->stateName()));
    } else {
        ui->pbHome->setToolTip(tr("Home the selected robot (G28). Clear the workspace first."));
    }
}

bool RobotWindow::submitManualDeviceCommand(const QString& commandLine,
                                            const QString& owner)
{
    if (!m_deviceCommandBroker)
        return false;

    const QString line = commandLine.trimmed();
    const int separator = line.indexOf(QRegularExpression(QStringLiteral("\\s")));
    if (separator <= 0) {
        SoftwareLog(tr("Manual command rejected: use '<device><index> <G-code>', "
                       "for example 'conveyor0 M310 100'."));
        return false;
    }

    const QString device = line.left(separator).trimmed().toLower();
    static const QRegularExpression devicePattern(
        QStringLiteral("^(robot|device|conveyor|slider|encoder)\\d+$"),
        QRegularExpression::CaseInsensitiveOption);
    const QString command = line.mid(separator).trimmed();
    if (!devicePattern.match(device).hasMatch() || command.isEmpty()) {
        SoftwareLog(tr("Manual command rejected: invalid device-qualified command '%1'.")
                        .arg(commandLine));
        return false;
    }

    m_deviceCommandBroker->RegisterDevice(device);
    return m_deviceCommandBroker->Submit(owner, device, command,
                                         DeviceCommandBroker::Origin::Manual,
                                         true,
                                         manualCommandTimeoutMs(device, command)) != 0;
}

void RobotWindow::updateCellStateUi(CellSupervisor::State state,
                                    const QString& stateName,
                                    const QString& reason)
{
    if (cellStateLabel) {
        QString statusRole;
        if (state == CellSupervisor::State::Ready)
            statusRole = QStringLiteral("success");
        else if (state == CellSupervisor::State::AutoRunning)
            statusRole = QStringLiteral("info");
        else if (state == CellSupervisor::State::Paused ||
                 state == CellSupervisor::State::Recovering)
            statusRole = QStringLiteral("warning");
        else if (state == CellSupervisor::State::Faulted)
            statusRole = QStringLiteral("danger");
        UiTheme::setStatusRole(cellStateLabel, statusRole);
        cellStateLabel->setText(reason.isEmpty()
            ? tr("CELL: %1").arg(stateName.toUpper())
            : tr("CELL: %1 — %2").arg(stateName.toUpper(), reason));
        cellStateLabel->setToolTip(reason);
    }
    refreshCellRestartAction();
}

void RobotWindow::refreshCellRestartAction()
{
    if (!cellResetButton || !m_cellSupervisor || m_shutdownStarted)
        return;
    const auto state = m_cellSupervisor->state();
    const bool stopped = state == CellSupervisor::State::Paused || state == CellSupervisor::State::Faulted;
    const bool recovery = m_recovery && m_recovery->required();
    cellResetButton->setVisible(recovery || stopped);
    if (!recovery && !stopped)
        return;
    const bool settling = cellStopSettling() || (recovery && m_deviceCommandBroker->pendingCommandCount() > 0);
    cellResetButton->setEnabled(!settling);
    cellResetButton->setText(recovery ? tr("Review recovery…") :
        state == CellSupervisor::State::Paused ? tr("Clear stop…") : tr("Clear fault…"));
    cellResetButton->setToolTip(settling ? tr("Wait for the programs and commands to finish stopping.") :
        recovery ? tr("Check interrupted objects and tools before a new run.") :
        tr("Check the cell and clear the stop so you can run again."));
}

void RobotWindow::InitUIController()
{
    connect(&UpdateUITimer, &QTimer::timeout, this, &RobotWindow::UpdateRobotPositionToUI);
    UpdateUITimer.start(100);

    connect(ui->pbHome, &QPushButton::clicked, this, [=](){emit Send(DeviceManager::ROBOT, "G28");});

    connect(ui->tbCopyRobotPosition, &QPushButton::clicked, [=]()
    {
        // Copy gi� tr? v�o clipboard
        QString text = QString("%1, %2, %3, %4, %5, %6").arg(ui->leX->text()).arg(ui->leY->text()).arg(ui->leZ->text()).arg(ui->leW->text()).arg(ui->leU->text()).arg(ui->leV->text());
        QClipboard *clipboard = QApplication::clipboard();
        clipboard->setText(text);

    });

    connect(ui->leX, &QLineEdit::returnPressed, this, [=](){RobotParameters[RbID].X = ui->leX->text().toFloat();
//        UpdateVariable("X", QString::number(RobotParameters[RbID].X));
        emit Send(DeviceManager::ROBOT, QString("G01 X") + ui->leX->text());});
    connect(ui->leY, &QLineEdit::returnPressed, this, [=](){RobotParameters[RbID].Y = ui->leY->text().toFloat();
//        UpdateVariable("Y", QString::number(RobotParameters[RbID].Y));
        emit Send(DeviceManager::ROBOT, QString("G01 Y") + ui->leY->text());});
    connect(ui->leZ, &QLineEdit::returnPressed, this, [=](){RobotParameters[RbID].Z = ui->leZ->text().toFloat();
//        UpdateVariable("Z", QString::number(RobotParameters[RbID].Z));
        emit Send(DeviceManager::ROBOT, QString("G01 Z") + ui->leZ->text());});
    connect(ui->leW, &QLineEdit::returnPressed, this, [=](){RobotParameters[RbID].W = ui->leW->text().toFloat();
//        UpdateVariable("W", QString::number(RobotParameters[RbID].W));
        emit Send(DeviceManager::ROBOT, QString("G01 W") + ui->leW->text());});
    connect(ui->leU, &QLineEdit::returnPressed, this, [=](){RobotParameters[RbID].U = ui->leU->text().toFloat();
//        UpdateVariable("U", QString::number(RobotParameters[RbID].U));
        emit Send(DeviceManager::ROBOT, QString("G01 U") + ui->leU->text());});
    connect(ui->leV, &QLineEdit::returnPressed, this, [=](){RobotParameters[RbID].V = ui->leV->text().toFloat();
//        UpdateVariable("V", QString::number(RobotParameters[RbID].V));
        emit Send(DeviceManager::ROBOT, QString("G01 V") + ui->leV->text());});

    connect(ui->pbSubPitch, &QPushButton::clicked, [=](){MoveRobot("V", 0 - RobotParameters[RbID].Step);});
    connect(ui->pbPlusPitch, &QPushButton::clicked, [=](){MoveRobot("V", RobotParameters[RbID].Step);});
    connect(ui->pbSubYaw, &QPushButton::clicked, [=](){MoveRobot("U", 0 - RobotParameters[RbID].Step);});
    connect(ui->pbPlusYaw, &QPushButton::clicked, [=](){MoveRobot("U", RobotParameters[RbID].Step);});
    connect(ui->pbSubRoll, &QPushButton::clicked, [=](){MoveRobot("W", 0 - RobotParameters[RbID].Step);});
    connect(ui->pbPlusRoll, &QPushButton::clicked, [=](){MoveRobot("W", RobotParameters[RbID].Step);});
    connect(ui->pbUp, &QPushButton::clicked, [=](){MoveRobot("Z", RobotParameters[RbID].Step);});
    connect(ui->pbDown, &QPushButton::clicked, [=](){MoveRobot("Z", 0 - RobotParameters[RbID].Step);});
    connect(ui->pbForward, &QPushButton::clicked, [=](){MoveRobot("Y", RobotParameters[RbID].Step);});
    connect(ui->pbBackward, &QPushButton::clicked, [=](){MoveRobot("Y", 0 - RobotParameters[RbID].Step);});
    connect(ui->pbLeft, &QPushButton::clicked, [=](){MoveRobot("X", 0 - RobotParameters[RbID].Step);});
    connect(ui->pbRight, &QPushButton::clicked, [=](){MoveRobot("X", RobotParameters[RbID].Step);});
    connect(ui->leVelocity, &QLineEdit::returnPressed, this, &RobotWindow::UpdateVelocity);
    connect(ui->leAccel, &QLineEdit::returnPressed, this, &RobotWindow::UpdateAccel);
    connect(ui->leStartSpeed, &QLineEdit::returnPressed, this, &RobotWindow::UpdateStartSpeed);
    connect(ui->leEndSpeed, &QLineEdit::returnPressed, this, &RobotWindow::UpdateEndSpeed);
    connect(ui->leJerk, &QLineEdit::returnPressed, this, &RobotWindow::UpdateJerk);

    connect(ui->pbContinuousLeft, &QPushButton::pressed, [=](){Jogging("left", true);});
    connect(ui->pbContinuousLeft, &QPushButton::released, [=](){Jogging("left", false);});
    connect(ui->pbContinuousRight, &QPushButton::pressed, [=](){Jogging("right", true);});
    connect(ui->pbContinuousRight, &QPushButton::released, [=](){Jogging("right", false);});
    connect(ui->pbContinuousForward, &QPushButton::pressed, [=](){Jogging("forward", true);});
    connect(ui->pbContinuousForward, &QPushButton::released, [=](){Jogging("forward", false);});
    connect(ui->pbContinuousBackward, &QPushButton::pressed, [=](){Jogging("backward", true);});
    connect(ui->pbContinuousBackward, &QPushButton::released, [=](){Jogging("backward", false);});
    connect(ui->pbContinuousUp, &QPushButton::pressed, [=](){Jogging("up", true);});
    connect(ui->pbContinuousUp, &QPushButton::released, [=](){Jogging("up", false);});
    connect(ui->pbContinuousDown, &QPushButton::pressed, [=](){Jogging("down", true);});
    connect(ui->pbContinuousDown, &QPushButton::released, [=](){Jogging("down", false);});
}

void RobotWindow::InitEvents()
{
    // -------- Debug Log --------
//    connect(ui->tbExpandLogBox, &QToolButton::toggled, this, &RobotWindow::ExpandLogBox);


    // ----------GScript----------
    connect(ui->pbSaveGcode, SIGNAL(clicked(bool)), this, SLOT(SaveProgram()));


    connect(ui->pbExecuteGcodes, SIGNAL(clicked(bool)), this, SLOT(ExecuteProgram()));
    connect(ui->pbBlockly, &QToolButton::clicked, this, &RobotWindow::OpenBlocklyEditor);
    ui->pbBlockly->setVisible(false);
    connect(ui->pteGcodeArea, SIGNAL(lineClicked(int, QString)), this, SLOT(ExecuteCurrentLine(int, QString)));
    connect(ui->pteGcodeArea, SIGNAL(textChanged()), this, SLOT(OnEditorTextChanged()));
    // ------------ Jogging -----------

    //---------- End effector -----------
	connect(ui->hsGripperAngle, SIGNAL(valueChanged(int)), this, SLOT(AdjustGripperAngle(int)));
	connect(ui->pbGrip, SIGNAL(clicked(bool)), this, SLOT(Grip()));
	connect(ui->pbPump, SIGNAL(clicked(bool)), this, SLOT(SetPump(bool)));
    connect(ui->pbPumpX3, SIGNAL(clicked(bool)), this, SLOT(SetPump(bool)));
	connect(ui->pbLaser, SIGNAL(clicked(bool)), this, SLOT(SetLaser(bool)));

    //----- Delta X 3 IO -----
    connect(ui->cbX3D0, SIGNAL(clicked(bool)), this, SLOT(SetOutputX3(bool)));
    connect(ui->cbX3D1, SIGNAL(clicked(bool)), this, SLOT(SetOutputX3(bool)));
    connect(ui->cbX3D2, SIGNAL(clicked(bool)), this, SLOT(SetOutputX3(bool)));
    connect(ui->cbX3D3, SIGNAL(clicked(bool)), this, SLOT(SetOutputX3(bool)));

    connect(ui->pbReadI0X3, SIGNAL(clicked()), this, SLOT(GetInputX3()));
    connect(ui->pbReadI1X3, SIGNAL(clicked()), this, SLOT(GetInputX3()));
    connect(ui->pbReadI2X3, SIGNAL(clicked()), this, SLOT(GetInputX3()));
    connect(ui->pbReadI3X3, SIGNAL(clicked()), this, SLOT(GetInputX3()));
    connect(ui->pbReadA0X3, SIGNAL(clicked()), this, SLOT(GetInputX3()));
    connect(ui->pbReadA1X3, SIGNAL(clicked()), this, SLOT(GetInputX3()));

    //----- Delta X S IO -----
    connect(ui->cbD0, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD1, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD2, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD3, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD4, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD5, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD6, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbD7, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));

    connect(ui->cbDx, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));
    connect(ui->cbRx, SIGNAL(clicked(bool)), this, SLOT(SetOnOffOutput(bool)));

    connect(ui->pbReadI0, SIGNAL(clicked()), this, SLOT(RequestValueInput()));
    connect(ui->pbReadI1, SIGNAL(clicked()), this, SLOT(RequestValueInput()));
    connect(ui->pbReadI2, SIGNAL(clicked()), this, SLOT(RequestValueInput()));
    connect(ui->pbReadI3, SIGNAL(clicked()), this, SLOT(RequestValueInput()));
    connect(ui->pbReadIx, SIGNAL(clicked()), this, SLOT(RequestValueInput()));

    connect(ui->pbReadA0, SIGNAL(clicked()), this, SLOT(RequestValueInput()));
    connect(ui->pbReadA1, SIGNAL(clicked()), this, SLOT(RequestValueInput()));
    connect(ui->pbReadAx, SIGNAL(clicked()), this, SLOT(RequestValueInput()));




    //------------- 2D control ----------------

    //------------- 3D control -------------------

#ifdef Q_OS_WIN
    #ifdef JOY_STICK
        //------------- Joystick -----------
        connect(joystick, SIGNAL(buttonEvent (const QJoystickButtonEvent&)), SLOT(ProcessJoystickButton(const QJoystickButtonEvent&)));
//        connect(joystick, SIGNAL(axisEvent(const QJoystickAxisEvent&)), SLOT(ProcessJoystickAxis(const QJoystickAxisEvent&)));
        connect(joystick, SIGNAL(POVEvent(const QJoystickPOVEvent&)), SLOT(ProcessJoystickPOV(const QJoystickPOVEvent&)));
    #endif
#endif
    //------------- Terminal ---------------
	connect(ui->leTerminal, SIGNAL(returnPressed()), this, SLOT(TerminalTransmit()));

    //------------- Connection --------------

    //------------- Gcode Editor -------------
	connect(ui->pbFormat, SIGNAL(clicked(bool)), this, SLOT(StandardFormatEditor()));
	connect(ui->pbOpenGcodeDocs, SIGNAL(clicked(bool)), this, SLOT(OpenGcodeReference()));

    connect(ui->cbEditGcodeLock, SIGNAL(stateChanged(int)), ui->pteGcodeArea, SLOT(setLockState(int)));
    connect(ui->cbGScriptEditorZoom, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &RobotWindow::changeFontSize);

    //------------ Image Processing -----------


    connect(ui->pbRunExternalScript, SIGNAL(clicked(bool)), this, SLOT(RunExternalScript()));
    connect(ui->pbExternalScriptOpen, SIGNAL(clicked(bool)), this, SLOT(OpenExternalScriptFolder()));
    connect(ui->pbExternalScriptHelp, &QPushButton::clicked,
            this, &RobotWindow::OpenExternalVisionGuide);
    connect(ui->pbOpenScriptExample, &QPushButton::clicked,
            this, &RobotWindow::OpenExternalVisionExample);

    connect(ui->cbSourceForImageProvider, SIGNAL(currentIndexChanged(int)), this, SLOT(SelectImageProviderOption(int)));

//    SelectImageProviderOption(0);

    // -------- Point Tool -------

    connect(ui->tbCopyEncoderPosition, &QPushButton::clicked, [=]()
    {
        QClipboard *clipboard = QApplication::clipboard();
        clipboard->setText(ui->leEncoderCurrentPosition->text());

    });

    connect(ui->tbCopyTestTrackingPoint, &QPushButton::clicked, [=]()
    {
        // Copy gi� tr? v�o clipboard
        QString text = QString("%1, %2, %3").arg(ui->leTestTrackingPointX->text()).arg(ui->leTestTrackingPointY->text()).arg(ui->leTestTrackingPointZ->text());
        QClipboard *clipboard = QApplication::clipboard();
        clipboard->setText(text);

    });

    connect(ui->tbPasteTestTrackingPoint, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leTestTrackingPointX, ui->leTestTrackingPointY, ui->leTestTrackingPointZ);
        }
    });

    connect(ui->pbMoveTestTrackingPoint, &QPushButton::clicked, this, &RobotWindow::MoveTestTrackingPoint);

    connect(ui->tbAutoMove, &QToolButton::toggled, [=](bool checked)
    {
        if (TrackingManagerInstance && !TrackingManagerInstance->Trackings.isEmpty()) {
            QMetaObject::invokeMethod(
                TrackingManagerInstance->Trackings.at(0),
                "SetUpdateTestPoint", Qt::QueuedConnection,
                Q_ARG(bool, checked));
        }
    });

    connect(ui->pbCalculateMappingMatrixTool, SIGNAL(clicked(bool)), this, SLOT(CalculateMappingMatrixTool()));
    connect(ui->pbCalculatePointMatrixTool, SIGNAL(clicked(bool)), this, SLOT(CalculatePointMatrixTool()));
    connect(ui->pbCalculateTestPoint, SIGNAL(clicked(bool)), this, SLOT(CalculateTestPoint()));
    connect(ui->pbCalVector, SIGNAL(clicked(bool)), this, SLOT(CalculateVector()));

    connect(ui->pbAnglePoint1, &QPushButton::clicked, [=](){
        if (m_pointToolController) {
            m_pointToolController->setCurrentRobotPosition(ui->leVectorPoint1X, ui->leVectorPoint1Y, ui->leVectorPoint1Z);
        }
    });
    connect(ui->pbAnglePoint2, &QPushButton::clicked, [=](){
        if (m_pointToolController) {
            m_pointToolController->setCurrentRobotPosition(ui->leVectorPoint2X, ui->leVectorPoint2Y, ui->leVectorPoint2Z);
        }
    });

    connect(ui->tbPasteVectorPoint1, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leVectorPoint1X, ui->leVectorPoint1Y, ui->leVectorPoint1Z);
        }
    });

    connect(ui->tbPasteVectorPoint2, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leVectorPoint2X, ui->leVectorPoint2Y, ui->leVectorPoint2Z);
        }
    });

    connect(ui->tbPasteSourcePoint1, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leMappingSourcePoint1X, ui->leMappingSourcePoint1Y, nullptr);
        }
    });
    connect(ui->tbPasteSourcePoint2, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leMappingSourcePoint2X, ui->leMappingSourcePoint2Y, nullptr);
        }
    });
    connect(ui->tbPasteDestinationPoint1, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leMappingDestinationPoint1X, ui->leMappingDestinationPoint1Y, nullptr);
        }
    });
    connect(ui->tbPasteDestinationPoint2, &QPushButton::clicked, [=]()
    {
        if (m_pointToolController) {
            m_pointToolController->pastePointValues(ui->leMappingDestinationPoint2X, ui->leMappingDestinationPoint2Y, nullptr);
        }
    });

    connect(ui->pbAddMappingMatrix, &QPushButton::clicked, [=]()
    {
        QString prefix = ProjectName + "." + ui->cbSelectedTracking->currentText() + ".";

        QString transformString = QString("%1,%2,%3,%4,%5,%6,%7,%8,%9")
                .arg(m_currentMappingTransform.m11())
                .arg(m_currentMappingTransform.m12())
                .arg(m_currentMappingTransform.m13())
                .arg(m_currentMappingTransform.m21())
                .arg(m_currentMappingTransform.m22())
                .arg(m_currentMappingTransform.m23())
                .arg(m_currentMappingTransform.m31())
                .arg(m_currentMappingTransform.m32())
                .arg(m_currentMappingTransform.m33());

        VariableManager::instance().updateVar(prefix + ui->leMatrixName->text(), m_currentMappingTransform);
        VariableManager::instance().updateVar(prefix + ui->leMatrixName->text() + "String", transformString);

        if (!isItemExit(ui->lwMappingMatrixList, ui->leMatrixName->text())) {
            ui->lwMappingMatrixList->addItem(ui->leMatrixName->text());
        }
    });

    connect(ui->pbAddPointMatrix, &QPushButton::clicked, [=]()
    {
        QString prefix = ProjectName + "." + ui->cbSelectedTracking->currentText() + ".";

        std::vector<double> matrixArray;
        matrixArray.assign(m_currentPerspectiveMatrix.begin<double>(), m_currentPerspectiveMatrix.end<double>());

        // T?o m?t QVariant t? m?ng v� luu tr? ma tr?n
        QVariant matrixVariant = QVariant::fromValue(matrixArray);

        VariableManager::instance().updateVar(prefix + ui->lePointMatrixName->text(), matrixVariant);

        if (!isItemExit(ui->lwPointMatrixList, ui->lePointMatrixName->text()))
        {
            ui->lwPointMatrixList->addItem(ui->lePointMatrixName->text());
        }
    });

    connect(ui->pbAddVector, &QPushButton::clicked, [=]()
    {
        m_currentCalculatedVector.setX(ui->leVectorX->text().toFloat());
        m_currentCalculatedVector.setY(ui->leVectorY->text().toFloat());
        m_currentCalculatedVector.setZ(ui->leVectorZ->text().toFloat());

        QString prefix = ProjectName + "." + ui->cbSelectedTracking->currentText() + ".";

        VariableManager::instance().updateVar(prefix + ui->leVectorName->text(), QVector3D(m_currentCalculatedVector.x(), m_currentCalculatedVector.y(), m_currentCalculatedVector.z()));

        if (!isItemExit(ui->lwVectorList, ui->leVectorName->text())) {
            ui->lwVectorList->addItem(ui->leVectorName->text());
        }

    });


    connect(ui->pbAddVariablePoint, &QPushButton::clicked, [=]()
    {
        const int selectedEncoderID = ui->cbSelectedTracking->currentIndex();
        if (!TrackingManagerInstance || selectedEncoderID < 0 ||
            selectedEncoderID >= TrackingManagerInstance->Trackings.count())
            return;

        float x = ui->leObjectX->text().isEmpty() ? QRandomGenerator::global()->generate() % 1000 : ui->leObjectX->text().toFloat();
        float y = ui->leObjectY->text().isEmpty() ? QRandomGenerator::global()->generate() % 1000 : ui->leObjectY->text().toFloat();
        float z = ui->leObjectZ->text().isEmpty() ? QRandomGenerator::global()->generate() % 1000 : ui->leObjectZ->text().toFloat();

        std::default_random_engine generator;  // You can seed it if you want: generator(seed);
        std::uniform_int_distribution<int> distribution(-180, 180);
        int angle = distribution(generator);

        if (ui->leObjectListName->text() ==
            TrackingManagerInstance->Trackings.at(selectedEncoderID)->GetListName())
        {
            QVector3D position(x, y, z);
            ObjectInfo object(-1, 0, position, 20, 40, angle); // UID will be assigned automatically

            // Add object directly to TrackedObjects (allows multiple objects)
            TrackingManagerInstance->AddObjectToTracking(ui->leObjectListName->text(), object);
        }
        else
        {
            QString listName = ui->leObjectListName->text();
            int counter = VariableManager::instance().getVarScoped(ProjectName, listName + ".Count", 0).toInt();
            const QString objectName = QString("%1.%2.").arg(listName).arg(counter);
            QHash<QString, QVariant> values;
            values.insert(objectName + "X", x);
            values.insert(objectName + "Y", y);
            values.insert(objectName + "Z", z);
            values.insert(objectName + "W", 20);
            values.insert(objectName + "L", 40);
            values.insert(objectName + "A", angle);
            values.insert(listName + ".Count", counter + 1);
            VariableManager::instance().updateBatchScoped(ProjectName, values);
        }
    });

    // ---- Object Detector Add Object Panel ----
    connect(ui->pbAddObjectHere, &QPushButton::clicked, this, &RobotWindow::AddObjectAtPosition);
    connect(ui->pbAddRandomObject, &QPushButton::clicked, this, &RobotWindow::AddRandomObject);
    connect(ui->pbClearAllObjects, &QPushButton::clicked, this, &RobotWindow::ClearAllTrackedObjects);

    // ---- Setting ----

    //----------- Camera -----------


    //---------- Menu -----------

    //----------- Drawing -----------
	connect(ui->pbOpenPicture, SIGNAL(clicked(bool)), DeltaDrawingExporter, SLOT(OpenImage()));
	connect(ui->pbPainting, SIGNAL(clicked(bool)), DeltaDrawingExporter, SLOT(ConvertToDrawingArea()));

	connect(ui->pbDrawLine, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectLineTool()));
	connect(ui->pbDrawRectangle, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectRectangleTool()));
	connect(ui->pbDrawCircle, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectCircleTool()));
	connect(ui->pbDrawArc, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectArcTool()));
	connect(ui->pbZoomIn, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectZoomInTool()));
	connect(ui->pbZoomOut, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectZoomOutTool()));
    connect(ui->pbEraserAll, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(EraserAll()));
	connect(ui->pbCursor, SIGNAL(clicked(bool)), ui->lbDrawingArea, SLOT(SelectCursor()));

    connect(ui->pbExportDrawingGcodes, SIGNAL(clicked(bool)), DeltaDrawingExporter, SLOT(ExportGcodes()));
    connect(ui->pbGetPlaneAPoint, &QPushButton::clicked, [=]()
    {
        pastePointValues(ui->leADrawingPoint);
    });
    connect(ui->pbGetPlaneBPoint, &QPushButton::clicked, [=]()
    {
        pastePointValues(ui->leBDrawingPoint);
    });
    connect(ui->pbGetPlaneCPoint, &QPushButton::clicked, [=]()
    {
        pastePointValues(ui->leCDrawingPoint);
    });


}

void RobotWindow::DisablePositionUpdatingEvents()
{
    ui->leX->blockSignals(true);
    ui->leY->blockSignals(true);
    ui->leZ->blockSignals(true);
    ui->leW->blockSignals(true);
    ui->leU->blockSignals(true);
    ui->leV->blockSignals(true);

    ui->leVelocity->blockSignals(true);
    ui->leAccel->blockSignals(true);
    ui->leStartSpeed->blockSignals(true);
    ui->leEndSpeed->blockSignals(true);
}

void RobotWindow::EnablePositionUpdatingEvents()
{
    ui->leX->blockSignals(false);
    ui->leY->blockSignals(false);
    ui->leZ->blockSignals(false);
    ui->leW->blockSignals(false);
    ui->leU->blockSignals(false);
    ui->leV->blockSignals(false);

    ui->leVelocity->blockSignals(false);
    ui->leAccel->blockSignals(false);
    ui->leStartSpeed->blockSignals(false);
    ui->leEndSpeed->blockSignals(false);
}


void RobotWindow::SetRobotState(bool isHold)
{
    if (isHold == false)
    {
        emit Send(DeviceManager::ROBOT, "M84");
    }
    else
    {
        emit Send(DeviceManager::ROBOT, "M85");
    }
}

void RobotWindow::RequestPosition()
{
    emit Send(DeviceManager::ROBOT, "Position");
}

void RobotWindow::closeEvent(QCloseEvent* event)
{
    for(auto* parent=parentWidget();parent;parent=parent->parentWidget()) {
        if(auto* main=qobject_cast<MainWindow*>(parent)) {
            event->setAccepted(main->close());return;
        }
    }
    if(!CloseDialog->PopUp(tr("Close cell"),tr("Save and close this cell?"))) {event->ignore();return;}
    prepareShutdown();saveWorkspace();QString error;
    if(!VariableManager::instance().saveNow(&error)) {
        QMessageBox::warning(this,tr("Cell not saved"),error);event->ignore();return;
    }
    if (!prepareForDestruction(&error)) {
        QMessageBox::warning(this, tr("Waiting for worker"), error); event->ignore(); return;
    }
    event->accept();
}

void RobotWindow::InitDefaultValue()
{
    ChangeEncoderType(ui->cbEncoderType->currentIndex());

    ui->pbSaveTrackingManager->click();

    ui->twModule->setCurrentIndex(0);
    ui->twDevices->setCurrentIndex(0);

    baseFontSize = ui->cbGScriptEditorZoom->font().pointSize();
    StandardFormatEditor();
    ui->cbGScriptEditorZoom->setCurrentIndex(2); // select "100%" and emit currentIndexChanged
    markGcodeEditorClean();

    ChangeRobotModel(ui->cbRobotModel->currentIndex());
    SelectImageProviderOption(0);

    //------ Hide UI ----
    ui->fCapturingImages->setVisible(false);
    ui->lwImageList->setVisible(false);

    // ------- Tracking -------
    SaveTrackingManager();
}

QString RobotWindow::GetRealNameWidget(QString name)
{
    QMapIterator<QString, QString> i(ParseNames);
    while (i.hasNext()) {
        i.next();
        if (i.key() == name)
            return i.value();
    }

    return "";
}

QString RobotWindow::GetRedefineNameWidget(QString name)
{
    QMapIterator<QString, QString> i(ParseNames);
    while (i.hasNext()) {
        i.next();
        if (i.key() == name)
            return i.key();
    }

    return "";
}

QStringList RobotWindow::GetShareDisplayWidgetNames()
{
    QStringList list;
    list.append("CameraWidget");

    return list;
}

void RobotWindow::ActivateButtonByName(const QString &buttonName)
{
    QPushButton *button = findChild<QPushButton*>(buttonName);
    if (button) {
        button->click();
    }
}

void RobotWindow::ActiveWidgetByName(QString type, QString name, QString action)
{
    SoftwareLog(QString("ActiveWidgetByName called: %1 %2 %3").arg(type).arg(name).arg(action));
    qDebug() << "ActiveWidgetByName called:" << type << name << action;

    bool buttonFound = false;

    if (type == "QPushButton")
    {
        QPushButton *button = findChild<QPushButton*>(name);
        if (button && action == "click")
        {
            qDebug() << "Clicking QPushButton:" << name;
            SoftwareLog(QString("Successfully clicked QPushButton: %1").arg(name));
            button->click();
            buttonFound = true;
        }
        else
        {
            qDebug() << "QPushButton not found or invalid action:" << name << action;
            // Try as QToolButton fallback
            QToolButton *toolButton = findChild<QToolButton*>(name);
            if (toolButton && action == "click")
            {
                qDebug() << "Fallback: Clicking as QToolButton:" << name;
                SoftwareLog(QString("Fallback: Successfully clicked QToolButton: %1").arg(name));
                toolButton->click();
                buttonFound = true;
            }
        }
    }
    else if (type == "QToolButton")
    {
        QToolButton *button = findChild<QToolButton*>(name);
        if (button && action == "click")
        {
            qDebug() << "Clicking QToolButton:" << name;
            SoftwareLog(QString("Successfully clicked QToolButton: %1").arg(name));
            button->click();
            buttonFound = true;
        }
        else if (button && action == "toggle")
        {
            qDebug() << "Toggling QToolButton:" << name;
            SoftwareLog(QString("Successfully toggled QToolButton: %1").arg(name));
            button->setChecked(!button->isChecked());
            buttonFound = true;
        }
        else
        {
            qDebug() << "QToolButton not found or invalid action:" << name << action;
            // Try as QPushButton fallback
            QPushButton *pushButton = findChild<QPushButton*>(name);
            if (pushButton && action == "click")
            {
                qDebug() << "Fallback: Clicking as QPushButton:" << name;
                SoftwareLog(QString("Fallback: Successfully clicked QPushButton: %1").arg(name));
                pushButton->click();
                buttonFound = true;
            }
        }
    }
    else if (type == "QRadioButton")
    {
        QRadioButton *button = findChild<QRadioButton*>(name);
        if (button && action == "toggle")
        {
            qDebug() << "Toggling QRadioButton:" << name;
            SoftwareLog(QString("Successfully toggled QRadioButton: %1").arg(name));
            button->toggle();
            buttonFound = true;
        }
        else if (button && action == "check")
        {
            qDebug() << "Checking QRadioButton:" << name;
            SoftwareLog(QString("Successfully checked QRadioButton: %1").arg(name));
            button->setChecked(true);
            buttonFound = true;
        }
        else
        {
            qDebug() << "QRadioButton not found or invalid action:" << name << action;
        }
    }
    else if (type == "QCheckBox")
    {
        QCheckBox *checkBox = findChild<QCheckBox*>(name);
        if (checkBox && action == "toggle")
        {
            qDebug() << "Toggling QCheckBox:" << name;
            checkBox->toggle();
        }
        else if (checkBox && (action == "true" || action == "false"))
        {
            qDebug() << "Setting QCheckBox:" << name << "to" << action;
            checkBox->setChecked(action == "true");
        }
        else
        {
            qDebug() << "QCheckBox not found or invalid action:" << name << action;
        }
    }
    else if (type == "QLineEdit")
    {
        QLineEdit *lineEdit = findChild<QLineEdit*>(name);
        if (lineEdit)
        {
            qDebug() << "Setting QLineEdit:" << name << "to" << action;
            lineEdit->setText(action);
            emit lineEdit->returnPressed();
        }
        else
        {
            qDebug() << "QLineEdit not found:" << name;
        }
    }
    else if (type == "QComboBox")
    {
        QComboBox *comboBox = findChild<QComboBox*>(name);
        if (comboBox)
        {
            // Try to set by text first
            int index = comboBox->findText(action);
            if (index >= 0)
            {
                qDebug() << "Setting QComboBox:" << name << "to text:" << action;
                comboBox->setCurrentIndex(index);
            }
            else
            {
                // Try to set by index
                bool ok;
                int indexValue = action.toInt(&ok);
                if (ok && indexValue >= 0 && indexValue < comboBox->count())
                {
                    qDebug() << "Setting QComboBox:" << name << "to index:" << indexValue;
                    comboBox->setCurrentIndex(indexValue);
        }
                else
                {
                    qDebug() << "QComboBox invalid value:" << name << action;
                }
            }
        }
        else
        {
            qDebug() << "QComboBox not found:" << name;
        }
    }
    else if (type == "QSpinBox")
    {
        QSpinBox *spinBox = findChild<QSpinBox*>(name);
        if (spinBox)
        {
            bool ok;
            int value = action.toInt(&ok);
            if (ok)
            {
                qDebug() << "Setting QSpinBox:" << name << "to" << value;
                spinBox->setValue(value);
            }
            else
            {
                qDebug() << "QSpinBox invalid value:" << name << action;
            }
        }
        else
        {
            qDebug() << "QSpinBox not found:" << name;
        }
    }
    else if (type == "QDoubleSpinBox")
    {
        QDoubleSpinBox *doubleSpinBox = findChild<QDoubleSpinBox*>(name);
        if (doubleSpinBox)
        {
            bool ok;
            double value = action.toDouble(&ok);
            if (ok)
            {
                qDebug() << "Setting QDoubleSpinBox:" << name << "to" << value;
                doubleSpinBox->setValue(value);
            }
            else
            {
                qDebug() << "QDoubleSpinBox invalid value:" << name << action;
            }
        }
        else
        {
            qDebug() << "QDoubleSpinBox not found:" << name;
        }
    }
    else if (type == "QSlider")
    {
        QSlider *slider = findChild<QSlider*>(name);
        if (slider)
        {
            bool ok;
            int value = action.toInt(&ok);
            if (ok)
            {
                qDebug() << "Setting QSlider:" << name << "to" << value;
                slider->setValue(value);
            }
            else
            {
                qDebug() << "QSlider invalid value:" << name << action;
            }
        }
        else
        {
            qDebug() << "QSlider not found:" << name;
        }
    }
    else
    {
        qDebug() << "Unsupported widget type:" << type;
        SoftwareLog(QString("Unsupported widget type: %1 %2 %3").arg(type).arg(name).arg(action));
    }

    // Log if no button was found
    if (!buttonFound && (type == "QPushButton" || type == "QToolButton"))
    {
        SoftwareLog(QString("ERROR: Button not found: %1 %2 %3").arg(type).arg(name).arg(action));
    }
}

void RobotWindow::GetDeviceInfo(QString json)
{
    CloseLoadingPopup();
    QJsonDocument jsonDocument = QJsonDocument::fromJson(json.toUtf8());
    QJsonObject jsonObject = jsonDocument.object();

    int id = jsonObject.value("id").toInt();
    QString device = jsonObject.value("device").toString();
    QString com_name = jsonObject.value("com_name").toString();
    QString state = jsonObject.value("state").toString();
    QString response = jsonObject.value("response").toString();
    QString gcode = jsonObject.value("gcode").toString();
    const QString deviceId = device + QString::number(id);
    const QString robotId = QStringLiteral("robot%1").arg(id);
    if (device == "robot" && m_robotConnectionCancelling.contains(robotId) && gcode != "disconnect") return;
    const bool connectionEvent = gcode == "connect" || gcode == "disconnect";
    const bool startupConnection = connectionEvent && m_startupConnecting.contains(deviceId);
    if (startupConnection)
        finishStartupConnection(deviceId, state == "open" ? QString() : tr("Could not open the saved connection."));
    if (state == "open" && gcode == "connect") {
        const auto address = jsonObject["connection_address"].toString();
        auto& variables = VariableManager::instance();
        const auto key = deviceId + ".COM.Address";
        if (!address.isEmpty() && variables.getVarScoped(ProjectName, key).toString() != address) {
            variables.updateTypedVarScoped(ProjectName, key, address);
            variables.scheduleSave();
        }
        m_startupConnectionErrors.remove(deviceId);
        refreshStartupConnectionControl();
    }
    if (device == "robot" && m_robotConnectionTimers.contains(robotId) &&
        (gcode == "connect" || gcode == "disconnect")) {
        const bool cancelled = m_robotConnectionCancelling.contains(robotId);
        QString message;
        if (cancelled)
            message = tr("Connection cancelled");
        else if (state != "open")
            message = jsonObject["connection_error"].toString() == "no_serial_ports"
                ? tr("No serial port detected. Check robot power and the USB data cable.")
                : tr("Connection failed. Check robot power, cable and serial port.");
        finishRobotConnection(robotId, message);
    }

            QString devicePrefix = getDevicePrefix(device, id);
        QHash<QString, QVariant> deviceUpdates;
        deviceUpdates["COM.Name"] = com_name;
        deviceUpdates["COM.State"] = state;
        batchUpdateVariables(devicePrefix, deviceUpdates);

    QHash<QString, QVariant> runtimeDeviceState;
    runtimeDeviceState.insert(devicePrefix + QStringLiteral("Connected"), state == QStringLiteral("open"));
    runtimeDeviceState.insert(devicePrefix + QStringLiteral("State"), state);
    runtimeDeviceState.insert(devicePrefix + QStringLiteral("LastResponse"), response);
    runtimeDeviceState.insert(devicePrefix + QStringLiteral("LastCommand"), gcode);
    runtimeDeviceState.insert(devicePrefix + QStringLiteral("UpdatedAt"),
                              QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    if (device == QStringLiteral("robot")) {
        runtimeDeviceState.insert(devicePrefix + QStringLiteral("Position.X"), jsonObject.value("x").toDouble());
        runtimeDeviceState.insert(devicePrefix + QStringLiteral("Position.Y"), jsonObject.value("y").toDouble());
        runtimeDeviceState.insert(devicePrefix + QStringLiteral("Position.Z"), jsonObject.value("z").toDouble());
        runtimeDeviceState.insert(devicePrefix + QStringLiteral("Position.W"), jsonObject.value("w").toDouble());
        runtimeDeviceState.insert(devicePrefix + QStringLiteral("Position.U"), jsonObject.value("u").toDouble());
        runtimeDeviceState.insert(devicePrefix + QStringLiteral("Position.V"), jsonObject.value("v").toDouble());
    }
    VariableManager::instance().updateBatchScoped(
        ProjectName, runtimeDeviceState, VariableManager::Persistence::Runtime);

    QString prefix = devicePrefix;

    if (device == "robot" && (state != "open" || gcode.contains("connect")))
        m_deviceCommandBroker->invalidateCoordinateMode(QStringLiteral("robot%1").arg(id));

    if (device == "robot" && id == ui->cbSelectedRobot->currentIndex())
    {
        m_selectedRobotConnected = state == QStringLiteral("open");
        updateHomeAvailability();

        float x = jsonObject.value("x").toDouble();
        float y = jsonObject.value("y").toDouble();
        float z = jsonObject.value("z").toDouble();
        float w = jsonObject.value("w").toDouble();
        float u = jsonObject.value("u").toDouble();
        float v = jsonObject.value("v").toDouble();

        float home_x = jsonObject.value("home_x").toDouble();
        float home_y = jsonObject.value("home_y").toDouble();
        float home_z = jsonObject.value("home_z").toDouble();
        float home_w = jsonObject.value("home_w").toDouble();
        float home_u = jsonObject.value("home_u").toDouble();
        float home_v = jsonObject.value("home_v").toDouble();

        ReceiveHomePosition(home_x, home_y, home_z, home_w, home_u, home_v);

        RobotParameters[RbID].X = x;
        RobotParameters[RbID].Y = y;
        RobotParameters[RbID].Z = z;
        RobotParameters[RbID].W = w;
        RobotParameters[RbID].U = u;
        RobotParameters[RbID].V = v;

        updateRobotConnectionControl();

        ui->lbComName->setText(m_selectedRobotConnected ? com_name : tr("Offline"));

        if (state == QStringLiteral("open") && gcode.contains("connect") && !startupConnection)
        {
            emit Send(DeviceManager::ROBOT, "Position");
        }



//        VariableManager::instance().updateVar(prefix + "Port", com_name);
//        VariableManager::instance().updateVar(prefix + "State", state);
    }

    else if (device == "device" && id == getIDfromName(ui->cbSelectedDevice->currentText()))
    {
        if (state == "open")
        {
            ui->pbExternalControllerConnect->setText("Disconnect");
        }
        else
        {
            ui->pbExternalControllerConnect->setText("Connect");
        }

        ui->lbExternalCOMName->setText(jsonObject.value("com_name").toString());

    }

    else if (device == "conveyor" && id == getIDfromName(ui->cbSelectedConveyor->currentText()))
    {
        if (state == "open")
        {
            ui->pbConveyorConnect->setText("Disconnect");
        }
        else
        {
            ui->pbConveyorConnect->setText("Connect");
        }

        ui->lbConveyorCOMName->setText(jsonObject.value("com_name").toString());
    }

    else if (device == "encoder" && id == getIDfromName(ui->cbSelectedEncoder->currentText()))
    {
        if (state == "open")
        {
            ui->pbConnectEncoder->setText("Disconnect");
        }
        else
        {
            ui->pbConnectEncoder->setText("Connect");
        }

        ui->lbEncoderCOMname->setText(jsonObject.value("com_name").toString());
    }

    else if (device == "slider" && id == getIDfromName(ui->cbSelectedSlider->currentText()))
    {
        if (state == "open")
        {
            ui->pbSlidingConnect->setText("Disconnect");
        }
        else
        {
            ui->pbSlidingConnect->setText("Connect");
        }

        ui->lbSliderCOMName->setText(jsonObject.value("com_name").toString());
    }
}

void RobotWindow::GetDeviceResponse(QString idName, QString response)
{
    UpdateTermite(idName, response, 0);

    QHash<QString, QVariant> responseState;
    responseState.insert(idName + QStringLiteral(".LastResponse"), response);
    responseState.insert(idName + QStringLiteral(".LastResponseAt"),
                         QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    responseState.insert(idName + QStringLiteral(".HasError"),
                         response.contains(QStringLiteral("error"), Qt::CaseInsensitive));
    VariableManager::instance().updateBatchScoped(
        ProjectName, responseState, VariableManager::Persistence::Runtime);

    static QTime previousEncoderUITime = QTime::currentTime();
    int timeDiff = previousEncoderUITime.msecsTo(QTime::currentTime());
    if (timeDiff < 500)
        return;
    previousEncoderUITime = QTime::currentTime();

    if (idName.contains("device"))
    {
        DisplayTextFromExternalMCU(response);
    }

    if (idName.contains("conveyor"))
    {
        if (response.contains("P"))
        {
            int id = response.mid(1,1).toInt();
            float value = response.mid(3).toFloat();

            if (getIDfromName(ui->cbSelectedEncoder->currentText()) == id)
            {
                ui->leEncoderCurrentPosition->setText(
                    QString::number(applyEncoderCalibration(id, value), 'f', 4));
            }
        }
    }

    if (idName.contains("encoder"))
    {


        idName = idName.mid(7);
        if (response.contains("P"))
        {
            int index = idName.toInt();
            QString value;
            if (response.contains(":"))
            {
                value = response.mid(3);
            }
            else
            {
                value = response.mid(1);
            }

            if (ui->cbSelectedEncoder->currentIndex() == index)
            {
                const float calibratedValue = applyEncoderCalibration(index, value.toFloat());
                // ----- Scheduled Encoder ---------
                if (qAbs(calibratedValue - scheduledStartEncoderValue) > ui->leScheduledDistance->text().toFloat() && isScheduledEncoder == true)
                {
                    submitManualDeviceCommand(ui->leScheduledGcode->text(),
                                              QStringLiteral("manual/scheduled-encoder"));
                    isScheduledEncoder = false;
                    ui->pbStartScheduledEncoder->setText("Start");
                }
                // ---------------------------------

                ui->leEncoderCurrentPosition->setText(QString::number(calibratedValue, 'f', 4));
            }
        }
    }
}

void RobotWindow::UpdateVarToView(QString fullKey, QVariant value)
{
    QStandardItem *parent = VarViewModel.invisibleRootItem();
    UnityTool::UpdateVarToModel(parent, fullKey, value);
}

void RobotWindow::UpdateObjectsToView()
{
    if (m_shutdownStarted) return;
    for (int i = 0; i < TrackingManagerInstance->Trackings.count();i++)
    {
        if (ui->leDetectingObjectListName->text() ==
            TrackingManagerInstance->Trackings.at(i)->GetListName())
        {
            QVector<ObjectInfo> snapshot;
            Tracking* tracking = TrackingManagerInstance->Trackings.at(i);
            if (tracking->thread() == QThread::currentThread()) {
                snapshot = tracking->getTrackedObjectsCopy();
            } else {
                QMetaObject::invokeMethod(tracking, "getTrackedObjectsCopy",
                                          Qt::BlockingQueuedConnection,
                                          Q_RETURN_ARG(QVector<ObjectInfo>, snapshot));
            }
            ObjectModel->setObjectInfoList(snapshot);
        }
    }
}

void RobotWindow::Load3DComponents()
{

}

void RobotWindow::AddDisplayObjectFromExternalScript(QString msg)
{
    if (msg == "\n")
        return;

    QStringList objectInfos = msg.split(";");

    QVector<Object> Objects;

    foreach(QString objectInfo, objectInfos)
    {
        if (objectInfo.trimmed().isEmpty())
            continue;

        Object object;

        QStringList paras = objectInfo.split(",");
        if (paras.count() >= 6)
        {
            bool valuesValid = true;
            const auto parseFinite = [&valuesValid](const QString& value) {
                bool ok = false;
                const float parsed = value.trimmed().toFloat(&ok);
                valuesValid = valuesValid && ok && std::isfinite(parsed);
                return parsed;
            };
            object.X.Image = parseFinite(paras[1]);
            object.Y.Image = parseFinite(paras[2]);
            object.Length.Image = parseFinite(paras[3]);
            object.Width.Image = parseFinite(paras[4]);
            object.Angle.Image = parseFinite(paras[5]);

            if (!valuesValid)
                continue;

            object.Type = paras[0];

            object.ToPoints();

            Objects.append(object);

        }
    }

    emit GotObjects(Objects);
}

void RobotWindow::ChangeSelectedTracking(int id)
{
    if (ui->cbSelectedTracking->currentText() == "+")
    {
        QStandardItemModel *model = qobject_cast<QStandardItemModel*>(ui->cbSelectedTracking->model());
        QStandardItem *item = model->item(id);
        item->setText(QString::number(id));

        AddTrackingThread();

        ui->cbSelectedTracking->addItem("+");
    }

    LoadTrackingThread();

    // Reflect selected tracking thresholds to UI
    if (TrackingManagerInstance && id >= 0 && id < TrackingManagerInstance->Trackings.count())
    {
        ui->leIoUThreshold->setText(
            QString::number(TrackingManagerInstance->Trackings.at(id)->GetIoUThreshold()));
        ui->leDistanceThreshold->setText(
            QString::number(TrackingManagerInstance->Trackings.at(id)->GetDistanceThreshold()));
    }

    // Sync detecting list name and image processing target with selected tracking
    if (TrackingManagerInstance && id >= 0 && id < TrackingManagerInstance->Trackings.count())
    {
        const QString listName = TrackingManagerInstance->Trackings.at(id)->GetListName();
        if (ui && ui->leDetectingObjectListName)
        {
            ui->leDetectingObjectListName->setText(listName);
        }
        if (ImageProcessingInstance)
        {
            QMetaObject::invokeMethod(
                ImageProcessingInstance, "SetObjectsName", Qt::QueuedConnection,
                Q_ARG(QString, listName));
        }
    }
}

void RobotWindow::ChangeSelectedTrackingEncoder(int id)
{
    Q_UNUSED(id)
    const int trackingId = ui->cbSelectedTracking->currentIndex();
    if (!TrackingManagerInstance || trackingId < 0 ||
        trackingId >= TrackingManagerInstance->Trackings.count())
        return;
    Tracking* tracking = TrackingManagerInstance->Trackings.at(trackingId);
    const QString encoderName = ui->cbTrackingEncoderSource->currentText();
    QMetaObject::invokeMethod(tracking, "SetEncoderName", Qt::QueuedConnection,
                              Q_ARG(QString, encoderName));
}

void RobotWindow::SaveTrackingManager()
{
    const int selectedEncoderID = ui->cbSelectedTracking->currentIndex();
    if (!TrackingManagerInstance || selectedEncoderID < 0 ||
        selectedEncoderID >= TrackingManagerInstance->Trackings.count())
        return;

    Tracking* tracking = TrackingManagerInstance->Trackings.at(selectedEncoderID);
    const QVector3D velocityVector = VariableManager::instance()
        .getVarScoped(ProjectName, ui->leVelocityVector->text()).value<QVector3D>();
    const QString vectorName = ui->leVectorName->text();
    const QString listName = ui->leSelectedTrackingObjectList->text().trimmed();
    const QString encoderName = ui->cbTrackingEncoderSource->currentText();
    const int publishMs = ui->sbTrackingPublishInterval->value();
    const int visionStaleMs = ui->sbTrackingVisionStale->value();
    const int encoderStaleMs = ui->sbTrackingEncoderStale->value();
    const int frameTimeoutMs = ui->sbTrackingFrameTimeout->value();
    const int maxFrames = ui->sbTrackingMaxFrames->value();
    const int maxEncoderReads = ui->sbTrackingMaxEncoderReads->value();

    QMetaObject::invokeMethod(tracking,
        [tracking, velocityVector, vectorName, listName, encoderName,
         publishMs, visionStaleMs, encoderStaleMs, frameTimeoutMs,
         maxFrames, maxEncoderReads]() {
            tracking->VelocityVector = velocityVector;
            tracking->SetVectorName(vectorName);
            if (!listName.isEmpty())
                tracking->SetListName(listName);
            tracking->SetEncoderName(encoderName);
            tracking->ConfigureRealtime(publishMs, visionStaleMs, encoderStaleMs,
                                        frameTimeoutMs, maxFrames, maxEncoderReads);
        }, Qt::QueuedConnection);

    const QString prefix = QString("tracking%1.Realtime.").arg(selectedEncoderID);
    VariableManager::instance().updateBatchScoped(ProjectName, {
        {prefix + "PublishIntervalMs", publishMs},
        {prefix + "VisionStaleMs", visionStaleMs},
        {prefix + "EncoderStaleMs", encoderStaleMs},
        {prefix + "FrameTimeoutMs", frameTimeoutMs},
        {prefix + "MaxPendingFrames", maxFrames},
        {prefix + "MaxPendingEncoderReads", maxEncoderReads}
    }, VariableManager::Persistence::Persistent);
    VariableManager::instance().scheduleSave();
}

void RobotWindow::CalculateMappingMatrixTool()
{
    if (m_pointToolController) {
        if (m_pointToolController->calculateMappingMatrix())
            emit GotMappingMatrix(m_currentMappingMatrix);
    }
}

void RobotWindow::CalculatePointMatrixTool()
{
    if (m_pointToolController) {
        m_pointToolController->calculatePerspectiveMatrix();
    }
}

void RobotWindow::CalculateTestPoint()
{
    if (m_pointToolController) {
        m_pointToolController->calculateTestPoint();
    }
}

void RobotWindow::CalculateVector()
{
    if (m_pointToolController) {
        m_pointToolController->calculateVector();
    }
}

void RobotWindow::UpdateTestPoint(QVector3D testPoint)
{
    if (m_pointToolController) {
        m_pointToolController->updateTestPoint(testPoint);
    }
}

void RobotWindow::MoveTestTrackingPoint()
{
    if (m_pointToolController) {
        m_pointToolController->moveTestTrackingPoint();
    }
}

void RobotWindow::ClearDetectObjects()
{
    int id = ui->cbTrackingThreadForCamera->currentIndex();
    QMetaObject::invokeMethod(TrackingManagerInstance->Trackings[id], "ClearTrackedObjects", Qt::QueuedConnection);
    VariableManager::instance().removeVarScoped(ProjectName, ui->leDetectingObjectListName->text());

    QTimer::singleShot(300, [this](){
        ui->pbCapture->clicked();
    });
}

QString RobotWindow::boldKey(QString key, QString htmlText)
{
	int keyOrder = htmlText.indexOf(key);

	if (keyOrder > -1)
	{
		htmlText = htmlText.replace(key, QString("<span style = \" font-weight:600;\">") + key + "</span>");
	}

	return htmlText;
}

QString RobotWindow::boldPlusKey(QString key, QString plus, QString htmlText)
{
	int keyOrder = htmlText.indexOf(key);

	if (keyOrder > -1)
	{
		htmlText = htmlText.replace(key, QString("<span style = \" font-weight:600;") + plus + "\">" + key + "</span>");
	}

	return htmlText;
}

QString RobotWindow::italyKey(QString key, QString htmlText)
{
	int keyOrder = htmlText.indexOf(key);

	if (keyOrder > -1)
	{
		htmlText = htmlText.replace(key, QString("<span style=\" font - style:italic; \">") + key + "</span>");
	}

	return htmlText;
}

QString RobotWindow::replaceHtmlSection(QString start, int offset, int maxlen, QString finish, QString beforeSection, QString afterSection, QString htmlText)
{
	int beginKey = -1;
	int endKey = 0;

	beginKey = htmlText.indexOf(start);

	while (beginKey > -1)
	{
		if (finish != "&&&")
		{
			endKey = htmlText.indexOf(finish, beginKey);
		}
		else
		{
			endKey = beginKey + 1;
			while (htmlText.at(endKey).isLetterOrNumber())
			{
				endKey++;
			}
		}

		QString cmtSentence = htmlText.mid(beginKey + offset, endKey - beginKey - offset);
		QString cmtSentenceAfter = beforeSection + cmtSentence + afterSection;
		if (cmtSentence.length() < maxlen)
			htmlText = htmlText.replace(beginKey + offset, endKey - beginKey - offset, cmtSentenceAfter);
		int panOrder = htmlText.indexOf("</p>", beginKey + cmtSentenceAfter.length());
		beginKey = htmlText.indexOf(start, panOrder);
	}
	return htmlText;
}

bool RobotWindow::openConnectionDialog(QSerialPort * comPort, QTcpSocket* socket, QPushButton* connectButton, QLabel* comNameInfo)
{
    if (comPort == NULL)
        return false;

	if (connectButton->text() == "Disconnect")
	{
		if (comPort->isOpen())
		{
			comPort->close();
		}
		if (socket->isOpen())
		{
			socket->close();
		}

		connectButton->setText("Connect");
        comNameInfo->setText("");
		return false;
	}

	QStringList connectionItems;
	connectionItems.append("COM");
	connectionItems.append("WIFI");
	bool ok;

	QString connectionType = QInputDialog::getItem(nullptr, tr("Connection"), tr("Type:"), connectionItems, 0, false, &ok);

	if (ok)
	{
		if (connectionType == "Socket")
		{
			bool ok2;
			QString address = QInputDialog::getText(nullptr, tr("Socket Address"), tr("IP:PORT"), QLineEdit::Normal, "192.168.1.12:80", &ok2);

			if (address.indexOf(':') > -1)
			{
				QString ip = address.split(':').at(0);
				QString Port = address.split(':').at(1);
				socket->connectToHost(QHostAddress(ip), Port.toInt());

				if (socket->open((QIODevice::ReadWrite)) == true)
				{
					connectButton->setText("Disconnect");
					return true;
				}
			}

		}
		else if (connectionType == "COM")
		{
			QStringList items;

			Q_FOREACH(QSerialPortInfo portInfo, QSerialPortInfo::availablePorts())
			{
                QSerialPort serial(portInfo);
                if(serial.open(QIODevice::ReadWrite))
                {
                    items << portInfo.portName() + " - " + portInfo.description();
                    serial.close();
                }
			}

			bool ok;
			QString item = QInputDialog::getItem(nullptr, tr("Serial Connection"), tr("Serial Ports:"), items, 0, false, &ok);
            QString comName = item.mid(0, item.indexOf(" - "));

			if (ok && !item.isEmpty())
			{
				bool ok2;
				QString baudrate = QInputDialog::getText(nullptr, tr("Select Baudrate"), tr("Baudrate:"), QLineEdit::Normal, "115200", &ok2);
				if (ok2 && !baudrate.isEmpty())
				{
                    comPort->setPortName(comName);
					comPort->setBaudRate(baudrate.toInt());

					if (comPort->open((QIODevice::ReadWrite)) == true)
					{
						//QMessageBox::information(this, "Noti", "Connected");

						connectButton->setText("Disconnect");

                        comNameInfo->setText(comName);

						return true;
					}
				}
			}
		}
	}

	return false;
}

void RobotWindow::UpdateTermite(QString device, QString mess, int direction)
{
    QString selectedTermite = ui->cbDeviceSender->currentText().toLower();
    if (!selectedTermite.contains("software") && !device.contains(selectedTermite))
        return;

    QString msg = "";

    if (direction == 0)
        msg = QString("%1 << %2").arg(device).arg(mess);
    else
        msg = QString("%1 >> %2").arg(device).arg(mess);

    if (!msg.endsWith(QLatin1Char('\n')))
        msg += QLatin1Char('\n');

    UpdateTermite(msg);
}

void RobotWindow::UpdateTermite(QString mess)
{
    if (ui->teDebug->document()->blockCount() > 200)
        ui->teDebug->setText("");

    ui->teDebug->moveCursor (QTextCursor::End);
    ui->teDebug->insertPlainText(mess);
    ui->teDebug->moveCursor(QTextCursor::End);
}

void RobotWindow::interpolateCircle()
{
	float r = 120;
	int resolution = 120;
	float raMinAngle;
	int xO = 0;
	int yO = 0;
	int x;
	int y;
	float raAngle;
	QString gcode;

	raMinAngle = qDegreesToRadians(360.0f / resolution);

	for (int i = 0; i < resolution; i++)
	{
		raAngle = raMinAngle * i;
		x = xO + r * qCos(raAngle);
		y = yO + r * qSin(raAngle);
		gcode += QString("G01 X") + QString::number(x) + " Y" + QString::number(y) + "\n";
	}

	ui->pteGcodeArea->setPlainText(gcode);
}

void RobotWindow::makeEffectExample()
{
	QCursor cursorTarget = QCursor(QPixmap("icon/Zoom In_16px.png"));
    ui->lbDrawingArea->setCursor(cursorTarget);
}

QString RobotWindow::checkAndCreateDir(const QString &path)
{
    QString appDirPath = QCoreApplication::applicationDirPath();
    QDir imagesDir(appDirPath + "/Images");

    if (imagesDir.exists()) {
    return imagesDir.absolutePath();  // Return absolute path if it exists
    }

    // The directory doesn't exist, create it.
    bool success = imagesDir.mkdir(".");
    if (!success) {
    return QString(); // Return an empty string if creation fails
    }

    return imagesDir.absolutePath();  // Return absolute path after creation

}

bool RobotWindow::saveImageWithUniqueName(const cv::Mat &image, const QString &dirPath) {
  // Check if the directory exists, create if not.
  if (!QDir(dirPath).exists()) {
    QDir().mkdir(dirPath);
  }

  // Generate a unique filename with increasing number.
  int count = 1;
  QString fileName;
  do {
    fileName = QString("%1/%2.png").arg(dirPath).arg(count);
    count++;
  } while (QFile::exists(fileName));

  // Save the image.
  bool success = cv::imwrite(fileName.toStdString(), image);


  QListWidgetItem* item = new QListWidgetItem(ui->lwImageList);
  // T�ch t�n ?nh t? fileName
    QString imageName = QFileInfo(fileName).fileName();
  item->setText(imageName);
  item->setData(Qt::UserRole, fileName);
  QPixmap pixmap(fileName);
  item->setIcon(pixmap.scaled(QSize(64, 64), Qt::KeepAspectRatio));

  return success;
}

void RobotWindow::loadImages(const QString &dirPath, QListWidget *lwImageList)
{
    if (!QDir(dirPath).exists()) {
    return;
    }

    lwImageList->clear();

      QDir dir(dirPath);
      foreach (const QFileInfo& fileInfo, dir.entryInfoList()) {
        if (!fileInfo.isDir()) {
          QListWidgetItem* item = new QListWidgetItem(lwImageList);

          QString fileName = fileInfo.fileName();

          item->setText(fileName);

          item->setData(Qt::UserRole, fileInfo.absoluteFilePath());

           QPixmap pixmap(fileInfo.absoluteFilePath());
           item->setIcon(pixmap.scaled(QSize(64, 64), Qt::KeepAspectRatio));
        }
      }
}

void RobotWindow::onImageItemClicked(QListWidgetItem *item)
{
    QString imagePath = item->data(Qt::UserRole).toString();

    // Hi?n th? ?nh t? imagePath tr�n c?a s? ImageLabel,
    // khi ngu?i d�ng ch?n m?t ?nh kh�c th� ?nh du?c load v�o c?a s? d�
    // Khi ngu?i d�ng t?t th� x�a c?a s? d�


    if (ImageLabel == NULL)
    {
        ImageLabel = new QLabel();
        ImageLabel->setWindowTitle("Image Viewer");
        ImageLabel->setAttribute(Qt::WA_DeleteOnClose);
        ImageLabel->show();
    }

    ImageLabel->hide();

    ImageLabel->setPixmap(QPixmap(imagePath));
    // Ch?nh c?a s? ImageLabel sao cho v?a v?i ?nh
    ImageLabel->adjustSize();
    //Hi?n th? c?a s? ImageLabel (QLabel) tr�n c?a s? ch�nh
    ImageLabel->show();;
}

void RobotWindow::pastePointValues(QLineEdit *leX, QLineEdit *leY, QLineEdit *leZ)
{
    QClipboard *clipboard = QApplication::clipboard();
    QString data = clipboard->text();
    // data = "%1, %2, %3"
    QStringList list = data.split(", ");

    if (list.count() < 2)
        return;

    if (list.count() == 2 || leZ == NULL )
    {
        QString x = list[0];
        QString y = list[1];

        leX->setText(QString::number(x.toFloat()));
        leY->setText(QString::number(y.toFloat()));
    }
    else if (leZ != NULL)
    {
        QString x = list[0];
        QString y = list[1];
        QString z = list[2];

        leX->setText(QString::number(x.toFloat()));
        leY->setText(QString::number(y.toFloat()));
        leZ->setText(QString::number(z.toFloat()));
    }
}

void RobotWindow::pastePointValues(QLineEdit *lePoint)
{
    QString x = ui->leX->text();
    QString y = ui->leY->text();
    QString z = ui->leZ->text();

    // convert x, y z to text "x,y,z"
    QString pointText = QString("%1, %2, %3").arg(x).arg(y).arg(z);
    lePoint->setText(pointText);
}

void RobotWindow::sendGcode(QString prefix, QString para1, QString para2)
{
    if (para1 != "")
        prefix += " ";
    if (para2 != "")
        para1 += " ";

    emit Send(DeviceManager::ROBOT, prefix + para1 + para2);
}

QObject* RobotWindow::getObjectByName(QObject* parent, QString name)
{
    QObjectList objList = parent->children();

    Q_FOREACH(QObject* obj, objList)
    {
        if (obj->objectName() == name)
            return obj;
    }

    return NULL;
}

void RobotWindow::initInputValueLabels()
{
    lbInputValues = new QList<QLabel*>();

    lbInputValues->append(ui->lbI0Value);
    lbInputValues->append(ui->lbI1Value);
    lbInputValues->append(ui->lbI2Value);
    lbInputValues->append(ui->lbI3Value);
    lbInputValues->append(ui->lbIxValue);

    lbInputValues->append(ui->lbA0Value);
    lbInputValues->append(ui->lbA1Value);
    lbInputValues->append(ui->lbAxValue);
}

void RobotWindow::plugValue(QLineEdit *le, float value)
{
    le->setText(QString::number(le->text().toFloat() + value));
}

bool RobotWindow::isItemExit(QListWidget *lw, QString item)
{
    bool itemExists = false;
    for (int i = 0; i < lw->count(); ++i) {
        if (lw->item(i)->text() == item) {
            itemExists = true;
            break;
        }
    }

    return itemExists;
}

int RobotWindow::getIDfromName(QString fullName)
{
    QStringList idParts = fullName.split(QRegularExpression("[^\\d]+"), Qt::SkipEmptyParts);
    QString id = idParts.isEmpty() ? QString() : idParts.last();
    return id.toInt();
}

QString RobotWindow::getModelPath()
{
    // 1. Ki?m tra t? setting tru?c
    QSettings settings;
    QString savedModelPath = settings.value("ExternalScript/ModelPath", "").toString();
    if (!savedModelPath.isEmpty() && QFile::exists(savedModelPath)) {
        return savedModelPath;
    }

    // 2. T? d?ng detect t? project folder
    QStringList possiblePaths = {
        "models/best.pt",           // Relative to app directory
        "models/yolov8n.pt",        // Common YOLO model
        "models/model.pt",          // Generic model name
        "script-example/best.pt",   // In script example folder
        "../models/best.pt",        // Parent directory
        "./best.pt"                 // Current directory
    };

    QString appDirPath = QCoreApplication::applicationDirPath();

    for (const QString& relativePath : possiblePaths) {
        QString fullPath = QDir(appDirPath).absoluteFilePath(relativePath);
        if (QFile::exists(fullPath)) {
            qDebug() << "Found model at:" << fullPath;
            return fullPath;
        }
    }

    // 3. Fallback - return empty ho?c default path
    qDebug() << "No model file found, using default path";
    return "models/best.pt"; // Default fallback
}

void RobotWindow::OpenLoadingPopup()
{
    lbLoadingPopup->show();
    mvLoadingPopup->start();
}

void RobotWindow::CloseLoadingPopup()
{
    lbLoadingPopup->hide();
    mvLoadingPopup->stop();
}

#ifdef Q_OS_WIN
    #ifdef JOY_STICK

void RobotWindow::ProcessJoystickButton(const QJoystickButtonEvent& event)
{
//    SoftwareLog(QString::number(event.button) + ": " + ((event.pressed == true)?"1":"0") + "\n");

    if (event.pressed == true)
    {
        int index = ui->cbDivision->currentIndex();

        switch (event.button)
        {
            case 1:
                ui->cbD0->click();
                break;
            case 2:
                ui->cbDx->click();
                break;
            case 9:
                ui->pbHome->click();
                break;
            case 4:
                ui->pbUp->click();
                break;

            case 5:
                index++;
                if (index == ui->cbDivision->count())
                    index = 0;
                ui->cbDivision->setCurrentIndex(index);
                break;

            case 6:
                ui->pbDown->click();
                break;

            case 7:
                index = ui->cbDivision->currentIndex();
                index--;
                if (index < 0)
                        index = ui->cbDivision->count();
                ui->cbDivision->setCurrentIndex(index);
                break;
            case 10:
//                AddGcodeLine();
                break;
        }
    }
}

void RobotWindow::ProcessJoystickAxis(const QJoystickAxisEvent &event)
{
    if (abs(event.value) < 0.2f)
        return;
    SoftwareLog(QString::number(event.axis) + ": " + QString::number(event.value) + "\n");

    switch(event.axis)
    {
        case 0:
            MoveRobot("X", event.value);
            break;
        case 1:
            MoveRobot("Y", -event.value);
            break;
        case 2:
            break;
        case 3:
            MoveRobot("Z", -event.value);
            break;
    }

}

void RobotWindow::ProcessJoystickPOV(const QJoystickPOVEvent &event)
{
//    SoftwareLog(QString::number(event.pov) + ": " + QString::number(event.angle) + "\n");

    switch (event.angle)
    {
        case 0:
            ui->pbForward->click();
            break;
        case 90:
            ui->pbRight->click();
            break;
        case 180:
            ui->pbBackward->click();
            break;
        case 270:
            ui->pbLeft->click();
            break;
    }
}

void RobotWindow::CheckSettingsSpeed()
{
    QElapsedTimer elapse;
    elapse.start();

    QVector<Object> objects;

    for (int counter = 0; counter < 1000; counter++)
    {
//        VariableManager::instance().updateVar(QString("ObjectTests.%1.X").arg(counter), 12);
//        VariableManager::instance().updateVar(QString("ObjectTests.%1.Y").arg(counter), 143);
//        VariableManager::instance().updateVar(QString("ObjectTests.%1.W").arg(counter), 21);
//        VariableManager::instance().updateVar(QString("ObjectTests.%1.L").arg(counter), 33);
//        VariableManager::instance().updateVar(QString("ObjectTests.%1.A").arg(counter), 100);

        Object object;
        object.X.Real = 34;
        object.Y.Real =33;
        object.Height.Real = 34;
        object.Width.Real = 34;
        object.Angle.Real = 21;

        objects.append(object);
    }

//    qDebug() << "var" << elapse.elapsed();
}
    #endif
#endif

void RobotWindow::MaximizeTab(int index)
{
    QTabWidget* selectedTabWidget = qobject_cast<QTabWidget*>(sender());

    bool isFull = false;

    if (FullDisplayLayout->count() > 0)
    {
        isFull = true;
    }

    if (isFull == false)
    {
        FullDisplayLayout->addWidget(selectedTabWidget);
        MainWindowStackedWidget->setCurrentWidget(FullDisplayPage);
    }
    else
    {
        if (selectedTabWidget == ui->twDevices)
        {
            ui->GeometryTabManagerLayout->addWidget(selectedTabWidget);
        }
        if (selectedTabWidget == ui->twModule)
        {
            ui->ModuleTabManagerLayout->addWidget(selectedTabWidget);
        }

        MainWindowStackedWidget->setCurrentWidget(MainWindowPage);
    }
}

void RobotWindow::OpenCameraWindow()
{
    if (ImageViewerWindow == NULL)
    {
        ImageViewerWindow = new QWidget();
    }
    ui->fImageViewer->setParent(ImageViewerWindow);
    ImageViewerWindow->show();
}

void RobotWindow::ProcessUIEvent()
{
    if (ImageViewerWindow != NULL && ImageViewerWindow->isHidden() && ui->fImageViewer->parent() == ImageViewerWindow)
    {
        ui->vlImageViewer->addWidget(ui->fImageViewer);
    }

    if (ui->cbAutoUpdateObjectsDisplay->currentIndex() == 1)
    {
        UpdateObjectsToView();
    }
}

bool RobotWindow::isRobotParametersValid() const
{
    return !RobotParameters.isEmpty() && RbID >= 0 && RbID < RobotParameters.size();
}

RobotPara RobotWindow::getSafeRobotParameters() const
{
    if (isRobotParametersValid()) {
        return RobotParameters[RbID];
    }
    return RobotPara(); // Return default-constructed RobotPara if not valid
}

void RobotWindow::handleLogMessage(QString message)
{
    // Display log message in software log with GScript prefix
    QString logEntry = QString("[GScript] %1").arg(message);
    RunJournal::append(ProjectName, "program.log", {{"message", message.left(6000)}});
    SoftwareLog(logEntry);
}

void RobotWindow::paintEvent(QPaintEvent *event)
{
    QMainWindow::paintEvent(event); // G?i h�m co b?n

//    int elapsed = performanceTimer.elapsed(); // L?y th?i gian d� tr�i qua t? l?n cu?i
//    qDebug() << "Th?i gian gi?a hai l?n g?i paintEvent:" << elapsed << "milliseconds";
//    performanceTimer.restart(); // Kh?i d?ng l?i timer cho l?n g?i k? ti?p
}

QString RobotWindow::getDevicePrefix(const QString& deviceType, int id) const
{
    QString key = deviceType + QString::number(id);
    return getCachedPrefix(key);
}

QString RobotWindow::getSelectedDevicePrefix(const QString& deviceType) const
{
    QString deviceName;
    if (deviceType == "Conveyor")
        deviceName = ui->cbSelectedConveyor->currentText();
    else if (deviceType == "Encoder")
        deviceName = ui->cbSelectedEncoder->currentText();
    else if (deviceType == "Detecting")
        deviceName = ui->cbSelectedDetecting->currentText();
    else if (deviceType == "Tracking")
        deviceName = ui->cbSelectedTracking->currentText();
    else
        deviceName = deviceType;

    QString key = deviceType + "_" + deviceName;
    return getCachedPrefix(key);
}

QString RobotWindow::getCachedPrefix(const QString& key) const
{
    if (m_prefixCache.contains(key))
        return m_prefixCache[key];

    QString prefix = ProjectName + "." + key + ".";
    m_prefixCache[key] = prefix;
    return prefix;
}

void RobotWindow::updateVariableOptimized(const QString& key, const QVariant& value)
{
    if (key.isEmpty())
        return;

    // Add to pending updates for batching
    m_pendingUpdates[key] = value;
    scheduleBatchUpdate();
}

void RobotWindow::updateVariablesOptimized(const QHash<QString, QVariant>& variables)
{
    if (variables.isEmpty())
        return;

    // Add all to pending updates
    for (auto it = variables.begin(); it != variables.end(); ++it)
    {
        m_pendingUpdates[it.key()] = it.value();
    }
    scheduleBatchUpdate();
}

void RobotWindow::batchUpdateVariables(const QString& prefix, const QHash<QString, QVariant>& variables)
{
    if (variables.isEmpty())
        return;

    for (auto it = variables.begin(); it != variables.end(); ++it)
    {
        QString fullKey = prefix + it.key();
        m_pendingUpdates[fullKey] = it.value();
    }
    scheduleBatchUpdate();
}

QVariant RobotWindow::getVariableOptimized(const QString& key, const QVariant& defaultValue) const
{
    if (key.isEmpty())
        return defaultValue;

    return m_variableManager->getVarScoped(ProjectName, key, defaultValue);
}

void RobotWindow::scheduleBatchUpdate()
{
    if (!m_batchUpdateTimer->isActive())
        m_batchUpdateTimer->start();
}

void RobotWindow::processBatchUpdates()
{
    if (m_pendingUpdates.isEmpty())
        return;

    // Commit the whole UI/device change with one lock acquisition.
    m_variableManager->updateBatchScoped(ProjectName, m_pendingUpdates);
    m_pendingUpdates.clear();
}

void RobotWindow::flushPendingUpdates()
{
    if (m_batchUpdateTimer->isActive())
        m_batchUpdateTimer->stop();
    processBatchUpdates();
}



// ===========================================
// OBJECT TABLE CONTEXT MENU METHODS
// ===========================================

void RobotWindow::initObjectTableContextMenu()
{
    // Set context menu policy for table view
    ui->tvObjectTable->setContextMenuPolicy(Qt::CustomContextMenu);

    // Connect context menu signal
    connect(ui->tvObjectTable, &QTableView::customContextMenuRequested,
            this, &RobotWindow::showObjectTableContextMenu);

    // Create context menu actions
    actionCopyCellValue = new QAction("Copy Cell Value", this);
    actionCopyCellValue->setShortcut(QKeySequence::Copy);
    connect(actionCopyCellValue, &QAction::triggered, this, &RobotWindow::copyCellValue);

    actionCopyRowData = new QAction("Copy Row Data", this);
    actionCopyRowData->setShortcut(QKeySequence("Ctrl+Shift+C"));
    connect(actionCopyRowData, &QAction::triggered, this, &RobotWindow::copyRowData);

    actionGoToObject = new QAction("Go to Object", this);
    actionGoToObject->setShortcut(QKeySequence("Ctrl+G"));
    connect(actionGoToObject, &QAction::triggered, this, &RobotWindow::goToObject);

    actionTogglePickedStatus = new QAction("Toggle Picked Status", this);
    actionTogglePickedStatus->setShortcut(QKeySequence("Ctrl+P"));
    connect(actionTogglePickedStatus, &QAction::triggered, this, &RobotWindow::togglePickedStatus);

    actionDeleteObject = new QAction("Delete Object", this);
    actionDeleteObject->setShortcut(QKeySequence::Delete);
    connect(actionDeleteObject, &QAction::triggered, this, &RobotWindow::deleteObject);

    actionShowObjectDetails = new QAction("Show Details", this);
    actionShowObjectDetails->setShortcut(QKeySequence("Ctrl+I"));
    connect(actionShowObjectDetails, &QAction::triggered, this, &RobotWindow::showObjectDetails);

    actionExportObjectData = new QAction("Export Object Data", this);
    actionExportObjectData->setShortcut(QKeySequence("Ctrl+E"));
    connect(actionExportObjectData, &QAction::triggered, this, &RobotWindow::exportObjectData);

    // Add actions to table view for keyboard shortcuts
    ui->tvObjectTable->addAction(actionCopyCellValue);
    ui->tvObjectTable->addAction(actionCopyRowData);
    ui->tvObjectTable->addAction(actionGoToObject);
    ui->tvObjectTable->addAction(actionTogglePickedStatus);
    ui->tvObjectTable->addAction(actionDeleteObject);
    ui->tvObjectTable->addAction(actionShowObjectDetails);
    ui->tvObjectTable->addAction(actionExportObjectData);
}

void RobotWindow::showObjectTableContextMenu(const QPoint& pos)
{
    QModelIndex index = ui->tvObjectTable->indexAt(pos);
    if (!index.isValid())
        return;

    // Store the context menu index for use in actions
    contextMenuIndex = index;
    contextObjectUID = ObjectModel->data(ObjectModel->index(index.row(), 0)).toInt();
    contextTrackingID = ui->cbSelectedTracking->currentIndex();

    // Create and show context menu
    QMenu contextMenu(this);

    // Add actions to menu
    contextMenu.addAction(actionCopyCellValue);
    contextMenu.addAction(actionCopyRowData);
    contextMenu.addSeparator();
    contextMenu.addAction(actionGoToObject);
    contextMenu.addAction(actionTogglePickedStatus);
    contextMenu.addSeparator();
    contextMenu.addAction(actionDeleteObject);
    contextMenu.addSeparator();
    contextMenu.addAction(actionShowObjectDetails);
    contextMenu.addAction(actionExportObjectData);

    // Update action states based on selection
    bool hasSelection = index.isValid();
    actionCopyCellValue->setEnabled(hasSelection);
    actionCopyRowData->setEnabled(hasSelection);
    actionGoToObject->setEnabled(hasSelection);
    actionTogglePickedStatus->setEnabled(hasSelection && m_cellSupervisor->activeOwners().isEmpty());
    actionDeleteObject->setEnabled(hasSelection && m_cellSupervisor->activeOwners().isEmpty());
    actionShowObjectDetails->setEnabled(hasSelection);
    actionExportObjectData->setEnabled(hasSelection);

    // Show context menu
    contextMenu.exec(ui->tvObjectTable->mapToGlobal(pos));
}

void RobotWindow::copyCellValue()
{
    if (!contextMenuIndex.isValid())
        return;

    QVariant data = ObjectModel->data(contextMenuIndex);
    QString text = data.toString();

    QApplication::clipboard()->setText(text);

    // Show status message
    UpdateTermite(QString("Copied cell value: %1").arg(text));
}

void RobotWindow::copyRowData()
{
    if (!contextMenuIndex.isValid())
        return;

    int row = contextMenuIndex.row();
    QStringList rowData;

    // Get data from all columns in the row
    for (int col = 0; col < ObjectModel->columnCount(); ++col)
    {
        QModelIndex index = ObjectModel->index(row, col);
        QVariant data = ObjectModel->data(index);
        rowData << data.toString();
    }

    // Create formatted string
    QString text = rowData.join("\t"); // Tab-separated for easy pasting into spreadsheet

    QApplication::clipboard()->setText(text);

    // Show status message
    UpdateTermite(QString("Copied row data: %1 values").arg(rowData.size()));
}

void RobotWindow::goToObject()
{
    if (!contextMenuIndex.isValid())
        return;

    int row = contextMenuIndex.row();

    // Get object coordinates
    QModelIndex xIndex = ObjectModel->index(row, 2); // X column
    QModelIndex yIndex = ObjectModel->index(row, 3); // Y column
    QModelIndex angleIndex = ObjectModel->index(row, 7); // Angle column

    if (!xIndex.isValid() || !yIndex.isValid() || !angleIndex.isValid())
        return;

    float x = ObjectModel->data(xIndex).toFloat();
    float y = ObjectModel->data(yIndex).toFloat();
    float angle = ObjectModel->data(angleIndex).toFloat();

    // Move robot to object position
    MoveRobotFollowObject(x, y, angle);

    // Show status message
    UpdateTermite(QString("Moving to object at position: X=%1, Y=%2, Angle=%3").arg(x).arg(y).arg(angle));
}

void RobotWindow::togglePickedStatus()
{
    if (contextObjectUID < 0 || contextTrackingID < 0 || contextTrackingID >= TrackingManagerInstance->Trackings.size() ||
        !m_cellSupervisor->activeOwners().isEmpty()) return;
    auto* tracking = TrackingManagerInstance->Trackings.at(contextTrackingID);
    const int uid = contextObjectUID;
    bool changed = false;
    auto mutate = [&] {
        for (const auto& object : tracking->getTrackedObjectsCopy())
            if (object.uid == uid) { changed = tracking->OperatorSetPickedByUID(uid, !object.isPicked); break; }
    };
    if (tracking->thread() == QThread::currentThread()) mutate();
    else QMetaObject::invokeMethod(tracking, mutate, Qt::BlockingQueuedConnection);
    UpdateTermite(changed ? tr("Object %1 updated").arg(uid) : tr("Object %1 is leased or no longer available").arg(uid));
}

void RobotWindow::deleteObject()
{
    if (contextObjectUID < 0 || contextTrackingID < 0 || contextTrackingID >= TrackingManagerInstance->Trackings.size() ||
        !m_cellSupervisor->activeOwners().isEmpty()) return;
    const int uid = contextObjectUID;
    auto* tracking = TrackingManagerInstance->Trackings.at(contextTrackingID);
    if (QMessageBox::question(this, tr("Delete object"), tr("Delete object %1?").arg(uid)) != QMessageBox::Yes) return;
    if (!m_cellSupervisor->activeOwners().isEmpty()) return;
    bool removed = false;
    auto mutate = [&] { removed = tracking->OperatorDeleteByUID(uid); };
    if (tracking->thread() == QThread::currentThread()) mutate();
    else QMetaObject::invokeMethod(tracking, mutate, Qt::BlockingQueuedConnection);
    UpdateTermite(removed ? tr("Object %1 deleted").arg(uid) : tr("Object %1 is leased or no longer available").arg(uid));
}

void RobotWindow::showObjectDetails()
{
    if (!contextMenuIndex.isValid())
        return;

    int row = contextMenuIndex.row();

    // Get all object data
    QStringList details;
    QStringList headers;

    // Get headers
    for (int col = 0; col < ObjectModel->columnCount(); ++col)
    {
        headers << ObjectModel->headerData(col, Qt::Horizontal).toString();
    }

    // Get row data
    for (int col = 0; col < ObjectModel->columnCount(); ++col)
    {
        QModelIndex index = ObjectModel->index(row, col);
        QVariant data = ObjectModel->data(index);
        details << QString("%1: %2").arg(headers[col]).arg(data.toString());
    }

    // Show details dialog
    QMessageBox msgBox;
    msgBox.setIcon(QMessageBox::Information);
    msgBox.setWindowTitle(QString("Object Details - Row %1").arg(row + 1));
    msgBox.setText(details.join("\n"));
    msgBox.setStandardButtons(QMessageBox::Ok);
    msgBox.exec();
}

void RobotWindow::exportObjectData()
{
    if (!contextMenuIndex.isValid())
        return;

    // Get save file path
    QString fileName = QFileDialog::getSaveFileName(this,
        "Export Object Data",
        QString("object_data_%1.csv").arg(QDateTime::currentDateTime().toString("yyyyMMdd_hhmmss")),
        "CSV Files (*.csv);;Text Files (*.txt)");

    if (fileName.isEmpty())
        return;

    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        QMessageBox::warning(this, "Export Error", "Could not open file for writing.");
        return;
    }

    QTextStream stream(&file);

    // Write headers
    QStringList headers;
    for (int col = 0; col < ObjectModel->columnCount(); ++col)
    {
        headers << ObjectModel->headerData(col, Qt::Horizontal).toString();
    }
    stream << headers.join(",") << "\n";

    // Write all rows
    for (int row = 0; row < ObjectModel->rowCount(); ++row)
    {
        QStringList rowData;
        for (int col = 0; col < ObjectModel->columnCount(); ++col)
        {
            QModelIndex index = ObjectModel->index(row, col);
            QVariant data = ObjectModel->data(index);
            rowData << data.toString();
        }
        stream << rowData.join(",") << "\n";
    }

    file.close();

    UpdateTermite(QString("Object data exported to: %1").arg(fileName));
}

void RobotWindow::Jogging(QString direction, bool isMove)
{
    float step = RobotParameters[RbID].Step;
    if (isMove == false)
    {
        step = 0;
    }

    if (direction.contains("left"))
    {
        //format: jogging (step, 0, 0)
        emit Send(DeviceManager::ROBOT, QString("jogging (%1, 0, 0)").arg(-step));
    }
    else if (direction.contains("right"))
    {
        emit Send(DeviceManager::ROBOT, QString("jogging (%1, 0, 0)").arg(step));
    }
    else if (direction.contains("forward"))
    {
        emit Send(DeviceManager::ROBOT, QString("jogging (0, %1, 0)").arg(step));
    }
    else if (direction.contains("backward"))
    {
        emit Send(DeviceManager::ROBOT, QString("jogging (0, %1, 0)").arg(-step));
    }
    else if (direction.contains("up"))
    {
        emit Send(DeviceManager::ROBOT, QString("jogging (0, 0, %1)").arg(step));
    }
    else if (direction.contains("down"))
    {
        emit Send(DeviceManager::ROBOT, QString("jogging (0, 0, %1)").arg(-step));
    }
}

// ========== CONVEYOR VISUALIZATION IMPLEMENTATION ==========

void RobotWindow::setupConveyorVisualization()
{
    // Create conveyor visualization widget
    conveyorViz = new ConveyorVisualization(this);

    // Replace the placeholder widget in UI
    QWidget* placeholder = ui->wConveyorCanvas;
    if (placeholder && placeholder->parentWidget()) {
        QLayout* layout = placeholder->parentWidget()->layout();
        if (layout) {
            // Remove placeholder and add our visualization
            layout->removeWidget(placeholder);
            layout->addWidget(conveyorViz);
            placeholder->deleteLater();
        }
    }

    // Configure visualization bounds with (0,0) at center
    // X-axis: ±400mm (vertical in real world), Y-axis: ±800mm (horizontal conveyor)
    conveyorViz->setConveyorBounds(-400, 400, -800, 800);

    // Set conveyor direction along Y-axis (horizontal movement)
    conveyorViz->setConveyorDirection(QVector3D(0, 1, 0));  // Positive Y direction

    // Setup update timer to refresh visualization periodically
    // Reduced frequency to minimize performance impact
    QTimer* vizTimer = new QTimer(this);
    connect(vizTimer, &QTimer::timeout, this, &RobotWindow::updateConveyorVisualization);
    vizTimer->start(200); // Update every 200ms (5 FPS) - reduced from 100ms for better performance

    // Start conveyor animation AFTER everything is set up
    conveyorViz->startAnimation();

    SoftwareLog("Conveyor visualization setup completed");
}

void RobotWindow::updateConveyorVisualization()
{
    // Enhanced null checks to prevent crashes
    if (!conveyorViz) {
        return;
    }

    if (!TrackingManagerInstance) {
        // Clear visualization if no tracking manager
        conveyorViz->updateObjects(QVector<ObjectInfo>());
        return;
    }

    // Additional safety check for Trackings container
    if (TrackingManagerInstance->Trackings.isEmpty()) {
        // Clear visualization if no tracking instances
        conveyorViz->updateObjects(QVector<ObjectInfo>());
        return;
    }

    // Get objects from all tracking instances with minimal copying
    QVector<ObjectInfo> allObjects;
    allObjects.reserve(100); // Pre-allocate to avoid reallocations

    // Safe iteration with bounds checking
    int trackingCount = TrackingManagerInstance->Trackings.count();
    for (int i = 0; i < trackingCount; i++) {
        // Additional bounds check
        if (i >= TrackingManagerInstance->Trackings.size()) {
            break; // Safety exit if container changed during iteration
        }

        Tracking* tracking = TrackingManagerInstance->Trackings.at(i);
        if (tracking) {
            try {
                // Thread-safe copy of objects using public method
                QVector<ObjectInfo> trackingObjects = tracking->getTrackedObjectsCopy();

                // Only process if there are objects to avoid unnecessary operations
                if (!trackingObjects.isEmpty()) {
                    allObjects.append(trackingObjects);
                }
            } catch (...) {
                // Handle any exceptions during object copying
                qDebug() << "Warning: Exception occurred while copying tracking objects from instance" << i;
                continue;
            }
        }
    }

    // Only update visualization if objects changed or every few cycles
    static int updateCounter = 0;
    static int lastObjectCount = -1;

    bool forceUpdate = (++updateCounter % 5 == 0); // Force update every 5 cycles (1 second)
    bool objectsChanged = (allObjects.size() != lastObjectCount);

    if (forceUpdate || objectsChanged) {
        try {
            // Update visualization with all objects
            if (conveyorViz) { // Double-check conveyorViz is still valid
                conveyorViz->updateObjects(allObjects);
            }

            // Update object count display
            updateObjectCount();

            lastObjectCount = allObjects.size();
        } catch (...) {
            qDebug() << "Warning: Exception occurred during conveyor visualization update";
        }
    }
}

// ========== OBJECT MANAGEMENT IMPLEMENTATIONS ==========

void RobotWindow::AddObjectAtPosition()
{
    SoftwareLog("AddObjectAtPosition() called");

    // Check if TrackingManager is available
    if (!TrackingManagerInstance) {
        SoftwareLog("Error: TrackingManagerInstance is null");
        return;
    }

    if (TrackingManagerInstance->Trackings.isEmpty()) {
        SoftwareLog("Error: No tracking instances available");
        return;
    }

    // Get input values from the new UI controls
    float x = ui->leAddObjectX->text().isEmpty() ? 0.0f : ui->leAddObjectX->text().toFloat();
    float y = ui->leAddObjectY->text().isEmpty() ? 0.0f : ui->leAddObjectY->text().toFloat();
    float width = ui->leAddObjectWidth->text().toFloat();
    float height = ui->leAddObjectHeight->text().toFloat();

    // Validate inputs
    if (width <= 0) width = 20.0f;
    if (height <= 0) height = 40.0f;

    SoftwareLog(QString("Input values: x=%1, y=%2, w=%3, h=%4").arg(x).arg(y).arg(width).arg(height));

    // Get current tracking instance - use first available if cbSelectedTracking is empty
    int selectedEncoderID = ui->cbSelectedTracking->currentIndex();

    if (selectedEncoderID < 0 || selectedEncoderID >= TrackingManagerInstance->Trackings.count()) {
        SoftwareLog(QString("Warning: Selected tracking ID %1 invalid, using first tracking instance (0)").arg(selectedEncoderID));
        selectedEncoderID = 0;
    }

    // Create object at specified position
    QVector3D position(x, y, 0); // Z = 0 for 2D tracking

    // Random angle for variety
    std::random_device rd;
    std::default_random_engine generator(rd());
    std::uniform_int_distribution<int> distribution(-180, 180);
    int angle = distribution(generator);

    ObjectInfo object(-1, 0, position, width, height, angle); // UID will be assigned automatically

    // Add object to tracking instance
    QString listName = TrackingManagerInstance->Trackings.at(selectedEncoderID)->GetListName();
    SoftwareLog(QString("Adding object to tracking list: %1").arg(listName));

    TrackingManagerInstance->AddObjectToTracking(listName, object);

    SoftwareLog(QString("Object added at position (%1, %2) with size %3x%4mm to list '%5'")
                .arg(x).arg(y).arg(width).arg(height).arg(listName));
}

void RobotWindow::AddRandomObject()
{
    SoftwareLog("AddRandomObject() called - starting random object generation");

    // Check if TrackingManager is available
    if (!TrackingManagerInstance) {
        SoftwareLog("Error: TrackingManagerInstance is null");
        return;
    }

    if (TrackingManagerInstance->Trackings.isEmpty()) {
        SoftwareLog("Error: No tracking instances available");
        return;
    }

    // Generate random position within conveyor bounds
    std::random_device rd;  // Better seed
    std::default_random_engine generator(rd());
    std::uniform_real_distribution<float> xDist(-200, 200);  // X range
    std::uniform_real_distribution<float> yDist(-200, 200);  // Y range
    std::uniform_real_distribution<float> sizeDist(15, 50);  // Size range
    std::uniform_int_distribution<int> angleDist(-180, 180);

    float x = xDist(generator);
    float y = yDist(generator);
    float width = sizeDist(generator);
    float height = sizeDist(generator);
    int angle = angleDist(generator);

    SoftwareLog(QString("Generated random values: x=%1, y=%2, w=%3, h=%4, angle=%5")
                .arg(x, 0, 'f', 1).arg(y, 0, 'f', 1).arg(width, 0, 'f', 1).arg(height, 0, 'f', 1).arg(angle));

    // Update UI fields to show generated values
    ui->leAddObjectX->setText(QString::number(x, 'f', 1));
    ui->leAddObjectY->setText(QString::number(y, 'f', 1));
    ui->leAddObjectWidth->setText(QString::number(width, 'f', 1));
    ui->leAddObjectHeight->setText(QString::number(height, 'f', 1));

    // Get current tracking instance - use first available if cbSelectedTracking is empty
    int selectedEncoderID = ui->cbSelectedTracking->currentIndex();

    if (selectedEncoderID < 0 || selectedEncoderID >= TrackingManagerInstance->Trackings.count()) {
        SoftwareLog(QString("Warning: Selected tracking ID %1 invalid, using first tracking instance (0)").arg(selectedEncoderID));
        selectedEncoderID = 0;
    }

    // Create and add object
    QVector3D position(x, y, 0);
    ObjectInfo object(-1, 0, position, width, height, angle);

    QString listName = TrackingManagerInstance->Trackings.at(selectedEncoderID)->GetListName();
    SoftwareLog(QString("Adding object to tracking list: %1").arg(listName));

    TrackingManagerInstance->AddObjectToTracking(listName, object);

    SoftwareLog(QString("Random object added at (%1, %2) with size %3x%4mm to list '%5'")
                .arg(x, 0, 'f', 1).arg(y, 0, 'f', 1).arg(width, 0, 'f', 1).arg(height, 0, 'f', 1).arg(listName));
}

void RobotWindow::ClearAllTrackedObjects()
{
    // Clear objects from all tracking instances
    for (int i = 0; i < TrackingManagerInstance->Trackings.count(); i++) {
        QString listName = TrackingManagerInstance->Trackings.at(i)->GetListName();
        TrackingManagerInstance->ClearObjects(listName);
    }

    // Clear input fields
    ui->leAddObjectX->clear();
    ui->leAddObjectY->clear();

    SoftwareLog("All tracked objects cleared");
}

void RobotWindow::updateObjectCount()
{
    if (!TrackingManagerInstance || TrackingManagerInstance->Trackings.isEmpty()) {
        ui->lblObjectCount->setText("Objects: 0");
        return;
    }

    // Performance optimization: Cache object count to avoid frequent expensive operations
    static int cachedObjectCount = -1;
    static QElapsedTimer lastUpdateTime;

    // Only recalculate if enough time has passed (500ms minimum)
    if (!lastUpdateTime.isValid() || lastUpdateTime.elapsed() > 500) {
        int totalObjects = 0;

        // Count total objects across all tracking instances with safety checks
        int trackingCount = TrackingManagerInstance->Trackings.count();
        for (int i = 0; i < trackingCount; i++) {
            // Additional bounds check
            if (i >= TrackingManagerInstance->Trackings.size()) {
                break; // Safety exit if container changed during iteration
            }

            Tracking* tracking = TrackingManagerInstance->Trackings.at(i);
            if (tracking) {
                try {
                    // Use more efficient method if available, or cache the result
                    QVector<ObjectInfo> objects = tracking->getTrackedObjectsCopy();
                    totalObjects += objects.size();
                } catch (...) {
                    qDebug() << "Warning: Exception occurred while counting objects from tracking instance" << i;
                    continue;
                }
            }
        }

        // Only update UI if count actually changed
        if (totalObjects != cachedObjectCount) {
            ui->lblObjectCount->setText(QString("Objects: %1").arg(totalObjects));
            cachedObjectCount = totalObjects;
        }

        lastUpdateTime.restart();
    }
}
