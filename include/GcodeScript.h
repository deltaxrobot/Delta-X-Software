/*
* GScript - new script language for robot automation
*/

#ifndef GCODE_SCRIPT
#define GCODE_SCRIPT

#include <QObject>
#include <QJsonObject>
#include "ScriptActivity.h"
#include "GScriptProgram.h"
#include <QMap>
#include <QtMath>
#include <QMutex>
#include <QReadWriteLock>
#include <QElapsedTimer>
#include <QDeadlineTimer>
#include "Parameter.h"
#include <QFileInfo>
#include <QVector3D>
#include "QtMatrixCompat.h"
#include <QTransform>
#include <QVariant>
#include <QRegularExpression>
#include <QStack>
#include <atomic>
#include <QMutex>
#include <memory>
#include "GScriptAnalyzer.h"

// Forward declarations for cloud point mapping
class GScriptCloudPointService;
class CellRecovery;

class GcodeScript : public QObject
{
    Q_OBJECT
public:
    explicit GcodeScript(QObject* parent = nullptr);
    ~GcodeScript();
    void setRecoveryStore(std::shared_ptr<CellRecovery> store);

    enum
    {
        BEGIN = 0,
        CURSOR_POSITION,
    };

    enum class ExecutionState {
        Idle,
        Validating,
        Running,
        WaitingForDevice,
        WaitingForTimer,
        WaitingForCondition,
        Stopping,
        Completed,
        Faulted
    };
    Q_ENUM(ExecutionState)

    QString ProjectName = "project0";

    QString DefaultRobot = "robot0";
    QString DefaultConveyor = "conveyor0";
    QString DefaultEncoder = "encoder0";
    QString DefaultSlider = "slider0";
    QString DefaultDevice = "device0";
    QString ActiveDevice = "robot0";
    QString ID = "thread0";

    void SetGcodeScript(QString gcode);
    QString GetGcodeScript();
    void SetProgramPath(QString path);
    QString GetProgramPath();
    QString GetProgramName();
    struct BeltControls {
        quint64 run = 0;
        double outbound = 0, returning = 0;
        double nextOutbound = 0, nextReturn = 0;
        bool stopAtA = false;
    };
    BeltControls beltControls() const;
    bool queueBeltSpeeds(quint64 run, double outbound, double returning);
    bool requestBeltStopAtA(quint64 run);
    bool IsRunning();
    ExecutionState State() const;
    QList<GScriptDiagnostic> Validate(const QString& source) const;

public slots:
    void ExecuteGcode(QString gcodes, int position);
    void GetResponse(QString deviceId, QString response);
    void SendMsgToDevice(QString deviceId, QString msg);
    void TransmitNextGcode();
    void ExecuteFunction(QString functionName, QStringList paras);
    void Stop();
    void DetectorReply(quint64 requestId, QString owner, QVariantMap result, QString error);
    void ReceivedGcode(QString gcode);

signals:
    void beltControlsChanged();
    void Finished();
    void Moved(int cursorPos);
    void RobotMoved(float x, float y, float z, float w, float u, float v, float f, float a, float s, float e);
    void RobotMoved(QString gcode);

    void DeleteAllObjects();
    void DeleteAllObjects(QString listName);
    void DeleteObject(int id);
    void PauseCamera();
    void CaptureCamera();
    void ResumeCamera();
    void LogMessage(QString message);
    void CycleEvent(QJsonObject record);
    void CheckpointSaved(QJsonObject record);
    void DiagnosticsReady(QList<GScriptDiagnostic> diagnostics);
    void ExecutionStateChanged(GcodeScript::ExecutionState state, QString message);
    void ExecutionFinished(bool success, QString message);

    void UpdateTrackingRequest(int id);
    void GetObjectsRequest(int trackingID, QString inAreaListName, float min, float max, bool isXDirection);
    void CaptureAndDetectRequest(quint64 requestId, int trackingId);
    void DetectorRequest(quint64 requestId, QString owner, QString action, QString camera,
                         QVariantMap arguments);
    void DetectorCancel(QString owner);
    void PocketAbort(QString owner);
    void TrackingCancel(QString owner);
    void ClaimObjectRequest(int trackingID, QString resultName, QString owner,
                            float minX, float maxX, float minY, float maxY,
                            int typeFilter, int leaseMs);
    void ReleaseObjectRequest(int trackingID, int uid, QString owner);
    void CompleteObjectRequest(int trackingID, int uid, QString owner);

    void SendPlannedMove(QString device, QString command, qint64 latestDispatchMs);
    void SendGcodeToDevice(QString deviceId, QString gcode);

    void AddObject(QString listName, QList<QStringList> objectsInfo);
    void AddObjectArray(QString listName, QList<QStringList> objectsInfo);
    void AddObjectArray2D(QString listName, QList<QStringList> objectsInfo, int rows, int cols);
    void AddObjectArray3D(QString listName, QList<QStringList> objectsInfo, int layers, int rows, int cols);

    void MoveToObject(QString listName, int objectId, float offsetX, float offsetY, float offsetZ);
    void MoveToObject3D(QString listName, int objectId, float offsetX, float offsetY, float offsetZ);
    void MoveToObject2D(QString listName, int objectId, float offsetX, float offsetY, float offsetZ);
    void MoveToFirstObject(QString listName);
    void MoveToLastObject(QString listName);
    void MoveToNearestObject(QString listName, float x, float y, float z);

    void AdjustZAxis(QString listName, int objectId, float z);
    void AdjustZAxis2D(QString listName, int objectId, float z);
    void AdjustZAxis3D(QString listName, int objectId, float z);

    void SetArrayMoveOrder(QString listName, int rows, int cols, int order);
    void SetArrayMoveOrder3D(QString listName, int layers, int rows, int cols, int order);

    void SetObjectNotPicked(QString listName, int objectId);
    void SetObjectPicked(QString listName, int objectId);

    void GetObjectValue(QString listName, int objectId, QString property);
    void GetObjectsCount(QString listName);
    void GetObjectsInArea(QString listName, QString inAreaListName, float min, float max, bool isXDirection);
    void GetObjectsInArea2D(QString listName, QString inAreaListName, float minX, float maxX, float minY, float maxY);
    void GetObjectsInArea3D(QString listName, QString inAreaListName, float minX, float maxX, float minY, float maxY, float minZ, float maxZ);

    void GetObjectsInRadius(QString listName, QString inAreaListName, float centerX, float centerY, float radius);
    void GetObjectsInRadius3D(QString listName, QString inAreaListName, float centerX, float centerY, float centerZ, float radius);

    void GetObjectsInPolygon(QString listName, QString inAreaListName, QList<QPointF> polygon);
    void GetObjectsInPolygon3D(QString listName, QString inAreaListName, QList<QVector3D> polygon);

    void GetObjectsInLine(QString listName, QString inAreaListName, QPointF start, QPointF end, float width);
    void GetObjectsInLine3D(QString listName, QString inAreaListName, QVector3D start, QVector3D end, float width);

    void GetObjectsInDirection(QString listName, QString inAreaListName, QPointF start, QPointF direction, float length, float width);
    void GetObjectsInDirection3D(QString listName, QString inAreaListName, QVector3D start, QVector3D direction, float length, float width);

    void GetObjectsByProperty(QString listName, QString inAreaListName, QString property, QString value);
    void GetObjectsByProperty2D(QString listName, QString inAreaListName, QString property, QString value);
    void GetObjectsByProperty3D(QString listName, QString inAreaListName, QString property, QString value);

    void SortObjects(QString listName, QString property, bool ascending);
    void SortObjects2D(QString listName, QString property, bool ascending);
    void SortObjects3D(QString listName, QString property, bool ascending);

    void FilterObjects(QString listName, QString inAreaListName, QString property, float min, float max);
    void FilterObjects2D(QString listName, QString inAreaListName, QString property, float min, float max);
    void FilterObjects3D(QString listName, QString inAreaListName, QString property, float min, float max);

    void GroupObjects(QString listName, QString inAreaListName, QString property);
    void GroupObjects2D(QString listName, QString inAreaListName, QString property);
    void GroupObjects3D(QString listName, QString inAreaListName, QString property);

    void GetObjectsStatistics(QString listName, QString property);
    void GetObjectsStatistics2D(QString listName, QString property);
    void GetObjectsStatistics3D(QString listName, QString property);

    void GetObjectsDistance(QString listName, int objectId1, int objectId2);
    void GetObjectsDistance2D(QString listName, int objectId1, int objectId2);
    void GetObjectsDistance3D(QString listName, int objectId1, int objectId2);

    void GetObjectsAngle(QString listName, int objectId1, int objectId2);
    void GetObjectsAngle2D(QString listName, int objectId1, int objectId2);
    void GetObjectsAngle3D(QString listName, int objectId1, int objectId2);

    void GetObjectsCenter(QString listName, QString inAreaListName);
    void GetObjectsCenter2D(QString listName, QString inAreaListName);
    void GetObjectsCenter3D(QString listName, QString inAreaListName);

    void GetObjectsBounds(QString listName, QString inAreaListName);
    void GetObjectsBounds2D(QString listName, QString inAreaListName);
    void GetObjectsBounds3D(QString listName, QString inAreaListName);

    void GetObjectsConvexHull(QString listName, QString inAreaListName);
    void GetObjectsConvexHull2D(QString listName, QString inAreaListName);
    void GetObjectsConvexHull3D(QString listName, QString inAreaListName);

    void GetObjectsCluster(QString listName, QString inAreaListName, int clusterCount);
    void GetObjectsCluster2D(QString listName, QString inAreaListName, int clusterCount);
    void GetObjectsCluster3D(QString listName, QString inAreaListName, int clusterCount);

    void GetObjectsPath(QString listName, QString inAreaListName, QString algorithm);
    void GetObjectsPath2D(QString listName, QString inAreaListName, QString algorithm);
    void GetObjectsPath3D(QString listName, QString inAreaListName, QString algorithm);

    void GetObjectsOptimalPath(QString listName, QString inAreaListName);
    void GetObjectsOptimalPath2D(QString listName, QString inAreaListName);
    void GetObjectsOptimalPath3D(QString listName, QString inAreaListName);

    void GetObjectsNearestNeighbor(QString listName, int objectId, int count);
    void GetObjectsNearestNeighbor2D(QString listName, int objectId, int count);
    void GetObjectsNearestNeighbor3D(QString listName, int objectId, int count);

    void GetObjectsKMeans(QString listName, QString inAreaListName, int k);
    void GetObjectsKMeans2D(QString listName, QString inAreaListName, int k);
    void GetObjectsKMeans3D(QString listName, QString inAreaListName, int k);

    void GetObjectsDBSCAN(QString listName, QString inAreaListName, float epsilon, int minPoints);
    void GetObjectsDBSCAN2D(QString listName, QString inAreaListName, float epsilon, int minPoints);
    void GetObjectsDBSCAN3D(QString listName, QString inAreaListName, float epsilon, int minPoints);

    void GetObjectsDelaunayTriangulation(QString listName, QString inAreaListName);
    void GetObjectsDelaunayTriangulation2D(QString listName, QString inAreaListName);
    void GetObjectsDelaunayTriangulation3D(QString listName, QString inAreaListName);

    void GetObjectsVoronoiDiagram(QString listName, QString inAreaListName);
    void GetObjectsVoronoiDiagram2D(QString listName, QString inAreaListName);
    void GetObjectsVoronoiDiagram3D(QString listName, QString inAreaListName);

    void GetObjectsMinimumSpanningTree(QString listName, QString inAreaListName);
    void GetObjectsMinimumSpanningTree2D(QString listName, QString inAreaListName);
    void GetObjectsMinimumSpanningTree3D(QString listName, QString inAreaListName);

    void GetObjectsTravelingSalesman(QString listName, QString inAreaListName);
    void GetObjectsTravelingSalesman2D(QString listName, QString inAreaListName);
    void GetObjectsTravelingSalesman3D(QString listName, QString inAreaListName);

    void GetObjectsShortestPath(QString listName, int startObjectId, int endObjectId);
    void GetObjectsShortestPath2D(QString listName, int startObjectId, int endObjectId);
    void GetObjectsShortestPath3D(QString listName, int startObjectId, int endObjectId);
    
    // Variable management signals
    void ChangeExternalVariable(QString value);
    void CatchVariable2(QString name, QVariant value);

private:
    QString gcodeScript;
    mutable QMutex beltMutex;
    BeltControls belt;
    bool verifyingBeltA = false;
    bool enterBeltCycle();
    bool latchBeltCycle();
    bool beltPositionMatchesA(const QString& response);
    QString cycleSourceDigest;
    std::shared_ptr<CellRecovery> recoveryStore;
    QString programPath;
    QString programName;
    mutable QReadWriteLock scriptMetadataLock;
    std::atomic_bool isRunning;
    std::atomic<ExecutionState> executionState{ExecutionState::Idle};

    //......... Global values

    QList<QString> gcodeList;
    QList<int> gcodeNumberList;
    int gcodeOrder;
    int currentGcodeEditorCursor;
    QString currentLine;
    QString response;
    QString transmitMsg;
    QString transmitDeviceId;
    QElapsedTimer elapsedTimer;
    
    // Cache for line numbers for optimized GOTO operations
    QMap<int, int> lineNumberCache;  // lineNumber -> gcodeOrder
    bool lineNumberCacheValid = false;
    
    // IF block state tracking
    struct IfBlockState {
        bool conditionMet;          // True if condition was met
        bool isExecuting;           // True if currently executing this block
        bool insideBlock;           // True if inside this block
        int startLine;              // Line where IF starts
        
        IfBlockState() : conditionMet(false), isExecuting(false), insideBlock(false), startLine(-1) {}
        IfBlockState(bool met, bool exec, int line) : conditionMet(met), isExecuting(exec), insideBlock(false), startLine(line) {}
    };
    
    QStack<IfBlockState> ifBlockStack;  // Stack to handle nested IF blocks
    
    // FOR loop state tracking
    enum ForLoopType {
        NUMERIC_FOR,    // FOR i = start TO end STEP step
        FOREACH_FOR     // FOR EACH item IN list
    };
    
    struct ForLoopState {
        ForLoopType type;           // Type of FOR loop
        QString counterVar;         // Counter variable name (without #)
        double startValue;           // Start value for numeric FOR
        double endValue;             // End value for numeric FOR
        double stepValue;            // Step value for numeric FOR
        double currentValue;         // Current counter value
        QString listName;           // List name for FOREACH
        int currentIndex;           // Current index for FOREACH
        int startLine;              // Line where FOR starts
        int endForLine;             // Line where ENDFOR is located
        
        ForLoopState() : type(NUMERIC_FOR), startValue(0), endValue(0), stepValue(1), 
                        currentValue(0), currentIndex(0), startLine(-1), endForLine(-1) {}
        ForLoopState(ForLoopType t, QString var, double start, double end, double step, int line)
            : type(t), counterVar(var), startValue(start), endValue(end), stepValue(step), 
              currentValue(start), currentIndex(0), startLine(line), endForLine(-1) {}
        ForLoopState(ForLoopType t, QString var, QString list, int line)
            : type(t), counterVar(var), listName(list), startValue(0), endValue(0), stepValue(1),
              currentValue(0), currentIndex(0), startLine(line), endForLine(-1) {}
    };
    
    QStack<ForLoopState> forLoopStack;  // Stack to handle nested FOR loops

    // WHILE loop state tracking
    struct WhileLoopState {
        QString condition;              // Condition expression
        int startLine;                  // Line where WHILE starts
        int endWhileLine;               // Line where ENDWHILE is located
        
        WhileLoopState() : startLine(-1), endWhileLine(-1) {}
        WhileLoopState(QString cond, int line) : condition(cond), startLine(line), endWhileLine(-1) {}
    };
    
    QStack<WhileLoopState> whileLoopStack;  // Stack to handle nested WHILE loops
    
    // SWITCH/CASE state tracking
    struct SwitchCaseState {
        QString switchVariable;         // Variable being switched on
        QString switchValue;            // Current value of switch variable
        int startLine;                  // Line where SWITCH starts
        int endSwitchLine;              // Line where ENDSWITCH is located
        bool caseMatched;               // Whether a case has been matched
        bool defaultFound;              // Whether default case was found
        
        SwitchCaseState() : startLine(-1), endSwitchLine(-1), caseMatched(false), defaultFound(false) {}
        SwitchCaseState(QString var, QString val, int line) : switchVariable(var), switchValue(val), startLine(line), endSwitchLine(-1), caseMatched(false), defaultFound(false) {}
    };
    
    QStack<SwitchCaseState> switchCaseStack;  // Stack to handle nested SWITCH statements
    
    // Loop control flags
    bool breakRequested;                // Flag for BREAK statement
    bool continueRequested;             // Flag for CONTINUE statement

    // Function call stacks
    struct CallFrame {
        QMap<QString, QVariant> locals;  // local variables (params + locals)
        QString retTarget;               // variable name (without #) to assign return value to
        QStack<IfBlockState> ifBlocks;
        QStack<ForLoopState> forLoops;
        QStack<WhileLoopState> whileLoops;
        QStack<SwitchCaseState> switches;
    };
    QStack<CallFrame> callStack;         // stack for function frames
    QStack<int> functionReturnStack;     // stack for return addresses
    
    // Variables for program control
    int returnPointerOrder;
    int returnSubProPointer[20];  // Array for subprogram pointers
    bool IsConveyorSync;
    QStringList deviceNames;

    // Execution gating flags
    bool waitForHomePosition = false;   // After sending G28, wait for Position response before proceeding
    quint64 pendingResponseToken = 0;   // Invalidate device-response timeouts when state changes
    quint64 expectedVisionRequestId = 0; // Exact camera request accepted by visionN.
    quint64 detectorRequestId = 0;
    QString detectorOwner, detectorResultTarget;
    QString pendingResponseVariable;   // Optional result target for Psend.
    QString pendingConditionExpression;
    QString pendingConditionMessage;
    QString pendingConditionResult; // Optional recoverable wait outcome (0/1).
    quint64 executionGeneration = 0;
    int pendingConditionTimeoutMs = 0;
    int pendingConditionPollMs = 20;
    quint64 pendingConditionToken = 0;
    QElapsedTimer pendingConditionTimer;
    
    // Simple function definition struct
    using SimpleFunctionDef = GScriptProgram::Function;

    QMap<QString, SimpleFunctionDef> functionDefinitions; // function name -> definition
    QMap<QString, int> labelDefinitions; // LABEL name -> line index (start of label line)

    // Pre-compiled regex patterns for better performance
    static const QRegularExpression m98Regex;
    static const QRegularExpression objectInAreaRegex;

    void prepareCurrentLine();
    bool shouldSkipLine();
    void collapseGcodeLine();
    int findClosingBracket(int openIndex);
    void normalizeOperators();
    
    // Performance optimization methods
    void buildLineNumberCache();
    bool handleGOTO_Optimized(int goID);
    QString normalizeWhitespace(const QString& line);
    void preprocessGcodeScript();  // Normalize entire script once

    bool isGlobalVariable(QString name);
    bool isConveyorGcode(QString gcode);
    bool isSlidingGcode(QString gcode);
    bool isEncoderGcode(QString gcode);
    bool isMovingGcode(QString gcode);

    bool findExeGcodeAndTransmit();

    void processVARIABLE();
    QString processFUNCTION(QString funcName, QStringList paras);
    
    // Missing function declarations
    bool handleGOTO(QList<QString> valuePairs, int i);
    bool handleIF(QList<QString> valuePairs, int i);
    bool handleELIF(QList<QString> valuePairs, int i);
    bool handleELSE(QList<QString> valuePairs, int i);
    bool handleENDIF(QList<QString> valuePairs, int i);
    void skipToNextConditional(); // Skip to next ELIF, ELSE, or ENDIF
    bool handleFOR(QList<QString> valuePairs, int i);
    bool handleENDFOR(QList<QString> valuePairs, int i);
    void skipToEndFor();
    bool executeForLoopIteration(); // Execute next iteration of FOR loop
    int findEndForLine(int startLine); // Find matching ENDFOR line
    
    bool handleWHILE(QList<QString> valuePairs, int i);
    bool handleENDWHILE(QList<QString> valuePairs, int i);
    void jumpToLine(int target);
    QHash<int, QList<int>> blockScopes;
    void unwindBranchesAfter(int line);
    void restoreCallerBlocks();
    bool handleBREAK();
    bool handleCONTINUE();
    int findEndWhileLine(int startLine) const;

    bool handleSWITCH(QList<QString> valuePairs, int i);
    bool handleCASE(QList<QString> valuePairs, int i);
    bool handleDEFAULT();
    bool handleENDSWITCH();
    int findEndSwitchLine(int startLine) const;
    int findMatchingSwitchBranch(int startLine, const QString& switchValue,
                                 bool* matchedCase);
    
    // Simple function methods
    bool handleFUNCTION(QList<QString> valuePairs, int i);
    bool handleENDFUNCTION(QList<QString> valuePairs, int i);
    bool handleRETURN(QList<QString> valuePairs, int i);
    bool callFunction(QString functionName, QStringList arguments);
    bool callFunction(QString functionName, QStringList arguments, const QString& retTarget);
    bool isFunctionCall(QString line);
    QString parseFunctionCall(QString line, QStringList& arguments);
    bool handleLOCAL(QList<QString> valuePairs, int i);
    bool handleJUMP(QList<QString> valuePairs, int i);

    bool handleVARIABLE(QList<QString> valuePairs, int i);
    bool handleDEFINE_SUBPROGRAM(QList<QString> valuePairs, int i);
    bool handleGCODE(QString transmitGcode);
    void handleSENT_TO_DEVICE(QList<QString> valuePairs, int i);
    void setExecutionState(ExecutionState state, const QString& message = QString());
    void finishExecution(bool abortActiveMotion, const QString& reason = QString(),
                         bool faulted = false);
    void requestActiveDeviceStop(const QString& deviceId, const QString& msg);
    void startPendingResponseTimeout(const QString& deviceId, const QString& msg, int timeoutMs = 120000);
    bool beginDeviceRequest(const QString& deviceId, const QString& msg,
                            int timeoutMs, const QString& responseVariable = QString(), qint64 latestDispatchMs = 0);
    void releaseDeviceLease(const QString& deviceId);
    bool isExplicitDeviceToken(const QString& token) const;
    void publishExecutionVariable(const QString& name, const QVariant& value);
    void faultExecution(const QString& message, bool abortActiveMotion = false);
    void pollResource(const QString& name, QDeadlineTimer deadline, quint64 generation);
    void pollPendingCondition();

    bool evaluateCondition(const QString& expression);
    QString calculateExpressions(QString expression);
    QString getLeftWord(QString s, int pos);
    QString getRightWord(QString s, int pos);
    QString deleteSpaces(QString s);
    QString formatSpaces(QString s);
    
    // Helpers for functions/expressions

    QStringList splitArgsRespectingParens(const QString& s);
    QString cleanedVarName(const QString& name) const; // remove leading '#', trim
    bool evaluatePureFunction(const QString& functionName, const QStringList& arguments, QString& outValue);
    float EvaluateFunctionToFloat(QString expression);
    QString getValueAsString(QString var);
    QVariant getValueAsQVariant(QString key);
    void updateVariables(QString str);
    void saveVariable(QString name, QString value);
    void saveVariable(QString name, QVariant value);
    void saveRuntimeVariable(const QString& name, const QVariant& value);
    void saveTypedVariable(QString name, const QVariant& value);
    bool tryGenerateMoveShortcut(const QStringList& tokens, QString& outGcode);
    bool resolvePointReference(const QString& token, QVector3D& outVec) const;
    bool variantToVector3D(const QVariant& value, QVector3D& outVec) const;
    bool parseVectorString(const QString& text, QVector3D& outVec) const;
    void processResponse(QString response);
    bool checkExclution(QString response);

    // Object management functions
    float setObjectPickedByIndex(QString resultListName, int resultIndex);
    float getObjectIndex(QString listName, int uid);

    ScriptActivity::Ticket m_activity;
    GScriptCloudPointService* m_cloudPointService = nullptr;
};

#endif
