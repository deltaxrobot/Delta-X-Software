#ifndef ROBOTWINDOW_H
#define ROBOTWINDOW_H

class YoloDetectorPanel;

// ========== SYSTEM INCLUDES ==========
class MouseJogPanel;

#include <stdio.h>
#include <optional>
#include <random>

// ========== QT INCLUDES ==========
#include <QObject>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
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
#include <QElapsedTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QVersionNumber>
#include <qfiledialog.h>
#include <qmath.h>
#include "QtMatrixCompat.h"
#include "VisionWorkflow.h"

// ========== OPENCV INCLUDES ==========
#include <opencv2/opencv.hpp>
#include <opencv2/highgui.hpp>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

// ========== PROJECT INCLUDES ==========
#include <SocketConnectionManager.h>
#include <UnityTool.h>
#include <DeltaVisualizer.h>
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
#include "ImagePipelineController.h"
#include "DeviceCommandBroker.h"
#include "CellSupervisor.h"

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
class QTabBar;
struct ActivityEntry;
class DevicePillBar;

namespace Ui {
    class RobotWindow;
}

// ========== MAIN CLASS DEFINITION ==========
class RemoteControlApi;
class CellScene;
class QDoubleSpinBox;
class RobotWindow : public QMainWindow
{
	Q_OBJECT

public:
    QString editYoloDatasetAt(const QString& path, bool collect = false);
    // ========== CONSTRUCTORS/DESTRUCTORS ==========
    explicit RobotWindow(QWidget *parent = 0, QString projectName = "project0");
    ~RobotWindow();
    void restoreLastUsbCamera();
    void flushPendingUpdates();

    // ========== INITIALIZATION METHODS ==========
    void setupUiBasic();           // Phase-0
    void createCoreManagers();     // Phase-1
    void initModules();            // Phase-2
    void wireUiEvents();           // Phase-3
    void loadSettings();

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
    void InitUIController();
    void LoadPlugin();
    void InitScriptThread();
    void AddScriptThread();
    void LoadScriptThread();
    void InitTrackingThread();
    void AddTrackingThread();
    void LoadTrackingThread();
    void InitDefaultValue();
    QJsonObject automationOperation(const QString& name, const QJsonObject& args);

    // ========== SETTINGS MANAGEMENT ==========
    void LoadSettings();
    void LoadGeneralSettings();
    void LoadJoggingSettings(QSettings* setting);
    void Load2DSettings(QSettings* setting);
    void Load3DSettings(QSettings* setting);
    void LoadExternalDeviceSettings();
    void LoadRobotSettings();
    void LoadTerminalSettings(QSettings* setting);
    void LoadGcodeEditorSettings(QSettings* setting);
    void LoadObjectDetectorSetting();
    void LoadDrawingSetting(QSettings* setting);
    void LoadPluginSetting(QSettings* setting);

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
    // An empty closeQuestion skips the yes/no question when no program is unsaved.
    static bool confirmCloseWithPrograms(QWidget* parent, const QList<RobotWindow*>& projects,
                                         const QString& title, const QString& closeQuestion, bool saveNow = false);

    // ========== PUBLIC MEMBER VARIABLES ==========
    SocketConnectionManager* ConnectionManager;
    DeviceManager* DeviceManagerInstance;
    QNetworkAccessManager HttpManager;
    QProcess* ExternalScriptProcess;
    
    QList<GcodeScript*> GcodeScripts;
    QTimer* UIEvent;
    QString m_cleanGcodeText;
    int baseFontSize = 12;
    
    int RbID = 0;
    QVector<RobotPara> RobotParameters;
    QTimer* ShortcutKeyTimer;
    QTimer UpdateUITimer;
    bool isLoadingSettings = false;
    bool isCameraLoaded = false;  // Track camera state internally
    
    QString openActivityTarget(const ActivityEntry& entry);
    QString ProjectName = "project0";
    QString serverEndpoint() const { return m_serverEndpoint; }
    // Phone access of this project, as last reported by its web server.
    bool phoneControlActive() const { return m_phoneControlActive; }
    int phoneControlDeviceCount() const { return int(m_phoneDevices.size()); }
    QString m_lastPositionVariableName;
    QString ProjectTitile = "Project 0";
    int DefaultBaudrate = DEFAULT_BAUDRATE;
    
    QStringList SentCommands;
    int SentCommandIndex = 0;
    
    ImageProcessing* ImageProcessingInstance;
    FilterWindow* ParameterPanel = nullptr;
    QTimer* ConvenyorTimer;
    QWidget* ImageViewerWindow = NULL;
    Camera* CameraInstance;
    QThread* CameraThread;
    QTimer CameraTimer;
    QTimer CameraOpenTimeoutTimer;
    int cameraOpenRequestId = 0;
    bool isCameraOpenPending = false;
    
    TrackingManager* TrackingManagerInstance;
    ConveyorVisualization* conveyorViz = nullptr;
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
    
    Ui::RobotWindow *ui;

public slots:
    // ========== EXTERNAL CONTROL SLOTS ==========
    bool startGScript(int workerIndex, const QString& source, QString* error,
                      bool interactive = true, bool allowUnhomed = false,
                      bool preserveEditor = false);
    bool requestRobotAutoConnect(QString* error = nullptr);
    bool resetCellFault(bool operatorConfirmedSafe, QString* error = nullptr);
    QString cellStateName() const;
    QString cellFaultReason() const;
    bool robotConnected() const;
    bool hasActiveProjectWork() const;
    bool canRestartForUpdate() const;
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
    void Jogging(QChar axis, float increment);
    void MoveRobot(QString gcode);
    void MoveRobot(QString axis, float step);
    void MoveRobotFollowObject(float x, float y, float angle);
    void DoADemo();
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
	void ExecuteSelectPrograms();
    void ExecuteCurrentLine(int, QString);
    void HighLineCurrentLine(int pos);
    void OnEditorTextChanged();
    void ValidateGScriptNow();
    void ShowGScriptDiagnostics(QList<GScriptDiagnostic> diagnostics);
    void UpdateGScriptExecutionState(GcodeScript::ExecutionState state, QString message);
    void RefreshGScriptAssistant();
    void RefreshGScriptRuntimePanels();
    void ShowGScriptTemplateWizard();
    void changeFontSize(int index);
    void RunSmartEditor();
    void StandardFormatEditor();
    void CleanTextFormatting();
    void OpenGcodeReference();
    void ExportBlocklyToGcode();
    void OpenBlocklyEditor();
    void LoadGscriptFromRemote(QString gcode);
    void DispatchRemoteGScript(QString gcode);
    void ExecuteRequestsFromExternal(QString request);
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
    void ProcessProximitySensorValue(int value);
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
    void openEncoderPickProbe();
    void setupConveyorVisualization();

    // ========== OBJECT MANAGEMENT SLOTS ==========
    void AddObjectAtPosition();
    void AddRandomObject();
    void ClearAllTrackedObjects();

    // ========== POINT TOOL SLOTS ==========
    void CalculateMappingMatrixTool();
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
    void projectSettingsRequested(const QString& projectLabel);
    void webControlRequested();
    void phoneControlStateChanged();
    // ========== DEVICE SIGNALS ==========
    void ChangeDeviceState(QString deviceName, bool isOpen, QString address, int baudrate = 0);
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
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QSet<int> m_pendingGScriptStarts;
    // Workers whose current run was started without the operator (CLI/MCP);
    // values tuned during such a run are not written back into the editor.
    QSet<int> m_nonInteractiveRuns;
    // ========== ROBOT PARAMETER ACCESS ==========
    bool isRobotParametersValid() const;
    RobotPara getSafeRobotParameters() const;
    
    // ========== PERFORMANCE & TESTING ==========
    void CheckSettingsSpeed();
    bool hasUnsavedGcodeText() const;
    void markGcodeEditorClean();
    void setupProgramStart();
    bool prepareProgramReplacement();
    bool canEditSelectedProgram() const;
    void openProgramDialog();
    void newProgramDocument(const QString& source, const QString& title);
    bool saveProgramDocument(bool choosePath);
    bool saveProgramForWorker(int workerIndex, bool choosePath, QWidget* dialogParent,
                              QSet<QString>* reservedPaths = nullptr);
    bool canEditProgramWorker(int workerIndex) const;
    QString programTextForWorker(int workerIndex) const;
    QList<int> unsavedProgramWorkers() const;
    void updateProgramTitle();
    void refreshProgramTargets();
    void runCurrentProgramLine();
    void refreshProgramRunSummary();
    // Sets the program status line and keeps the cell state label consistent with it.
    void setProgramStatusText(const QString& text);
    void updateRobotRecoveryControls();
    QString robotRecoveryAddress(const QString& device) const;
    void confirmRobotRecovery(const QString& device);
    void finishRobotRecovery(const QString& error);
    void updateModuleTabLabels();
    void updateHomeAvailability();
    void setupResponsiveShell();
    void updateResponsiveLayout();
    void setDeviceDockVisible(bool visible, bool userInitiated = false);
    void updateShellToggleState();
    void applyWorkspaceSplit();
    void loadDeviceInventory();
    QString inventoryRemovalBlock(const QString& id) const;
    QString removeInventoryDevice(const QString& id);
    void confirmRemoveInventoryDevice(const QString& id, const QString& name);
    void applyRemovedSerialDevicesToSelectors();
    void setupDeviceInventory();
    void addInventoryDevice(const QString& id);
    void refreshDeviceInventory();
    CellScene* m_scene = nullptr;
    QComboBox* m_trackingConveyor = nullptr;
    QSize m_sceneImageSize;
    void refreshSceneTracking();
    void refreshSceneTrackingSelector();
    QString trackingEncoderType(const QString& encoder) const;
    QString beltEncoderRoute(const QString& encoder) const;
    double trackingEncoderScale(const QString& encoder) const;
    QVector3D measuredBeltDirection(int target, bool* reverse = nullptr) const;
    bool needsBeltCalibration(int target) const;
    bool usesCameraMotion(int target) const;
    int detectorCameraMotionFps(int target) const;
    void refreshCameraMotionReadout();
    void refreshBeltTrackingControls();
    void openBeltCalibration(int target);
    void setTrackingEncoder(int target, const QString& encoder);
    QString sceneVisionKey() const;
    void openDetectorTools();
    void openYoloDataset(bool collect);
    void refreshDetectorToolProfile();
    void refreshSceneVision();
    enum class SceneMappingKind { LegacyAffine, Similarity, Homography };
    bool storeSceneVision(const QTransform& matrix, bool negativeY, const QString& method,
                          SceneMappingKind kind = SceneMappingKind::LegacyAffine,
                          bool flipImageY = true);
    void invalidateSceneVision();
    QString m_liveVisionCamera, m_liveIndustrialCamera;
    QWidget* m_cameraDevicePage = nullptr;
    QLabel* m_usbDevicePreview = nullptr;
    QPointer<QWidget> m_industrialCameraPanel;
    QComboBox* m_detectorCamera = nullptr;
    QLabel *m_cameraDeviceState = nullptr, *m_calibrationCamera = nullptr;
    QCheckBox* m_cameraReopenOnStartup = nullptr;
    QPushButton *m_cameraDeviceAction = nullptr, *m_cameraUseInDetector = nullptr;
    QPushButton* m_detectorTrackingButton = nullptr;
    QPushButton* m_beltTrackingButton = nullptr;
    QLabel* m_beltTrackingStatus = nullptr;
    QLabel* m_detectorMotionReadout = nullptr;
    QSpinBox* m_detectorMotionFps = nullptr;
    QComboBox* m_beltEncoder = nullptr;
    QLabel* m_detectorStatus = nullptr;
    QSpinBox *m_cameraWidth = nullptr, *m_cameraHeight = nullptr;
    QDoubleSpinBox* m_cameraFps = nullptr;
    QString m_cameraDeviceId, m_chosenDetectorInput, m_detectorBackend;
    QString m_pendingCameraDevice;
    QHash<QString, QString> m_cameraConnectionErrors;
    bool m_cameraLoadingPopupOpen = false;
    cv::Mat m_calibrationFrame;
    QElapsedTimer m_cachedVisionFrameAge;
    bool m_detectorUsesVideo = false;
    quint64 m_cameraInputEpoch = 0;
    bool m_restoringCameraMapping = false;
    bool m_detectorTracking = false;
    int m_runningDetectorTrackingId = -1;
    QTabBar* m_detectorObjectModes = nullptr;
    QWidget* m_detectedObjectsPane = nullptr;
    QTableWidget* m_detectedObjectsTable = nullptr;
    QBoxLayout* m_detectorFooter = nullptr;
    QToolButton* m_frameAction = nullptr;
    QLabel* m_frameState = nullptr;
    QLabel* m_detectedObjectsStatus = nullptr;
    DetectorViewFrame m_latestDetectorView;
    QList<QPolygonF> m_displayedDetectorOutlines;
    bool m_holdingDetectorView = false;
    QLabel* m_readXYReadout = nullptr;
    bool m_compactDetectorTools = false;
    // Vision step bar: one button per setup step, driving the settings pages.
    QTabWidget* m_visionPages = nullptr;
    QList<QAbstractButton*> m_visionStepButtons;
    QList<QLabel*> m_visionStepMarks;
    QList<QLabel*> m_visionStepSummaries;
    QWidget* m_visionNotice = nullptr;
    QLabel* m_visionNoticeText = nullptr;
    QPushButton* m_visionNoticeJump = nullptr;
    QLabel* m_visionCalibrationStatus = nullptr;
    VisionWorkflow::State m_visionState;
    int m_visionPartCount = 0;
    std::optional<QPointF> m_readXYPoint;
    bool m_readXYHasFrame = false;
    bool m_readXYPinned = false;
    int m_objectsTrackingTarget = -1;
    QString m_detectorFault;
    QString m_detectorTrackingHealth;
    QString detectorInput() const;
    bool selectDetectorSource(const QString& id);
    void selectFirstCameraIfUnset(const QString& id);
    int detectorTrackingTarget() const;
    bool detectorHasLiveInput() const;
    void refreshDetectorTrackingTargets();
    void refreshDetectorControls();
    void openPerspectiveTool();
    void openDetectorXYCalibration();
    static quint64 nextVisionSnapshotRequest();
    bool restorePerspectiveTool();
    void startDetectorTracking(bool start);
    void stopDetectorTracking();
    void detectorCaptureTick();
    QString calibrationLensKey() const;
    bool cameraEditsAllowed() const;
    bool loadVisionMedia(const QStringList& files);
    QString cameraBackend(const QString& id) const;
    void setupCameraDevices(QMenu* addMenu);
    void showCameraDevice(const QString& id);
    void refreshCameraDevices();
    void refreshDetectorCameraRouting();
    void migrateDetectorCalibration(const QString& key, const QString& id);
    void connectCameraDevice();
    void openUsbCamera(const QString& id, int index, int backend, const QString& native, bool restoring);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    void connectSavedUsbCamera(const QString& id, const QString& native, bool restoring);
#endif
    void reportCameraConnectionError(const QString& id, const QString& reason);
    void disconnectLocalCamera();
    void updateCameraProfile();
    void logProjectActivity(const QString& message);
    void recordDeviceError(const QString& device, const QString& message);
    void recordScriptErrors(int worker, const QString& source, const QList<GScriptDiagnostic>& diagnostics, bool validation = false);
    QHash<int, QStringList> m_activityValidationErrors;
    void selectInventoryDevice(const QString& id);
    QComboBox* deviceSelector(int type) const;
    void updateConnectionSummary(const QString& id, const QString& port);
    void loadConveyorSettings();
    int conveyorProfile(const QString& conveyor) const;
    void updateConveyorControls();
    void readConveyorMode(const QString& conveyor);
    void updateEncoderChannelControl();
    void makeCollapsibleGroup(QGroupBox* group, bool initiallyExpanded);
    void setupPointToolWorkspace();
    void buildGeometryPages();
    void setupGeometryPointList();
    QStackedWidget* m_geometryPages = nullptr;
    bool saveGeometryVariable(const QString& category, const QString& name, const QVariant& value,
                              const QVariantMap& details = {});
    class HomographyEditorState;
    QStackedWidget* m_visionWorkspace = nullptr;
    HomographyEditorState* createHomographyEditor(QWidget* pane, QComboBox* method);
    void closeDetectorXYCalibration();
    bool mappingInputAvailable(const HomographyEditorState* editor) const;
    bool mappingFrameIsCurrent(const HomographyEditorState* editor) const;
    void restoreCalibrationPreview(HomographyEditorState* editor);
    void captureGeometryImage(HomographyEditorState* editor);
    void solveGeometryDraft(HomographyEditorState* editor);
    bool restoreGeometryInputs(HomographyEditorState* editor);
    void refreshGeometryCheck(HomographyEditorState* editor);
    void applyGeometryMapping(HomographyEditorState* editor);
    void refreshHomographyEditor();
    void refreshMappingEditor(HomographyEditorState* editor);
    void clearHomographyImage();
    void resetHomographyDraft(HomographyEditorState* editor);
    void selectHomographyReference(HomographyEditorState* editor, int index);
    void showHomographyVerification(HomographyEditorState* editor, const QPointF& pixel);
    HomographyEditorState* m_detectorXYEditor = nullptr;
    void setupProgressiveDisclosure();
    void setupDetectorWorkspace(QWidget* toolbar);
    void setupReadXY(QWidget* overlay);
    void updateDetectorImageTools();
    QWidget* createVisionStepBar();
    int visionStep() const;
    void selectVisionStep(int step);
    void refreshVisionSteps();
    VisionWorkflow::Inputs visionInputs() const;
    void updateVisionState();
    void refreshReadXYAvailability();
    void updateReadXYReadout();
    void clearReadXYPoint();
    void showTrackedObjectList(bool tracked);
    void showDetectorView(const DetectorViewFrame& frame);
    void clearDetectorView();
    void resumeDetectorView();
    void updateDetectedObjectsStatus();
    void updateTrackedObjectsView(const QVector<ObjectInfo>& objects);
    void updateDetectorWorkspaceLayout();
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
    QString promptSerialPortPath(const QString& dialogTitle, const QString& device);
    void rememberSerialPort(const QString& device, const QString& port, const QString& identity);
    void startConveyorSerialScan(const QString& conveyor);
    void updateConveyorConnectionButton();
    int savedSerialBaudrate(const QString& device) const;
    int promptSerialBaudrate(const QString& device);
    void applyEncoderRoute(const QString& encoder);
    void loadEncoderSettings();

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
                                 const QString& statusRole);
    QString selectedDeviceName(int deviceType) const;
    bool submitManualDeviceCommand(const QString& commandLine,
                                   const QString& owner = QStringLiteral("manual/ui"));
    void performControlledCellStop(const QString& reason);
    void updateCellStateUi(CellSupervisor::State state, const QString& stateName,
                           const QString& reason);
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
    QPersistentModelIndex contextMenuIndex;
    
    // Controllers
    PointToolController* m_pointToolController;
    ImagePipelineController* m_imagePipelineController = nullptr;
    DeviceCommandBroker* m_deviceCommandBroker = nullptr;
    RemoteControlApi* m_remoteControl = nullptr;
    QString m_localJogDevice;
    QSet<QString> m_connectedBrokerTransports;
    CellSupervisor* m_cellSupervisor = nullptr;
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
    MouseJogPanel* m_mouseJog = nullptr;
    bool m_selectedRobotConnected = false;
    QHash<QString, bool> m_confirmedVacuum;
    void updateVacuumControls();

    // Responsive application shell
    QToolButton* m_deviceDockToggle = nullptr;
    QString m_serverEndpoint;
    bool m_phoneControlActive = false;
    QJsonArray m_phoneDevices;
    QTabWidget* m_programModes = nullptr;
    QWidget* m_programPage = nullptr;
    QStackedWidget* m_programEditorStack = nullptr;
    double m_preferredDeviceShare = -1.0; // No saved drag: use the responsive default.
    QStringList m_inventoryIds;
    QStringList m_removedSerialDevices;
    QSet<QString> m_openingInventoryDevices;
    QSet<QString> m_scanningConveyors;
    QHash<QString, QString> m_inventoryPorts;
    QSet<QString> m_onlineDevices;
    DevicePillBar* m_devicePills = nullptr;
    QString m_activeInventoryId;
    QStackedWidget* m_deviceNavigation = nullptr;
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
    QLabel* gscriptValidationLabel = nullptr;
    QLabel* m_programTitle = nullptr;
    QComboBox* m_programTarget = nullptr;
    QPushButton* m_programWorkers = nullptr;
    QFrame* m_programStatusBar = nullptr;
    QAction* m_runCurrentProgramLine = nullptr;
    struct ProgramDraft {
        QString text, clean, title;
        int cursor = 0;
        int scroll = 0;
    };
    QHash<int, ProgramDraft> m_programDrafts;
    int m_editorProgramWorker = 0;
    bool m_loadingProgramDraft = false;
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
    QPushButton* cellResetButton = nullptr;
    QPushButton* programReconnectButton = nullptr;
    QPushButton* m_deviceRobotRecovery = nullptr;
    QString m_reconnectingRobot;
    bool m_recoveryResetsCell = false;
    quint64 m_recoveryPositionRequest = 0;
    quint64 m_robotRecoveryAttempt = 0;
    QTimer* gscriptRuntimeUiTimer = nullptr;
    QTimer* gscriptCompletionRefreshTimer = nullptr;
    QSet<QString> gscriptPinnedWatch;
    QSet<QString> gscriptKnownCompletionKeys;
    QStringList gscriptAutomaticWatch;
    int gscriptWatchDocumentRevision = -1;
    QList<GScriptDiagnostic> gscriptDiagnostics;

    // External Vision/DXV2 status panel
    bool externalVisionConnected = false;
    YoloDetectorPanel* m_yoloPanel = nullptr;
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
    void scheduleBatchUpdate();

public slots:
    // ========== UI UPDATE SLOTS ==========
    void updateCameraInfoDisplay();    // Update camera size and zoom info
    void handleLogMessage(QString message);  // Handle log message from GScript
    
    void onMappingMatrixUpdated(QMatrix matrix); // Cache mapping matrix for current detecting

private slots:
    void industrialSceneConnection(bool connected, QString name);
    void industrialSceneSources(QStringList names);
    void processBatchUpdates();
    void ClearDetectObjects();
};

#endif // ROBOTWINDOW_H
