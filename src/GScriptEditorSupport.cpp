#include "GScriptSyntax.h"
#include "GScriptEditorSupport.h"
#include "GScriptAnalyzer.h"
#include "PluginExtensionRegistry.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>

namespace {
QString uncommentedLine(const QString& line)
{ return GScriptSyntax::stripInlineComment(line); }

QString codeWithoutStringsOrComment(const QString& line)
{
    QString result;
    result.reserve(line.size());
    bool singleQuoted = false;
    bool doubleQuoted = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (c == '\'' && !doubleQuoted) {
            singleQuoted = !singleQuoted;
            result.append(' ');
        } else if (c == '"' && !singleQuoted) {
            doubleQuoted = !doubleQuoted;
            result.append(' ');
        } else if (c == ';' && !singleQuoted && !doubleQuoted) {
            break;
        } else {
            result.append(singleQuoted || doubleQuoted ? QChar(' ') : c);
        }
    }
    return result;
}

int activeArgument(const QString& text, int openParenthesis)
{
    int argument = 1;
    int depth = 0;
    bool singleQuoted = false;
    bool doubleQuoted = false;
    for (int i = openParenthesis + 1; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c == '\'' && !doubleQuoted) {
            singleQuoted = !singleQuoted;
            continue;
        }
        if (c == '"' && !singleQuoted) {
            doubleQuoted = !doubleQuoted;
            continue;
        }
        if (singleQuoted || doubleQuoted)
            continue;
        if (c == '(' || c == '[')
            ++depth;
        else if (c == ')' || c == ']') {
            if (depth == 0)
                return -1;
            --depth;
        } else if (c == ',' && depth == 0) {
            ++argument;
        }
    }
    return argument;
}

QString number(double value)
{
    return QString::number(value, 'f', 3).remove(QRegularExpression("\\.?0+$"));
}
}

QStringList GScriptEditorSupport::builtInCompletions()
{
    QStringList result = {
        "SELECT", "LOCAL", "FUNCTION", "ENDFUNCTION", "RETURN",
        "IF", "ELIF", "ELSE", "ENDIF", "THEN", "FOR", "TO", "STEP",
        "ENDFOR", "WHILE", "ENDWHILE", "SWITCH", "CASE", "DEFAULT",
        "ENDSWITCH", "BREAK", "CONTINUE", "LABEL", "JUMP", "GOTO",
        "SYNC", "G00", "G01", "G04", "G28", "M03", "M05", "M42",
        "M84", "M85", "M98", "M204", "M311", "M317",
        "Psend", "PatomicAdd", "PcompareExchange", "Passert", "PwaitUntil", "PupdateTracking",
        "PobjectClaim", "PobjectRelease", "PobjectComplete",
        "PcaptureAndDetect", "PclaimObject", "PreleaseObject",
        "PwaitSignal", "PvisionProfile", "PvisionMove", "PvisionRoute", "PvisionPick", "PvisionRefresh", "PvisionConveyor", "PvisionRobotFrame", "PvisionQueue", "PvisionQueueReset", "PvisionRead", "PvisionObject", "PvisionWait", "PvisionClaim", "PvisionRelease",
        "PvisionComplete", "PvisionStart", "PvisionStop",
        "PcompleteObject", "Pdelay", "PbeltCycle", "PbeltAtA", "PaddObject", "PclearObjects",
        "PdeleteFirstObject", "PdeleteObject", "PpauseCamera",
        "PcaptureCamera", "PresumeCamera", "PlogMessage", "PcycleEvent", "Pcheckpoint", "PresourceLock", "PresourceUnlock",
        "PsyncConveyor", "PstopSyncConveyor", "PsendGcode",
        "PpocketSetup", "PpocketFrame", "PpocketClaim", "PpocketRefresh", "PpocketComplete",
        "PpocketRelease", "PpocketArm", "PpocketClear", "PpocketStatus"
    };
    const auto legacy = result;
    for (const auto& candidate : legacy)
        if (candidate.startsWith('P') && GScriptAnalyzer::isPrimitive(candidate.mid(1)))
            result.append(candidate.mid(1));
    for (int i = 0; i < 8; ++i) {
        result << QString("robot%1").arg(i)
               << QString("conveyor%1").arg(i)
               << QString("encoder%1").arg(i)
               << QString("slider%1").arg(i)
               << QString("device%1").arg(i)
               << QString("tracking%1").arg(i);
    }
    for (const PluginGScriptPrimitive& primitive :
         PluginExtensionRegistry::instance().gscriptPrimitives()) {
        result << QStringLiteral("P") + primitive.name << primitive.name;
    }
    result.removeDuplicates();
    result.sort(Qt::CaseInsensitive);
    return result;
}

QString GScriptEditorSupport::signatureHelp(const QString& line, int cursorColumn)
{
    const QString beforeCursor = uncommentedLine(line.left(qBound(0, cursorColumn, line.size())));
    static const QRegularExpression legacyPattern(
        R"rx(^\s*(?:N[0-9]+\s+)?M98\s+P([A-Za-z_][A-Za-z0-9_]*)\s*\()rx",
        QRegularExpression::CaseInsensitiveOption);
    const int bodyStart = GScriptSyntax::inlineBodyStart(beforeCursor);
    const auto body = beforeCursor.mid(bodyStart);
    auto selected = legacyPattern.match(body);
    const bool direct = !selected.hasMatch();
    if (direct) selected = GScriptSyntax::directCallStart(body);
    if (!selected.hasMatch()) return {};
    auto name = selected.captured(1).toLower().remove('_');
    if (direct && !GScriptAnalyzer::isPrimitive(name)) return {};

    const int openParenthesis = bodyStart + selected.capturedEnd() - 1;
    const int argument = activeArgument(beforeCursor, openParenthesis);
    if (argument < 1)
        return QString();

    static const QHash<QString, QString> signatures = {
        {"send", "M98 Psend(deviceId, command[, responseVariable[, timeoutMs]])"},
        {"sendgcode", "M98 PsendGcode(deviceId, command[, responseVariable[, timeoutMs]])"},
        {"atomicadd", "M98 PatomicAdd(#shared, delta)"},
        {"compareexchange", "M98 PcompareExchange(#shared, expected, desired, #changed)"},
        {"assert", "M98 Passert(condition[, message])"},
        {"waituntil", "M98 PwaitUntil(condition, timeoutMs[, pollMs[, message[, resultVariable]]])"},
        {"updatetracking", "M98 PupdateTracking([trackingId])"},
        {"captureanddetect", "M98 PcaptureAndDetect([trackingId])"},
        {"objectclaim", "M98 PobjectClaim(source, result[, camera: algorithm, class, lease | tracking: minX, maxX, minY, maxY, type, lease])"},
        {"objectrelease", "M98 PobjectRelease(source, result)"},
        {"objectcomplete", "M98 PobjectComplete(source, result)"},
        {"claimobject", "M98 PclaimObject(trackingId, result, owner, minX, maxX, minY, maxY, typeFilter, leaseMs)"},
        {"releaseobject", "M98 PreleaseObject(trackingId, uid, owner)"},
        {"completeobject", "M98 PcompleteObject(trackingId, uid, owner)"},
        {"pocketsetup", "M98 PpocketSetup(name, trackingId, pitchMm, encoderDatumMm, x, y, z, dx, dy, dz, trackedTravelMm, maximumSpeedMmS)"},
        {"pocketframe", "M98 PpocketFrame(name, robot, tx, ty, tz, r00, r01, r02, r10, r11, r12, r20, r21, r22)"},
        {"pocketclaim", "M98 PpocketClaim(name, result, robot, minX, maxX, minY, maxY, claimToReleaseMs, leaseMs)"},
        {"pocketrefresh", "M98 PpocketRefresh(name, token, result)"},
        {"pocketcomplete", "M98 PpocketComplete(name, token)"},
        {"pocketrelease", "M98 PpocketRelease(name, token) ; Only before physical placement begins"},
        {"pocketarm", "M98 PpocketArm(name) ; Stopped belt, aligned reference, no active workers"},
        {"pocketclear", "M98 PpocketClear(name) ; Stop workers and clear all boxes first"},
        {"pocketstatus", "M98 PpocketStatus(name, result)"},
        {"waitsignal","M98 PwaitSignal(signalName, state, timeoutMs)"},
        {"visionroute","M98 PvisionRoute(cameraId, robotId, hover, travelFeed, contactFeed, W, toolX, toolY, toolZ, rotate)"},
        {"visionprofile","M98 PvisionProfile(cameraId, robotId, #Job)"},
        {"visionmove","M98 PvisionMove(cameraId, token, approach|contact)"},
        {"visionpick", "M98 PvisionPick(cameraId, result, robot, minX, maxX, minY, maxY[, algorithm[, classId[, leaseMs[, leadMs[, anglePolicy]]]]])"},
        {"visionrefresh", "M98 PvisionRefresh(cameraId, token, result)"},
        {"visionrobotframe", "M98 PvisionRobotFrame(cameraId, robotId, tx, ty, tz, r00, r01, r02, r10, r11, r12, r20, r21, r22)"},
        {"visionqueue", "M98 PvisionQueue(cameraId, maxTravelMm, maxAgeMs, identityToleranceMm)"},
        {"visionqueuereset", "M98 PvisionQueueReset(cameraId) ; Only after clearing the entire conveyor"},
        {"visionconveyor", "M98 PvisionConveyor(cameraId, trackingId, directionX, directionY[, latencyMs[, directionZ]])"},
        {"visionread", "M98 PvisionRead(cameraId, result)"},
        {"visionobject", "M98 PvisionObject(cameraId, index, result)"},
        {"visionwait", "M98 PvisionWait(cameraId, result, timeoutMs)"},
        {"visionclaim", "M98 PvisionClaim(cameraId, result[, algorithm[, classId[, leaseMs[, leadMs[, anglePolicy]]]]])"},
        {"visionrelease", "M98 PvisionRelease(cameraId, token)"},
        {"visioncomplete", "M98 PvisionComplete(cameraId, token)"},
        {"visionstart", "M98 PvisionStart(cameraId)"},
        {"visionstop", "M98 PvisionStop(cameraId)"},
        {"delay", "M98 Pdelay(milliseconds)"},
        {"beltcycle", "M98 PbeltCycle(dwellMs)"},
        {"beltata", "M98 PbeltAtA()"},
        {"addobject", "M98 PaddObject(list, type, x, y, z, width, length, angle)"},
        {"clearobjects", "M98 PclearObjects(list)"},
        {"logmessage", "M98 PlogMessage(message)"},
        {"cycleevent", "M98 PcycleEvent(phase, cycle, uid, robot, evidence)"},
        {"checkpoint", "M98 Pcheckpoint(phase, cycle, uid, robot, tool, evidence)"},
        {"resourcelock", "M98 PresourceLock(name, timeoutMs)"},
        {"resourceunlock", "M98 PresourceUnlock(name)"},
        {"deleteobject", "M98 PdeleteObject(objectIndex)"},
        {"syncconveyor", "M98 PsyncConveyor (legacy flag; use SYNC robotN (vx, vy, vz))"},
        {"stopsyncconveyor", "M98 PstopSyncConveyor (legacy flag)"}
    };
    auto signature = signatures.value(name);
    if (GScriptSyntax::isBareLegacyPrimitive(name)) {
        const auto spelling = selected.captured(1);
        signature = direct ? spelling + "()" : "M98 P" + spelling;
    }
    if (signature.isEmpty()) {
        for (const auto& primitive : PluginExtensionRegistry::instance().gscriptPrimitives()) {
            if (primitive.name == name) {
                signature = primitive.signature;
                break;
            }
        }
    }
    if (signature.isEmpty()) return {};
    if (direct && signature.startsWith("M98 P", Qt::CaseInsensitive))
        signature.remove(0, 5);
    return QStringLiteral("%1  •  parameter %2").arg(signature).arg(argument);
}

QStringList GScriptEditorSupport::referencedVariables(const QString& source)
{
    static const QRegularExpression variablePattern(
        QStringLiteral("#([A-Za-z0-9_][A-Za-z0-9_.]*)"));
    QSet<QString> unique;
    const QStringList lines = source.split('\n');
    for (const QString& rawLine : lines) {
        auto matches = variablePattern.globalMatch(codeWithoutStringsOrComment(rawLine));
        while (matches.hasNext()) {
            const QString name = normalizeWatchName(matches.next().captured(1));
            if (!name.isEmpty())
                unique.insert(name);
        }
    }
    QStringList result = unique.values();
    result.sort(Qt::CaseInsensitive);
    return result;
}

QString GScriptEditorSupport::normalizeWatchName(const QString& name)
{
    QString result = name.trimmed();
    while (result.startsWith('#'))
        result.remove(0, 1);
    while (result.startsWith('.'))
        result.remove(0, 1);
    while (result.endsWith('.'))
        result.chop(1);
    if (result.contains(QRegularExpression("\\s")))
        return QString();
    if (!QRegularExpression("^[A-Za-z0-9_][A-Za-z0-9_.]*$").match(result).hasMatch())
        return QString();
    return result;
}

QString GScriptEditorSupport::visionTemplate(int trackingId, int loopDelayMs)
{
    trackingId = qBound(0, trackingId, 999);
    loopDelayMs = qBound(0, loopDelayMs, 60000);
    return QString(
        "; Vision/tracking worker generated by Delta X Software\n"
        "; Run exactly one vision worker for tracking %1.\n\n"
        "LABEL VISION_LOOP\n"
        "M98 PcaptureAndDetect(%1)\n"
        "M98 Pdelay(%2)\n"
        "JUMP VISION_LOOP\n")
        .arg(trackingId)
        .arg(loopDelayMs);
}

QString GScriptEditorSupport::robotTemplate(const GScriptRobotTemplateOptions& rawOptions)
{
    GScriptRobotTemplateOptions options = rawOptions;
    options.trackingId = qBound(0, options.trackingId, 999);
    options.robotId = qBound(0, options.robotId, 999);
    options.typeFilter = qBound(-1, options.typeFilter, 999999);
    if (options.minX > options.maxX)
        qSwap(options.minX, options.maxX);
    if (options.minY > options.maxY)
        qSwap(options.minY, options.maxY);
    QString vacuum = normalizeWatchName(options.vacuumVariable);
    if (vacuum.isEmpty())
        vacuum = QString("Vacuum.R%1.OK").arg(options.robotId);

    const QString prefix = QString("R%1").arg(options.robotId);
    const QString feedback = options.useVacuumFeedback
        ? QString("        M98 PwaitUntil(#%1 == 1,500,10,\"robot%2: vacuum timeout\")\n")
              .arg(vacuum).arg(options.robotId)
        : QStringLiteral("        M98 Pdelay(60)\n");

    return QString(
        "; Robot worker generated by Delta X Software\n"
        "; Verify every pose, zone and safety limit before enabling motion.\n\n"
        "SELECT robot%1\n\n"
        "#%2SafeZ = -260\n"
        "#%2PickZ = -335\n"
        "#%2PlaceX = 0\n"
        "#%2PlaceY = 0\n"
        "#%2PlaceZ = -330\n"
        "#%2AngleOffset = 0\n"
        "#%2BeltVector = (0,200,0)\n"
        "#%2Owner = \"robot%1\"\n"
        "#%2MinConfidence = 0.60\n\n"
        "M98 Passert(#%2SafeZ > #%2PickZ,\"robot%1: Safe Z must be above Pick Z\")\n"
        "M05\n"
        "SYNC robot%1 #%2BeltVector\n\n"
        "LABEL %2_LOOP\n"
        "M98 PclaimObject(%3,#%2Target,#%2Owner,%4,%5,%6,%7,%8,30000)\n\n"
        "IF #%2Target.Found == 1\n"
        "    IF #%2Target.Confidence >= #%2MinConfidence\n"
        "        #%2Pick = #%3.ConveyorToRobot%1.Map(#%2Target.X,#%2Target.Y)\n"
        "        #%2PickA = #%2Target.A + #%2AngleOffset\n\n"
        "        G01 X[#%2Pick.X] Y[#%2Pick.Y] Z[#%2SafeZ] W[#%2PickA] F1200 SYNC\n"
        "        G01 X[#%2Pick.X] Y[#%2Pick.Y] Z[#%2PickZ] W[#%2PickA] F500 SYNC\n"
        "        M03\n"
        "%9"
        "        M98 PcompleteObject(%3,#%2Target.UID,#%2Owner)\n\n"
        "        G01 Z[#%2SafeZ] F700\n"
        "        G01 X[#%2PlaceX] Y[#%2PlaceY] Z[#%2SafeZ] W0 F1200\n"
        "        G01 Z[#%2PlaceZ] F500\n"
        "        M05\n"
        "        M98 Pdelay(60)\n"
        "        G01 Z[#%2SafeZ] F700\n"
        "    ELSE\n"
        "        M98 PreleaseObject(%3,#%2Target.UID,#%2Owner)\n"
        "    ENDIF\n"
        "ENDIF\n\n"
        "M98 Pdelay(20)\n"
        "JUMP %2_LOOP\n")
        .arg(options.robotId)
        .arg(prefix)
        .arg(options.trackingId)
        .arg(number(options.minX))
        .arg(number(options.maxX))
        .arg(number(options.minY))
        .arg(number(options.maxY))
        .arg(options.typeFilter)
        .arg(feedback);
}

QString GScriptEditorSupport::detectorPickTemplate(const GScriptDetectorPickOptions& o)
{
    // Camera IDs come from the workspace, but also validate callers of this helper.
    if (!QRegularExpression("^[A-Za-z0-9_-]+$").match(o.cameraId).hasMatch()) return {};
    const QString r = QString::number(qBound(0, o.robotId, 999));
    const QString p = "R" + r;
    const QString camera = "\"" + o.cameraId + "\"";
    const QString algorithm = QStringList{"Blob", "Circle", "Template", "YOLO", "QR", "External"}.contains(o.algorithm) ? o.algorithm : "Blob";
    QString code =
        "; Object Detector pick & place — " + QString(o.conveyor ? "moving conveyor" : "stationary tray") + "\n"
        "; Camera Coordinates must be calibrated directly in robot" + r + " mm.\n"
        "; DryRun=1 logs/releases candidates. Set all poses, then Configured=1 and DryRun=0 for motion.\n"
        "SELECT robot" + r + "\n"
        "#" + p + "DryRun = 1\n#" + p + "Configured = 0\n"
        "#" + p + "SafeZ = 0\n#" + p + "PickZ = 0\n"
        "#" + p + "PlaceX = 0\n#" + p + "PlaceY = 0\n#" + p + "PlaceZ = 0\n"
        "#" + p + "TravelFeed = " + QString(o.conveyor ? "300" : "100") + "\n"
        "#" + p + "PickFeed = " + QString(o.conveyor ? "200" : "50") + "\n"
        "#" + p + "MinConfidence = 0.6\n"
        "IF #" + p + "DryRun == 0 THEN\n"
        " M98 Passert(#" + p + "Configured == 1, \"Configure calibrated poses before motion\")\n"
        " M98 Passert(#" + p + "SafeZ > #" + p + "PickZ)\n"
        " M98 Passert(#" + p + "SafeZ > #" + p + "PlaceZ)\n"
        "ENDIF\n"
        "M98 PvisionConveyor(" + camera + ", " + QString::number(o.conveyor ? o.trackingId : -1) + ", " +
            number(o.directionX) + ", " + number(o.directionY) + ")\n"
        "M98 PvisionStart(" + camera + ")\n"
        "LABEL " + p + "_PICK_LOOP\n"
        "M98 PvisionWait(" + camera + ", #" + p + "Vision, 5000)\n"
        "M98 PvisionPick(" + camera + ", #" + p + "Pick, robot" + r + ", " +
          number(qMin(o.minX,o.maxX)) + ", " + number(qMax(o.minX,o.maxX)) + ", " +
          number(qMin(o.minY,o.maxY)) + ", " + number(qMax(o.minY,o.maxY)) + ", " + algorithm + ", " +
          QString::number(qBound(-1, o.typeFilter, 10000)) + ", 30000)\n"
        "IF #" + p + "Pick.Found == 1 THEN\n"
        " IF #" + p + "DryRun == 1 OR #" + p + "Pick.Confidence < #" + p + "MinConfidence THEN\n"
        "  M98 PlogMessage(#" + p + "Pick.X)\n  M98 PlogMessage(#" + p + "Pick.Y)\n"
        "  M98 PvisionRelease(" + camera + ", #" + p + "Pick.Token)\n"
        " ELSE\n";
    const QString refresh = "  M98 PvisionRefresh(" + camera + ", #" + p + "Pick.Token, #" + p + "Pick)\n";
    const QString sync = o.conveyor ? "  SYNC robot" + r + " ([#" + p + "Pick.VelocityX],[#" + p + "Pick.VelocityY],0)\n" : QString();
    const QString suffix = o.conveyor ? " SYNC" : "";
    code += "  M05\n  G01 Z[#" + p + "SafeZ] F[#" + p + "TravelFeed]\n" + refresh + sync +
        "  G01 X[#" + p + "Pick.X] Y[#" + p + "Pick.Y] Z[#" + p + "SafeZ] F[#" + p + "TravelFeed]" + suffix + "\n" +
        refresh + sync +
        "  G01 X[#" + p + "Pick.X] Y[#" + p + "Pick.Y] Z[#" + p + "PickZ] F[#" + p + "PickFeed]" + suffix + "\n"
        "  M03\n";
    QString vacuum = normalizeWatchName(o.vacuumVariable);
    if (vacuum.isEmpty()) vacuum = "Vacuum.R" + r + ".OK";
    code += o.useVacuumFeedback ? "  M98 PwaitUntil(#" + vacuum + " == 1,500,10,\"Vacuum timeout\")\n" : "  M98 Pdelay(60)\n";
    code += "  M98 PvisionComplete(" + camera + ", #" + p + "Pick.Token)\n"
        "  G01 Z[#" + p + "SafeZ] F[#" + p + "TravelFeed]\n"
        "  G01 X[#" + p + "PlaceX] Y[#" + p + "PlaceY] Z[#" + p + "SafeZ] F[#" + p + "TravelFeed]\n"
        "  G01 Z[#" + p + "PlaceZ] F[#" + p + "PickFeed]\n  M05\n  M98 Pdelay(60)\n"
        "  G01 Z[#" + p + "SafeZ] F[#" + p + "TravelFeed]\n ENDIF\nENDIF\n"
        "M98 Pdelay(100)\nJUMP " + p + "_PICK_LOOP\n";
    return code;
}
