#pragma once
#include <QString>
#include <QStringList>
#include <QList>
#include <functional>
#include <cmath>
#include <stdexcept>

// Pure expression semantics; runtime variable/function lookup is injected.
namespace GScriptExpression {
using Resolver = std::function<QString(const QString&)>;
inline QString evaluate(QString expression, const Resolver& resolve, int depth = 0)
{
    if (expression.size() > 65536 || depth > 128)
        throw std::runtime_error("Expression exceeds the size or nesting limit.");
    expression = expression.trimmed();
    // Split on the lowest-precedence top-level operator. Choosing the rightmost
    // operator at each precedence makes subtraction/division left-associative.
    // Parentheses, function arguments, quoted strings and brackets stay intact.
    const QList<QStringList> precedence = {
        {"OR", "||"}, {"XOR", "^^"}, {"AND", "&&"},
        {"==", "!=", "<=", ">=", "EQ", "NE", "LE", "GE", "LT", "GT", "<", ">"},
        {"+", "-"}, {"*", "/", "%"}
    };
    for (const auto& operators : precedence) {
        int nesting = 0, split = -1;
        QChar quote;
        QString operation;
        for (int at = 0; at < expression.size(); ++at) {
            const QChar ch = expression.at(at);
            if (!quote.isNull()) { if (ch == quote) quote = QChar(); continue; }
            if (ch == '\'' || ch == '"') { quote = ch; continue; }
            if (ch == '(' || ch == '[') { ++nesting; continue; }
            if (ch == ')' || ch == ']') { --nesting; continue; }
            if (nesting != 0) continue;
            for (const QString& op : operators) {
                if (expression.mid(at, op.size()) != op) continue;
                if (op.at(0).isLetter() &&
                    (at == 0 || !expression.at(at - 1).isSpace() ||
                     at + op.size() == expression.size() || !expression.at(at + op.size()).isSpace())) continue;
                if ((op == "<" || op == ">") && expression.mid(at + 1, 1) == "=") continue;
                const QString left = expression.left(at).trimmed();
                if (left.isEmpty()) continue;
                if ((op == "-" || op == "+") &&
                    (QString("+-*/%<>=,").contains(left.back()) ||
                     ((left.back() == 'e' || left.back() == 'E') && left.size() > 1 && left.at(left.size() - 2).isDigit()))) continue;
                split = at;
                operation = op;
                at += op.size() - 1;
                break;
            }
        }
        if (split < 0) continue;
        QString left = evaluate(expression.left(split), resolve, depth + 1);
        bool logicalLeft = false;
        const double leftNumber = left.toDouble(&logicalLeft);
        const bool logical = operation == "OR" || operation == "||" || operation == "AND" || operation == "&&" || operation == "XOR" || operation == "^^";
        if (logical && (!logicalLeft || !std::isfinite(leftNumber)))
            throw std::runtime_error("Logical operands must be finite numbers.");
        if ((operation == "OR" || operation == "||") && leftNumber != 0) return "1";
        if ((operation == "AND" || operation == "&&") && leftNumber == 0) return "0";
        QString right = evaluate(expression.mid(split + operation.size()), resolve, depth + 1);
        const auto unquote = [](QString text) {
            if (text.size() >= 2 && ((text.front() == '"' && text.back() == '"') ||
                                    (text.front() == '\'' && text.back() == '\'')))
                return text.mid(1, text.size() - 2);
            return text;
        };
        left = unquote(left); right = unquote(right);
        bool leftNumeric = false, rightNumeric = false;
        const double a = left.toDouble(&leftNumeric), b = right.toDouble(&rightNumeric);
        const bool equal = leftNumeric && rightNumeric ? a == b : left == right;
        const bool equality = operation == "==" || operation == "EQ" || operation == "!=" || operation == "NE";
        if (!equality && (!leftNumeric || !rightNumeric || !std::isfinite(a) || !std::isfinite(b)))
            throw std::runtime_error("Arithmetic and logical operands must be finite numbers (check variable names).");
        if ((operation == "/" || operation == "%") && b == 0)
            throw std::runtime_error("Division or modulo by zero.");
        double result = 0;
        if (operation == "OR" || operation == "||") result = a != 0 || b != 0;
        else if (operation == "XOR" || operation == "^^") result = (a != 0) != (b != 0);
        else if (operation == "AND" || operation == "&&") result = a != 0 && b != 0;
        else if (operation == "==" || operation == "EQ") result = equal;
        else if (operation == "!=" || operation == "NE") result = !equal;
        else if (operation == "<" || operation == "LT") result = a < b;
        else if (operation == ">" || operation == "GT") result = a > b;
        else if (operation == "<=" || operation == "LE") result = a <= b;
        else if (operation == ">=" || operation == "GE") result = a >= b;
        else if (operation == "+") result = a + b;
        else if (operation == "-") result = a - b;
        else if (operation == "*") result = a * b;
        else if (operation == "/") result = b != 0 ? a / b : 0;
        else if (operation == "%") result = b != 0 ? std::fmod(a, b) : 0;
        if (!std::isfinite(result)) throw std::runtime_error("Non-finite calculation result.");
        return QString::number(result, 'g', 12);
    }
    // Atoms and fully enclosed groups are evaluated after binary operators.
    if (expression.size() >= 2 &&
        ((expression.front() == '"' && expression.back() == '"') ||
         (expression.front() == '\'' && expression.back() == '\'')))
        return expression.mid(1, expression.size() - 2);
    if (expression.size() >= 2 &&
        ((expression.front() == '[' && expression.back() == ']') ||
         (expression.front() == '(' && expression.back() == ')')))
        return evaluate(expression.mid(1, expression.size() - 2), resolve, depth + 1);
    if (expression.startsWith('-') || expression.startsWith('+')) {
        bool numeric = false;
        expression.toDouble(&numeric);
        if (!numeric) {
            bool operandNumeric = false;
            const double value = evaluate(expression.mid(1), resolve, depth + 1).toDouble(&operandNumeric);
            if (!operandNumeric || !std::isfinite(value))
                throw std::runtime_error("Unary sign requires a finite number.");
            return QString::number(expression.startsWith('-') ? -value : value, 'g', 12);
        }
    }
    const QString result = resolve(expression);
    bool numeric = false;
    const double number = result.toDouble(&numeric);
    if (numeric && !std::isfinite(number)) throw std::runtime_error("Non-finite calculation result.");
    return result;
}

}
