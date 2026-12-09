/*
* GScript - new script language for robot automation
*/

#ifndef GCODE_SCRIPT
#define GCODE_SCRIPT

#include <QObject>
#include "UnityTool.h"
#include <QMap>
#include <QtMath>
#include <QMutex>
#include <QReadWriteLock>
#include <QElapsedTimer>
#include "Parameter.h"
#include <QFileInfo>
#include <QVector3D>
#include "QtMatrixCompat.h"
#include <QTransform>
#include <QVariant>
#include <QRegularExpression>
#include <QStack>
#include <QSet>
#include <atomic>
#include <memory>
#include "GScriptAnalyzer.h"
#include "GScriptSyntax.h"

class GScriptCloudPoint;
class SoftwareManager;

class GcodeScript : public QObject
{
    Q_OBJECT
public:
    explicit GcodeScript(QObject* parent = nullptr);
    ~GcodeScript();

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
        Faulted,
        Failed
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
    bool IsRunning();
    ExecutionState State() const;
    QList<GScriptDiagnostic> Validate(const QString& source) const;
    std::optional<GScriptSyntax::LiveSpeed> liveSpeed(int line, const QString& source) const;
    bool queueLiveSpeed(int line, const QString& source, quint64 run, double speed);
    // Any operand from GScriptSyntax::liveOperands, addressed by its column.
    std::optional<GScriptSyntax::LiveSpeed> liveValue(int line, const QString& source, int start) const;
    bool queueLiveValue(int line, const QString& source, int start, quint64 run, double value);

public slots:
    void ExecuteGcode(QString gcodes, int position);
    void GetResponse(QString deviceId, QString response);
    void FailDeviceRequest(const QString& device, const QString& command, const QString& reason);
    void GetTrackingResponse(quint64 requestId, QString deviceId, QString response, QVariantMap result);
    void GetDetectionList(quint64 requestId, quint64 frameId, QVariantMap result);
    void SendMsgToDevice(QString deviceId, QString msg);
    void TransmitNextGcode();
    void Stop();
    void StopAfterCurrentCommand();
    void ReceivedGcode(QString gcode);

signals:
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
    void DiagnosticsReady(QList<GScriptDiagnostic> diagnostics);
    void ExecutionStateChanged(GcodeScript::ExecutionState state, QString message);
    void ExecutionFinished(bool success, QString message);
    // Literal values retuned during the run, for writing back into the source.
    // Each entry: line (0-based), start, length, source (line text), text (new value).
    void LiveValuesKept(QVariantList edits);

    void UpdateTrackingRequest(int id);
    void GetObjectsRequest(int trackingID, QString inAreaListName, float min, float max, bool isXDirection);
    void GetObjectsCorrelatedRequest(quint64 requestId, int trackingID, QString inAreaListName,
                                     float min, float max, bool isXDirection);
    void CaptureAndDetectRequest(quint64 requestId, int trackingId);
    void DetectRequest(quint64 requestId, QString profile, bool allowTestMedia);
    void ClaimObjectRequest(int trackingID, QString resultName, QString owner,
                            float minX, float maxX, float minY, float maxY,
                            int typeFilter, int leaseMs);
    void ReleaseObjectRequest(int trackingID, int uid, QString owner);
    void CompleteObjectRequest(int trackingID, int uid, QString owner);
    void UpdateTrackingCorrelatedRequest(quint64 requestId, int trackingID);
    void ClaimObjectCorrelatedRequest(quint64 requestId, int trackingID, QString resultName, QString owner,
                                      float minX, float maxX, float minY, float maxY,
                                      int typeFilter, int leaseMs);
    void ReleaseObjectCorrelatedRequest(quint64 requestId, int trackingID, int uid, QString owner);
    void CompleteObjectCorrelatedRequest(quint64 requestId, int trackingID, int uid, QString owner);
    void ObjectsInRectangleRequest(quint64 requestId, int trackingID, double minX,
                                   double maxX, double minY, double maxY, int typeFilter);
    void SetObjectOffsetRequest(quint64 requestId, int trackingID, int uid, QString owner,
                                QVector3D offset, double angle);
    void RemoveObjectRequest(quint64 requestId, int trackingID, int uid, QString owner);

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
    QString programPath;
    QString programName;
    mutable QReadWriteLock scriptMetadataLock;
    std::atomic_bool isRunning;
    std::atomic<ExecutionState> executionState{ExecutionState::Idle};
    bool completedDeviceAction = false;
    // Stop was pressed while a robot command was in flight: end the program
    // when that command replies, so the robot stops at a known position.
    bool stopAfterReply = false;

    struct SpeedTarget {
        QString source;
        QString key;
        GScriptSyntax::SpeedOperand operand;
    };
    mutable QMutex m_liveSpeedLock;
    quint64 m_liveSpeedRun = 0;
    QHash<int, QList<SpeedTarget>> m_speedTargets;
    QSet<QString> m_positiveSpeeds;
    QHash<QString, double> m_pendingSpeeds;
    QHash<QString, double> m_liveSpeeds;
    QHash<int, QString> m_speedLines;
    // Jump cycles that cross each other or return to the same label form one
    // group: one pass runs all of them, and only the back-edges to mainStart
    // end that pass.
    struct LiveCycleGroup {
        int first = 0;
        int last = 0;
        int mainStart = -1;  // -1: no back-edge of the group is known to end the pass
    };
    struct LiveBody {
        int first = 0;      // first body line
        int end = 0;        // ENDFUNCTION / M99 line
        QList<int> callers; // lines (in any scope) that call this body
    };
    QList<LiveBody> m_liveBodies;            // FUNCTION and O-subprogram bodies
    QHash<int, int> m_lineBody;              // body line -> index in m_liveBodies
    QHash<QString, QList<int>> m_keyLines;   // live value key -> lines that use it
    QList<QPair<int, int>> m_backwardCycles;
    QList<int> m_cycleGroupOf;               // parallel to m_backwardCycles
    QList<LiveCycleGroup> m_cycleGroups;
    void prepareLiveSpeeds(const QStringList& lines);
    void latchLiveSpeeds(int firstLine, int lastLine);
    const SpeedTarget* liveTarget(int line, const QString& source, int start) const;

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
        float startValue;           // Start value for numeric FOR
        float endValue;             // End value for numeric FOR
        float stepValue;            // Step value for numeric FOR
        float currentValue;         // Current counter value
        QString listName;           // List name for FOREACH
        int currentIndex;           // Current index for FOREACH
        int startLine;              // Line where FOR starts
        int endForLine;             // Line where ENDFOR is located
        quint64 nestingOrder = 0;
        int ifDepth = 0;
        int switchDepth = 0;
        
        ForLoopState() : type(NUMERIC_FOR), startValue(0), endValue(0), stepValue(1), 
                        currentValue(0), currentIndex(0), startLine(-1), endForLine(-1) {}
        ForLoopState(ForLoopType t, QString var, float start, float end, float step, int line) 
            : type(t), counterVar(var), startValue(start), endValue(end), stepValue(step), 
              currentValue(start), currentIndex(0), startLine(line), endForLine(-1) {}
        ForLoopState(ForLoopType t, QString var, QString list, int line)
            : type(t), counterVar(var), startValue(0), endValue(0), stepValue(1), currentValue(0),
              listName(list), currentIndex(0), startLine(line), endForLine(-1) {}
    };
    
    QStack<ForLoopState> forLoopStack;  // Stack to handle nested FOR loops

    // WHILE loop state tracking
    struct WhileLoopState {
        QString condition;              // Condition expression
        int startLine;                  // Line where WHILE starts
        int endWhileLine;               // Line where ENDWHILE is located
        quint64 nestingOrder = 0;
        int ifDepth = 0;
        int switchDepth = 0;
        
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
    quint64 nextLoopNestingOrder = 0;

    // Function call stacks
    struct CallFrame {
        QMap<QString, QVariant> locals;  // local variables (params + locals)
        QString retTarget;               // variable name (without #) to assign return value to
        int ifDepth = 0;
        int forDepth = 0;
        int whileDepth = 0;
        int switchDepth = 0;
        QString functionName;
        int callLine = 0;
        int subprogramDepth = 0;
    };
    QStack<CallFrame> callStack;         // stack for function frames
    QStack<int> functionReturnStack;     // stack for return addresses
    void unwindFunctionFrame();
    
    // Variables for program control
    int returnPointerOrder;
    int returnSubProPointer[20];  // Array for subprogram pointers
    struct SubprogramFrame {
        int ifDepth = 0;
        int forDepth = 0;
        int whileDepth = 0;
        int switchDepth = 0;
        int functionDepth = 0;
    };
    SubprogramFrame subprogramFrames[20] = {};
    bool IsConveyorSync;
    QStringList deviceNames;

    // Execution gating flags
    bool waitForHomePosition = false;   // After sending G28, wait for Position response before proceeding
    quint64 pendingResponseToken = 0;   // Invalidate device-response timeouts when state changes
    quint64 executionGeneration = 0;   // Invalidate queued interpreter continuations across runs.
    quint64 expectedVisionRequestId = 0; // Exact camera request accepted by visionN.
    QString pendingDetectionList;
    quint64 expectedTrackingRequestId = 0;
    QString pendingClaimResult;
    bool requireCorrelatedTrackingResponse = false;
    bool pendingAreaResult = false;
    QString pendingResponseVariable;   // Optional result target for Psend.
    QString pendingConditionExpression;
    QString pendingConditionMessage;
    int pendingConditionTimeoutMs = 0;
    int pendingConditionPollMs = 20;
    quint64 pendingConditionToken = 0;
    QElapsedTimer pendingConditionTimer;
    
    // Simple function definition struct
    struct SimpleFunctionDef {
        QString name;
        QStringList parameters;  // Parameter names (without #)
        int startLine;
        int endLine;             // Inclusive ENDFUNCTION line
        
        SimpleFunctionDef() : startLine(-1), endLine(-1) {}
        SimpleFunctionDef(QString n, QStringList params, int line, int end = -1) 
            : name(n), parameters(params), startLine(line), endLine(end) {}
    };
    
    QMap<QString, SimpleFunctionDef> functionDefinitions; // function name -> definition
    QMap<QString, int> labelDefinitions; // LABEL name -> line index (start of label line)

    void prepareCurrentLine();
    bool shouldSkipLine();
    void collapseGcodeLine();
    int findClosingBracket(int openIndex);
    void normalizeOperators();
    
    // Performance optimization methods
    void buildLineNumberCache();
    bool handleGOTO_Optimized(int goID);
    void preprocessGcodeScript();  // Normalize entire script once

    bool isConveyorGcode(QString gcode);
    bool isSlidingGcode(QString gcode);
    bool isEncoderGcode(QString gcode);
    bool isMovingGcode(QString gcode);

    bool findExeGcodeAndTransmit();
    bool executeCurrentStatement();
    bool handleLoopControl(bool isContinue);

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
    bool executeForLoopIteration(); // Execute next iteration of FOR loop
    int findEndForLine(int startLine); // Find matching ENDFOR line
    
    bool handleWHILE(QList<QString> valuePairs, int i);
    bool handleENDWHILE(QList<QString> valuePairs, int i);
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
                         ExecutionState result = ExecutionState::Completed);
    void requestActiveDeviceStop(const QString& deviceId, const QString& msg);
    void startPendingResponseTimeout(const QString& deviceId, const QString& msg, int timeoutMs = 120000);
    bool beginDeviceRequest(const QString& deviceId, const QString& msg,
                            int timeoutMs, const QString& responseVariable = QString());
    void releaseDeviceLease(const QString& deviceId);
    bool isExplicitDeviceToken(const QString& token) const;
    void publishExecutionVariable(const QString& name, const QVariant& value);
    void faultExecution(const QString& message, bool abortActiveMotion = false);
    void pollPendingCondition();

    QString calculateExpressions(QString expression);
    QString formatSpaces(QString s);
    
    // Helpers for functions/expressions

    QStringList splitArgsRespectingParens(const QString& s);
    QString cleanedVarName(const QString& name) const; // remove leading '#', trim
    float EvaluateFunctionToFloat(QString expression);
    QString getValueAsString(QString var);
    QVariant getValueAsQVariant(QString key);
    void saveVariable(QString name, QString value);
    void saveVariable(QString name, QVariant value);
    void saveRuntimeVariable(const QString& name, const QVariant& value);
    bool tryGenerateMoveShortcut(const QStringList& tokens, QString& outGcode);
    bool resolvePointReference(const QString& token, QVector3D& outVec) const;
    bool variantToVector3D(const QVariant& value, QVector3D& outVec) const;
    bool parseVectorString(const QString& text, QVector3D& outVec) const;
    void processResponse(QString response);
    bool checkExclution(QString response);

    // The #cloudPoint... expression functions and their mapping.
    std::unique_ptr<GScriptCloudPoint> m_cloudPoint;
};

#endif
