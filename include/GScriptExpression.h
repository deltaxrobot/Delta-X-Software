#pragma once

#include <QString>
#include <functional>
#include <stdexcept>

// The G-Script expression evaluator: arithmetic, comparison and boolean
// operators with their precedence, parentheses, brackets and string literals.
// Variables and function calls are looked up through a callback, so the
// evaluator itself has no program state.
namespace GScriptExpression
{

class Error final : public std::runtime_error
{
public:
    explicit Error(const QString& message) : std::runtime_error(message.toStdString()) {}
};

// The number in value, or Error naming the context when it is not finite.
double finiteNumber(const QString& value, const QString& context);
// "true" and "false" in any case become "1" and "0"; other text is unchanged.
QString conditionNumber(const QString& value);

// Returns the value of expression as text: numbers in 'g' format with 12
// digits, strings without their quotes. resolve gets each variable name
// (#Name or Name) and each function call. Throws Error on a malformed
// expression, a non-numeric operand, division by zero or a non-finite result.
QString evaluate(QString expression, const std::function<QString(const QString&)>& resolve);

} // namespace GScriptExpression
