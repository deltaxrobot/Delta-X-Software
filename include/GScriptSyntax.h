#ifndef GSCRIPTSYNTAX_H
#define GSCRIPTSYNTAX_H

#include <QRegularExpression>
#include <QStringList>
#include <QVector>
#include <optional>

// Shared lexical rules and immutable built-in contracts. No device or UI state.
namespace GScriptSyntax {
inline QString stripComment(const QString& input)
{
    QChar quote;
    for (int at = 0; at < input.size(); ++at) {
        const QChar ch = input.at(at);
        if (!quote.isNull()) {
            if (ch == quote) quote = QChar();
        } else if (ch == '\'' || ch == '"') {
            quote = ch;
        } else if (ch == ';') {
            return input.left(at);
        }
    }
    return input;
}

inline QString maskStringsAndComments(const QString& input)
{
    QString result = input;
    QChar quote;
    bool comment = false;
    for (int at = 0; at < input.size(); ++at) {
        const QChar ch = input.at(at);
        if (comment) {
            result[at] = ' ';
        } else if (!quote.isNull()) {
            result[at] = ' ';
            if (ch == quote) quote = QChar();
        } else if (ch == '\'' || ch == '"') {
            quote = ch;
            result[at] = ' ';
        } else if (ch == ';') {
            result[at] = ' ';
            comment = true;
        }
    }
    return result;
}

inline QString withoutLineNumber(const QString& input, int* number = nullptr)
{
    static const QRegularExpression pattern("^\\s*N(\\d+)\\b\\s*",
                                            QRegularExpression::CaseInsensitiveOption);
    const auto match = pattern.match(input);
    if (number) *number = match.hasMatch() ? match.captured(1).toInt() : -1;
    return (match.hasMatch() ? input.mid(match.capturedLength()) : input).trimmed();
}

inline QString command(const QString& statement)
{
    return withoutLineNumber(statement).section(QRegularExpression("\\s+"), 0, 0).toUpper();
}

inline QString inlineStatement(const QString& input)
{
    const QString statement = withoutLineNumber(stripComment(input));
    const QString first = command(statement);
    if (first == "ELSE") return statement.mid(4).trimmed();
    if (first != "IF" && first != "ELIF") return QString();
    const auto match = QRegularExpression("\\bTHEN\\b", QRegularExpression::CaseInsensitiveOption)
                           .match(maskStringsAndComments(statement));
    return match.hasMatch() ? statement.mid(match.capturedEnd()).trimmed() : QString();
}

inline QString effectiveStatement(const QString& input)
{
    QString result = withoutLineNumber(stripComment(input));
    // Inline IF nesting is finite because every suffix is shorter.
    for (;;) {
        const QString nested = inlineStatement(result);
        if (nested.isEmpty()) return result;
        result = nested;
    }
}

struct SpeedOperand {
    int start;
    int length;
    QString text;
    bool signedSpeed;   // a negative value is meaningful (coordinates, belt direction)
    QChar axis = QChar();  // X, Y, Z, W, U, V or F on a move; empty for a conveyor speed
};

struct LiveSpeed {
    quint64 run;
    double active;
    std::optional<double> pending;
    bool signedSpeed;
};

// Values a running worker may retune on one line: the written coordinates and
// the feed of a robot G0-G3 move, or the speed of a conveyor M311/M313. A
// coordinate must be a number; a speed may also be a variable. Either may sit
// in a single bracket pair.
inline QList<SpeedOperand> liveOperands(const QString& source)
{
    const QString masked = maskStringsAndComments(source);
    const QString statement = effectiveStatement(masked);
    const int offset = masked.lastIndexOf(statement);
    static const QString value = QStringLiteral(
        R"((?:[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[Ee][+-]?\d+)?|#[A-Za-z0-9_]+(?:\.[A-Za-z0-9_]+)*))");
    static const QString argument = QStringLiteral(R"((?:\[\s*(%1)\s*\]|(%1))(?=\s|$))").arg(value);
    static const QRegularExpression robot(
        QStringLiteral(R"(^(?:robot\d+\s+)?G0*[0-3](?=\s|$))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression parameter(
        QStringLiteral(R"(\s([XYZWUVF]))").append(argument),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression belt(
        QStringLiteral(R"(^(?:conveyor\d+\s+)?M(311|313)\s+)").append(argument),
        QRegularExpression::CaseInsensitiveOption);

    QList<SpeedOperand> operands;
    const auto conveyor = belt.match(statement);
    if (conveyor.hasMatch()) {
        const int group = conveyor.capturedStart(2) >= 0 ? 2 : 3;
        operands.append(SpeedOperand{offset + int(conveyor.capturedStart(group)),
                                     int(conveyor.capturedLength(group)),
                                     conveyor.captured(group), conveyor.captured(1) == "311"});
        return operands;
    }
    const auto motion = robot.match(statement);
    if (!motion.hasMatch())
        return operands;
    auto parameters = parameter.globalMatch(statement, motion.capturedEnd());
    while (parameters.hasNext()) {
        const auto match = parameters.next();
        // Skip words inside an expression such as [#X + 5] or a call argument.
        const auto before = statement.left(match.capturedStart());
        if (before.count('[') != before.count(']') || before.count('(') != before.count(')'))
            continue;
        const QChar axis = match.captured(1).at(0).toUpper();
        const int group = match.capturedStart(2) >= 0 ? 2 : 3;
        // A coordinate held in a variable is usually recomputed each cycle
        // (vision, claims) and checked by the program; overriding it with a
        // constant would bypass both, so only a written number is tunable.
        if (axis != 'F' && match.captured(group).startsWith('#'))
            continue;
        operands.append(SpeedOperand{offset + int(match.capturedStart(group)), int(match.capturedLength(group)),
                                     match.captured(group), axis != 'F', axis});
    }
    return operands;
}

inline std::optional<SpeedOperand> liveSpeedOperand(const QString& source)
{
    for (const auto& operand : liveOperands(source)) {
        if (operand.axis.isNull() || operand.axis == 'F')
            return operand;
    }
    return std::nullopt;
}

inline int findSubprogramEnd(const QStringList& lines, int definitionIndex)
{
    QStringList blocks;
    for (int index = definitionIndex + 1; index < lines.size(); ++index) {
        const QString statement = withoutLineNumber(stripComment(lines.at(index)));
        const QString token = command(statement);
        // O definitions are separate callable regions, not nested declarations.
        // Never borrow another definition's return to close a missing one.
        if (QRegularExpression("^O[A-Za-z0-9_]+$", QRegularExpression::CaseInsensitiveOption)
                .match(token).hasMatch()) return -1;
        if (token == "M99" && blocks.isEmpty()) return index;
        if ((token == "IF" && inlineStatement(statement).isEmpty()) ||
            token == "FOR" || token == "WHILE" || token == "SWITCH" || token == "FUNCTION") {
            blocks.append(token);
        } else if (token == "ENDIF" || token == "ENDFOR" || token == "ENDWHILE" ||
                   token == "ENDSWITCH" || token == "ENDFUNCTION") {
            if (!blocks.isEmpty()) blocks.removeLast();
        }
    }
    return -1;
}

inline QStringList splitArguments(const QString& input)
{
    QStringList result;
    if (input.trimmed().isEmpty()) return result;
    const QString syntax = maskStringsAndComments(input);
    int depth = 0;
    int start = 0;
    for (int at = 0; at < syntax.size(); ++at) {
        const QChar ch = syntax.at(at);
        if (ch == '(' || ch == '[') ++depth;
        else if (ch == ')' || ch == ']') --depth;
        else if (ch == ',' && depth == 0) {
            result.append(input.mid(start, at - start).trimmed());
            start = at + 1;
        }
    }
    result.append(input.mid(start).trimmed());
    return result;
}

struct Primitive {
    QString name;
    QString completion;
    QString signature;
    QString diagnosticCode;
    int minimumArguments;
    int maximumArguments;
    bool legacyBare = false;
};

inline const QVector<Primitive>& builtInPrimitives()
{
    static const QVector<Primitive> values = {
        {"send", "Psend", "M98 Psend(deviceId, command[, responseVariable[, timeoutMs]])", "GS1913", 2, 4},
        {"sendgcode", "PsendGcode", "M98 PsendGcode(deviceId, command[, responseVariable[, timeoutMs]])", "GS1913", 2, 4},
        {"assert", "Passert", "M98 Passert(condition[, message])", "GS1914", 1, 2},
        {"waituntil", "PwaitUntil", "M98 PwaitUntil(condition, timeoutMs[, pollMs[, message]])", "GS1916", 2, 4},
        {"updatetracking", "PupdateTracking", "M98 PupdateTracking([trackingId])", "GS1915", 0, 1, true},
        {"captureanddetect", "PcaptureAndDetect", "M98 PcaptureAndDetect([trackingId])", "GS1915", 0, 1, true},
        {"detect", "Pdetect", "detect(profile, list[, allowTestMedia])", "GS1915", 2, 3},
        {"readdetection", "PreadDetection", "readDetection(list, index, result)", "GS1915", 3, 3},
        {"claimobject", "PclaimObject", "M98 PclaimObject(trackingId, result, owner, minX, maxX, minY, maxY[, typeFilter[, leaseMs]])", "GS1910", 7, 9},
        {"releaseobject", "PreleaseObject", "M98 PreleaseObject(trackingId, uid, owner)", "GS1911", 3, 3},
        {"completeobject", "PcompleteObject", "M98 PcompleteObject(trackingId, uid, owner)", "GS1911", 3, 3},
        {"objectsinarea", "PobjectsInArea", "M98 PobjectsInArea(trackingId, result, minX, maxX, minY, maxY[, type])", "GS1917", 6, 7},
        {"setobjectoffset", "PsetObjectOffset", "M98 PsetObjectOffset(trackingId, uid, owner, dx, dy, dz[, angle])", "GS1917", 6, 7},
        {"removeobject", "PremoveObject", "M98 PremoveObject(trackingId, uid, owner)", "GS1911", 3, 3},
        {"syncdelay", "PsyncDelay", "M98 PsyncDelay(robotId, milliseconds)", "GS1912", 2, 2},
        {"delay", "Pdelay", "M98 Pdelay(milliseconds)", "GS1912", 1, 1},
        {"addobject", "PaddObject", "M98 PaddObject(list, type, x, y, z, width, length, angle)", "GS1917", 8, 8},
        {"clearobjects", "PclearObjects", "M98 PclearObjects(list)", "GS1917", 1, 1, true},
        {"deletefirstobject", "PdeleteFirstObject", "M98 PdeleteFirstObject", "GS1917", 0, 0, true},
        {"deleteobject", "PdeleteObject", "M98 PdeleteObject(objectIndex)", "GS1917", 1, 1},
        {"pausecamera", "PpauseCamera", "M98 PpauseCamera", "GS1917", 0, 0, true},
        {"capturecamera", "PcaptureCamera", "M98 PcaptureCamera", "GS1917", 0, 0, true},
        {"resumecamera", "PresumeCamera", "M98 PresumeCamera", "GS1917", 0, 0, true},
        {"logmessage", "PlogMessage", "M98 PlogMessage(message)", "GS1917", 1, 1, true},
        {"syncconveyor", "PsyncConveyor", "M98 PsyncConveyor", "GS1917", 0, 0, true},
        {"stopsyncconveyor", "PstopSyncConveyor", "M98 PstopSyncConveyor", "GS1917", 0, 0, true}
    };
    return values;
}

inline const Primitive* findPrimitive(QString name)
{
    name.remove('_');
    name = name.toLower();
    const auto legacyTracking = QRegularExpression("^(updatetracking|captureanddetect)\\d+$")
                                    .match(name);
    if (legacyTracking.hasMatch()) name = legacyTracking.captured(1);
    for (const Primitive& primitive : builtInPrimitives())
        if (primitive.name == name) return &primitive;
    return nullptr;
}

inline QString normalizeMacroTarget(QString target)
{
    target.remove('_');
    target = target.toLower();
    // Preserve unprefixed pauseCamera while accepting PpauseCamera and aliases.
    if (!findPrimitive(target) && target.startsWith('p')) target.remove(0, 1);
    return target;
}

struct MacroCall {
    bool valid = false;
    bool parenthesized = false;
    bool direct = false;
    bool complete = true;
    QString name;
    QString target;
    QStringList arguments;
    int openParenthesis = -1;
};

// Parse an already isolated executable statement (not its enclosing IF).
inline MacroCall parseDirectCall(const QString& statement)
{
    static const QRegularExpression pattern("^([A-Za-z_][A-Za-z0-9_]*)\\s*(\\()");
    static const QRegularExpression reserved(
        "^(?:[GMO]\\d+|IF|ELIF|ELSE|ENDIF|WHILE|ENDWHILE|FOR|ENDFOR|"
        "SWITCH|CASE|DEFAULT|ENDSWITCH|FUNCTION|ENDFUNCTION|RETURN|LOCAL|"
        "LABEL|JUMP|GOTO|SELECT|SYNC|BREAK|CONTINUE)$",
        QRegularExpression::CaseInsensitiveOption);
    MacroCall result;
    const auto match = pattern.match(statement);
    if (!match.hasMatch() || reserved.match(match.captured(1)).hasMatch())
        return result;

    result.valid = result.direct = result.parenthesized = true;
    result.complete = false;
    result.name = match.captured(1);
    result.target = QString(result.name).remove('_').toLower();
    result.openParenthesis = match.capturedStart(2);
    const QString syntax = maskStringsAndComments(statement);
    int depth = 1;
    for (int i = result.openParenthesis + 1; i < syntax.size(); ++i) {
        if (syntax.at(i) == '(') ++depth;
        else if (syntax.at(i) == ')' && --depth == 0) {
            result.complete = statement.mid(i + 1).trimmed().isEmpty();
            result.arguments = splitArguments(
                statement.mid(result.openParenthesis + 1, i - result.openParenthesis - 1));
            return result;
        }
    }
    return result;
}

inline MacroCall parseMacroCall(const QString& input)
{
    MacroCall result;
    const QString statement = effectiveStatement(input);
    static const QRegularExpression pattern("^M98\\s+([A-Za-z0-9_]+)\\s*",
                                            QRegularExpression::CaseInsensitiveOption);
    const auto match = pattern.match(maskStringsAndComments(statement));
    if (!match.hasMatch()) return parseDirectCall(statement);
    result.valid = true;
    result.name = match.captured(1);
    result.target = normalizeMacroTarget(result.name);
    const QString tail = statement.mid(match.capturedEnd()).trimmed();
    result.parenthesized = tail.startsWith('(');
    if (result.parenthesized) {
        result.openParenthesis = statement.indexOf('(', match.capturedStart(1));
        const int close = statement.lastIndexOf(')');
        result.arguments = splitArguments(statement.mid(result.openParenthesis + 1,
                                          close - result.openParenthesis - 1));
    }
    return result;
}
} // namespace GScriptSyntax

#endif // GSCRIPTSYNTAX_H
