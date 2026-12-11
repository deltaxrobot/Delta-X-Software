#include "GScriptExpression.h"

#include <QRegularExpression>
#include <QStack>
#include <QStringList>
#include <cmath>

namespace GScriptExpression
{

double finiteNumber(const QString& value, const QString& context)
{
    bool ok = false;
    const double number = value.trimmed().toDouble(&ok);
    if (!ok || !std::isfinite(number))
        throw Error(QString("%1 requires a finite number; received '%2'.").arg(context, value));
    return number;
}

QString conditionNumber(const QString& value)
{
    // Tracking and device status fields are stored as typed Qt booleans.
    // Keep their text for display but accept both boolean and numeric tests.
    if (value.compare("true", Qt::CaseInsensitive) == 0)
        return QStringLiteral("1");
    if (value.compare("false", Qt::CaseInsensitive) == 0)
        return QStringLiteral("0");
    return value;
}

QString evaluate(QString expression, const std::function<QString(const QString&)>& resolve)
{
    expression = expression.trimmed();
    if (expression.isEmpty())
        throw Error("Expression is empty or has a missing operand.");
    QStack<QChar> delimiters;
    QChar expressionQuote;
    for (const QChar ch : expression)
    {
        if (!expressionQuote.isNull())
        {
            if (ch == expressionQuote)
                expressionQuote = QChar();
            continue;
        }
        if (ch == '\'' || ch == '"')
        {
            expressionQuote = ch;
            continue;
        }
        if (ch == '(' || ch == '[')
            delimiters.push(ch);
        else if (ch == ')' || ch == ']')
        {
            if (delimiters.isEmpty() || delimiters.pop() != (ch == ')' ? '(' : '['))
                throw Error("Expression has mismatched delimiters.");
        }
    }
    if (!delimiters.isEmpty() || !expressionQuote.isNull())
        throw Error("Expression has an unclosed delimiter or string.");
    // Split on the lowest-precedence top-level operator. Choosing the rightmost
    // operator at each precedence makes subtraction/division left-associative.
    // Parentheses, function arguments, quoted strings and brackets stay intact.
    const QList<QStringList> precedence = {
        {"OR", "||"},  {"XOR", "^^"},
        {"AND", "&&"}, {"==", "!=", "<=", ">=", "EQ", "NE", "LE", "GE", "LT", "GT", "<", ">"},
        {"+", "-"},    {"*", "/", "%"},
        {"^"}};
    for (const auto& operators : precedence)
    {
        int depth = 0, split = -1;
        QChar quote;
        QString operation;
        for (int at = 0; at < expression.size(); ++at)
        {
            const QChar ch = expression.at(at);
            if (!quote.isNull())
            {
                if (ch == quote)
                    quote = QChar();
                continue;
            }
            if (ch == '\'' || ch == '"')
            {
                quote = ch;
                continue;
            }
            if (ch == '(' || ch == '[')
            {
                ++depth;
                continue;
            }
            if (ch == ')' || ch == ']')
            {
                --depth;
                continue;
            }
            if (depth != 0)
                continue;
            for (const QString& op : operators)
            {
                if (expression.mid(at, op.size()).compare(op, Qt::CaseInsensitive) != 0)
                    continue;
                if (op.at(0).isLetter() && (at == 0 || !expression.at(at - 1).isSpace() ||
                                            at + op.size() == expression.size() ||
                                            !expression.at(at + op.size()).isSpace()))
                    continue;
                if ((op == "<" || op == ">") && expression.mid(at + 1, 1) == "=")
                    continue;
                const QString left = expression.left(at).trimmed();
                if (left.isEmpty())
                    continue;
                if ((op == "-" || op == "+") &&
                    (QString("+-*/%^<>=,").contains(left.back()) ||
                     ((left.back() == 'e' || left.back() == 'E') && left.size() > 1 &&
                      left.at(left.size() - 2).isDigit())))
                    continue;
                split = at;
                operation = op;
                at += op.size() - 1;
                break;
            }
            if (operation == "^")
                break; // Exponentiation is right-associative.
        }
        if (split < 0)
            continue;
        QString left = evaluate(expression.left(split), resolve);
        // Boolean guards do not evaluate an unreachable right-hand expression.
        if ((operation == "OR" || operation == "||") &&
            finiteNumber(conditionNumber(left), "OR") != 0)
            return QStringLiteral("1");
        if ((operation == "AND" || operation == "&&") &&
            finiteNumber(conditionNumber(left), "AND") == 0)
            return QStringLiteral("0");
        QString right = evaluate(expression.mid(split + operation.size()), resolve);
        bool leftNumeric = false, rightNumeric = false;
        const bool equality =
            operation == "==" || operation == "EQ" || operation == "!=" || operation == "NE";
        const bool logical = operation == "OR" || operation == "||" || operation == "AND" ||
                             operation == "&&" || operation == "XOR" || operation == "^^";
        const double a =
            (equality || logical ? conditionNumber(left) : left).toDouble(&leftNumeric);
        const double b =
            (equality || logical ? conditionNumber(right) : right).toDouble(&rightNumeric);
        if (!equality && (!leftNumeric || !rightNumeric || !std::isfinite(a) || !std::isfinite(b)))
            throw Error(QString("Operator %1 requires finite numeric operands.").arg(operation));
        const bool equal = leftNumeric && rightNumeric ? a == b : left == right;
        double result = 0;
        if (operation == "OR" || operation == "||")
            result = a != 0 || b != 0;
        else if (operation == "XOR" || operation == "^^")
            result = (a != 0) != (b != 0);
        else if (operation == "AND" || operation == "&&")
            result = a != 0 && b != 0;
        else if (operation == "==" || operation == "EQ")
            result = equal;
        else if (operation == "!=" || operation == "NE")
            result = !equal;
        else if (operation == "<" || operation == "LT")
            result = a < b;
        else if (operation == ">" || operation == "GT")
            result = a > b;
        else if (operation == "<=" || operation == "LE")
            result = a <= b;
        else if (operation == ">=" || operation == "GE")
            result = a >= b;
        else if (operation == "+")
            result = a + b;
        else if (operation == "-")
            result = a - b;
        else if (operation == "*")
            result = a * b;
        else if (operation == "/" || operation == "%")
        {
            if (b == 0)
                throw Error("Division or modulo by zero.");
            result = operation == "/" ? a / b : std::fmod(a, b);
        }
        else if (operation == "^")
            result = std::pow(a, b);
        if (!std::isfinite(result))
            throw Error("Expression produced a non-finite result.");
        return QString::number(result, 'g', 12);
    }
    // Atoms and fully enclosed groups are evaluated after binary operators.
    if (expression.size() >= 2 && ((expression.front() == '"' && expression.back() == '"') ||
                                   (expression.front() == '\'' && expression.back() == '\'')))
    {
        if (expression.indexOf(expression.front(), 1) != expression.size() - 1)
            throw Error("Unexpected text after a string literal.");
        return expression.mid(1, expression.size() - 2);
    }
    if (expression.size() >= 2 && ((expression.front() == '[' && expression.back() == ']') ||
                                   (expression.front() == '(' && expression.back() == ')')))
        return evaluate(expression.mid(1, expression.size() - 2), resolve);
    if (expression.startsWith('-') || expression.startsWith('+'))
    {
        bool numeric = false;
        expression.toDouble(&numeric);
        if (!numeric)
        {
            const double value =
                finiteNumber(evaluate(expression.mid(1), resolve), "Unary operator");
            return QString::number(expression.startsWith('-') ? -value : value, 'g', 12);
        }
    }
    bool numeric = false;
    const double literal = expression.toDouble(&numeric);
    if (numeric)
    {
        if (!std::isfinite(literal))
            throw Error("Numeric literal is not finite.");
        return expression;
    }
    static const QRegularExpression atom(
        "^(?:#[A-Za-z0-9_][A-Za-z0-9_.]*|[A-Za-z_][A-Za-z0-9_.]*)$");
    static const QRegularExpression function("^#?[A-Za-z_][A-Za-z0-9_]*\\s*\\(.*\\)$");
    if (!atom.match(expression).hasMatch() && !function.match(expression).hasMatch())
        throw Error(QString("Malformed expression '%1'.").arg(expression));
    const QString value = resolve(expression);
    bool valueNumeric = false;
    const double resolved = value.toDouble(&valueNumeric);
    if (valueNumeric && !std::isfinite(resolved))
        throw Error("Variable or function resolved to a non-finite value.");
    return value;
}

} // namespace GScriptExpression
