#include "GScriptProgram.h"
#include "GScriptSyntax.h"
#include <QRegularExpression>

namespace GScriptProgram {
Index index(const QStringList& lines)
{
    Index result;

    for (int order = 0; order < lines.size(); order++)
    {
        QString line = lines[order].trimmed();
        line.remove(QRegularExpression("^N[0-9]+\\s+", QRegularExpression::CaseInsensitiveOption));
        if (line.isEmpty() || line.startsWith(';'))
            continue;

        line = GScriptSyntax::stripInlineComment(line).trimmed();

        QStringList tokens = line.split(' ', Qt::SkipEmptyParts);
        if (tokens.isEmpty())
            continue;

        QString firstToken = tokens[0].toUpper();
        // Skip line numbers like N10
        if (firstToken.startsWith("N") && firstToken.length() > 1)
        {
            if (tokens.size() > 1)
                firstToken = tokens[1].toUpper();
            else
                continue;
        }

        if (firstToken == "FUNCTION")
        {
            // Derive function name and parameters similarly to handleFUNCTION
            QString functionName;
            QStringList parameters;

            // Case 1: FUNCTION functionName or FUNCTION functionName(params)
            if (tokens.size() >= 2)
            {
                functionName = tokens[1];
                // Trim any parameter tail if present in the same token
                int parIdx = functionName.indexOf('(');
                if (parIdx != -1)
                    functionName = functionName.left(parIdx).trimmed();
            }

            // Case 2: Parameters located elsewhere in the line
            if (line.contains('('))
            {
                int openParen = line.indexOf('(');
                int closeParen = line.lastIndexOf(')');
                if (openParen != -1 && closeParen != -1 && closeParen > openParen)
                {
                    // If functionName not yet set with parentheses part, extract before '('
                    if (functionName.isEmpty())
                    {
                        // Find token immediately before '('
                        int nameEnd = openParen;
                        int nameStart = line.lastIndexOf(' ', nameEnd - 1);
                        if (nameStart == -1) nameStart = 0; else nameStart += 1;
                        functionName = line.mid(nameStart, nameEnd - nameStart).trimmed();
                    }

                    QString paramStr = line.mid(openParen + 1, closeParen - openParen - 1).trimmed();
                    if (!paramStr.isEmpty())
                    {
                        const QStringList paramTokens = GScriptSyntax::splitArgs(paramStr);
                        for (QString p : paramTokens)
                        {
                            p = p.trimmed();
                            if (p.startsWith('#')) p = p.mid(1);
                            if (!p.isEmpty()) parameters.append(p);
                        }
                    }
                }
            }

            if (functionName.startsWith('#')) functionName = functionName.mid(1);
            functionName = functionName.toUpper();

            if (!functionName.isEmpty())
            {
                // find matching ENDFUNCTION line
                int endLine = -1;
                for (int i = order + 1; i < lines.size(); ++i) {
                    QString l = lines[i].trimmed();
                    if (l.startsWith(';')) continue;
                    if (QRegularExpression(R"rx(^(?:N[0-9]+\s+)?ENDFUNCTION\s*$)rx",
                                           QRegularExpression::CaseInsensitiveOption)
                            .match(GScriptSyntax::stripInlineComment(l)).hasMatch()) { endLine = i; break; }
                }
                Function newFunction(functionName, parameters, order, endLine);
                result.functions[functionName] = newFunction;
            }
        }
        else if (firstToken == "LABEL")
        {
            // LABEL name
            if (tokens.size() >= 2)
            {
                QString name = tokens[1].trimmed();
                if (name.startsWith('#')) name = name.mid(1);
                name = name.toUpper();
                if (!name.isEmpty())
                {
                    result.labels[name] = order;
                }
            }
        }
    }
    return result;
}
}
