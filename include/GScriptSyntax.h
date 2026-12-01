#ifndef GSCRIPTSYNTAX_H
#define GSCRIPTSYNTAX_H

#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>

namespace GScriptSyntax {
inline QString stripInlineComment(const QString& input)
{
    bool inSingleQuote = false;
    bool inDoubleQuote = false;
    for (int i = 0; i < input.size(); ++i) {
        const QChar character = input.at(i);
        if (character == '\'' && !inDoubleQuote)
            inSingleQuote = !inSingleQuote;
        else if (character == '"' && !inSingleQuote)
            inDoubleQuote = !inDoubleQuote;
        else if (character == ';' && !inSingleQuote && !inDoubleQuote)
            return input.left(i);
    }
    return input;
}
inline QStringList splitArgs(const QString& s)
{
    QStringList out;
    QString curr;
    int depthParen = 0;
    int depthBracket = 0;
    bool inQuote = false;
    QChar quoteChar = '\0';

    for (int i = 0; i < s.size(); ++i) {
        const QChar ch = s.at(i);
        if (ch == '"' || ch == '\'') {
            if (!inQuote) { inQuote = true; quoteChar = ch; }
            else if (quoteChar == ch) { inQuote = false; quoteChar = '\0'; }
            curr.append(ch);
            continue;
        }
        if (!inQuote) {
            if (ch == '(') depthParen++;
            else if (ch == ')') depthParen = qMax(0, depthParen - 1);
            else if (ch == '[') depthBracket++;
            else if (ch == ']') depthBracket = qMax(0, depthBracket - 1);
            if (ch == ',' && depthParen == 0 && depthBracket == 0) {
                out.append(curr.trimmed());
                curr.clear();
                continue;
            }
        }
        curr.append(ch);
    }
    if (!curr.trimmed().isEmpty()) out.append(curr.trimmed());
    return out;
}

// Keywords in text payloads are data, not control flow. Quotes do not escape.
inline int keywordPosition(const QString& text, const QString& keyword, int from = 0)
{
    QChar quote;
    for (int at = 0; at < text.size(); ++at) {
        const QChar ch = text.at(at);
        if (!quote.isNull()) {
            if (ch == quote) quote = QChar();
            continue;
        }
        if (ch == '\'' || ch == '"') { quote = ch; continue; }
        if (at < from || (at > 0 && !text.at(at - 1).isSpace())) continue;
        const int end = at + keyword.size();
        if (end <= text.size() && (end == text.size() || text.at(end).isSpace()) &&
            text.mid(at, keyword.size()).compare(keyword, Qt::CaseInsensitive) == 0)
            return at;
    }
    return -1;
}
// Match the name and opening parenthesis of a statement call, excluding
// expression syntax such as #sqrt(...) and dotted receivers.
inline QRegularExpressionMatch directCallStart(const QString& statement)
{
    if (!statement.contains('(')) return {};
    static const QRegularExpression pattern(R"rx(^\s*(?:N[0-9]+\s+)?([A-Za-z_][A-Za-z0-9_]*)\s*\()rx",
                                             QRegularExpression::CaseInsensitiveOption);
    return pattern.match(statement);
}

inline bool isBareLegacyPrimitive(const QString& canonicalName)
{
    static const QSet<QString> names{
        "deletefirstobject", "pausecamera", "capturecamera", "resumecamera",
        "syncconveyor", "stopsyncconveyor"
    };
    return names.contains(canonicalName);
}

inline bool endsWithCall(const QString& statement, int open)
{
    QChar quote;
    int depth = 1;
    for (int at = open + 1; at < statement.size(); ++at) {
        const QChar ch = statement.at(at);
        if (!quote.isNull()) {
            if (ch == quote) quote = QChar();
        } else if (ch == '"' || ch == '\'') {
            quote = ch;
        } else if (ch == '(') {
            ++depth;
        } else if (ch == ')' && --depth == 0) {
            return statement.mid(at + 1).trimmed().isEmpty();
        }
    }
    return false;
}

inline int inlineBodyStart(const QString& statement)
{
    static const QRegularExpression prefix(R"rx(^\s*(?:N[0-9]+\s+)?(IF|ELIF|ELSE)\s+)rx",
                                            QRegularExpression::CaseInsensitiveOption);
    const auto match = prefix.match(statement);
    if (!match.hasMatch()) return 0;
    if (match.captured(1).compare("ELSE", Qt::CaseInsensitive) == 0) return match.capturedEnd();
    const int then = keywordPosition(statement, "THEN", match.capturedEnd());
    return then >= 0 ? then + 4 : 0;
}
}
#endif
