#ifndef GSCRIPT_FUNCTIONS_H
#define GSCRIPT_FUNCTIONS_H

#include <QString>
#include <QStringList>

// The built-in functions a G-Script expression can call, such as #sin(30) or
// #cloudPointTransformX(...). Names are given in lower case.
namespace GScriptFunctions
{

// Every built-in function name, in lower case.
QStringList names();

// The number of arguments `name` takes. Returns false when `name` is not a
// built-in function.
bool arity(const QString& name, int* minimum, int* maximum);

// Whether argument `index` of `name` is text (a file or variable name, a label)
// rather than a number.
bool isTextArgument(const QString& name, int index);

// Evaluates a math function. Angles are in degrees. `values` holds the
// arguments as numbers in text. Returns false when `name` is not a math
// function.
bool evaluateMath(const QString& name, const QStringList& values, float* result);

} // namespace GScriptFunctions

#endif
