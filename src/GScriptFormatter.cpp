#include "GScriptFormatter.h"

#include "GScriptSyntax.h"

#include <QMap>
#include <QRegularExpression>
#include <QStringList>

namespace
{
// Lines that open, close or name a block. They are never numbered.
bool isControlLine(const QString& upper)
{
    static const QStringList keywords{QStringLiteral("FOR"),         QStringLiteral("ENDFOR"),
                                      QStringLiteral("IF"),          QStringLiteral("ELSE"),
                                      QStringLiteral("ENDIF"),       QStringLiteral("WHILE"),
                                      QStringLiteral("ENDWHILE"),    QStringLiteral("FUNCTION"),
                                      QStringLiteral("ENDFUNCTION"), QStringLiteral("RETURN")};
    static const QRegularExpression subprogram(QStringLiteral("^O\\d+\\b"));
    for (const QString& keyword : keywords)
        if (upper.startsWith(keyword))
            return true;
    return subprogram.match(upper).hasMatch();
}

// Comments, program markers and named labels also stay as they are.
bool isNumbered(const QString& upper)
{
    return !upper.startsWith(QLatin1Char('(')) && !upper.startsWith(QLatin1Char('%')) &&
           !upper.startsWith(QStringLiteral("LABEL")) && !isControlLine(upper);
}

QString retargetJumps(const QString& text, const QMap<int, int>& newNumbers, int* updated)
{
    static const QRegularExpression jump(QStringLiteral("\\bGOTO\\s+(\\d+)"));
    QString result;
    int copied = 0;
    auto matches = jump.globalMatch(text);
    while (matches.hasNext())
    {
        const auto match = matches.next();
        bool ok = false;
        const int target = match.captured(1).toInt(&ok);
        if (!ok || !newNumbers.contains(target))
            continue;
        result += text.mid(copied, match.capturedStart() - copied);
        result += QStringLiteral("GOTO %1").arg(newNumbers.value(target));
        copied = match.capturedEnd();
        ++*updated;
    }
    return result + text.mid(copied);
}
} // namespace

GScriptFormatResult GScriptFormatter::format(const QString& source)
{
    static const QRegularExpression blankLines(QStringLiteral("(\\n[ \\t]*){3,}"));
    static const QRegularExpression spaces(QStringLiteral("[\\t ]+"));

    GScriptFormatResult result;
    QString text = source;
    text.replace(blankLines, QStringLiteral("\n\n")); // At most one blank line in a row.
    text.replace(spaces, QStringLiteral(" "));

    const QStringList lines = text.split(QLatin1Char('\n'));
    if (lines.size() > MaxLines)
    {
        result.status = GScriptFormatResult::Status::TooManyLines;
        return result;
    }
    if (text.length() > MaxCharacters)
    {
        result.status = GScriptFormatResult::Status::TooLarge;
        return result;
    }

    QMap<int, int> newNumbers; // Old N number -> new N number.
    int oldNumber = -1;        // The number waiting for the next numbered statement.
    int next = 0;
    QString formatted;
    for (QString line : lines)
    {
        int label = -1;
        line = GScriptSyntax::withoutLineNumber(line, &label);
        // A number on its own line, or on a line that is not numbered, names
        // the next numbered statement.
        if (label >= 0)
            oldNumber = label;

        if (!line.isEmpty() && line.at(0) != QLatin1Char(';'))
        {
            const QString upper = line.toUpper();
            if (isNumbered(upper))
            {
                if (oldNumber >= 0)
                    newNumbers.insert(oldNumber, next);
                oldNumber = -1; // One statement per number: the next line has its own.
                line = QLatin1Char('N') + QString::number(next) + QLatin1Char(' ') + line;
                next += LineStep;
                ++result.numberedLines;
            }
            else if (isControlLine(upper))
            {
                ++result.controlLines;
            }
        }
        formatted += line + QLatin1Char('\n');
    }

    result.text = retargetJumps(formatted, newNumbers, &result.updatedJumps);
    return result;
}
