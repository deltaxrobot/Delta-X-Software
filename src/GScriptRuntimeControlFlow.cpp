#include "GcodeScript.h"
#include "GScriptSyntax.h"
#include "CellRecovery.h"
#include "CloudPointMapper.h"
#include "PluginExtensionRegistry.h"
#include "VariableManager.h"
#include "VisionScriptBridge.h"
#include <QTimer>
#include <QDir>
#include <QStandardPaths>
#include <QDateTime>
#include <QJsonDocument>
#include <QUuid>
#include <cmath>
#include <limits>
#include <stdexcept>
using GScriptSyntax::stripInlineComment;
namespace { constexpr float NULL_NUMBER = -6789; }

bool GcodeScript::handleELIF(QList<QString> valuePairs, int i)
{
    if (ifBlockStack.isEmpty())
    {
        // ELIF without IF - error, skip line
        gcodeOrder++;
        return false;
    }

    IfBlockState& currentBlock = ifBlockStack.top();

    // If any previous condition was met, skip this ELIF
    if (currentBlock.conditionMet)
    {
        skipToNextConditional();
        return false;
    }

    // Evaluate ELIF condition (between ELIF and THEN if present)
    QString upperLine = currentLine.toUpper();
    int elifPos = upperLine.indexOf("ELIF");
    int thenPos = GScriptSyntax::keywordPosition(currentLine, "THEN", elifPos + 4);
    QString conditionStr;
    if (elifPos != -1 && thenPos != -1)
        conditionStr = currentLine.mid(elifPos + 4, thenPos - (elifPos + 4)).trimmed();
    else if (elifPos != -1)
        conditionStr = currentLine.mid(elifPos + 4).trimmed();
    else
        conditionStr = valuePairs.size() > i + 1 ? valuePairs[i + 1] : "";
    bool conditionResult = evaluateCondition(conditionStr);

    // Single-line THEN statement extraction
    QString statement;
    if (thenPos != -1)
        statement = currentLine.mid(thenPos + 4).trimmed();

    if (!statement.isEmpty())
    {
        // Single-line ELIF THEN statement
        if (conditionResult)
        {
            currentBlock.conditionMet = true;
            currentBlock.insideBlock = true;
            currentLine = statement;
            return findExeGcodeAndTransmit();
        }
        else
        {
            gcodeOrder++;
            return false;
        }
    }
    else
    {
        // Multi-line ELIF block
        if (conditionResult)
        {
            currentBlock.conditionMet = true;
            currentBlock.insideBlock = true;
            gcodeOrder++;
        }
        else
        {
            skipToNextConditional();
        }
        return false;
    }
}

bool GcodeScript::handleELSE(QList<QString> valuePairs, int i)
{
    if (ifBlockStack.isEmpty())
    {
        // ELSE without IF - error, skip line
        gcodeOrder++;
        return false;
    }

    IfBlockState& currentBlock = ifBlockStack.top();

    // Check if there's a single-line ELSE statement
    QString statement = currentLine.mid(currentLine.toUpper().indexOf("ELSE") + 4).trimmed();

    if (!statement.isEmpty())
    {
        // Single-line ELSE statement
        if (!currentBlock.conditionMet)
        {
            currentBlock.conditionMet = true;
            currentBlock.insideBlock = true;
            currentLine = statement;
            return findExeGcodeAndTransmit();
        }
        else
        {
            gcodeOrder++;
            return false;
        }
    }
    else
    {
        // Multi-line ELSE block
        if (!currentBlock.conditionMet)
        {
            currentBlock.conditionMet = true;
            currentBlock.insideBlock = true;
            gcodeOrder++;
        }
        else
        {
            // Skip to ENDIF
            skipToNextConditional();
        }
        return false;
    }
}

bool GcodeScript::handleENDIF(QList<QString> valuePairs, int i)
{
    if (ifBlockStack.isEmpty())
    {
        // ENDIF without IF - error, skip line
        gcodeOrder++;
        return false;
    }

    // Pop the current IF block
    ifBlockStack.pop();
    gcodeOrder++;
    return false;
}

void GcodeScript::skipToNextConditional()
{
    int nestedLevel = 1;
    int originalOrder = gcodeOrder;

    for (int i = gcodeOrder + 1; i < gcodeList.size(); i++)
    {
        QString line = gcodeList[i].trimmed();
        if (line.isEmpty() || line.startsWith(";"))
            continue;

        QStringList tokens = line.split(' ', Qt::SkipEmptyParts);
        if (tokens.isEmpty())
            continue;

        QString firstToken = tokens[0].toUpper();

        // Skip line numbers (N10, N20, etc.)
        if (firstToken.startsWith("N") && firstToken.length() > 1)
        {
            if (tokens.size() > 1)
            {
                firstToken = tokens[1].toUpper();
            }
            else
            {
                continue;
            }
        }

        if (firstToken == "IF")
        {
            const int then = GScriptSyntax::keywordPosition(stripInlineComment(line), "THEN");
            if (then < 0 || stripInlineComment(line).mid(then + 4).trimmed().isEmpty())
                nestedLevel++;
        }
        else if (firstToken == "ENDIF")
        {
            nestedLevel--;
            if (nestedLevel == 0)
            {
                gcodeOrder = i;
                return;
            }
        }
        else if (nestedLevel == 1 && (firstToken == "ELIF" || firstToken == "ELSE"))
        {
            gcodeOrder = i;
            return;
        }
    }

    // If we reach here, no matching conditional found
    gcodeOrder = gcodeList.size();
}

bool GcodeScript::handleFOR(QList<QString> valuePairs, int i)
{
    if (valuePairs.size() < (i + 2))
        return false;

    // Check for FOREACH syntax: FOR EACH item IN list
    if (valuePairs[i + 1].toUpper() == "EACH" && valuePairs.size() >= (i + 5))
    {
        if (valuePairs[i + 3].toUpper() == "IN")
        {
            QString counterVar = valuePairs[i + 2];
            QString listName = valuePairs[i + 4];

            // Remove # from variable name if present
            if (counterVar.startsWith("#"))
                counterVar = counterVar.mid(1);
            if (listName.startsWith("#"))
                listName = listName.mid(1);

            // Find ENDFOR line
            int endForLine = findEndForLine(gcodeOrder);
            if (endForLine == -1)
            {
                // ENDFOR not found - skip this FOR
                gcodeOrder++;
                return false;
            }

            // Create FOREACH loop state
            ForLoopState newLoop(FOREACH_FOR, counterVar, listName, gcodeOrder);
            newLoop.endForLine = endForLine;
            forLoopStack.push(newLoop);

            // Start first iteration
            return executeForLoopIteration();
        }
    }

    static const QRegularExpression numericFor(
        R"rx(^FOR\s+(#[A-Za-z_][A-Za-z0-9_.]*|#[0-9]+)\s*=\s*(.+?)\s+TO\s+(.+?)(?:\s+STEP\s+(.+))?$)rx",
        QRegularExpression::CaseInsensitiveOption);
    const auto numeric = numericFor.match(currentLine);
    if (numeric.hasMatch())
    {
        QString counterVar = cleanedVarName(numeric.captured(1));
        {
            bool startOk = false, endOk = false, stepOk = false;
            const double startValue = calculateExpressions(numeric.captured(2)).toDouble(&startOk);
            const double endValue = calculateExpressions(numeric.captured(3)).toDouble(&endOk);
            const double stepValue = calculateExpressions(numeric.captured(4).isEmpty() ? "1" : numeric.captured(4)).toDouble(&stepOk);
            if (!startOk || !endOk || !stepOk || !std::isfinite(startValue) ||
                !std::isfinite(endValue) || !std::isfinite(stepValue) || stepValue == 0) {
                faultExecution("FOR bounds and STEP must be finite numbers; STEP must be nonzero.");
                return true;
            }

            // Find ENDFOR line
            int endForLine = findEndForLine(gcodeOrder);
            if (endForLine == -1)
            {
                // ENDFOR not found - skip this FOR
                gcodeOrder++;
                return false;
            }

            // Create numeric FOR loop state
            ForLoopState newLoop(NUMERIC_FOR, counterVar, startValue, endValue, stepValue, gcodeOrder);
            newLoop.endForLine = endForLine;
            forLoopStack.push(newLoop);

            // Check if loop should run at least once
            bool shouldRun = false;
            if (stepValue > 0)
            {
                shouldRun = (startValue <= endValue);
            }
            else
            {
                shouldRun = (startValue >= endValue);
            }

            if (shouldRun)
            {
                // Set initial counter value and start first iteration
                saveVariable(counterVar, QString::number(startValue));

                gcodeOrder++;
                return false;
            }
            else
            {
                // Skip loop - go to ENDFOR
                forLoopStack.pop();
                gcodeOrder = endForLine + 1;
                return false;
            }
        }
    }

    faultExecution("Invalid FOR syntax.");
    return true;
}

bool GcodeScript::handleENDFOR(QList<QString> valuePairs, int i)
{
    if (forLoopStack.isEmpty())
    {
        // ENDFOR without FOR - error, skip line
        gcodeOrder++;
        return false;
    }

    ForLoopState& currentLoop = forLoopStack.top();

    if (currentLoop.type == NUMERIC_FOR)
    {
        // Update counter for next iteration
        const double next = currentLoop.currentValue + currentLoop.stepValue;
        if (!std::isfinite(next) || next == currentLoop.currentValue)
            throw std::runtime_error("FOR counter cannot advance with this STEP.");
        currentLoop.currentValue = next;

        // Check if loop should continue with the updated counter
        bool continueLoop = false;
        if (currentLoop.stepValue > 0)
        {
            continueLoop = (currentLoop.currentValue <= currentLoop.endValue);
        }
        else
        {
            continueLoop = (currentLoop.currentValue >= currentLoop.endValue);
        }


        if (continueLoop)
        {
            // Continue loop - update counter variable and jump back to start
            saveVariable(currentLoop.counterVar, QString::number(currentLoop.currentValue));
            forLoopStack.top() = currentLoop; // Update the stack

            gcodeOrder = currentLoop.startLine + 1;
            return false;
        }
        else
        {
            // Loop finished - pop from stack and continue
            forLoopStack.pop();
            gcodeOrder++;
            return false;
        }
    }
    else if (currentLoop.type == FOREACH_FOR)
    {
        // Move to next item in list
        currentLoop.currentIndex++;

        // Check if there are more objects
        QString objectVar = currentLoop.listName + "." + QString::number(currentLoop.currentIndex) + ".X";
        QString objectExists = getValueAsString(objectVar);

        if (objectExists != objectVar && objectExists != "NULL" && !objectExists.isEmpty())
        {
            // Continue loop with next object
            forLoopStack.top() = currentLoop; // Update the stack
            return executeForLoopIteration();
        }
        else
        {
            // Loop finished - pop from stack and continue
            forLoopStack.pop();
            gcodeOrder++;
            return false;
        }
    }

    // Should never reach here
    gcodeOrder++;
    return false;
}

bool GcodeScript::executeForLoopIteration()
{
    if (forLoopStack.isEmpty())
        return false;

    ForLoopState& currentLoop = forLoopStack.top();

    if (currentLoop.type == FOREACH_FOR)
    {
        // Set loop variable to current object index
        saveVariable(currentLoop.counterVar, QString::number(currentLoop.currentIndex));

        // Set convenience variables for current object
        QString objectPrefix = currentLoop.listName + "." + QString::number(currentLoop.currentIndex);
        QString currentObjPrefix = currentLoop.counterVar + "_current";

        // Copy object properties to current object variables
        saveVariable(currentObjPrefix + "_X", getValueAsString(objectPrefix + ".X"));
        saveVariable(currentObjPrefix + "_Y", getValueAsString(objectPrefix + ".Y"));
        saveVariable(currentObjPrefix + "_Z", getValueAsString(objectPrefix + ".Z"));
        saveVariable(currentObjPrefix + "_W", getValueAsString(objectPrefix + ".W"));
        saveVariable(currentObjPrefix + "_L", getValueAsString(objectPrefix + ".L"));
        saveVariable(currentObjPrefix + "_A", getValueAsString(objectPrefix + ".A"));

        // Start executing loop body
        gcodeOrder = currentLoop.startLine + 1;
        return false;
    }

    return false;
}

int GcodeScript::findEndForLine(int startLine)
{
    int nestedLevel = 1;

    for (int i = startLine + 1; i < gcodeList.size(); i++)
    {
        QString line = gcodeList[i].trimmed();
        if (line.isEmpty() || line.startsWith(";"))
            continue;

        QStringList tokens = line.split(' ', Qt::SkipEmptyParts);
        if (tokens.isEmpty())
            continue;

        QString firstToken = tokens[0].toUpper();

        // Skip line numbers (N10, N20, etc.)
        if (firstToken.startsWith("N") && firstToken.length() > 1)
        {
            if (tokens.size() > 1)
            {
                firstToken = tokens[1].toUpper();
            }
            else
            {
                continue;
            }
        }

        if (firstToken == "FOR")
        {
            nestedLevel++;
        }
        else if (firstToken == "ENDFOR")
        {
            nestedLevel--;
            if (nestedLevel == 0)
            {
                return i;
            }
        }
    }

    return -1; // ENDFOR not found
}

void GcodeScript::skipToEndFor()
{
    int endForLine = findEndForLine(gcodeOrder);
    if (endForLine != -1)
    {
        gcodeOrder = endForLine;
    }
    else
    {
        gcodeOrder = gcodeList.size();
    }
}

bool GcodeScript::handleWHILE(QList<QString> valuePairs, int i)
{
    Q_UNUSED(valuePairs)
    Q_UNUSED(i)
    const QRegularExpressionMatch match = QRegularExpression(
        "^\\s*WHILE\\s+(.+)$", QRegularExpression::CaseInsensitiveOption).match(currentLine);
    if (!match.hasMatch()) {
        faultExecution("WHILE requires a condition.");
        return true;
    }

    const int endLine = findEndWhileLine(gcodeOrder);
    if (endLine < 0) {
        faultExecution("WHILE has no matching ENDWHILE.");
        return true;
    }

    const QString condition = match.captured(1).trimmed();
    const bool conditionResult = evaluateCondition(condition);
    const bool sameLoop = !whileLoopStack.isEmpty() &&
                          whileLoopStack.top().startLine == gcodeOrder;
    if (!conditionResult) {
        if (sameLoop)
            whileLoopStack.pop();
        gcodeOrder = endLine + 1;
        return false;
    }

    if (!sameLoop) {
        WhileLoopState state(condition, gcodeOrder);
        state.endWhileLine = endLine;
        whileLoopStack.push(state);
    } else {
        whileLoopStack.top().condition = condition;
        whileLoopStack.top().endWhileLine = endLine;
    }
    gcodeOrder++;
    return false;
}

bool GcodeScript::handleENDWHILE(QList<QString> valuePairs, int i)
{
    Q_UNUSED(valuePairs)
    Q_UNUSED(i)
    if (whileLoopStack.isEmpty()) {
        faultExecution("ENDWHILE has no active WHILE.");
        return true;
    }
    gcodeOrder = whileLoopStack.top().startLine;
    return false;
}

int GcodeScript::findEndWhileLine(int startLine) const
{
    int depth = 1;
    for (int lineIndex = startLine + 1; lineIndex < gcodeList.size(); ++lineIndex) {
        QString statement = gcodeList.at(lineIndex).trimmed();
        statement.remove(QRegularExpression("^N\\d+\\s+",
                                            QRegularExpression::CaseInsensitiveOption));
        const QString command = statement.section(QRegularExpression("\\s+"), 0, 0).toUpper();
        if (command == "WHILE")
            ++depth;
        else if (command == "ENDWHILE" && --depth == 0)
            return lineIndex;
    }
    return -1;
}

bool GcodeScript::handleBREAK()
{
    const int forStart = forLoopStack.isEmpty() ? -1 : forLoopStack.top().startLine;
    const int whileStart = whileLoopStack.isEmpty() ? -1 : whileLoopStack.top().startLine;
    if (forStart < 0 && whileStart < 0) {
        faultExecution("BREAK can only be used inside FOR or WHILE.");
        return true;
    }

    unwindBranchesAfter(qMax(forStart, whileStart));
    if (whileStart > forStart) {
        const int endLine = whileLoopStack.top().endWhileLine;
        whileLoopStack.pop();
        gcodeOrder = endLine + 1;
    } else {
        const int endLine = forLoopStack.top().endForLine;
        forLoopStack.pop();
        gcodeOrder = endLine + 1;
    }
    return false;
}

bool GcodeScript::handleCONTINUE()
{
    const int forStart = forLoopStack.isEmpty() ? -1 : forLoopStack.top().startLine;
    const int whileStart = whileLoopStack.isEmpty() ? -1 : whileLoopStack.top().startLine;
    if (forStart < 0 && whileStart < 0) {
        faultExecution("CONTINUE can only be used inside FOR or WHILE.");
        return true;
    }

    unwindBranchesAfter(qMax(forStart, whileStart));
    gcodeOrder = whileStart > forStart
        ? whileLoopStack.top().endWhileLine
        : forLoopStack.top().endForLine;
    return false;
}

bool GcodeScript::handleSWITCH(QList<QString> valuePairs, int i)
{
    Q_UNUSED(valuePairs)
    Q_UNUSED(i)
    const QRegularExpressionMatch match = QRegularExpression(
        "^\\s*SWITCH\\s+(.+)$", QRegularExpression::CaseInsensitiveOption).match(currentLine);
    if (!match.hasMatch()) {
        faultExecution("SWITCH requires a value.");
        return true;
    }

    QString expression = match.captured(1).trimmed();
    QString switchValue;
    if (expression.size() >= 2 &&
        ((expression.startsWith('"') && expression.endsWith('"')) ||
         (expression.startsWith('\'') && expression.endsWith('\''))))
        switchValue = expression.mid(1, expression.size() - 2);
    else if (expression.startsWith('#'))
        switchValue = getValueAsString(expression);
    else
        switchValue = calculateExpressions(expression).trimmed();

    const int endLine = findEndSwitchLine(gcodeOrder);
    if (endLine < 0) {
        faultExecution("SWITCH has no matching ENDSWITCH.");
        return true;
    }

    bool matchedCase = false;
    const int branchLine = findMatchingSwitchBranch(gcodeOrder, switchValue, &matchedCase);
    if (branchLine < 0) {
        gcodeOrder = endLine + 1;
        return false;
    }

    SwitchCaseState state(QString(), switchValue, gcodeOrder);
    state.endSwitchLine = endLine;
    state.caseMatched = true;
    state.defaultFound = !matchedCase;
    switchCaseStack.push(state);
    gcodeOrder = branchLine + 1;
    return false;
}

bool GcodeScript::handleCASE(QList<QString> valuePairs, int i)
{
    Q_UNUSED(valuePairs)
    Q_UNUSED(i)
    if (switchCaseStack.isEmpty()) {
        faultExecution("CASE can only be used inside SWITCH.");
        return true;
    }
    const int endLine = switchCaseStack.top().endSwitchLine;
    switchCaseStack.pop();
    gcodeOrder = endLine + 1;
    return false;
}

bool GcodeScript::handleDEFAULT()
{
    if (switchCaseStack.isEmpty()) {
        faultExecution("DEFAULT can only be used inside SWITCH.");
        return true;
    }
    const int endLine = switchCaseStack.top().endSwitchLine;
    switchCaseStack.pop();
    gcodeOrder = endLine + 1;
    return false;
}

bool GcodeScript::handleENDSWITCH()
{
    if (!switchCaseStack.isEmpty())
        switchCaseStack.pop();
    gcodeOrder++;
    return false;
}

int GcodeScript::findEndSwitchLine(int startLine) const
{
    int depth = 1;
    for (int lineIndex = startLine + 1; lineIndex < gcodeList.size(); ++lineIndex) {
        QString statement = gcodeList.at(lineIndex).trimmed();
        statement.remove(QRegularExpression("^N\\d+\\s+",
                                            QRegularExpression::CaseInsensitiveOption));
        const QString command = statement.section(QRegularExpression("\\s+"), 0, 0).toUpper();
        if (command == "SWITCH")
            ++depth;
        else if (command == "ENDSWITCH" && --depth == 0)
            return lineIndex;
    }
    return -1;
}

int GcodeScript::findMatchingSwitchBranch(int startLine, const QString& switchValue,
                                          bool* matchedCase)
{
    int depth = 1;
    int defaultLine = -1;
    for (int lineIndex = startLine + 1; lineIndex < gcodeList.size(); ++lineIndex) {
        QString statement = gcodeList.at(lineIndex).trimmed();
        statement.remove(QRegularExpression("^N\\d+\\s+",
                                            QRegularExpression::CaseInsensitiveOption));
        const QString command = statement.section(QRegularExpression("\\s+"), 0, 0).toUpper();
        if (command == "SWITCH") {
            ++depth;
            continue;
        }
        if (command == "ENDSWITCH") {
            if (--depth == 0)
                break;
            continue;
        }
        if (depth != 1)
            continue;
        if (command == "DEFAULT") {
            defaultLine = lineIndex;
            continue;
        }
        if (command != "CASE")
            continue;

        QString caseExpression = statement.mid(statement.indexOf(QRegularExpression("\\s+"))).trimmed();
        if (caseExpression.endsWith(':'))
            caseExpression.chop(1);
        QString caseValue;
        if (caseExpression.size() >= 2 &&
            ((caseExpression.startsWith('"') && caseExpression.endsWith('"')) ||
             (caseExpression.startsWith('\'') && caseExpression.endsWith('\''))))
            caseValue = caseExpression.mid(1, caseExpression.size() - 2);
        else if (caseExpression.startsWith('#'))
            caseValue = getValueAsString(caseExpression);
        else
            caseValue = calculateExpressions(caseExpression).trimmed();

        bool leftOk = false;
        bool rightOk = false;
        const double leftNumber = switchValue.toDouble(&leftOk);
        const double rightNumber = caseValue.toDouble(&rightOk);
        const bool equal = leftOk && rightOk
            ? qFuzzyCompare(1.0 + leftNumber, 1.0 + rightNumber)
            : switchValue == caseValue;
        if (equal) {
            if (matchedCase)
                *matchedCase = true;
            return lineIndex;
        }
    }
    if (matchedCase)
        *matchedCase = false;
    return defaultLine;
}

// ============== FUNCTION HANDLING METHODS ==============

bool GcodeScript::handleFUNCTION(QList<QString> valuePairs, int i)
{
    Q_UNUSED(valuePairs)
    Q_UNUSED(i)
    for (const auto& definition : functionDefinitions) {
        if (definition.startLine == gcodeOrder && definition.endLine >= gcodeOrder) {
            gcodeOrder = definition.endLine + 1;
            return false;
        }
    }
    faultExecution("Invalid FUNCTION definition.");
    return true;
}


void GcodeScript::restoreCallerBlocks()
{
    if (callStack.isEmpty()) return;
    const CallFrame frame = callStack.pop();
    ifBlockStack = frame.ifBlocks;
    forLoopStack = frame.forLoops;
    whileLoopStack = frame.whileLoops;
    switchCaseStack = frame.switches;
}

void GcodeScript::jumpToLine(int target)
{
    const auto scopes = blockScopes.value(target + 1);
    while (!ifBlockStack.isEmpty() && !scopes.contains(ifBlockStack.top().startLine + 1)) ifBlockStack.pop();
    while (!forLoopStack.isEmpty() && !scopes.contains(forLoopStack.top().startLine + 1)) forLoopStack.pop();
    while (!whileLoopStack.isEmpty() && !scopes.contains(whileLoopStack.top().startLine + 1)) whileLoopStack.pop();
    while (!switchCaseStack.isEmpty() && !scopes.contains(switchCaseStack.top().startLine + 1)) switchCaseStack.pop();
    gcodeOrder = target;
}

void GcodeScript::unwindBranchesAfter(int line)
{
    while (!ifBlockStack.isEmpty() && ifBlockStack.top().startLine > line)
        ifBlockStack.pop();
    while (!switchCaseStack.isEmpty() && switchCaseStack.top().startLine > line)
        switchCaseStack.pop();
}

bool GcodeScript::handleENDFUNCTION(QList<QString> valuePairs, int i)
{
    // If currently inside a function call (via callFunction), return to caller
    if (!functionReturnStack.isEmpty())
    {
        int ret = functionReturnStack.pop();
        restoreCallerBlocks();
        gcodeOrder = ret + 1;
        return false;
    }

    // Otherwise, we are skipping a function definition in main flow
    gcodeOrder++;
    return false;
}

bool GcodeScript::handleRETURN(QList<QString> valuePairs, int i)
{
    QString returnTarget;
    QVariant returnValue;
    bool hasReturnValue = false;

    // Handle return value if provided
    if (valuePairs.size() > (i + 1))
    {
        const QRegularExpressionMatch returnMatch = QRegularExpression(
            "\\bRETURN\\b", QRegularExpression::CaseInsensitiveOption).match(currentLine);
        QString returnExpr = currentLine.mid(returnMatch.capturedEnd()).trimmed();
        if (!returnExpr.isEmpty())
        {
            returnValue = calculateExpressions(returnExpr);
            hasReturnValue = true;
            if (!callStack.isEmpty())
                returnTarget = callStack.top().retTarget;
        }
    }

    // Return to caller
    if (!functionReturnStack.isEmpty())
    {
        int ret = functionReturnStack.pop();
        restoreCallerBlocks();
        if (hasReturnValue && !returnTarget.isEmpty())
            saveVariable(returnTarget, returnValue);
        gcodeOrder = ret + 1;
    }
    else
    {
        gcodeOrder++;
    }
    return false;
}

bool GcodeScript::handleLOCAL(QList<QString> valuePairs, int i)
{
    Q_UNUSED(valuePairs)
    Q_UNUSED(i)
    if (callStack.isEmpty()) {
        faultExecution("LOCAL can only be used inside a FUNCTION.");
        return true;
    }

    const QRegularExpression keyword("\\bLOCAL\\b",
                                     QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch keywordMatch = keyword.match(currentLine);
    QString declaration = currentLine.mid(keywordMatch.capturedEnd()).trimmed();
    const int equals = declaration.indexOf('=');
    const QString name = cleanedVarName(equals >= 0
                                            ? declaration.left(equals)
                                            : declaration);
    if (name.isEmpty() || name.contains('.')) {
        faultExecution("LOCAL requires a simple variable name.");
        return true;
    }

    QVariant value = 0.0;
    if (equals >= 0) {
        const QString expression = declaration.mid(equals + 1).trimmed();
        if (expression.size() >= 2 &&
            ((expression.startsWith('"') && expression.endsWith('"')) ||
             (expression.startsWith('\'') && expression.endsWith('\'')))) {
            value = expression.mid(1, expression.size() - 2);
        } else if (expression.startsWith('#') &&
                   !expression.contains(QRegularExpression("[+\\-*/%^<>=]"))) {
            value = getValueAsQVariant(expression);
        } else {
            value = calculateExpressions(expression);
        }
    }

    callStack.top().locals.insert(name, value);
    emit CatchVariable2(name, value);
    gcodeOrder++;
    return false;
}

bool GcodeScript::callFunction(QString functionName, QStringList arguments)
{
    return callFunction(functionName, arguments, QString());
}

bool GcodeScript::callFunction(QString functionName, QStringList arguments, const QString& retTarget)
{
    // Normalize name for consistent lookup
    // Final normalization for function name
    if (functionName.startsWith("#"))
        functionName = functionName.mid(1);
    // Ensure no trailing parentheses remain due to odd spacing
    {
        int parIdx = functionName.indexOf('(');
        if (parIdx != -1)
            functionName = functionName.left(parIdx);
    }
    functionName = functionName.toUpper();

    // Check if function exists
    if (!functionDefinitions.contains(functionName))
    {
        faultExecution(QString("Undefined function: %1.").arg(functionName));
        return false;
    }

    SimpleFunctionDef& funcDef = functionDefinitions[functionName];

    // Create call frame and bind parameters
    CallFrame frame;
    frame.retTarget = retTarget;
    if (arguments.size() != funcDef.parameters.size()) {
        faultExecution(QString("Function %1 expects %2 argument(s), received %3.")
                           .arg(functionName)
                           .arg(funcDef.parameters.size())
                           .arg(arguments.size()));
        return false;
    }
    const int bindCount = qMin(funcDef.parameters.size(), arguments.size());
    for (int i = 0; i < bindCount; ++i) {
        const QString paramName = funcDef.parameters[i];
        const QString argValue = calculateExpressions(arguments[i]);
        frame.locals[paramName] = argValue;
    }
    if (callStack.size() >= 64) {
        faultExecution("Function call depth exceeds 64.");
        return false;
    }
    frame.ifBlocks = ifBlockStack;
    frame.forLoops = forLoopStack;
    frame.whileLoops = whileLoopStack;
    frame.switches = switchCaseStack;
    ifBlockStack.clear(); forLoopStack.clear(); whileLoopStack.clear(); switchCaseStack.clear();
    callStack.push(frame);

    // Save return address and jump to function
    functionReturnStack.push(gcodeOrder);

    // Jump to function definition (skip FUNCTION line)
    gcodeOrder = funcDef.startLine + 1;

    return false;
}

bool GcodeScript::isFunctionCall(QString line)
{
    QStringList arguments;
    const QString name = parseFunctionCall(line, arguments);
    return !name.isEmpty() && functionDefinitions.contains(name);
}

QString GcodeScript::parseFunctionCall(QString line, QStringList& arguments)
{
    arguments.clear();
    static const QRegularExpression pattern(
        R"rx(^\s*(?:N[0-9]+\s+)?#?([A-Za-z_][A-Za-z0-9_]*)\s*\((.*)\)\s*$)rx",
        QRegularExpression::CaseInsensitiveOption);
    const auto match = pattern.match(line);
    if (!match.hasMatch()) return {};
    arguments = splitArgsRespectingParens(match.captured(2));
    return match.captured(1).toUpper();
}

// Missing function implementations

// ======== OBJECT MANAGEMENT FUNCTIONS IMPLEMENTATION ========
