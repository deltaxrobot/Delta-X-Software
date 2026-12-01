#include "GScriptSyntax.h"
/*
* GScript - new script language for robot automation
*/

#include "GcodeScript.h"
#include "CellRecovery.h"
#include <atomic>
#include <QPointer>
#include <QMutexLocker>
#include <QReadLocker>
#include <QWriteLocker>
#include <QMetaEnum>
#include <QCryptographicHash>
#include <QJsonObject>

namespace {
constexpr float NULL_NUMBER = -6789;
QMutex g_deviceLeaseMutex;
QHash<QString, QPointer<GcodeScript>> g_deviceLeases;

void upgradeLegacyBeltLoop(QList<QString>& lines)
{
    // Older saved copies have the same two legs but used an ordinary dwell.
    // Upgrade just the stock loop in the execution copy, preserving editor line numbers.
    const QString outbound = "G01 X[#BeltTune.Bx] Y[#BeltTune.By] Z[#BeltTune.Z] F[#BeltTune.Speed]";
    const QString returning = "G01 X[#BeltTune.Ax] Y[#BeltTune.Ay] Z[#BeltTune.Z] F[#BeltTune.ReturnSpeed]";
    for (int i = 1; i + 5 < lines.size(); ++i) {
        if (lines[i] != "M98 Pdelay(300)" || lines[i + 1] != outbound ||
            lines[i + 2] != returning || !lines[i + 3].startsWith("#BeltTune.Completed") ||
            lines[i + 5] != "M98 PlogMessage(\"Belt speed test complete. Robot returned to A.\")")
            continue;
        const bool finite = lines[i - 1].startsWith("FOR #BeltTune.Cycle ") && lines[i + 4] == "ENDFOR";
        const bool continuous = lines[i - 1].startsWith("WHILE #BeltTune.StopAfterCycle ") && lines[i + 4] == "ENDWHILE";
        if (!finite && !continuous) continue;
        lines[i] = "M98 PbeltCycle(300)";
        lines[i + 1].replace("#BeltTune.Speed", "#BeltCycle.Outbound");
        lines[i + 2].replace("#BeltTune.ReturnSpeed", "#BeltCycle.Return");
        lines[i + 5] = "M98 PbeltAtA()";
    }
}

bool isDeviceFaultResponse(const QString& response)
{
    const QString text = response.trimmed();
    return text.contains(QStringLiteral("error"), Qt::CaseInsensitive) ||
           text.startsWith(QStringLiteral("Unknown:"), Qt::CaseInsensitive) ||
           text.startsWith(QStringLiteral("Delta:EStop"), Qt::CaseInsensitive) ||
           text.compare(QStringLiteral("Delta:Stop"), Qt::CaseInsensitive) == 0 ||
           text.compare(QStringLiteral("Delta:Pause"), Qt::CaseInsensitive) == 0;
}

using GScriptSyntax::stripInlineComment;
}
#include "GScriptCloudPointService.h"
#include "PluginExtensionRegistry.h"
#include "VariableManager.h"
#include "VisionScriptBridge.h"
#include <QUuid>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <QStandardPaths>
#include <QDir>
#include <QDateTime>
#include <QDebug>
#include <QTimer>
#include <QRegularExpression>
#include <QPointF>

// Initialize static regex patterns for better performance
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
static constexpr QRegularExpression::PatternOptions kRegexOptimizeOption = QRegularExpression::PatternOptions();
#else
static constexpr QRegularExpression::PatternOptions kRegexOptimizeOption = QRegularExpression::OptimizeOnFirstUsageOption;
#endif

const QRegularExpression GcodeScript::m98Regex(
    "M98\\s+([A-Za-z][A-Za-z0-9_]*)(?:\\s*\\((.*)\\))?",
    kRegexOptimizeOption | QRegularExpression::CaseInsensitiveOption);
const QRegularExpression GcodeScript::objectInAreaRegex("\\(([^)]+)\\)", kRegexOptimizeOption);

// Initialize cloud point mapper member variables
GcodeScript::GcodeScript(QObject* parent)
    : QObject(parent)
    , isRunning(false)
    , returnPointerOrder(-1)
    , IsConveyorSync(false)
{
    qRegisterMetaType<GScriptDiagnostic>("GScriptDiagnostic");
    qRegisterMetaType<QList<GScriptDiagnostic>>("QList<GScriptDiagnostic>");
    qRegisterMetaType<GcodeScript::ExecutionState>("GcodeScript::ExecutionState");

    // Initialize array
    for (int i = 0; i < 20; i++) {
        returnSubProPointer[i] = -1;
    }
    
    // Initialize cloud point mapper
    m_cloudPointService = new GScriptCloudPointService(this);
}

GcodeScript::~GcodeScript()
{
    if (!detectorOwner.isEmpty()) {
        if(isRunning)emit PocketAbort(detectorOwner);
        emit DetectorCancel(detectorOwner);
    }
    releaseDeviceLease(transmitDeviceId);
}

GcodeScript::BeltControls GcodeScript::beltControls() const
{
    QMutexLocker lock(&beltMutex);
    return belt;
}

bool GcodeScript::queueBeltSpeeds(quint64 run, double outbound, double returning)
{
    if (!std::isfinite(outbound) || !std::isfinite(returning) || outbound <= 0 || returning <= outbound)
        return false;
    {
        QMutexLocker lock(&beltMutex);
        if (!run || belt.run != run || belt.stopAtA) return false;
        belt.nextOutbound = outbound;
        belt.nextReturn = returning;
    }
    emit beltControlsChanged();
    return true;
}

bool GcodeScript::requestBeltStopAtA(quint64 run)
{
    {
        QMutexLocker lock(&beltMutex);
        if (!run || belt.run != run) return false;
        belt.stopAtA = true;
    }
    emit beltControlsChanged();
    return true;
}

bool GcodeScript::enterBeltCycle()
{
    if (forLoopStack.isEmpty() && whileLoopStack.isEmpty()) {
        faultExecution("Belt cycle must be inside the A-B loop.");
        return false;
    }
    if (beltControls().run) return true;
    const double outbound = getValueAsQVariant("BeltTune.Speed").toDouble();
    const double returning = getValueAsQVariant("BeltTune.ReturnSpeed").toDouble();
    if (!std::isfinite(outbound) || !std::isfinite(returning) || outbound <= 0 || returning <= outbound) {
        faultExecution("Invalid belt test feeds.");
        return false;
    }
    {
        QMutexLocker lock(&beltMutex);
        belt = {executionGeneration, outbound, returning, outbound, returning, false};
    }
    emit beltControlsChanged();
    return true;
}

bool GcodeScript::latchBeltCycle()
{
    bool changed;
    {
        QMutexLocker lock(&beltMutex);
        if (belt.stopAtA) return false;
        changed = belt.outbound != belt.nextOutbound || belt.returning != belt.nextReturn;
        belt.outbound = belt.nextOutbound;
        belt.returning = belt.nextReturn;
    }
    if (changed) emit beltControlsChanged();
    return true;
}

bool GcodeScript::beltPositionMatchesA(const QString& response)
{
    const auto axes = response.trimmed().split(',');
    if (axes.size() < 3 || axes.size() > 6) return false;
    const QStringList target{"BeltTune.Ax", "BeltTune.Ay", "BeltTune.Z"};
    for (int i = 0; i < 3; ++i) {
        bool validPose, validTarget;
        const double position = axes[i].trimmed().toDouble(&validPose);
        const double expected = getValueAsQVariant(target[i]).toDouble(&validTarget);
        if (!validPose || !validTarget || !std::isfinite(position) || !std::isfinite(expected) ||
            std::abs(position - expected) > 0.5) return false;
    }
    return true;
}

void GcodeScript::SetGcodeScript(QString gcode)
{
    QWriteLocker locker(&scriptMetadataLock);
    gcodeScript = gcode;
}

QString GcodeScript::GetGcodeScript()
{
    QReadLocker locker(&scriptMetadataLock);
    return gcodeScript;
}

void GcodeScript::SetProgramPath(QString path)
{
    QWriteLocker locker(&scriptMetadataLock);
    programPath = path;
    QFileInfo fileInfo(programPath);
    programName = fileInfo.fileName();
}

QString GcodeScript::GetProgramPath()
{
    QReadLocker locker(&scriptMetadataLock);
    return programPath;
}

QString GcodeScript::GetProgramName()
{
    QReadLocker locker(&scriptMetadataLock);
    return programName;
}

bool GcodeScript::IsRunning()
{
    return isRunning.load(std::memory_order_acquire);
}

GcodeScript::ExecutionState GcodeScript::State() const
{
    return executionState.load(std::memory_order_acquire);
}

QList<GScriptDiagnostic> GcodeScript::Validate(const QString& source) const
{
    return GScriptAnalyzer::analyze(source).diagnostics;
}

void GcodeScript::setRecoveryStore(std::shared_ptr<CellRecovery> store)
{
    if (!isRunning) recoveryStore = std::move(store);
}

void GcodeScript::ExecuteGcode(QString gcodes, int startMode)
{
    m_cloudPointService->setScope(ProjectName);
    if (isRunning) {
        GScriptDiagnostic diagnostic;
        diagnostic.severity = GScriptDiagnostic::Error;
        diagnostic.code = "GSR1001";
        diagnostic.message = "This program thread is already running.";
        diagnostic.hint = "Stop the active run before starting another program.";
        emit DiagnosticsReady({diagnostic});
        emit LogMessage(diagnostic.message);
        return;
    }

    // QTextEdit normalizes line endings, while files received through the CLI
    // retain Windows CRLF. Normalize once at the runtime boundary so tokens,
    // labels and subprogram names never contain a trailing carriage return.
    gcodes.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    gcodes.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    setExecutionState(ExecutionState::Validating, "Validating program");
    const GScriptAnalysisResult analysis = GScriptAnalyzer::analyze(gcodes);
    emit DiagnosticsReady(analysis.diagnostics);
    if (analysis.hasErrors()) {
        QString firstError;
        for (const GScriptDiagnostic& diagnostic : analysis.diagnostics) {
            if (diagnostic.severity == GScriptDiagnostic::Error) {
                firstError = QString("Line %1: %2")
                                 .arg(diagnostic.line)
                                 .arg(diagnostic.message);
                break;
            }
        }
        const QString message = QString("Validation failed: %1 error(s), %2 warning(s).%3")
                                    .arg(analysis.errorCount())
                                    .arg(analysis.warningCount())
                                    .arg(firstError.isEmpty()
                                             ? QString()
                                             : QString(" %1").arg(firstError));
        publishExecutionVariable("Running", false);
        publishExecutionVariable("Succeeded", false);
        publishExecutionVariable("LastError", message);
        publishExecutionVariable("FinishedAt",
                                 QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        setExecutionState(ExecutionState::Faulted, message);
        emit LogMessage(message);
        emit ExecutionFinished(false, message);
        emit Finished();
        return;
    }

    blockScopes = analysis.blockScopes;
    SetGcodeScript(gcodes);
    cycleSourceDigest = QString::fromLatin1(QCryptographicHash::hash(
        gcodeScript.toUtf8(), QCryptographicHash::Sha256).toHex());
    isRunning = true;
    ++executionGeneration;
    m_activity.start();
    setExecutionState(ExecutionState::Running, "Program running");
    publishExecutionVariable("Running", true);
    publishExecutionVariable("Program", GetProgramName());
    publishExecutionVariable("StartedAt",
                             QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    publishExecutionVariable("LastError", QString());
    publishExecutionVariable("Response", QString());
    publishExecutionVariable("ActiveCondition", QString());

    QList<QString> tempGcodeList = gcodes.split('\n');

    gcodeList.clear();
    gcodeNumberList.clear();
    lineNumberCacheValid = false;  // Invalidate cache when gcodeList changes
    response.clear();
    transmitMsg.clear();
    transmitDeviceId.clear();
    waitForHomePosition = false;
    pendingResponseToken++;
    expectedVisionRequestId = 0;
    detectorRequestId = 0;
    detectorResultTarget.clear();
    detectorOwner = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (recoveryStore) {
        QString error;
        if (!recoveryStore->begin(detectorOwner, ID, cycleSourceDigest, &error)) {
            faultExecution(error, false); return;
        }
    }
    pendingResponseVariable.clear();
    pendingConditionExpression.clear();
    pendingConditionMessage.clear();
    pendingConditionResult.clear();
    pendingConditionTimeoutMs = 0;
    pendingConditionPollMs = 20;
    pendingConditionToken = 0;
    ActiveDevice = DefaultRobot;
    
    // Clear IF block stack when starting new script
    ifBlockStack.clear();
    
    // Clear FOR loop stack when starting new script
    forLoopStack.clear();
    whileLoopStack.clear();
    switchCaseStack.clear();
    breakRequested = false;
    continueRequested = false;
    
    // Clear function and label definitions and call stacks when starting new script
    functionDefinitions.clear();
    labelDefinitions.clear();
    callStack.clear();
    functionReturnStack.clear();

    if (startMode == BEGIN)
    {
        gcodeOrder = 0;
    }
    else
    {
        gcodeOrder = currentGcodeEditorCursor;
    }

    for (int i = 0; i < tempGcodeList.size(); i++)
    {
        QString line = tempGcodeList.at(i);

        // Preserve quoted spaces; use the same lexical preparation as execution.
        currentLine = line;
        prepareCurrentLine();
        line = currentLine;

        QList<QString> pairs = line.split(' ');
        if (pairs.count() > 1)
        {
            if (pairs[0] != "")
            {
                if (pairs[0].at(0) == 'N')
                {
                    int id = -1;
                    id = pairs[0].mid(1).toInt();

                    gcodeNumberList.append(id);
                }
            }
        }

        gcodeList.push_back(line);
    }

    upgradeLegacyBeltLoop(gcodeList);
    tempGcodeList.clear();

    // Pre-scan to collect all function definitions before execution
    preprocessGcodeScript();

    TransmitNextGcode();
}

void GcodeScript::GetResponse(QString deviceId, QString response)
{
    if (detectorRequestId) return;
    if (!isRunning)
        return;

    if (deviceId == transmitDeviceId && deviceId.startsWith("vision"))
    {
        const QStringList parts = response.split(':');
        if ((response.startsWith("FrameReady:") || response.startsWith("VisionError:")) &&
            parts.size() >= 2)
        {
            bool ok = false;
            const quint64 responseRequestId = parts.at(1).toULongLong(&ok);
            if (!ok || responseRequestId != expectedVisionRequestId)
                return; // A preview or another script's request may share visionN.

            if (response.startsWith("VisionError:")) {
                const QString message = QString("Vision request %1 failed: %2")
                                            .arg(responseRequestId)
                                            .arg(parts.mid(2).join(':'));
                saveRuntimeVariable("Response", response);
                saveRuntimeVariable("LastError", message);
                emit LogMessage(message);
                expectedVisionRequestId = 0;
                finishExecution(true, message, true);
                return;
            }
        }
        else
        {
            return; // Never unblock a vision wait with an uncorrelated response.
        }
    }

    if (deviceId == transmitDeviceId && response.startsWith("TrackingFault:"))
    {
        saveRuntimeVariable("Response", response);
        const QString message = QString("Tracking health fault: %1 (%2).")
                                    .arg(response, deviceId);
        saveRuntimeVariable("LastError", message);
        emit LogMessage(message);
        finishExecution(true, message, true);
        return;
    }

    if (deviceId == transmitDeviceId &&
        (response == "CompleteRejected" || response == "ReleaseRejected"))
    {
        saveRuntimeVariable("Response", response);
        const QString message = QString("Tracking ownership operation failed: %1 (%2).")
                                    .arg(response, deviceId);
        saveRuntimeVariable("LastError", message);
        emit LogMessage(message);
        finishExecution(true, message, true);
        return;
    }

    if (deviceId == transmitDeviceId && isDeviceFaultResponse(response))
    {
        const QString message = QString("Device %1 rejected '%2': %3")
                                    .arg(deviceId, transmitMsg, response.trimmed());
        faultExecution(message, true);
        return;
    }

    if (checkExclution(response))
        return;

    // Gate progression after homing: wait until Position data is received
    if (waitForHomePosition && deviceId == transmitDeviceId)
    {
        // Heuristic: Position response contains multiple comma-separated values
        if (response.count(',') >= 2)
        {
            // Position received; clear gate and proceed
            waitForHomePosition = false;
        }
        else
        {
            // Ignore intermediate responses while waiting for Position
            return;
        }
    }

    if (verifyingBeltA && deviceId == transmitDeviceId) {
        verifyingBeltA = false;
        if (!beltPositionMatchesA(response)) {
            faultExecution("Belt test ended without a confirmed position at A.", false);
            return;
        }
        bool stopAtA;
        {
            QMutexLocker lock(&beltMutex);
            stopAtA = belt.stopAtA;
            belt = {};
        }
        emit beltControlsChanged();
        if (stopAtA) {
            finishExecution(false, "Stopped at A.");
            return;
        }
        emit LogMessage("Belt speed test complete. Robot returned to A.");
    }
    processResponse(response);
    if (deviceId == transmitDeviceId)
    {
        // Invalidate the timeout immediately. The next statement may be local
        // and must not inherit a completed device wait.
        pendingResponseToken++;
        expectedVisionRequestId = 0;
        this->response = response;
        saveRuntimeVariable("Response", response);
        publishExecutionVariable("Response", response);
        if (!pendingResponseVariable.isEmpty())
            saveVariable(pendingResponseVariable, response);
        pendingResponseVariable.clear();
        releaseDeviceLease(deviceId);
        setExecutionState(ExecutionState::Running, "Device response received");
        TransmitNextGcode();
    }
}

void GcodeScript::DetectorReply(quint64 requestId, QString owner, QVariantMap result, QString error)
{
    if (!isRunning || !detectorRequestId || requestId != detectorRequestId || owner != detectorOwner) return;
    const bool plannedMove = transmitMsg=="M98 Pvisionmove";
    detectorRequestId = 0;
    ++pendingResponseToken;
    transmitDeviceId.clear();
    transmitMsg.clear();
    const auto target = detectorResultTarget;
    detectorResultTarget.clear();
    if (!error.isEmpty()) { faultExecution(error, false); return; }
    if(plannedMove){
        QElapsedTimer clock;clock.start();
        const auto age=clock.msecsSinceReference()-result["PlannedAtMs"].toLongLong();
        const auto cmd=result["MoveCommand"].toString();
        if(age<0 || age>50 || !cmd.startsWith("G01 ")){faultExecution("Stale or missing planned contact",false);return;}
        beginDeviceRequest(result["MoveRobot"].toString(),cmd,120000,{},result["PlannedAtMs"].toLongLong()+50);
        return;
    }
    if (!target.isEmpty())
        for (auto it = result.begin(); it != result.end(); ++it)
            saveRuntimeVariable(target + "." + it.key(), it.value());
    setExecutionState(ExecutionState::Running, "Object Detector response received");
    TransmitNextGcode();
}

void GcodeScript::SendMsgToDevice(QString deviceId, QString msg)
{
    beginDeviceRequest(deviceId, msg, 120000);
}

void GcodeScript::TransmitNextGcode()
{
    if (!isRunning)
        return;

    const ExecutionState currentState = executionState.load(std::memory_order_acquire);
    if (currentState == ExecutionState::WaitingForDevice ||
        currentState == ExecutionState::WaitingForTimer)
        setExecutionState(ExecutionState::Running, "Program running");

    if (gcodeOrder >= gcodeList.size())
    {
        finishExecution(false);

        return;
    }

    QElapsedTimer slice;
    slice.start();
    int instructions = 0;
    while (true)
    {
        // Yield to queued Stop, I/O and other workers without pumping a nested
        // event loop. A callback from an old run must never advance a new run.
        if (++instructions > 128 || slice.elapsed() >= 5) {
            const quint64 generation = executionGeneration;
            QTimer::singleShot(0, this, [this, generation] {
                if (isRunning && executionGeneration == generation)
                    TransmitNextGcode();
            });
            return;
        }
        currentLine = gcodeList.at(gcodeOrder);
        publishExecutionVariable("CurrentLine", gcodeOrder + 1);
        publishExecutionVariable("CurrentSource", currentLine);
        bool isGcode = true;

        if (currentLine == "")
        {
            isGcode = false;
            gcodeOrder += 1;
        }
        else
        {
            static const QRegularExpression lineNumber(R"rx(^N[0-9]+\s+)rx",
                                                        QRegularExpression::CaseInsensitiveOption);
            const auto number = lineNumber.match(currentLine);
            if (number.hasMatch()) currentLine.remove(0, number.capturedLength());

            try {
                isGcode = findExeGcodeAndTransmit();
            } catch (const std::exception& error) {
                faultExecution(QString("Line %1: %2").arg(gcodeOrder + 1).arg(QString::fromUtf8(error.what())));
                return;
            }
        }

        // The last instruction may still be awaiting its asynchronous result.
        // Only its completion callback may finish the program in that case.
        const ExecutionState state = executionState.load(std::memory_order_acquire);
        if (!isRunning || state == ExecutionState::WaitingForDevice ||
            state == ExecutionState::WaitingForTimer ||
            state == ExecutionState::WaitingForCondition)
            break;

        if (gcodeOrder >= gcodeList.size())
        {
            finishExecution(false);

            break;
        }

        if (isGcode == true)
        {
            break;
        }
    }
}

void GcodeScript::ExecuteFunction(QString functionName, QStringList paras)
{
    m_cloudPointService->setScope(ProjectName);
    // Ensure functions are pre-scanned
    if (functionDefinitions.isEmpty())
    {
        preprocessGcodeScript();
    }

    // Normalize function name for lookup
    QString normalizedName = functionName;
    if (normalizedName.startsWith("#"))
        normalizedName = normalizedName.mid(1);
    normalizedName = normalizedName.toUpper();

    // If function not found, try to pre-scan again (in case script changed)
    if (!functionDefinitions.contains(normalizedName))
    {
        preprocessGcodeScript();
    }

    // Call function if exists
    if (functionDefinitions.contains(normalizedName))
    {
        try {
            callFunction(normalizedName, paras);
        } catch (const std::exception& error) {
            faultExecution(QString::fromUtf8(error.what()));
        }
    }
}

void GcodeScript::Stop()
{
    if (!isRunning) {
        setExecutionState(ExecutionState::Idle, "Ready");
        return;
    }
    setExecutionState(ExecutionState::Stopping, "Stopping program");
    finishExecution(true, "GScript execution stopped.");
}

void GcodeScript::setExecutionState(ExecutionState state, const QString& message)
{
    executionState.store(state, std::memory_order_release);
    const QMetaEnum stateMeta = QMetaEnum::fromType<ExecutionState>();
    publishExecutionVariable("State", QString::fromLatin1(stateMeta.valueToKey(static_cast<int>(state))));
    publishExecutionVariable("StateMessage", message);
    emit ExecutionStateChanged(state, message);
}

void GcodeScript::finishExecution(bool abortActiveMotion, const QString& requestedReason,
                                  bool faulted)
{
    if (!isRunning)
        return;

    QString reason = requestedReason;
    const QString activeDeviceId = transmitDeviceId;
    const QString activeMsg = transmitMsg;

    isRunning = false;
    verifyingBeltA = false;
    bool hadControls;
    {
        QMutexLocker lock(&beltMutex);
        // Only the Position reply can acknowledge a cooperative stop.
        if (belt.stopAtA && !abortActiveMotion && !faulted) {
            faulted = true;
            reason = "Belt stop ended without verifying A.";
        }
        hadControls = belt.run != 0;
        belt = {};
    }
    if (hadControls) emit beltControlsChanged();
    ++executionGeneration;
    if (!detectorOwner.isEmpty()) { if(abortActiveMotion || faulted)emit PocketAbort(detectorOwner);emit DetectorCancel(detectorOwner); emit TrackingCancel(detectorOwner); }
    detectorRequestId = 0;
    detectorResultTarget.clear();
    pendingResponseToken++;
    pendingConditionToken = 0;
    pendingConditionExpression.clear();
    pendingConditionMessage.clear();
    pendingConditionResult.clear();
    expectedVisionRequestId = 0;
    waitForHomePosition = false;
    response.clear();
    transmitMsg.clear();
    transmitDeviceId.clear();

    if (abortActiveMotion && !activeDeviceId.isEmpty())
        requestActiveDeviceStop(activeDeviceId, activeMsg);
    releaseDeviceLease(activeDeviceId);

    m_activity.finish();

    gcodeList.clear();
    gcodeNumberList.clear();
    gcodeOrder = 0;
    currentLine.clear();
    lineNumberCacheValid = false;

    ifBlockStack.clear();
    forLoopStack.clear();
    whileLoopStack.clear();
    switchCaseStack.clear();
    breakRequested = false;
    continueRequested = false;

    functionDefinitions.clear();
    labelDefinitions.clear();
    callStack.clear();
    functionReturnStack.clear();

    if (!reason.isEmpty())
        emit LogMessage(reason);

    const bool userStopped = reason == QStringLiteral("GScript execution stopped.");
    bool success = !faulted && !userStopped;
    QString recoveryError;
    if (recoveryStore && !recoveryStore->finish(detectorOwner, success, reason, &recoveryError)) {
        success = false; faulted = true;
        emit LogMessage(recoveryError);
        publishExecutionVariable("LastError", recoveryError);
    }
    if (success && recoveryStore && recoveryStore->required()) {
        success = false; faulted = true;
        recoveryError = "Program ended with an unresolved checkpoint; open Recovery.";
        emit LogMessage(recoveryError);
        publishExecutionVariable("LastError", recoveryError);
    }
    publishExecutionVariable("Running", false);
    publishExecutionVariable("Succeeded", success);
    publishExecutionVariable("ActiveCondition", QString());
    publishExecutionVariable("FinishedAt",
                             QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    if (faulted)
        setExecutionState(ExecutionState::Faulted, recoveryError.isEmpty() ? reason : recoveryError);
    else if (userStopped)
        setExecutionState(ExecutionState::Idle, reason);
    else
        setExecutionState(ExecutionState::Completed,
                          reason.isEmpty() ? QStringLiteral("Program completed") : reason);

    emit ExecutionFinished(success, recoveryError.isEmpty() ? reason : recoveryError);
    emit Finished();
}

void GcodeScript::requestActiveDeviceStop(const QString& deviceId, const QString& msg)
{
    const QString normalizedDeviceId = deviceId.trimmed();
    const QString normalizedMsg = msg.trimmed().toUpper();

    if (normalizedDeviceId.contains("robot", Qt::CaseInsensitive))
    {
        emit SendGcodeToDevice(normalizedDeviceId, "M84");
        return;
    }

    if (normalizedDeviceId.contains("slider", Qt::CaseInsensitive))
    {
        emit SendGcodeToDevice(normalizedDeviceId, "M323");
        return;
    }

    if (normalizedDeviceId.contains("conveyor", Qt::CaseInsensitive))
    {
        const QRegularExpression channelRegex("C(\\d+)");
        const QRegularExpressionMatch channelMatch = channelRegex.match(normalizedMsg);
        const QString channel = channelMatch.hasMatch() ? channelMatch.captured(1) : QString();

        if (normalizedMsg.startsWith("M402") && !channel.isEmpty())
        {
            emit SendGcodeToDevice(normalizedDeviceId, QString("M402 C%1:0").arg(channel));
            return;
        }

        if (normalizedMsg.startsWith("M401") && !channel.isEmpty())
        {
            emit SendGcodeToDevice(normalizedDeviceId, QString("M401 C%1:0").arg(channel));
            return;
        }

        if (normalizedMsg.startsWith("M313"))
        {
            emit SendGcodeToDevice(normalizedDeviceId, "M313 0");
            return;
        }

        emit SendGcodeToDevice(normalizedDeviceId, "M311 0");
    }
}

void GcodeScript::startPendingResponseTimeout(const QString& deviceId, const QString& msg, int timeoutMs)
{
    setExecutionState(ExecutionState::WaitingForDevice,
                      QString("Waiting for %1").arg(deviceId));
    const quint64 expectedToken = pendingResponseToken;
    QTimer::singleShot(timeoutMs, this, [this, deviceId, msg, expectedToken]() {
        if (!isRunning)
            return;

        if (pendingResponseToken != expectedToken)
            return;

        if (transmitDeviceId != deviceId || transmitMsg != msg)
            return;

        const QString timeoutMessage =
            QString("GScript timed out waiting for %1 to respond to '%2'.").arg(deviceId, msg);

        response = "Timeout";
        saveRuntimeVariable("Response", response);
        saveRuntimeVariable("LastError", timeoutMessage);
        publishExecutionVariable("Response", response);
        publishExecutionVariable("LastError", timeoutMessage);
        emit LogMessage(timeoutMessage);
        finishExecution(true, "GScript execution stopped after a device response timeout.", true);
    });
}

bool GcodeScript::beginDeviceRequest(const QString& deviceId, const QString& msg,
                                     int timeoutMs, const QString& responseVariable, qint64 latestDispatchMs)
{
    const QString normalizedDevice = deviceId.trimmed().toLower();
    const QString normalizedMessage = msg.trimmed();
    static const QRegularExpression devicePattern(
        QStringLiteral("^(robot|conveyor|encoder|slider|device)\\d+$"),
        QRegularExpression::CaseInsensitiveOption);

    const bool pluginDevice =
        PluginExtensionRegistry::instance().hasDevice(normalizedDevice);
    if ((!devicePattern.match(normalizedDevice).hasMatch() && !pluginDevice) ||
        normalizedMessage.isEmpty()) {
        faultExecution(QString("Invalid device request: device='%1', command='%2'.")
                           .arg(deviceId, msg));
        return false;
    }

    if (recoveryStore) {
        QString error;
        if (!recoveryStore->beforeCommand(detectorOwner, normalizedDevice, normalizedMessage, &error)) {
            faultExecution(error, false); return false;
        }
    }
    QString busyOwnerId;
    {
        QMutexLocker locker(&g_deviceLeaseMutex);
        const QPointer<GcodeScript> owner = g_deviceLeases.value(normalizedDevice);
        if (owner && owner != this)
            busyOwnerId = owner->ID;
        else
            g_deviceLeases.insert(normalizedDevice, this);
    }
    if (!busyOwnerId.isEmpty()) {
        faultExecution(QString("Device %1 is busy in G-Script %2.")
                           .arg(normalizedDevice, busyOwnerId));
        return false;
    }

    transmitDeviceId = normalizedDevice;
    transmitMsg = normalizedMessage;
    pendingResponseVariable = cleanedVarName(responseVariable);
    pendingResponseToken++;
    publishExecutionVariable("ActiveDevice", transmitDeviceId);
    publishExecutionVariable("ActiveCommand", transmitMsg);
    setExecutionState(ExecutionState::WaitingForDevice,
                      QString("Waiting for %1").arg(transmitDeviceId));
    if (latestDispatchMs) emit SendPlannedMove(transmitDeviceId, transmitMsg, latestDispatchMs);
    else emit SendGcodeToDevice(transmitDeviceId, transmitMsg);
    startPendingResponseTimeout(transmitDeviceId, transmitMsg,
                                qBound(10, timeoutMs, 86400000));
    return true;
}

void GcodeScript::releaseDeviceLease(const QString& deviceId)
{
    const QString normalizedDevice = deviceId.trimmed().toLower();
    if (normalizedDevice.isEmpty())
        return;
    QMutexLocker locker(&g_deviceLeaseMutex);
    if (g_deviceLeases.value(normalizedDevice) == this)
        g_deviceLeases.remove(normalizedDevice);
}

bool GcodeScript::isExplicitDeviceToken(const QString& token) const
{
    static const QRegularExpression devicePattern(
        QStringLiteral("^(robot|conveyor|encoder|slider|device)\\d+$"),
        QRegularExpression::CaseInsensitiveOption);
    return devicePattern.match(token.trimmed()).hasMatch() ||
           PluginExtensionRegistry::instance().hasDevice(token.trimmed());
}

void GcodeScript::publishExecutionVariable(const QString& name, const QVariant& value)
{
    VariableManager::instance().updateVarScoped(
        ProjectName, QString("GScript.%1.%2").arg(ID, name), value,
        VariableManager::Persistence::Runtime);
}

void GcodeScript::pollResource(const QString& name, QDeadlineTimer deadline, quint64 generation)
{
    if (!isRunning || executionGeneration != generation) return;
    if (deadline.hasExpired()) { faultExecution("Shared resource timeout: " + name);return; }
    QString error;const int acquired = recoveryStore ? recoveryStore->lockResource(detectorOwner,name,&error) : -1;
    if (acquired < 0) { faultExecution(error.isEmpty() ? "Resource coordination is unavailable" : error); return; }
    if (acquired == 1) { ++gcodeOrder;setExecutionState(ExecutionState::Running,"Shared resource acquired");publishExecutionVariable("ActiveCondition",QString());TransmitNextGcode();return; }
    QTimer::singleShot(20,this,[this,name,deadline,generation]{pollResource(name,deadline,generation);});
}

void GcodeScript::faultExecution(const QString& message, bool abortActiveMotion)
{
    saveRuntimeVariable("LastError", message);
    publishExecutionVariable("LastError", message);
    finishExecution(abortActiveMotion, message, true);
}

void GcodeScript::pollPendingCondition()
{
    if (!isRunning || pendingConditionToken == 0 ||
        pendingConditionToken != pendingResponseToken)
        return;

    bool ok = false;
    double value = 0;
    try {
        value = calculateExpressions(pendingConditionExpression).trimmed().toDouble(&ok);
    } catch (const std::exception& error) {
        faultExecution(QString::fromUtf8(error.what()));
        return;
    }
    if (!ok || !std::isfinite(value)) {
        faultExecution("waitUntil condition must evaluate to a finite number.");
        return;
    }
    if (value != 0) {
        if (!pendingConditionResult.isEmpty()) saveRuntimeVariable(pendingConditionResult, 1);
        pendingConditionResult.clear();
        pendingConditionToken = 0;
        pendingConditionExpression.clear();
        pendingConditionMessage.clear();
        publishExecutionVariable("ActiveCondition", QString());
        setExecutionState(ExecutionState::Running, QStringLiteral("Program running"));
        TransmitNextGcode();
        return;
    }

    if (pendingConditionTimer.isValid() &&
        pendingConditionTimer.elapsed() >= pendingConditionTimeoutMs) {
        const QString message = pendingConditionMessage.isEmpty()
            ? QString("Condition timed out after %1 ms: %2")
                  .arg(pendingConditionTimeoutMs)
                  .arg(pendingConditionExpression)
            : pendingConditionMessage;
        pendingConditionToken = 0;
        publishExecutionVariable("ActiveCondition", QString());
        if (!pendingConditionResult.isEmpty()) {
            saveRuntimeVariable(pendingConditionResult, 0);
            pendingConditionResult.clear();
            pendingConditionExpression.clear();
            pendingConditionMessage.clear();
            setExecutionState(ExecutionState::Running, "Condition timed out; result is 0");
            TransmitNextGcode();
        } else {
            faultExecution(message);
        }
        return;
    }

    const quint64 expectedToken = pendingConditionToken;
    QTimer::singleShot(pendingConditionPollMs, this, [this, expectedToken]() {
        if (pendingConditionToken != expectedToken)
            return;
        pollPendingCondition();
    });
}

void GcodeScript::ReceivedGcode(QString gcode)
{
    ExecuteGcode(gcode, BEGIN);
}

void GcodeScript::prepareCurrentLine()
{
    // Normalize syntax only. Protocol payloads, paths and labels are literal.
    QString code = stripInlineComment(currentLine).trimmed();
    const int bodyStart = code.contains('(') ? GScriptSyntax::inlineBodyStart(code) : 0;
    const auto direct = GScriptSyntax::directCallStart(code.mid(bodyStart));
    if (direct.hasMatch() && GScriptAnalyzer::isPrimitive(direct.captured(1))) {
        // Keep arguments literal, just as for M98. Normalize the enclosing
        // conditional head so its tokenization still accepts tabs.
        const int argsStart = bodyStart + direct.capturedEnd();
        currentLine = code.left(argsStart).replace('\t', ' ') + code.mid(argsStart);
        return;
    }
    QStringList literals;
    QChar quote;
    int begin = -1;
    for (int at = 0; at < code.size(); ++at) {
        const QChar ch = code.at(at);
        if (quote.isNull() && (ch == '\'' || ch == '"')) {
            quote = ch; begin = at;
        } else if (!quote.isNull() && ch == quote) {
            literals.append(code.mid(begin, at - begin + 1));
            const QString marker = QString(QChar(0xE000)) + QString::number(literals.size() - 1) + QChar(0xE001);
            code.replace(begin, at - begin + 1, marker);
            at = begin + marker.size() - 1;
            quote = QChar();
        }
    }
    currentLine = code.replace('\t', ' ');
    if (!QRegularExpression(R"rx(^(?:N[0-9]+\s+)?M98\s)rx", QRegularExpression::CaseInsensitiveOption)
             .match(currentLine).hasMatch())
        normalizeOperators();
    currentLine = formatSpaces(currentLine);
    for (int n = 0; n < literals.size(); ++n)
        currentLine.replace(QString(QChar(0xE000)) + QString::number(n) + QChar(0xE001), literals[n]);
}

bool GcodeScript::shouldSkipLine()
{
    currentLine = stripInlineComment(currentLine).trimmed();
    if (currentLine.isEmpty()) {
        gcodeOrder++;
        return true;
    }
    return false;
}

void GcodeScript::collapseGcodeLine()
{
    QChar quote;
    for (int at = 0; at < currentLine.size(); ++at) {
        const QChar ch = currentLine.at(at);
        if (!quote.isNull()) { if (ch == quote) quote = QChar(); continue; }
        if (ch == '\'' || ch == '"') { quote = ch; continue; }
        if (ch != '[') continue;
        const int close = findClosingBracket(at);
        if (close < 0) { faultExecution("Unclosed coordinate expression."); return; }
        const QString result = calculateExpressions(currentLine.mid(at, close - at + 1));
        bool numeric = false;
        const double coordinate = result.toDouble(&numeric);
        if (!numeric || !std::isfinite(coordinate))
            throw std::runtime_error("Coordinate expression must evaluate to a finite number.");
        currentLine.replace(at, close - at + 1, result);
        at += result.size() - 1;
    }
}

int GcodeScript::findClosingBracket(int openIndex)
{
    int subBracNum = 1;
    for (int i = openIndex + 1; i < currentLine.length(); i++) {
        if (currentLine.at(i) == '[') subBracNum++;
        if (currentLine.at(i) == ']') {
            subBracNum--;
            if (subBracNum == 0) return i;
        }
    }
    return -1; // or throw an exception if unmatched bracket is an error
}

void GcodeScript::normalizeOperators()
{
    // Handle variable assignments first
    // Find variable assignments starting with # and containing =
    if (currentLine.contains('#') && currentLine.contains('=')) {
        // Use simple string replacement for variable assignments
        QRegularExpression varAssignRegex("(#[a-zA-Z_][a-zA-Z0-9_.]*)=([^\\s].*)");
        currentLine.replace(varAssignRegex, "\\1 = \\2");
    }
    
    // Comprehensive normalization of all operators in the entire line
    // Handle ALL cases of missing spaces around operators
    
    // 1. Handle comparison operators first (longer operators first to avoid conflicts)
    currentLine.replace(QRegularExpression("([^\\s])<=([^\\s])"), "\\1 <= \\2");  // both missing
    currentLine.replace(QRegularExpression("([^\\s])<=\\s"), "\\1 <= ");          // missing before
    currentLine.replace(QRegularExpression("\\s<=([^\\s])"), " <= \\1");          // missing after
    
    currentLine.replace(QRegularExpression("([^\\s])>=([^\\s])"), "\\1 >= \\2");
    currentLine.replace(QRegularExpression("([^\\s])>=\\s"), "\\1 >= ");
    currentLine.replace(QRegularExpression("\\s>=([^\\s])"), " >= \\1");
    
    currentLine.replace(QRegularExpression("([^\\s])!=([^\\s])"), "\\1 != \\2");
    currentLine.replace(QRegularExpression("([^\\s])!=\\s"), "\\1 != ");
    currentLine.replace(QRegularExpression("\\s!=([^\\s])"), " != \\1");
    
    currentLine.replace(QRegularExpression("([^\\s])==([^\\s])"), "\\1 == \\2");
    currentLine.replace(QRegularExpression("([^\\s])==\\s"), "\\1 == ");
    currentLine.replace(QRegularExpression("\\s==([^\\s])"), " == \\1");
    
    // 2. Handle arithmetic operators
    currentLine.replace(QRegularExpression("([^\\s])\\*([^\\s])"), "\\1 * \\2");
    currentLine.replace(QRegularExpression("([^\\s])\\*\\s"), "\\1 * ");
    currentLine.replace(QRegularExpression("\\s\\*([^\\s])"), " * \\1");
    
    currentLine.replace(QRegularExpression("([^\\s])/([^\\s])"), "\\1 / \\2");
    currentLine.replace(QRegularExpression("([^\\s])/\\s"), "\\1 / ");
    currentLine.replace(QRegularExpression("\\s/([^\\s])"), " / \\1");
    
    currentLine.replace(QRegularExpression("([^\\s])%([^\\s])"), "\\1 % \\2");
    currentLine.replace(QRegularExpression("([^\\s])%\\s"), "\\1 % ");
    currentLine.replace(QRegularExpression("\\s%([^\\s])"), " % \\1");
    
    currentLine.replace(QRegularExpression("([^\\s])\\+([^\\s])"), "\\1 + \\2");
    currentLine.replace(QRegularExpression("([^\\s])\\+\\s"), "\\1 + ");
    currentLine.replace(QRegularExpression("\\s\\+([^\\s])"), " + \\1");
    
    // 3. Handle subtraction carefully - avoid breaking negative numbers and G-code coordinates
    // Only add spaces if it's clearly a subtraction operation (not a negative number or G-code coordinate)
    // Don't add spaces for G-code coordinates like X-10, Y-20, Z-430, etc.
    // Use negative lookahead to avoid matching single letter followed by minus and digit
    currentLine.replace(QRegularExpression("(?<![A-Z])([a-zA-Z0-9_\\.\\]])\\-(?![0-9])([a-zA-Z0-9_\\.\\#])"), "\\1 - \\2");
    currentLine.replace(QRegularExpression("(?<![A-Z])([a-zA-Z0-9_\\.\\]])\\-\\s"), "\\1 - ");
    currentLine.replace(QRegularExpression("\\s\\-(?![0-9])([a-zA-Z0-9_\\.\\#])"), " - \\1");
    
    // 4. Handle single < and > (after handling <= and >=)
    currentLine.replace(QRegularExpression("([^\\s<])(<)([^\\s=])"), "\\1 \\2 \\3");
    currentLine.replace(QRegularExpression("([^\\s<])(<)\\s"), "\\1 \\2 ");
    currentLine.replace(QRegularExpression("\\s(<)([^\\s=])"), " \\1 \\2");
    
    currentLine.replace(QRegularExpression("([^\\s>])(>)([^\\s=])"), "\\1 \\2 \\3");
    currentLine.replace(QRegularExpression("([^\\s>])(>)\\s"), "\\1 \\2 ");
    currentLine.replace(QRegularExpression("\\s(>)([^\\s=])"), " \\1 \\2");
    
    // Clean up multiple spaces that might be created
    while (currentLine.contains("  ")) {
        currentLine.replace("  ", " ");
    }
}

bool GcodeScript::isGlobalVariable(QString name)
{
    if (name.isNull())
        return false;

    if (name.length() > 6)
    {
        if (name.indexOf("#GLOBAL") == 0)
            return true;
    }

    return false;
}

bool GcodeScript::isConveyorGcode(QString gcode)
{
    QString conveyorGcodes = "M310 M311 M312 M313";
    QString prefix = gcode.trimmed().section(' ', 0, 0).toUpper();
    if (conveyorGcodes.split(' ').contains(prefix))
        return true;
    return false;
}

bool GcodeScript::isSlidingGcode(QString gcode)
{
    QString conveyorGcodes = "M320 M321 M322 M323";
    QString prefix = gcode.trimmed().section(' ', 0, 0).toUpper();
    if (conveyorGcodes.split(' ').contains(prefix))
        return true;
    return false;
}

bool GcodeScript::isEncoderGcode(QString gcode)
{
    QString encoderGcodes = "M316 M317 M318 M319 M422";
    QString prefix = gcode.trimmed().section(' ', 0, 0).toUpper();
    if (encoderGcodes.split(' ').contains(prefix))
        return true;
    return false;
}

bool GcodeScript::isMovingGcode(QString gcode)
{
    QString movingGcodes = "G01 G00 G1 G0 G02 G03";
    QString prefix = gcode.trimmed().section(' ', 0, 0).toUpper();
    if (movingGcodes.split(' ').contains(prefix))
        return true;
    return false;
}

QString GcodeScript::getLeftWord(QString s, int pos)
{
    if (pos < 0)
        return "0";

    if (pos > s.length() - 1)
        return "0";

    QString word;

    while (1)
    {
        if (s[pos] != ' ')
        {
            pos--;
            if (pos < 0)
            {
                return "0";
            }
        }
        else
        {
            break;
        }
    }

    for (int index = pos; index >= 0; index--)
    {
        if (s[index] != ' ')
        {
            word.insert(0, s[index]);
        }
        else if (word.length() > 0)
        {
            break;
        }
    }

    return word;
}

QString GcodeScript::getRightWord(QString s, int pos)
{
    if (pos < 0)
        return "0";

    if (pos > s.length() - 1)
        return "0";

    QString word;

    while (1)
    {
        if (s[pos] != ' ')
        {
            pos++;
            if (pos == s.length())
            {
                return "0";
            }
        }
        else
        {
            break;
        }
    }

    for (int index = pos + 1; index < s.length(); index++)
    {
        if (s[index] != ' ')
        {
            word += s[index];
        }
        else if (word.length() > 0)
        {
            break;
        }
    }

    return word;
}

QString GcodeScript::deleteSpaces(QString s)
{
    while (s.indexOf(' ') > -1)
    {
        s.replace(" ", "");
    }
    return s;
}

QString GcodeScript::formatSpaces(QString s)
{
    QRegularExpression opRegExp("(?<!\\S)(\\+|\\*|\\/|\\%|\\(|\\)|\\^)(?!\\S)");
    s.replace(opRegExp, " \\1 ");

    return s;
}

bool GcodeScript::handleJUMP(QList<QString> valuePairs, int i)
{
    // Expect: JUMP labelName
    if (valuePairs.size() <= i + 1)
        return false;

    QString label = valuePairs[i + 1].trimmed();
    if (label.startsWith('#')) label = label.mid(1);
    label = label.toUpper();

    // Ensure labels are preprocessed
    if (labelDefinitions.isEmpty())
    {
        preprocessGcodeScript();
    }

    if (labelDefinitions.contains(label))
    {
        // Jump to the line after the label marker
        jumpToLine(labelDefinitions.value(label) + 1);
        return false;
    }
    else
    {
        // Try rescanning once more in case script changed
        preprocessGcodeScript();
        if (labelDefinitions.contains(label))
        {
            jumpToLine(labelDefinitions.value(label) + 1);
            return false;
        }
        // Label not found: skip line
        gcodeOrder++;
        return false;
    }
}

// Split a comma-separated argument list while respecting (), [], quotes
QStringList GcodeScript::splitArgsRespectingParens(const QString& s)
{ return GScriptSyntax::splitArgs(s); }

QString GcodeScript::cleanedVarName(const QString& name) const
{
    QString n = name;
    if (n.startsWith('#')) n = n.mid(1);
    return n.trimmed();
}

bool GcodeScript::tryGenerateMoveShortcut(const QStringList& tokens, QString& outGcode)
{
    if (tokens.isEmpty()) {
        return false;
    }

    QString command = tokens[0].trimmed().toUpper();
    if (command != "MOVE" && command != "MOVETO") {
        return false;
    }
    if (tokens.size() < 2) {
        return false;
    }

    QVector3D target;
    if (!resolvePointReference(tokens[1], target)) {
        return false;
    }

    double feedValue = -1.0;
    for (int i = 2; i < tokens.size(); ++i) {
        QString token = tokens[i].trimmed();
        if (token.isEmpty()) {
            continue;
        }
        if (token.startsWith(';')) {
            break;
        }
        if (token.startsWith("F", Qt::CaseInsensitive)) {
            QString feedExpr = token.mid(1).trimmed();
            if (feedExpr.isEmpty() && i + 1 < tokens.size()) {
                feedExpr = tokens[++i].trimmed();
            }
            if (!feedExpr.isEmpty()) {
                feedExpr.remove('[').remove(']');
                QString evaluated = calculateExpressions(feedExpr);
                bool ok = false;
                double value = evaluated.toDouble(&ok);
                if (ok && value > 0) {
                    feedValue = value;
                }
            }
        }
    }

    QString gcode = QString("G01 X%1 Y%2 Z%3")
                        .arg(target.x(), 0, 'f', 3)
                        .arg(target.y(), 0, 'f', 3)
                        .arg(target.z(), 0, 'f', 3);
    if (feedValue > 0) {
        gcode += QString(" F%1").arg(feedValue, 0, 'f', 3);
    }

    outGcode = gcode;
    return true;
}

bool GcodeScript::resolvePointReference(const QString& token, QVector3D& outVec) const
{
    QString trimmed = token.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }

    if (trimmed.startsWith('#')) {
        QString varName = cleanedVarName(trimmed);
        QVariant value = VariableManager::instance().getVarScoped(ProjectName, varName, QVariant());
        return variantToVector3D(value, outVec);
    }

    return parseVectorString(trimmed, outVec);
}

bool GcodeScript::variantToVector3D(const QVariant& value, QVector3D& outVec) const
{
    if (!value.isValid()) {
        return false;
    }

    if (value.canConvert<QVector3D>()) {
        outVec = value.value<QVector3D>();
        return true;
    }

    if (value.canConvert<QPointF>()) {
        QPointF point = value.toPointF();
        outVec = QVector3D(point.x(), point.y(), 0.0f);
        return true;
    }

    if (value.canConvert<QString>()) {
        return parseVectorString(value.toString(), outVec);
    }

    if (value.type() == QVariant::List) {
        QVariantList list = value.toList();
        if (list.size() >= 3) {
            bool okX = false, okY = false, okZ = false;
            double x = list[0].toDouble(&okX);
            double y = list[1].toDouble(&okY);
            double z = list[2].toDouble(&okZ);
            if (okX && okY && okZ) {
                outVec = QVector3D(x, y, z);
                return true;
            }
        }
    }

    return false;
}

bool GcodeScript::parseVectorString(const QString& text, QVector3D& outVec) const
{
    QString cleaned = text.trimmed();
    if (cleaned.startsWith("(") && cleaned.endsWith(")")) {
        cleaned = cleaned.mid(1, cleaned.length() - 2);
    }

    QStringList parts = cleaned.split(QRegularExpression("[,\\s]+"), Qt::SkipEmptyParts);
    if (parts.size() < 3) {
        return false;
    }

    bool okX = false, okY = false, okZ = false;
    double x = parts[0].toDouble(&okX);
    double y = parts[1].toDouble(&okY);
    double z = parts[2].toDouble(&okZ);
    if (okX && okY && okZ) {
        outVec = QVector3D(x, y, z);
        return true;
    }

    return false;
}

// Advanced whitespace normalization for better performance and cleaner parsing
QString GcodeScript::normalizeWhitespace(const QString& line)
{
    // Temporarily disabled - using simple processing instead
    return line;
}

// Preprocess entire gcode script: collect all FUNCTION definitions for later lookup
void GcodeScript::preprocessGcodeScript()
{
    const auto index = GScriptProgram::index(gcodeList);
    functionDefinitions = index.functions;
    labelDefinitions = index.labels;
}

void GcodeScript::processResponse(QString response)
{
    QRegularExpression pattern("^I\\d+\\sV\\d+$");

    QRegularExpressionMatch match = pattern.match(response);
    if (match.hasMatch())
    {
        QString value1 = response.split(' ')[0];
        QString value2 = response.split(' ')[1].split('V')[1];
        saveVariable(value1, value2);
    }
    else
    {

    }
}

bool GcodeScript::checkExclution(QString response)
{
    // Normalize
    const QString r = response.trimmed();

    // 1) Ignore empty and echo responses
    if (r.isEmpty() || r == transmitMsg)
        return true;

    // 2) If homing gate is active, ignore intermediate responses until Position data arrives
    if (waitForHomePosition)
    {
        // Position response is typically comma-separated values
        if (r.count(',') < 2)
            return true; // ignore until Position
    }

    // 3) Common OK ack should not be excluded
    if (r.compare("ok", Qt::CaseInsensitive) == 0)
        return false;

    // 4) Generic error handling: block progression on error messages
    if (r.contains("error", Qt::CaseInsensitive))
    {
        saveRuntimeVariable("LastError", r);
        return true; // do not proceed automatically on errors
    }

    // Default: do not exclude
    return false;
}

float GcodeScript::setObjectPickedByIndex(QString resultListName, int resultIndex)
{
    if (resultListName.isEmpty() || resultIndex < 0) {
        return 0.0f;
    }
    
    // Validate result list
    QVariant countVar = getValueAsQVariant(resultListName + ".Count");
    int count = countVar.toInt();
    if (resultIndex >= count) {
        return 0.0f;
    }
    
    // Get UID from result list (GetObjectsInArea result)
    QString uidVarName = resultListName + "." + QString::number(resultIndex) + ".UID";
    QVariant uidVar = getValueAsQVariant(uidVarName);
    int uid = uidVar.toInt();
    
    if (uid <= 0) {
        return 0.0f; // Invalid UID
    }
    
    // Send UID-based command for accurate tracking
    QString cmd = QString("SetObjectPickedByUID=Objects,%1").arg(uid);
    emit ChangeExternalVariable(cmd);
    
    return 1.0f; // Success
}

float GcodeScript::getObjectIndex(QString listName, int uid)
{
    if (listName.isEmpty() || uid < 0) {
        return -1.0f; // Invalid parameters
    }
    
    QVariant countVar = getValueAsQVariant(listName + ".Count");
    int count = countVar.toInt();
    
    for (int i = 0; i < count; i++) {
        QString uidVarName = listName + "." + QString::number(i) + ".UID";
        QVariant objUidVar = getValueAsQVariant(uidVarName);
        
        if (objUidVar.toInt() == uid) {
            return static_cast<float>(i); // Return index
        }
    }
    
    return -1.0f; // Object not found
}
