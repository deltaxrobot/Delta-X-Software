#pragma once
#include <QMap>
#include <QStringList>

// Immutable definitions derived from validated source; no worker/UI/storage state.
namespace GScriptProgram {
struct Function {
        QString name;
        QStringList parameters;  // Parameter names (without #)
        int startLine;
        int endLine;             // Inclusive ENDFUNCTION line

        Function() : startLine(-1), endLine(-1) {}
        Function(QString n, QStringList params, int line, int end = -1)
            : name(n), parameters(params), startLine(line), endLine(end) {}
    };
struct Index { QMap<QString, Function> functions; QMap<QString, int> labels; };
Index index(const QStringList& lines);
}
