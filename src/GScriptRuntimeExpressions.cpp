#include "GScriptMath.h"
#include "GScriptExpression.h"
#include "GcodeScript.h"
#include "GScriptSyntax.h"
#include "CellRecovery.h"
#include "GScriptCloudPointService.h"
#include "PluginExtensionRegistry.h"
#include "VariableManager.h"
#include "VisionScriptBridge.h"
#include <QTimer>
#include <QDir>
#include <QStandardPaths>
#include <QDateTime>
#include <QJsonDocument>
#include <QUuid>
#include <cmath>
#include <limits>
#include <stdexcept>
using GScriptSyntax::stripInlineComment;
namespace { constexpr float NULL_NUMBER = -6789; }

bool GcodeScript::evaluateCondition(const QString& expression)
{
    bool numeric = false;
    const double value = calculateExpressions(expression).toDouble(&numeric);
    if (!numeric || !std::isfinite(value))
        throw std::runtime_error("Condition must evaluate to a finite number (check variable names).");
    return value != 0;
}

QString GcodeScript::calculateExpressions(QString expression)
{
    // Function arguments can re-enter through the injected atom resolver.
    // Bound that path as well as the evaluator's own expression recursion.
    struct Entry {
        int& depth;
        explicit Entry(int& d) : depth(d) { ++depth; }
        ~Entry() { --depth; }
    };
    static thread_local int depth = 0;
    if (depth >= 128) throw std::runtime_error("Expression function nesting limit exceeded.");
    Entry entry(depth);
    return GScriptExpression::evaluate(expression,
        [this](const QString& atom) { return getValueAsString(atom); });
}

// Performance optimization: Build cache of line numbers for O(1) GOTO lookups
// Evaluate built-in math functions and supported helpers with full expression args
float GcodeScript::EvaluateFunctionToFloat(QString expression)
{
    if (expression.isEmpty()) return NULL_NUMBER;

    int p1 = expression.indexOf('(');
    int p2 = expression.lastIndexOf(')');
    if (p1 == -1 || p2 == -1 || p2 <= p1) return NULL_NUMBER;

    int nameStart = (expression.at(0) == '#') ? 1 : 0;
    QString functionName = expression.mid(nameStart, p1 - nameStart).trimmed();
    QString argsStr = expression.mid(p1 + 1,  p2 - p1 - 1);

    QStringList values;
    if (!argsStr.trimmed().isEmpty())
        values = splitArgsRespectingParens(argsStr);
    for (int i = 0; i < values.size(); ++i) {
        values[i] = calculateExpressions(values.at(i).trimmed());
    }
    QString fname = functionName.toLower();
    if (const auto result = GScriptMath::evaluate(fname, values)) {
        if (std::abs(*result) > std::numeric_limits<float>::max())
            throw std::runtime_error("Math result exceeds runtime numeric range.");
        return float(*result);
    }
    const QHash<QString, QPair<int, int>> cloudArity{
        {"cloudpointaddcalibration", {6,8}}, {"cloudpointtransformx", {3,4}},
        {"cloudpointtransformy", {3,4}}, {"cloudpointtransformz", {3,4}},
        {"cloudpointgetconfidence", {3,4}}, {"cloudpointgeterror", {3,4}},
        {"cloudpointgetcount", {0,0}}, {"cloudpointisvalid", {0,0}}, {"cloudpointclear", {0,0}},
        {"cloudpointbuildgrid", {0,1}}, {"cloudpointvalidate", {0,1}},
        {"cloudpointsave", {0,1}}, {"cloudpointload", {1,1}},
        {"cloudpointexport", {0,1}}, {"cloudpointimport", {0,1}},
        {"cloudpointremove", {1,1}}, {"cloudpointupdate", {7,8}},
        {"cloudpointgetimagex", {1,1}}, {"cloudpointgetimagey", {1,1}}, {"cloudpointgetimagez", {1,1}},
        {"cloudpointgetrealx", {1,1}}, {"cloudpointgetrealy", {1,1}}, {"cloudpointgetrealz", {1,1}},
        {"cloudpointgetpointconfidence", {1,1}}, {"cloudpointgetpointerror", {1,1}}
    };
    if (cloudArity.contains(fname)) {
        const auto arity = cloudArity.value(fname);
        if (values.size() < arity.first || values.size() > arity.second)
            throw std::runtime_error("Incorrect calibration function argument count.");
        const bool textual = fname == "cloudpointsave" || fname == "cloudpointload" ||
                             fname == "cloudpointexport" || fname == "cloudpointimport";
        for (int i = 0; !textual && i < values.size(); ++i) {
            if (fname == "cloudpointaddcalibration" && i == 7) continue;
            bool ok = false; const double value = values[i].toDouble(&ok);
            if (!ok || !std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
                throw std::runtime_error("Calibration arguments must be finite numbers.");
            const bool index = (fname == "cloudpointremove" || fname == "cloudpointupdate" ||
                               fname.startsWith("cloudpointgetimage") || fname.startsWith("cloudpointgetreal") ||
                               fname.startsWith("cloudpointgetpoint")) && i == 0;
            const bool method = (fname.startsWith("cloudpointtransform") || fname == "cloudpointgetconfidence" || fname == "cloudpointgeterror") && i == 3;
            if ((index && (value < 0 || value > std::numeric_limits<int>::max() || value != std::floor(value))) ||
                (method && (value < 0 || value > 4 || value != std::floor(value))))
                throw std::runtime_error("Invalid calibration index or interpolation method.");
        }
    }

    // Optional calibration service; separate from the pure language core.
    if (fname == "cloudpointaddcalibration")
        return m_cloudPointService->cloudPointAddCalibration(values[0].toFloat(), values[1].toFloat(), values[2].toFloat(), values[3].toFloat(), values[4].toFloat(), values[5].toFloat(), values.size()>6?values[6].toFloat():1.0f, values.size()>7?values[7]:"");
    if (fname == "cloudpointtransformx")
        return m_cloudPointService->cloudPointTransformX(values[0].toFloat(), values[1].toFloat(), values[2].toFloat(), values.size()>3?values[3].toInt():1);
    if (fname == "cloudpointtransformy")
        return m_cloudPointService->cloudPointTransformY(values[0].toFloat(), values[1].toFloat(), values[2].toFloat(), values.size()>3?values[3].toInt():1);
    if (fname == "cloudpointtransformz")
        return m_cloudPointService->cloudPointTransformZ(values[0].toFloat(), values[1].toFloat(), values[2].toFloat(), values.size()>3?values[3].toInt():1);
    if (fname == "cloudpointgetconfidence")
        return m_cloudPointService->cloudPointGetConfidence(values[0].toFloat(), values[1].toFloat(), values[2].toFloat(), values.size()>3?values[3].toInt():1);
    if (fname == "cloudpointgeterror")
        return m_cloudPointService->cloudPointGetError(values[0].toFloat(), values[1].toFloat(), values[2].toFloat(), values.size()>3?values[3].toInt():1);
    if (fname == "cloudpointgetcount") return m_cloudPointService->cloudPointGetCount();
    if (fname == "cloudpointisvalid") return m_cloudPointService->cloudPointIsValid();
    if (fname == "cloudpointclear") return m_cloudPointService->cloudPointClear();
    if (fname == "cloudpointbuildgrid") return m_cloudPointService->cloudPointBuildGrid(values.size()>0?values[0].toFloat():10.0f);
    if (fname == "cloudpointvalidate") return m_cloudPointService->cloudPointValidate(values.size()>0?values[0].toFloat():0.2f);
    if (fname == "cloudpointsave") return m_cloudPointService->cloudPointSave(values.size()>0?values[0]:"");
    if (fname == "cloudpointload") return m_cloudPointService->cloudPointLoad(values.size()>0?values[0]:"");
    if (fname == "cloudpointexport") return m_cloudPointService->cloudPointExport(values.size()>0?values[0]:"CloudMapping");
    if (fname == "cloudpointimport") return m_cloudPointService->cloudPointImport(values.size()>0?values[0]:"CloudMapping");
    if (fname == "cloudpointremove") return m_cloudPointService->cloudPointRemove(values[0].toInt());
    if (fname == "cloudpointupdate") return m_cloudPointService->cloudPointUpdate(values[0].toInt(), values[1].toFloat(), values[2].toFloat(), values[3].toFloat(), values[4].toFloat(), values[5].toFloat(), values[6].toFloat(), values.size()>7?values[7].toFloat():1.0f);
    if (fname == "cloudpointgetimagex") return m_cloudPointService->cloudPointGetImageX(values[0].toInt());
    if (fname == "cloudpointgetimagey") return m_cloudPointService->cloudPointGetImageY(values[0].toInt());
    if (fname == "cloudpointgetimagez") return m_cloudPointService->cloudPointGetImageZ(values[0].toInt());
    if (fname == "cloudpointgetrealx") return m_cloudPointService->cloudPointGetRealX(values[0].toInt());
    if (fname == "cloudpointgetrealy") return m_cloudPointService->cloudPointGetRealY(values[0].toInt());
    if (fname == "cloudpointgetrealz") return m_cloudPointService->cloudPointGetRealZ(values[0].toInt());
    if (fname == "cloudpointgetpointconfidence") return m_cloudPointService->cloudPointGetPointConfidence(values[0].toInt());
    if (fname == "cloudpointgetpointerror") return m_cloudPointService->cloudPointGetPointError(values[0].toInt());

    return NULL_NUMBER;
}

QString GcodeScript::getValueAsString(QString name)
{
    // Prefer function-local variables (simple names only)
    {
        QString localKey = name;
        localKey.replace("#", "");
        localKey = localKey.trimmed();
        if (!localKey.contains('.') && !callStack.isEmpty()) {
            if (callStack.top().locals.contains(localKey)) {
                QVariant v = callStack.top().locals.value(localKey);
                emit CatchVariable2(localKey, v);
                return v.metaType().id() == QMetaType::Bool ? (v.toBool() ? "1" : "0") : v.toString();
            }
        }
    }

    if (name.contains('(') && name.contains(')'))
    {
        float result = EvaluateFunctionToFloat(name);
        if (result != NULL_NUMBER)
        {
            return QString::number(result);
        }
    }

    name = name.replace("#", "");

    QString fullName = name;

    fullName = fullName.replace(" ", "");

    if (fullName == "BeltCycle.Outbound" || fullName == "BeltCycle.Return")
        return getValueAsQVariant(fullName).toString();
    if (fullName.endsWith(".X", Qt::CaseInsensitive) ||
        fullName.endsWith(".Y", Qt::CaseInsensitive) ||
        fullName.endsWith(".Z", Qt::CaseInsensitive))
    {
        QString baseName = fullName.left(fullName.length() - 2);
        QVariant var = getValueAsQVariant(baseName);

        // Support QVector3D for .X/.Y/.Z
        if (var.canConvert<QVector3D>())
        {
            QVector3D v = var.value<QVector3D>();
            emit CatchVariable2(baseName, var);

            if (fullName.endsWith(".X", Qt::CaseInsensitive))
            {
                return QString::number(v.x());
            }
            if (fullName.endsWith(".Y", Qt::CaseInsensitive))
            {
                return QString::number(v.y());
            }
            // .Z
            return QString::number(v.z());
        }

        // Backward-compatible: QPointF supports .X/.Y
        if (var.canConvert<QPointF>())
        {
            QPointF p = var.value<QPointF>();
            emit CatchVariable2(baseName, var);

            if (fullName.endsWith(".X", Qt::CaseInsensitive))
            {
                return QString::number(p.x());
            }
            if (fullName.endsWith(".Y", Qt::CaseInsensitive))
            {
                return QString::number(p.y());
            }
            // .Z on QPointF defaults to 0
            return QString::number(0.0f);
        }

        // A robot Position reply with auxiliary axes remains a string in the
        // store. Expose its Cartesian components without changing that value.
        if (var.metaType().id() == QMetaType::QString &&
            !VariableManager::instance().containsFullKeyScoped(ProjectName, fullName)) {
            const auto axes = var.toString().split(',');
            if (axes.size() >= 4 && axes.size() <= 6) {
                bool valid = true;
                for (const auto& axis : axes) {
                    bool ok = false;
                    const double coordinate = axis.toDouble(&ok);
                    valid = valid && ok && std::isfinite(coordinate);
                }
                if (valid) {
                    const int index = fullName.endsWith(".X", Qt::CaseInsensitive) ? 0 :
                                      fullName.endsWith(".Y", Qt::CaseInsensitive) ? 1 : 2;
                    emit CatchVariable2(baseName, var);
                    return axes[index].trimmed();
                }
            }
        }
    }

    const auto var = VariableManager::instance().getVarScoped(ProjectName, fullName);
    if (var.isValid())
    {
        emit CatchVariable2(name, var);
        return var.metaType().id() == QMetaType::Bool ? (var.toBool() ? "1" : "0") : var.toString();
    }
    else
    {
        return name;
    }
}

QVariant GcodeScript::getValueAsQVariant(QString key)
{
    // Prefer function-local variables (simple names only)
    {
        QString localKey = key;
        localKey.replace("#", "");
        localKey = localKey.trimmed();
        if (!localKey.contains('.') && !callStack.isEmpty()) {
            if (callStack.top().locals.contains(localKey)) {
                QVariant v = callStack.top().locals.value(localKey);
                emit CatchVariable2(localKey, v);
                return v;
            }
        }
    }
    key = key.replace("#", "");
//    name = name.replace("_", ".");

    QString fullName = key;

    fullName = fullName.replace(" ", "");

    if (fullName == "BeltCycle.Outbound" || fullName == "BeltCycle.Return") {
        const auto state = beltControls();
        if (state.run) return fullName == "BeltCycle.Outbound" ? state.outbound : state.returning;
    }
    return VariableManager::instance().getVarScoped(ProjectName, fullName);
}

void GcodeScript::updateVariables(QString str)
{
    QStringList pairs = str.split(';');

    foreach(QString pair, pairs)
    {
        QStringList map = pair.split("=");

        if (map.count() != 2)
        {
            continue;
        }

        saveVariable(map[0], map[1]);

    }
}

void GcodeScript::saveVariable(QString name, QString value)
{
//    name = name.replace("_", ".");

    name = cleanedVarName(name);
    if (!name.contains('.') && !callStack.isEmpty() && callStack.top().locals.contains(name)) {
        callStack.top().locals[name] = value;
        emit CatchVariable2(name, value);
        return;
    }

    emit CatchVariable2(name, value);

    VariableManager::instance().updateVarScoped(ProjectName, name, value);
}

void GcodeScript::saveVariable(QString name, QVariant value)
{
    name = cleanedVarName(name);
    if (!name.contains('.') && !callStack.isEmpty() && callStack.top().locals.contains(name)) {
        callStack.top().locals[name] = value;
        emit CatchVariable2(name, value);
        return;
    }
    emit CatchVariable2(name, value);

    VariableManager::instance().updateVarScoped(ProjectName, name, value);
}

void GcodeScript::saveTypedVariable(QString name, const QVariant& value)
{
    name = cleanedVarName(name);
    if (!name.contains('.') && !callStack.isEmpty() && callStack.top().locals.contains(name))
        callStack.top().locals[name] = value;
    else
        VariableManager::instance().updateTypedVarScoped(ProjectName, name, value);
    emit CatchVariable2(name, value);
}

void GcodeScript::saveRuntimeVariable(const QString& name, const QVariant& value)
{
    if (!name.contains('.') && !callStack.isEmpty() && callStack.top().locals.contains(name)) {
        callStack.top().locals[name] = value;
        emit CatchVariable2(name, value);
        return;
    }
    emit CatchVariable2(name, value);
    VariableManager::instance().updateTypedVarScoped(
        ProjectName, name, value, VariableManager::Persistence::Runtime);
}
