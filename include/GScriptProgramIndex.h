#pragma once

#include <QMap>
#include <QString>
#include <QStringList>

// A FUNCTION block of a G-Script program.
struct GScriptFunctionDefinition
{
    QString name;
    QStringList parameters; // Parameter names (without #)
    int startLine = -1;
    int endLine = -1; // Inclusive ENDFUNCTION line, or -1 when it is missing

    GScriptFunctionDefinition() = default;
    GScriptFunctionDefinition(QString n, QStringList params, int line, int end = -1)
        : name(n), parameters(params), startLine(line), endLine(end)
    {
    }
};

// Finds the FUNCTION blocks and LABEL lines of a program before it runs, so
// CALL and GOTO can jump to them. Names are upper case and without '#'.
namespace GScriptProgramIndex
{

struct Index
{
    QMap<QString, GScriptFunctionDefinition> functions;
    QMap<QString, int> labels; // LABEL name -> line index
};

Index scan(const QStringList& lines);

} // namespace GScriptProgramIndex
