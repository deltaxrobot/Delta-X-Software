#include "GScriptFunctions.h"

#include <QHash>
#include <QPair>
#include <QtGlobal>
#include <QtMath>

#include <cmath>

namespace GScriptFunctions
{
namespace
{

const QHash<QString, QPair<int, int>>& arities()
{
    static const QHash<QString, QPair<int, int>> table = {{"sin", {1, 1}},
                                                          {"cos", {1, 1}},
                                                          {"tan", {1, 1}},
                                                          {"atan", {1, 1}},
                                                          {"atan2", {2, 2}},
                                                          {"sqrt", {1, 1}},
                                                          {"abs", {1, 1}},
                                                          {"round", {1, 1}},
                                                          {"floor", {1, 1}},
                                                          {"ceil", {1, 1}},
                                                          {"min", {2, 2}},
                                                          {"max", {2, 2}},
                                                          {"pow", {2, 2}},
                                                          {"log", {1, 1}},
                                                          {"log10", {1, 1}},
                                                          {"exp", {1, 1}},
                                                          {"cloudpointaddcalibration", {6, 8}},
                                                          {"cloudpointtransformx", {3, 4}},
                                                          {"cloudpointtransformy", {3, 4}},
                                                          {"cloudpointtransformz", {3, 4}},
                                                          {"cloudpointgetconfidence", {3, 4}},
                                                          {"cloudpointgeterror", {3, 4}},
                                                          {"cloudpointgetcount", {0, 0}},
                                                          {"cloudpointisvalid", {0, 0}},
                                                          {"cloudpointclear", {0, 0}},
                                                          {"cloudpointbuildgrid", {0, 1}},
                                                          {"cloudpointvalidate", {0, 1}},
                                                          {"cloudpointsave", {0, 1}},
                                                          {"cloudpointload", {0, 1}},
                                                          {"cloudpointexport", {0, 1}},
                                                          {"cloudpointimport", {0, 1}},
                                                          {"cloudpointremove", {1, 1}},
                                                          {"cloudpointupdate", {7, 8}},
                                                          {"cloudpointgetimagex", {1, 1}},
                                                          {"cloudpointgetimagey", {1, 1}},
                                                          {"cloudpointgetimagez", {1, 1}},
                                                          {"cloudpointgetrealx", {1, 1}},
                                                          {"cloudpointgetrealy", {1, 1}},
                                                          {"cloudpointgetrealz", {1, 1}},
                                                          {"cloudpointgetpointconfidence", {1, 1}},
                                                          {"cloudpointgetpointerror", {1, 1}}};
    return table;
}

} // namespace

QStringList names()
{
    QStringList result = arities().keys();
    result.sort();
    return result;
}

bool arity(const QString& name, int* minimum, int* maximum)
{
    const auto found = arities().constFind(name);
    if (found == arities().constEnd())
        return false;
    *minimum = found->first;
    *maximum = found->second;
    return true;
}

bool isTextArgument(const QString& name, int index)
{
    return name == "cloudpointsave" || name == "cloudpointload" || name == "cloudpointexport" ||
           name == "cloudpointimport" || (name == "cloudpointaddcalibration" && index == 7);
}

bool evaluateMath(const QString& name, const QStringList& values, float* result)
{
    const auto number = [&values](int index) { return values.value(index).toFloat(); };
    if (name == "sin")
        *result = sin((number(0) / 180) * M_PI);
    else if (name == "cos")
        *result = cos((number(0) / 180) * M_PI);
    else if (name == "tan")
        *result = tan((number(0) / 180) * M_PI);
    else if (name == "atan")
        *result = atan(number(0)) * 180 / M_PI;
    else if (name == "atan2")
        *result = atan2(number(0), number(1)) * 180 / M_PI;
    else if (name == "sqrt")
        *result = sqrt(number(0));
    else if (name == "abs")
        *result = fabs(number(0));
    else if (name == "round")
        *result = round(number(0));
    else if (name == "floor")
        *result = floor(number(0));
    else if (name == "ceil")
        *result = ceil(number(0));
    else if (name == "min")
        *result = qMin(number(0), number(1));
    else if (name == "max")
        *result = qMax(number(0), number(1));
    else if (name == "pow")
        *result = pow(number(0), number(1));
    else if (name == "log")
        *result = log(number(0));
    else if (name == "log10")
        *result = log10(number(0));
    else if (name == "exp")
        *result = exp(number(0));
    else
        return false;
    return true;
}

} // namespace GScriptFunctions
