#ifndef ROBOTWINDOW_H
#define ROBOTWINDOW_H

// ========== SYSTEM INCLUDES ==========
#include <stdio.h>
#include <random>
#include <memory>
class CellRecovery;
class QDoubleSpinBox;
class AutomationSetupDialog;
class AutomationWorkflowDialog;

// ========== QT INCLUDES ==========
#include <QObject>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QCheckBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLayout>
#include <QList>
#include <QMainWindow>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QModelIndex>
#include <QMovie>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPluginLoader>
#include <QPointer>
#include <QProcess>
#include <QRandomGenerator>
#include <QSettings>
#include <QSet>
#include <QStackedWidget>
#include <QTabWidget>
#include <QFileSystemModel>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QListWidget>
#include <QTableWidget>
#include <QVector3D>
#include <QHash>
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QtSvgWidgets/QSvgWidget>
#else
#include <QSvgWidget>
#endif
#include <QTextStream>
#include <QTimer>
#include <QTime>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QVersionNumber>
#include <qfiledialog.h>
#include <qmath.h>
#include "QtMatrixCompat.h"

// ========== OPENCV INCLUDES ==========
#include <opencv2/opencv.hpp>
#include <opencv2/highgui.hpp>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

// ========== PROJECT INCLUDES ==========
#include <SocketConnectionManager.h>
#include <UnityTool.h>
#include <FilterWindow.h>
#include <ImageUnity.h>
#include <GcodeReference.h>
#include <DrawingExporter.h>
#include <device/DeviceManager.h>
#include "device/camera.h"
#include "TrackingManager.h"
#include "ConveyorVisualization.h"
#include "ObjectInfo.h"
#include "PointTool.h"
#include "PointCalculator.h"
#include "PointToolController.h"
#include "InputValidator.h"
#include "sdk/DeltaXPlugin.h"
#include "SmartDialog.h"
#include "GcodeHighlighter.h"
#include "ObjectInfoModel.h"
#include "ImageProcessing.h"
#include "GcodeScript.h"
#include "GScriptAnalyzer.h"
#include "WorkerThreadGroup.h"
#include "ImagePipelineController.h"
#include "DeviceCommandBroker.h"
#include "CellSupervisor.h"
#include "CellController.h"

// ========== DEFINES AND CONSTANTS ==========
#define DEFAULT_BAUDRATE 115200
#define DEFAULT_FPS			2
#define DEFAULT_INTERVAL	1000/DEFAULT_FPS

//#define JOY_STICK

// ========== CONDITIONAL INCLUDES ==========
#ifdef Q_OS_WIN
    #ifdef JOY_STICK
        #include <QJoysticks.h>
    #endif
#endif

// ========== FORWARD DECLARATIONS ==========
class GcodeProgramManager;
class ObjectDetector;
class GcodeVariable;
class GcodeScript;
class SoftwareManager;
class PluginManager;
class QGroupBox;
class QToolButton;

namespace Ui {
    class RobotWindow;
}

// ========== MAIN CLASS DEFINITION ==========
class RobotWindow : public QMainWindow
{
	Q_OBJECT

public:
    // ========== CONSTRUCTORS/DESTRUCTORS ==========
    explicit RobotWindow(QWidget *parent = 0, QString projectName = "project0");
    ~RobotWindow() override;

    // ========== INITIALIZATION METHODS ==========

    void InitOtherThreadObjects();
	void InitEvents();
    void InitVariables();
    void InitSocketConnection();
    void InitObjectDetectingModule();
    void InitExternalVisionUI();
    void InitGcodeEditorModule();
    void InitGScriptHelp();
    void InitGScriptWorkspace();
    void InitControlPlane();
    void RestoreRobotMotionLimits();
    void ShowRobotMotionLimits();
    void InitUIController();
    void LoadPlugin();
    void InitScriptThread();
    void AddScriptThread();
    void ConnectDetectorScript(GcodeScript* script);
    void ConnectDetectorEncoder(Tracking* tracking);
    void LoadScriptThread();
    void InitTrackingThread();
    void AddTrackingThread();
    void LoadTrackingThread();
    void InitDefaultValue();

    // ========== SETTINGS MANAGEMENT ==========
    void LoadSettings();
    void LoadExternalDeviceSettings();
    void LoadRobotSettings();
    void LoadObjectDetectorSetting();
    void LoadDrawingSetting(QSettings* setting);
    void LoadPluginSetting(QSettings* setting);

    void prepareShutdown(bool final = false);
    bool prepareForDestruction(QString* error = nullptr, int timeoutMs = 2000);
    void saveWorkspace();
    void restoreStartupConnections();
    QJsonArray programSnapshot() const;
    void restorePrograms(const QJsonArray& programs);
    void SaveSettings(QSettings* setting);
    void SaveGeneralSettings(QSettings* setting);
    void SaveJoggingSettings(QSettings* setting);
    void Save2DSettings(QSettings* setting);
    void Save3DSettings(QSettings* setting);
    void SaveExternalDeviceSettings(QSettings* setting);
    void SaveTerminalSettings(QSettings* setting);
    void SaveGcodeEditorSettings(QSettings* setting);
    void SaveObjectDetectorSetting(QSettings* setting);
    void SaveDrawingSetting(QSettings* setting);
    void SavePluginSetting(QSettings* setting);

    // ========== UI MANAGEMENT ==========
    void SetID(QString id);
    void SetMainStackedWidgetAndPages(QStackedWidget* mainStack, QWidget* mainPage, QWidget* fullDisplayPage, QLayout* fullDisplayLayout);
    void SetSubStackedWidget(QStackedWidget* subStackedWidget);
    QWidget* GetWidget(QString name);
    QString GetRealNameWidget(QString name);
    QString GetRedefineNameWidget(QString name);
    QStringList GetShareDisplayWidgetNames();

    // ========== EVENT HANDLING ==========
    void DisablePositionUpdatingEvents();
    void EnablePositionUpdatingEvents();
    void closeEvent(QCloseEvent *event) override;

    // ========== PUBLIC MEMBER VARIABLES ==========
    SocketConnectionManager* ConnectionManager;
    DeviceManager* DeviceManagerInstance = nullptr;
    QNetworkAccessManager HttpManager;
    QProcess* ExternalScriptProcess;
    
    QList<GcodeScript*> GcodeScripts;
    QTimer* UIEvent;
    QString m_cleanGcodeText;
    int m_editorThreadIndex = -1;
    int baseFontSize;
    
    int RbID = 0;
    QVector<RobotPara> RobotParameters;
    QTimer* ShortcutKeyTimer;
    QTimer UpdateUITimer;
    bool isLoadingSettings = false;
    bool isCameraLoaded = false;  // Track camera state internally
    
    QString ProjectName = "project0";
    QString m_lastPositionVariableName;
    QString ProjectTitile = "Project 0";
    int DefaultBaudrate = DEFAULT_BAUDRATE;
    
    QStringList SentCommands;
    int SentCommandIndex = 0;
    
    ImageProcessing* ImageProcessingInstance;
    FilterWindow* ParameterPanel;
    QTimer* ConvenyorTimer;
    QWidget* ImageViewerWindow = NULL;
    Camera* CameraInstance;
    QThread* CameraThread;
    QTimer CameraTimer;
    QTimer CameraOpenTimeoutTimer;
    int cameraOpenRequestId = 0;
    bool isCameraOpenPending = false;
    
    TrackingManager* TrackingManagerInstance;
    ConveyorVisualization* conveyorViz;
    DrawingExporter* DeltaDrawingExporter;
    
    QLabel* lbLoadingPopup;
    QMovie *mvLoadingPopup;
	QAction* SelectedAction = NULL;
    
	float UIScale = 1;
    SmartDialog* CloseDialog;
    QStackedWidget* MainWindowStackedWidget;
    QWidget* MainWindowPage;
    QWidget* FullDisplayPage;
    QLayout* FullDisplayLayout;
    QLabel* ImageLabel = NULL;
    QStackedWidget* SubWindowStackedWidget;
    QElapsedTimer performanceTimer;
    
    QString copiedRobotPos[6];
    QMap<QString, QString> ParseNames;
    QStandardItemModel VarViewModel;
    ObjectInfoModel *ObjectModel;
    QTransform m_currentMappingTransform;
    QMatrix m_currentMappingMatrix;
    cv::Mat m_currentPerspectiveMatrix;
    QVector3D m_currentCalculatedVector;
    
    Ui::RobotWindow *ui;

public slots:
    // ========== EXTERNAL CONTROL SLOTS ==========
    bool startGScript(int workerIndex, const QString& source, QString* error,
                      bool interactive = true, bool allowUnhomed = false, bool preserveProgram = false);
    QJsonObject customerStatus() const;
    QJsonObject recoveryStatus() const;
    void showRecoveryDialog();
    void showProductionDialog();
    bool reconcileRecovery(qint64 revision, const QJsonObject& decisions, const QString& operatorName, const QString& note, bool archiveDamaged, QString* error = nullptr);
    QString customerStartIssue(const QList<int>& workers,
                               bool* simulationResetRequired = nullptr) const;
    bool startCustomerPrograms(const QList<int>& workers, QString* error = nullptr);
    void stopCustomerCell();
    QJsonObject webControlState() const;
    void handleWebControlAction(QString request, QJsonObject action, qint64 deadline);
    void InitWebControl();
    void InitCameraPositionRead();
    void InitSocketApi();
    void showSocketAccess();
    void handleSocketRequest(QString ticket, QString owner, QString method, QJsonObject params, qint64 deadline, quint64 generation);
    void showWebControlAccess(const QUrl& url, const QString& error);
    void openCustomerSetup(const QString& section);
    void initLayoutTab();
    bool requestRobotAutoConnect(QString* error = nullptr);
    bool resetCellFault(bool operatorConfirmedSafe, QString* error = nullptr);
    QString confirmClearCellStop(QWidget* parent);
    QString cellStateName() const;
    QString cellFaultReason() const;
    bool robotConnected() const;
    void ActivateButtonByName(const QString &buttonName);
    void ActiveWidgetByName(QString type, QString name, QString action);

    // ========== VIEW UPDATE SLOTS ==========
    void GetDeviceInfo(QString json);
    void GetDeviceResponse(QString id, QString response);
    void UpdateVarToView(QString fullKey, QVariant value);
    void UpdateObjectsToView();
    void Load3DComponents();

    // ========== ROBOT CONTROL SLOTS ==========
    void ConnectRobot();
    void ChangeSelectedRobot(int id);
    void ChangeRobotDOF(int id);
    void ChangeRobotModel(int id);
    void SetRobotState(bool isHold);
    void RequestPosition();
    void Home();
    void UpdatePositionControl(RobotPara robotPara);
    void ReceiveHomePosition(float x, float y, float z, float w, float u, float v);
	void UpdateVelocity();
	void UpdateAccel();
    void UpdateStartSpeed();
    void UpdateEndSpeed();
    void UpdateJerk();
	void AdjustGripperAngle(int angle);
	void Grip();
    void Jogging(QString direction, bool isMove);
    void MoveRobot(QString gcode);
    void MoveRobot(QString axis, float step);
    void MoveRobotFollowObject(float x, float y, float angle);
    void UpdateRobotPositionToUI();

    // ========== END EFFECTOR SLOTS ==========
	void SetPump(bool value);
    void SetLaser(bool value);
    void SetOnOffOutput(bool result);
    void SetOutputX3(bool state);
    void SetValueOutput();
    void RequestValueInput();
    void GetInputX3();
    void GetValueInput(QString response);

    // ========== GCODE EDITOR SLOTS ==========
	void SaveProgram();
	void ExecuteProgram();
    void ClickExecuteButton(bool val);
    void ImportGcodeFilesFromComputer();
    void ExecuteCurrentLine(int, QString);
    void HighLineCurrentLine(int pos);
    void OnEditorTextChanged();
    void ValidateGScriptNow();
    void ShowGScriptDiagnostics(QList<GScriptDiagnostic> diagnostics);
    void UpdateGScriptExecutionState(GcodeScript::ExecutionState state, QString message);
    void RefreshGScriptAssistant();
    void RefreshGScriptRuntimePanels();
    void ShowGScriptTemplateWizard();
    void ShowAutomationSetup();
    void showConveyorPickSetup();
    void ShowWorkflowComposer();
    AutomationWorkflowDialog* createAutomationWorkflowEditor();
    AutomationSetupDialog* createAutomationOperationEditor(QWidget* parent);
    void ShowFeederTraySetup();
    int installAutomationPrograms(const Automation::Build&,QString* error=nullptr);
    QJsonObject automationCalibrationContext() const;
    QVariantMap upstreamPickProfile(const QString& camera,const QString& robot,QString& error) const;
    void changeFontSize(int index);
    void StandardFormatEditor();
    void CleanTextFormatting();
    void OpenGcodeReference();
    void ExportBlocklyToGcode();
    void OpenBlocklyEditor();
    void LoadGscriptFromRemote(QString gcode);
    void DispatchRemoteGScript(QString gcode);
    void AddGcodeLine(QString gcode);
    void LoadGcodeFromFileToEditor(const QModelIndex &index);
    void LoadGcode(QString filePath);
    void SelectGcodeExplorer();
    void BackParentExplorer();
    void CreateNewGcodeFile();
    QString SaveGcodeFile(QString fileName, QString content);
    void RefreshExplorer();
    void DeleteGcodeFile();
    void ChangeSelectedEditorThread(int id);

    // ========== VARIABLE MANAGEMENT SLOTS ==========
    void UpdateVariable(QString key, QVariant value);
    void UpdateVariables(QString cmd);
    void RespondVariableValue(QIODevice* s, QString name);
    void UpdateGcodeValueToDeviceUI(QString deviceName, QString gcode);

    // ========== CONVEYOR CONTROL SLOTS ==========
    void ChangeConveyorType(int index);
    void ChangeSelectedConveyor(int id);
    void ConnectConveyor();
    void SetConveyorMode(int mode);
    void SetConveyorMovingMode(int mode);
    void SetConveyorSpeed();
    void StopConveyor();
    void ForwardConveyor();
    void BackwardConveyor();
    void SetConveyorPosition();
    void SetConveyorAbsolutePosition();
    void TriggedCustomConveyor();
    void UpdatePointPositionOnConveyor(QLineEdit* x, QLineEdit* y, float angle, float distance);
    void UpdateCursorPosition(float x, float y);
    void ProcessShortcutKey();

    // ========== ENCODER CONTROL SLOTS ==========
    void ChangeEncoderType(int index);
    void ChangeConveyorLinkToEncoder(int);
    void ConnectEncoder();
    void ReadEncoder();
    void SetEncoderAutoRead();
    void ResetEncoderPosition();
    void SetEncoderVelocity();
    void CalibrateEncoder();
    void OnEncoderPositionReceived(int id, float rawValue);
    void CalculateEncoderVelocity(int id, float value);
    void StartScheduledEncoder();

    // ========== SLIDER CONTROL SLOTS ==========
	void ConnectSliding();
	void GoHomeSliding();
	void DisableSliding();
	void SetSlidingSpeed();
	void SetSlidingPosition();

    // ========== EXTERNAL DEVICE SLOTS ==========
	void ConnectExternalMCU();
	void TransmitTextToExternalMCU();
    void DisplayTextFromExternalMCU(QString text);

    // ========== TERMINAL SLOTS ==========
    void TerminalTransmit();
    void RunExternalScript();
    void OpenExternalScriptFolder();
    void OpenExternalVisionGuide();
    void OpenExternalVisionExample();
    void UpdateTermite(QString device, QString mess, int direction);
    void UpdateTermite(QString mess);

    // ========== OBJECT DETECTION SLOTS ==========
    void UpdateCameraConnectedState(bool isOpen, int requestId);
    void StartContinuousCapture(bool isCheck);
    void ChangeOutputDisplay(QString outputName);
    void LoadWebcam();
    void LoadImages();
    void StopCapture();
    void HandleCameraOpenTimeout();
    void OpenColorFilterWindow();
    void SelectObjectDetectingAlgorithm(int algorithm);
    void UpdateCircleParameters();
    void GetObjectSizeFromImage(QRectF rect);
    void GetMappingPointFromImage(QPointF point);
    void GetNewImageSize();
    void UnselectToolButtons();
    void EditImage(bool isWarp, bool isCropTool);
    void SendImageToExternalScript(cv::Mat input);
    void AddDisplayObjectFromExternalScript(QString msg);
    
    // ========== OBJECT TABLE CONTEXT MENU SLOTS ==========
    void showObjectTableContextMenu(const QPoint& pos);
    void copyCellValue();
    void copyRowData();
    void goToObject();
    void togglePickedStatus();
    void deleteObject();
    void showObjectDetails();
    void exportObjectData();

    // ========== TRACKING SLOTS ==========
    void ChangeSelectedTracking(int id);
    void ChangeSelectedTrackingEncoder(int id);
    void SaveTrackingManager();
    void setupConveyorVisualization();
    void updateConveyorVisualization();
    void updateObjectCount();

    // ========== OBJECT MANAGEMENT SLOTS ==========
    void AddObjectAtPosition();
    void AddRandomObject();
    void ClearAllTrackedObjects();

    // ========== POINT TOOL SLOTS ==========
    void CalculateMappingMatrixTool();
    void CalculatePointMatrixTool();
    void CalibrateCameraIntrinsics();
    void CalculateTestPoint();
    void CalculateVector();
    void UpdateTestPoint(QVector3D testPoint);
    void MoveTestTrackingPoint();

    // ========== DISPLAY SLOTS ==========
    void OpenLoadingPopup();
    void CloseLoadingPopup();
    void MaximizeTab(int index);
    void OpenCameraWindow();
    void SelectImageProviderOption(int option);

    // ========== TIMER SLOTS ==========
    void ProcessUIEvent();

#ifdef Q_OS_WIN
    #ifdef JOY_STICK
    // ========== JOYSTICK SLOTS ==========
    void ProcessJoystickButton(const QJoystickButtonEvent& event);
    void ProcessJoystickAxis(const QJoystickAxisEvent& event);
    void ProcessJoystickPOV(const QJoystickPOVEvent& event);
    #endif
#endif

signals:
    void hardwareCopyRequested();
    void objectDetectorGuideRequested();
    // ========== DEVICE SIGNALS ==========
    void ChangeDeviceState(QString deviceName, bool isOpen, QString address);
    void Send(int device, QString msg);
    void ScanAndConnectRobot();
    void DisconnectRobot();

    // ========== OBJECT DETECTION SIGNALS ==========
    void GotObjects(QVector<Object> objects);
    void GotResizePara(cv::Size size);
    void GotMappingMatrix(QMatrix matrix);
    void GotOjectFilterInfo(Object obj);
    void RequestClearObjects();
    void RequestDeleteObject(int index);

protected:
    // ========== PROTECTED METHODS ==========
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    CellController* m_cellController = nullptr;
    mutable QList<int> m_customerCheckedWorkers;
    mutable QStringList m_customerCheckedSources;
    mutable QJsonObject m_customerCheckedContext;
    mutable QString m_customerValidationIssue;
    mutable bool m_customerValidationCached = false;
    // ========== ROBOT PARAMETER ACCESS ==========
    bool isRobotParametersValid() const;
    RobotPara getSafeRobotParameters() const;
    
    // ========== PERFORMANCE & TESTING ==========
    void CheckSettingsSpeed();
    bool hasUnsavedGcodeText() const;
    void markGcodeEditorClean();
    void updateModuleTabLabels();
    void updateHomeAvailability();
    void setupResponsiveShell();
    void updateResponsiveLayout();
    void setDeviceDockVisible(bool visible, bool userInitiated = false);
    void updateShellToggleState();
    void resetWorkspaceSplitter();
    void makeCollapsibleGroup(QGroupBox* group, bool initiallyExpanded);
    void setupPointToolWorkspace();
    void setupProgressiveDisclosure();
    void integrateBlockProgrammingPanel(QWidget* panel);
    void SaveDetectingUI();
	void interpolateCircle();
	void makeEffectExample();

    // ========== GCODE EDITOR PRIVATE METHODS ==========
	QString boldKey(QString key, QString htmlText);
	QString boldPlusKey(QString key, QString plus, QString htmlText);
	QString italyKey(QString key, QString htmlText);
	QString replaceHtmlSection(QString start, int offset, int maxlen, QString finish, QString beforeSection, QString afterSection, QString htmlText);

    // ========== DIALOG & UI PRIVATE METHODS ==========
    bool openConnectionDialog(QSerialPort* comPort, QTcpSocket* socket,QPushButton* connectButton, QLabel* comNameInfo = NULL);
    QString promptSerialPortPath(const QString& dialogTitle, const QString& defaultPath = "/dev/ttys000");

    // ========== UTILITY PRIVATE METHODS ==========
    void sendGcode(QString prefix, QString para1, QString para2);
    QObject* getObjectByName(QObject* parent, QString name);
    void initInputValueLabels();
    void openPositionVariableDialog();
    void initObjectTableContextMenu();
    void plugValue(QLineEdit* le, float value);
    bool isItemExit(QListWidget* lw, QString item);
    int getIDfromName(QString fullName);
    QString checkAndCreateDir(const QString& path);
    bool saveImageWithUniqueName(const cv::Mat& image, const QString& dirPath);
    void loadImages(const QString& dirPath, QListWidget* lwImageList);
    void onImageItemClicked(QListWidgetItem* item);
    void pastePointValues(QLineEdit* leX, QLineEdit* leY, QLineEdit* leZ);
    void pastePointValues(QLineEdit* lePoint);
    QString normalizePositionVariableName(const QString& rawName) const;
    bool tryConvertVariantToVector3D(const QVariant& value, QVector3D& out) const;
    void insertOrUpdatePositionDeclaration(const QString& varName, const QVector3D& vector);
    void runPythonFile(QString filePath);
    QString getModelPath();

    // ========== PLUGIN PRIVATE METHODS ==========
    
    // ✅ New safe plugin management methods
    void connectPluginSignals(DeltaXPlugin* plugin);
    DeltaXPlugin* findPluginByName(const QString& name);
    void updateIndustrialCameraAvailability();
    QString resolveExternalVisionFile(const QString& relativePath) const;
    void setExternalVisionStatus(const QString& state, const QString& detail,
                                 const QString& color);
    QString selectedDeviceName(int deviceType) const;
    bool submitManualDeviceCommand(const QString& commandLine,
                                   const QString& owner = QStringLiteral("manual/ui"));
    void performControlledCellStop(const QString& reason);
    void updateCellStateUi(CellSupervisor::State state, const QString& stateName,
                                    const QString& reason);
    bool cellStopSettling() const;
    void refreshCellRestartAction();
    QVariantList pluginGScriptWorkers(QString* error = nullptr) const;
    QVariantList pluginValidateGScript(const QString& source,
                                       QString* error = nullptr) const;
    bool pluginLoadGScript(int workerIndex, const QString& source,
                           QString* error = nullptr);
    bool pluginRunGScript(int workerIndex, const QString& source,
                          QString* error = nullptr);
    bool pluginStopGScript(int workerIndex, QString* error = nullptr);

    // ========== PRIVATE MEMBER VARIABLES ==========
    
    // Context Menu Actions
    QAction* actionCopyCellValue;
    QAction* actionCopyRowData;
    QAction* actionGoToObject;
    QAction* actionTogglePickedStatus;
    QAction* actionDeleteObject;
    QAction* actionShowObjectDetails;
    QAction* actionExportObjectData;
    QModelIndex contextMenuIndex;
    int contextObjectUID = -1;
    int contextTrackingID = -1;
    
    // Controllers
    PointToolController* m_pointToolController;
    ImagePipelineController* m_imagePipelineController = nullptr;
    class MultiCameraVisionWorkspace* m_multiCameraVision = nullptr;
    DeviceCommandBroker* m_deviceCommandBroker = nullptr;
    QPointer<QDialog> m_webControlDialog;
    QPointer<QDialog> m_socketAccessDialog;
    quint64 m_socketVisionSequence = 0;
    QHash<QString, QJsonObject> m_webRobotPositions;
    QHash<QString, qint64> m_webPositionTimes;
    QHash<QString, QJsonObject> m_webOutputStates;
    int m_webManualRequests = 0;
    CellSupervisor* m_cellSupervisor = nullptr;
    WorkerThreadGroup m_workerThreads;
    WorkerQuiescence m_quiescence;
    bool m_shutdownStarted = false;
    QString m_cameraSource = QStringLiteral("Webcam");
    cv::Mat m_cameraFrame;
    QSize m_cameraSize{0, 0};
    bool m_quiescing = false;
    QJsonObject m_closingStatus;
    std::shared_ptr<CellRecovery> m_recovery;
    QHash<QString, QMatrix> m_mappingMatrices;
    
#ifdef Q_OS_WIN
    #ifdef JOY_STICK
    QJoysticks *joystick;
    #endif
#endif

    // Process
    QProcess *process = nullptr;

    // Plugin Management
    PluginManager* m_pluginManager = nullptr;
    DeltaXPlugin* industrialCameraPlugin = nullptr;
    bool industrialCameraBackendAvailable = false;
    QString industrialCameraBackendStatus;
    bool m_selectedRobotConnected = false;
    QHash<QString, QTimer*> m_robotConnectionTimers;
    QSet<QString> m_robotConnectionCancelling;
    QHash<QString, QString> m_robotConnectionMessages;
    void beginRobotConnection(const QString& device, const QString& address);
    void initStartupConnectionControl();
    void refreshStartupConnectionControl();
    void finishStartupConnection(const QString& device, const QString& error = {});
    QString selectedStartupDevice() const;
    QString startupAddress(const QString& device) const;
    QCheckBox* m_connectOnStartup = nullptr;
    QSet<QString> m_startupConnecting;
    QHash<QString, QString> m_startupConnectionErrors;
    void finishRobotConnection(const QString& device, const QString& message = {});
    void updateRobotConnectionControl();

    // Responsive application shell
    QToolButton* m_deviceDockToggle = nullptr;
    QTabWidget* m_programModes = nullptr;
    QWidget* m_programPage = nullptr;
    QList<int> m_splitterSizesBeforeDeviceHide;
    bool m_workspaceSplitterInitialized = false;
    bool m_deviceDockUserOverride = false;

    // Widget Pointers
    QList<QLabel*>* lbInputValues;
    QLineEdit* leChessPoints[4][2];

    // Event Management
    QString positionEmitter = "";

    // Gcode Editor
    QFileSystemModel explorerModel;
    GCodeHighlighter *highlighter;
    QTimer* gscriptValidationTimer = nullptr;
    QLabel* gscriptStatusLabel = nullptr;
    QLabel* gscriptCursorLabel = nullptr;
    QTableWidget* gscriptProblemsTable = nullptr;
    QTableWidget* gscriptWatchTable = nullptr;
    QTableWidget* gscriptThreadTable = nullptr;
    QTabWidget* gscriptInspectionTabs = nullptr;
    QToolButton* gscriptDetailsButton = nullptr;
    QLineEdit* gscriptWatchEdit = nullptr;
    QPushButton* gscriptValidateButton = nullptr;
    QPushButton* gscriptTemplateButton = nullptr;
    QLabel* gscriptSignatureLabel = nullptr;
    QLabel* cellStateLabel = nullptr;
    void initBeltControls(QVBoxLayout* layout);
    void refreshBeltControls();
    QWidget* beltControlsRow = nullptr;
    QDoubleSpinBox* beltOutbound = nullptr;
    QDoubleSpinBox* beltReturn = nullptr;
    QPushButton* beltApply = nullptr;
    QPushButton* beltStop = nullptr;
    QPointer<GcodeScript> beltWorker;
    quint64 beltRun = 0;
    QPushButton* cellResetButton = nullptr;
    QTimer* gscriptRuntimeUiTimer = nullptr;
    QTimer* gscriptCompletionRefreshTimer = nullptr;
    QSet<QString> gscriptPinnedWatch;
    QSet<QString> gscriptKnownCompletionKeys;
    QStringList gscriptAutomaticWatch;
    int gscriptWatchDocumentRevision = -1;
    QList<GScriptDiagnostic> gscriptDiagnostics;

    // External Vision/DXV1 status panel
    QLabel* externalVisionStatusLabel = nullptr;
    QLabel* externalVisionMetricsLabel = nullptr;
    QLineEdit* externalVisionPythonEdit = nullptr;
    quint64 externalVisionFramesSent = 0;
    quint64 externalVisionResultsReceived = 0;

    // Buffer Values
    float encoderLastValue = 0;
    float scheduledStartEncoderValue = 0;
    bool isScheduledEncoder = false;
    QElapsedTimer encoderUpdateTimer;
    QHash<int, float> m_encoderLastRawPositions;
    QHash<int, float> m_encoderLastCalibratedPositions;
    QHash<int, qint64> m_encoderLastSampleEpochMs;

    // Optimized Variable Management
    VariableManager* m_variableManager;
    mutable QHash<QString, QString> m_prefixCache;
    mutable QHash<QString, QVariant> m_pendingUpdates;
    mutable QTimer* m_batchUpdateTimer;
    
    // Prefix generation helpers
    QString getDevicePrefix(const QString& deviceType, int id = -1) const;
    QString getSelectedDevicePrefix(const QString& deviceType) const;
    QString getCachedPrefix(const QString& key) const;
    
    // Optimized variable operations
    void updateVariableOptimized(const QString& key, const QVariant& value);
    void updateVariablesOptimized(const QHash<QString, QVariant>& variables);
    void batchUpdateVariables(const QString& prefix, const QHash<QString, QVariant>& variables);
    QVariant getVariableOptimized(const QString& key, const QVariant& defaultValue = QVariant()) const;
    float applyEncoderCalibration(int id, float rawValue) const;
    
    // Batch processing
    void flushPendingUpdates();
    void scheduleBatchUpdate();

public slots:
    // ========== UI UPDATE SLOTS ==========
    void updateCameraInfoDisplay();    // Update camera size and zoom info
    void handleLogMessage(QString message);  // Handle log message from GScript
    
    void onMappingMatrixUpdated(QMatrix matrix); // Cache mapping matrix for current detecting

private slots:
    void processBatchUpdates();
    void ClearDetectObjects();
};

#endif // ROBOTWINDOW_H
