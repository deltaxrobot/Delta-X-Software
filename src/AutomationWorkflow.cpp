#include "AutomationWorkflow.h"
#include "AutomationCalibration.h"
#include "GScriptAnalyzer.h"
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUuid>
#include <cmath>
#include <functional>

namespace Automation::Workflow
{
namespace
{
bool id(const QString& s)
{
    return QRegularExpression("^[A-Za-z_][A-Za-z0-9_]{0,63}$").match(s).hasMatch();
}
bool variable(const QString& s)
{
    return QRegularExpression("^[A-Za-z_][A-Za-z0-9_]*(?:\\.[A-Za-z0-9_]+)*$").match(s).hasMatch();
}
bool text(const QString& s)
{
    return s.size() <= 4096 && !s.contains('\n') && !s.contains('\r') && !s.contains(QChar(0));
}
QString quoted(const QString& s)
{
    return s.contains('"') ? "'" + s + "'" : '"' + s + '"';
}
bool expression(const QString& s)
{
    if (!text(s) || s.trimmed().isEmpty() || s.contains(';'))
        return false;
    QVector<QChar> stack;
    QChar quote;
    for (const auto c : s)
    {
        if (!quote.isNull())
        {
            if (c == quote)
                quote = QChar();
            continue;
        }
        if (c == '"' || c == '\'')
        {
            quote = c;
            continue;
        }
        if (c == '(' || c == '[')
            stack.append(c);
        else if (c == ')' || c == ']')
        {
            if (stack.isEmpty() || stack.takeLast() != (c == ')' ? '(' : '['))
                return false;
        }
        else if (!c.isLetterOrNumber() && !c.isSpace() && !QString("#_.,+-*/%<>=!&|^").contains(c))
            return false;
    }
    return quote.isNull() && stack.isEmpty();
}
QString actionRole(const Program& p)
{
    if (p.source.contains(" / box phase\n"))
        return "phase";
    if (p.source.contains(" / belt controls\n"))
        return p.name.endsWith("Start belts") ? "belts:start" : "belts:stop";
    return "worker:" + QString::number(p.robot);
}
QString clean(QString s)
{
    s.remove('-');
    return s;
}
Field f(QString key, QString title, QString type, QJsonValue initial, QString help = {},
        int minimum = 0, int maximum = 1000000)
{
    return {key, title, type, help, initial, minimum, maximum};
}
} // namespace
QVector<StepSpec> steps()
{
    return {
        {"operation",
         "Robot operation",
         "Run a calibrated operation. Pattern indices continue across calls within this worker; "
         "operation-specific container exchanges still follow its recipe.",
         {f("operation", "Operation", "operation", "operation1"),
          f("role", "Action", "role", "worker:0")},
         {}},
        {"assign",
         "Set variable",
         "Assign a project-scoped value. Use a resource lock for read-modify-write of shared "
         "counters.",
         {f("variable", "Variable", "variable", "Batch.Count"),
          f("expression", "Value", "expression", "0")},
         {}},
        {"condition",
         "Branch",
         "Evaluate the expression and execute one branch.",
         {f("expression", "Condition", "expression", "#Batch.Count > 0")},
         {"Yes", "No"}},
        {"repeat",
         "Repeat",
         "Bounded loop. Break exits the nearest repeat; preview runs at most 20 iterations.",
         {f("count", "Count", "expression", "10"),
          f("limit", "Maximum", "integer", 1000, {}, 1, 1000000)},
         {"Body"}},
        {"break", "Break", "Exit the nearest Repeat. Only valid inside its body.", {}, {}},
        {"wait",
         "Wait for signal",
         "Freshly evaluate a condition until timeout. Handle timeout explicitly; a device fault "
         "still stops the cell.",
         {f("expression", "Condition", "expression", "#robot0.Input0 == 1"),
          f("timeoutMs", "Timeout (ms)", "integer", 5000, {}, 1, 120000),
          f("pollMs", "Poll (ms)", "integer", 20, {}, 5, 1000),
          f("result", "Result", "variable", "Batch.Ready"),
          f("previewReady", "Preview ready", "boolean", true)},
         {"Ready", "Timeout"}},
        {"delay",
         "Delay",
         "Wait for a bounded interval. Skipped in Logic preview.",
         {f("ms", "Delay (ms)", "integer", 100, {}, 0, 120000)},
         {}},
        {"output",
         "Device output",
         "Single output/handshake command. Robot motion belongs in a calibrated operation, never "
         "here.",
         {f("device", "Device", "text", "robot0"), f("command", "Command", "text", "M03 D1"),
          f("timeoutMs", "Timeout (ms)", "integer", 5000, {}, 10, 120000),
          f("retainOnStop", "Retain on Stop", "boolean", false,
            "Retain gripper outputs when a part may be held. Auxiliary drives normally use their "
            "Stop command."),
          f("stopCommand", "Stop command", "text", "M05 D1")},
         {}},
        {"detect",
         "Read detector",
         "Wait for a fresh detector snapshot; branch using Result.Ready/Pass/Count. Does not claim "
         "or move objects.",
         {f("camera", "Camera", "text", "camera1"), f("result", "Result", "variable", "Inspection"),
          f("timeoutMs", "Timeout (ms)", "integer", 1000, {}, 1, 120000),
          f("previewReady", "Preview ready", "boolean", true),
          f("previewPass", "Preview pass", "boolean", true),
          f("previewCount", "Preview count", "integer", 1)},
         {}},
        {"resource",
         "Exclusive resource",
         "Hold a named cell resource throughout this block. Fault/Stop cleanup releases the lease; "
         "it does not undo physical actions.",
         {f("name", "Resource", "text", "station1"),
          f("timeoutMs", "Timeout (ms)", "integer", 5000, {}, 10, 120000)},
         {"Body"}},
        {"call",
         "Call procedure",
         "Reuse a named procedure. Recursive calls are rejected.",
         {f("procedure", "Procedure", "procedure", "procedure1")},
         {}},
        {"assert",
         "Require",
         "Stop with the supplied message if the condition is false.",
         {f("expression", "Condition", "expression", "#Batch.Ready == 1"),
          f("message", "Message", "text", "Station not ready")},
         {}},
        {"log",
         "Log",
         "Record an operator message.",
         {f("message", "Message", "text", "Batch completed")},
         {}},
    };
}
QJsonObject step(const QString& type)
{
    QJsonObject args;
    for (const auto& s : steps())
        if (s.key == type)
        {
            for (const auto& field : s.fields)
                args[field.key] = field.initial;
            QJsonObject out{{"id", "s_" + QUuid::createUuid().toString(QUuid::Id128)},
                            {"type", type},
                            {"args", args}};
            if (!s.branches.isEmpty())
                out["steps"] = QJsonArray{};
            if (s.branches.size() == 2)
                out["otherwise"] = QJsonArray{};
            return out;
        }
    return {};
}
Document blank()
{
    Document d;
    d.id = "flow_" + QUuid::createUuid().toString(QUuid::Id128);
    d.workers.append(Worker{});
    return d;
}
QJsonObject Document::toJson() const
{
    QJsonArray ws;
    for (const auto& w : workers)
        ws.append(QJsonObject{{"id", w.id},
                              {"name", w.name},
                              {"robot", w.robot},
                              {"stage", w.stage},
                              {"steps", w.steps}});
    QJsonObject ops, procs;
    for (auto it = operations.begin(); it != operations.end(); ++it)
    {
        auto r = it.value();
        r.dryRun = true;
        r.commissioned = false;
        ops[it.key()] = r.toJson();
    }
    for (auto it = procedures.begin(); it != procedures.end(); ++it)
        procs[it.key()] = it.value();
    return {{"schema", 1},   {"format", "delta-workflow"}, {"id", id},
            {"name", name},  {"dryRun", dryRun},           {"executionLimit", executionLimit},
            {"workers", ws}, {"operations", ops},          {"procedures", procs}};
}
bool Document::fromJson(const QJsonObject& o, Document* result, QString* error)
{
    auto fail = [&](QString s)
    {
        if (error)
            *error = s;
        return false;
    };
    if (!result || o["schema"] != 1 || o["format"] != "delta-workflow")
        return fail("Unsupported workflow format/schema");
    if (!o["workers"].isArray() || !o["operations"].isObject() || !o["procedures"].isObject() ||
        !o["dryRun"].isBool())
        return fail("Invalid workflow structure");
    Document d;
    d.id = o["id"].toString();
    d.name = o["name"].toString();
    d.dryRun = o["dryRun"].toBool();
    const auto limit = o.value("executionLimit");
    if (!limit.isDouble() || limit.toDouble() != std::floor(limit.toDouble()) ||
        limit.toDouble() < 1 || limit.toDouble() > 10000000)
        return fail("Invalid execution limit");
    d.executionLimit = limit.toInt();
    if (o["workers"].toArray().size() > 32 || o["operations"].toObject().size() > 64 ||
        o["procedures"].toObject().size() > 64)
        return fail("Workflow collection limit exceeded");
    for (auto v : o["workers"].toArray())
    {
        const auto w = v.toObject();
        const auto robot = w["robot"];
        if (!v.isObject() || !w["steps"].isArray() || !robot.isDouble() ||
            robot.toDouble() != std::floor(robot.toDouble()))
            return fail("Invalid worker structure");
        d.workers.append({w["id"].toString(), w["name"].toString(), w["stage"].toString(),
                          robot.toInt(-1), w["steps"].toArray()});
    }
    const auto ops = o["operations"].toObject();
    for (auto it = ops.begin(); it != ops.end(); ++it)
    {
        Recipe r;
        QString problem;
        if (!it.value().isObject() || !Recipe::fromJson(it.value().toObject(), &r, &problem))
            return fail("Operation " + it.key() + ": " + problem);
        d.operations[it.key()] = r;
    }
    const auto procs = o["procedures"].toObject();
    for (auto it = procs.begin(); it != procs.end(); ++it)
    {
        if (!it.value().isArray())
            return fail("Invalid procedure " + it.key());
        d.procedures[it.key()] = it.value().toArray();
    }
    *result = d;
    return true;
}
QStringList roles(const Recipe& recipe)
{
    auto r = recipe;
    r.dryRun = true;
    QStringList out;
    for (const auto& p : Automation::compile(r).programs)
        out << actionRole(p);
    return out;
}
Document fromRecipe(const Recipe& r)
{
    auto d = blank();
    d.name = r.name;
    d.operations["operation1"] = r;
    d.workers.clear();
    const auto actions = roles(r);
    QVector<QString> prepare, shutdown;
    for (const auto& role : actions)
    {
        if (role == "phase" || role == "belts:start")
            prepare.append(role);
        else if (role == "belts:stop")
            shutdown.append(role);
        else
        {
            Worker w;
            w.robot = role.mid(7).toInt();
            w.id = "robot" + QString::number(w.robot);
            w.name = r.name + " · " + w.id;
            auto s = step("operation");
            auto a = s["args"].toObject();
            a["role"] = role;
            s["args"] = a;
            w.steps.append(s);
            d.workers.append(w);
        }
    }
    auto addStage = [&](const QVector<QString>& roles, QString stage)
    {
        if (roles.isEmpty())
            return;
        Worker w;
        w.id = stage;
        w.name = stage == "prepare" ? "Prepare cell" : "Stop belts";
        w.stage = stage;
        w.robot =
            r.kind == Kind::MultiRobot && !r.workers.isEmpty() ? r.workers.first().robot : r.robot;
        for (const auto& role : roles)
        {
            auto s = step("operation");
            auto a = s["args"].toObject();
            a["role"] = role;
            s["args"] = a;
            w.steps.append(s);
        }
        if (stage == "prepare")
            d.workers.prepend(w);
        else
            d.workers.append(w);
    };
    addStage(prepare, "prepare");
    addStage(shutdown, "shutdown");
    return d;
}

Build compile(const Document& d)
{
    Build out;
    auto error = [&](QString s) { out.errors.append(s); };
    if (!id(d.id) || !text(d.name) || d.name.trimmed().isEmpty())
        error("Invalid workflow ID/name");
    if (d.executionLimit < 1 || d.executionLimit > 10000000 || d.workers.isEmpty() ||
        d.workers.size() > 32 || d.operations.size() > 64 || d.procedures.size() > 64)
        error("Invalid workflow limits");
    if (QJsonDocument(d.toJson()).toJson(QJsonDocument::Compact).size() > 2 * 1024 * 1024)
        error("Workflow document exceeds 2 MB");
    QMap<QString, StepSpec> specs;
    for (const auto& s : steps())
        specs[s.key] = s;
    QSet<QString> ids;
    int total = 0;
    QMap<QString, QSet<QString>> calls;
    QMap<QString, QString> outputPolicies;
    std::function<void(const QJsonArray&, QString, int, int)> validate =
        [&](const QJsonArray& list, QString owner, int depth, int loops)
    {
        if (depth > 16)
        {
            error(owner + ": maximum nesting is 16");
            return;
        }
        for (auto value : list)
        {
            if (++total > 2048)
            {
                error("Maximum 2048 steps");
                return;
            }
            auto s = value.toObject();
            auto type = s["type"].toString();
            auto sid = s["id"].toString();
            if (!value.isObject() || !id(sid) || ids.contains(sid) || !specs.contains(type) ||
                !s["args"].isObject())
            {
                error(owner + ": invalid/duplicate step " + sid);
                continue;
            }
            ids.insert(sid);
            const auto spec = specs[type];
            auto args = s["args"].toObject();
            QSet<QString> keys;
            for (const auto& field : spec.fields)
            {
                keys.insert(field.key);
                const auto v = args[field.key];
                bool valid = true;
                if (field.type == "integer")
                    valid = v.isDouble() && v.toDouble() == std::floor(v.toDouble()) &&
                            v.toDouble() >= field.minimum && v.toDouble() <= field.maximum;
                else if (field.type == "boolean")
                    valid = v.isBool();
                else
                    valid = v.isString() && text(v.toString());
                if (valid && field.type == "variable")
                    valid = variable(v.toString());
                if (valid && field.type == "expression")
                    valid = expression(v.toString());
                if (valid && (field.key == "command" || field.key == "message") &&
                    v.toString().contains('"') && v.toString().contains('\''))
                    valid = false;
                if (!valid)
                    error(sid + ": invalid " + field.title);
            }
            for (auto it = args.begin(); it != args.end(); ++it)
                if (!keys.contains(it.key()))
                    error(sid + ": unknown parameter " + it.key());
            if (type == "break" && !loops)
                error(sid + ": Break requires Repeat");
            if (type == "call")
            {
                const auto target = args["procedure"].toString();
                if (!d.procedures.contains(target))
                    error(sid + ": missing procedure " + target);
                else
                    calls[owner].insert(target);
            }
            if (type == "operation" && !d.operations.contains(args["operation"].toString()))
                error(sid + ": missing operation");
            if (type == "output")
            {
                const auto device = args["device"].toString(), command = args["command"].toString();
                if (!QRegularExpression("^(?:robot|conveyor|device)(?:0|[1-9][0-9]{0,2})$")
                         .match(device)
                         .hasMatch() ||
                    command.trimmed().isEmpty())
                    error(sid + ": invalid output device/command");
                if (device.startsWith("robot") &&
                    !QRegularExpression("^M0?(?:3|5|6)(?: D[0-9]+)?$",
                                        QRegularExpression::CaseInsensitiveOption)
                         .match(command)
                         .hasMatch())
                    error(sid + ": robot outputs accept M03/M05/M6 Dn; use a calibrated operation "
                                "for motion");
                if (device.startsWith("conveyor") &&
                    !QRegularExpression("^M311 [0-9]+(?:\\.[0-9]+)?$").match(command).hasMatch())
                    error(sid + ": conveyor output requires M311 speed");
                if (!args["retainOnStop"].toBool())
                {
                    const auto stop = args["stopCommand"].toString();
                    if (stop.trimmed().isEmpty())
                        error(sid + ": provide a Stop command or select Retain on Stop");
                    if (device.startsWith("robot"))
                    {
                        const auto on =
                            QRegularExpression("^M0?(?:3|5|6)(?: D([0-9]+))?$",
                                               QRegularExpression::CaseInsensitiveOption)
                                .match(command);
                        const auto off =
                            QRegularExpression("^M0?(?:5|6)(?: D([0-9]+))?$",
                                               QRegularExpression::CaseInsensitiveOption)
                                .match(stop);
                        bool onValid = false, offValid = false;
                        const int a = on.captured(1).isEmpty() ? 0 : on.captured(1).toInt(&onValid),
                                  b = off.captured(1).isEmpty() ? 0
                                                                : off.captured(1).toInt(&offValid);
                        if (!on.hasMatch() || !off.hasMatch() ||
                            (!on.captured(1).isEmpty() && !onValid) ||
                            (!off.captured(1).isEmpty() && !offValid) || a != b)
                            error(sid + ": robot Stop must turn off the same output channel");
                    }
                    if (device.startsWith("conveyor") && stop != "M311 0")
                        error(sid + ": conveyor Stop must be M311 0");
                }
            }
            if (type == "output")
            {
                const auto device = args["device"].toString();
                QString channel = device;
                if (device.startsWith("robot"))
                {
                    const auto port = QRegularExpression("(?:^| )D([0-9]+)(?:$| )")
                                          .match(args["command"].toString().toUpper());
                    channel += "/" + QString::number(port.captured(1).toInt());
                }
                if (!device.startsWith("device"))
                {
                    const auto policy = args["retainOnStop"].toBool()
                                            ? "retain"
                                            : args["stopCommand"].toString().trimmed().toUpper();
                    if (outputPolicies.contains(channel) && outputPolicies[channel] != policy)
                        error(sid + ": conflicting Stop policies for " + channel);
                    outputPolicies[channel] = policy;
                }
            }
            if (type == "detect" && !QRegularExpression("^[A-Za-z0-9_-]{1,128}$")
                                         .match(args["camera"].toString())
                                         .hasMatch())
                error(sid + ": invalid camera ID");
            if (type == "resource" && !id(args["name"].toString()))
                error(sid + ": invalid resource name");
            for (const auto& key : QStringList{"steps", "otherwise"})
                if (s.contains(key))
                {
                    const int branch = key == "steps" ? 0 : 1;
                    if (spec.branches.size() <= branch || !s[key].isArray())
                        error(sid + ": invalid " + key + " branch");
                    else
                        validate(s[key].toArray(), owner, depth + 1, loops + (type == "repeat"));
                }
            for (int b = 0; b < spec.branches.size(); ++b)
                if (!s.contains(b == 0 ? "steps" : "otherwise"))
                    error(sid + ": missing branch");
        }
    };
    for (auto it = d.operations.begin(); it != d.operations.end(); ++it)
        if (!id(it.key()))
            error("Invalid operation ID " + it.key());
    for (auto it = d.procedures.begin(); it != d.procedures.end(); ++it)
    {
        if (!id(it.key()))
            error("Invalid procedure ID " + it.key());
        validate(it.value(), it.key(), 0, 0);
    }
    QSet<QString> workers;
    QSet<int> robots;
    for (const auto& w : d.workers)
    {
        if (!id(w.id) || workers.contains(w.id) || d.procedures.contains(w.id) || !text(w.name) ||
            w.name.trimmed().isEmpty() || w.robot < -1 || w.robot > 999 ||
            !QStringList{"prepare", "production", "shutdown"}.contains(w.stage))
            error("Invalid worker " + w.id);
        if (w.steps.isEmpty())
            error(w.id + ": add at least one step");
        workers.insert(w.id);
        if (w.stage == "production" && w.robot >= 0 && robots.contains(w.robot))
            error("Production workers must own distinct robots; combine this robot's steps in one "
                  "worker");
        if (w.stage == "production" && w.robot >= 0)
            robots.insert(w.robot);
        validate(w.steps, "@" + w.id, 0, 0);
    }
    QSet<QString> visiting, visited;
    std::function<void(QString)> visit = [&](QString p)
    {
        if (visiting.contains(p))
        {
            error("Recursive procedure " + p);
            return;
        }
        if (visited.contains(p))
            return;
        visiting.insert(p);
        for (const auto& c : calls[p])
            visit(c);
        visiting.remove(p);
        visited.insert(p);
    };
    for (auto it = d.procedures.begin(); it != d.procedures.end(); ++it)
        visit(it.key());
    QMap<QString, int> heights;
    std::function<int(QString)> height = [&](QString p)
    {
        if (heights.contains(p))
            return heights[p];
        int h = 1;
        for (const auto& target : calls[p])
            h = qMax(h, 1 + height(target));
        heights[p] = h;
        return h;
    };
    if (out.errors.isEmpty())
        for (auto it = d.procedures.begin(); it != d.procedures.end(); ++it)
            if (height(it.key()) > 16)
                error("Maximum procedure call depth is 16");
    if (out.errors.isEmpty())
    {
        QSet<QString> checked;
        int checks = 0;
        std::function<void(const QJsonArray&, QSet<QString>)> resources;
        resources = [&](const QJsonArray& list, QSet<QString> held)
        {
            if (++checks > 50000)
            {
                error("Resource graph is too complex");
                return;
            }
            for (auto value : list)
            {
                const auto s = value.toObject(), a = s["args"].toObject();
                auto next = held;
                if (s["type"] == "resource")
                {
                    const auto name = a["name"].toString();
                    if (held.contains(name))
                        error(s["id"].toString() + ": recursive acquisition of resource " + name);
                    next.insert(name);
                }
                resources(s["steps"].toArray(), next);
                resources(s["otherwise"].toArray(), held);
                if (s["type"] == "call")
                {
                    auto names = held.values();
                    names.sort();
                    const auto name = a["procedure"].toString(), key = name + "/" + names.join(',');
                    if (!checked.contains(key))
                    {
                        checked.insert(key);
                        resources(d.procedures[name], held);
                    }
                }
            }
        };
        for (const auto& w : d.workers)
            resources(w.steps, {});
    }
    if (!out.errors.isEmpty())
        return out;

    for (const auto& w : d.workers)
    {
        const auto ns = "Flow_" + clean(d.id) + "_" + w.id;
        QString guards, definitions, initialization;
        QMap<QString, QString> functions;
        QSet<QString> usedProcedures;
        auto internal = [&](QString field) { return "#" + ns + "." + field; };
        std::function<QString(const QJsonArray&, int)> emitSteps;
        std::function<QString(QString, QString)> operation = [&](QString key, QString role)
        {
            const auto cache = key + "/" + role;
            if (functions.contains(cache))
                return functions[cache];
            auto r = d.operations[key];
            r.dryRun = d.dryRun;
            r.commissioned = false;
            const auto b = Automation::compile(r);
            if (!b.valid())
            {
                for (const auto& e : b.errors)
                    error(key + ": " + e);
                return QString();
            }
            Program selected;
            bool found = false;
            for (const auto& p : b.programs)
                if (actionRole(p) == role)
                {
                    selected = p;
                    found = true;
                    break;
                }
            if (!found)
            {
                error(key + ": action is unavailable: " + role);
                return QString();
            }
            if (selected.robot != w.robot)
            {
                error(w.id + ": operation belongs to robot" + QString::number(selected.robot));
                return QString();
            }
            if ((role == "phase" || role.startsWith("belts:")) && w.stage == "production")
                error(w.id + ": place registration/belt controls in Prepare or Shutdown");
            if (role.startsWith("worker:") && r.kind != Kind::Path)
            {
                auto tools = r.tools;
                if (r.kind == Kind::MultiRobot)
                    for (const auto& worker : r.workers)
                        if (worker.robot == selected.robot && !worker.on.isEmpty())
                            tools[0].on = worker.on;
                for (const auto& tool : tools)
                {
                    const auto on = QRegularExpression("^M0?3(?: D([0-9]+))?$",
                                                       QRegularExpression::CaseInsensitiveOption)
                                        .match(tool.on);
                    if (on.hasMatch())
                    {
                        const auto channel = "robot" + QString::number(selected.robot) + "/" +
                                             QString::number(on.captured(1).toInt());
                        if (outputPolicies.contains(channel) && outputPolicies[channel] != "retain")
                            error(key + ": gripper output " + channel +
                                  " must retain its state on Stop");
                    }
                }
            }
            const auto func = ns + "_Op_" + key + "_" + QString::number(functions.size());
            functions[cache] = func;
            QString body, lifted;
            bool inFunction = false;
            const auto oldNs = "Auto_" + clean(r.id) + "_R" + QString::number(selected.robot),
                       newNs = ns + "_" + key;
            for (auto line : selected.source.split('\n'))
            {
                if (line.startsWith("; @calibration "))
                {
                    guards += line + '\n';
                    continue;
                }
                if (line.startsWith("; @calibration-source ") ||
                    line.startsWith("; Automation recipe "))
                    continue;
                line.replace(oldNs, newNs);
                if (line.startsWith("FUNCTION "))
                    inFunction = true;
                if (inFunction)
                    lifted += line + '\n';
                else if (line != "#" + newNs + ".SourceIndex = 0" &&
                         line != "#" + newNs + ".DestinationIndex = 0")
                    body += line + '\n';
                if (line == "ENDFUNCTION")
                    inFunction = false;
            }
            initialization +=
                "#" + newNs + ".SourceIndex = 0\n#" + newNs + ".DestinationIndex = 0\n";
            definitions += lifted + "FUNCTION " + func + "()\n" + body + "ENDFUNCTION\n";
            return func;
        };
        QMap<QString, int> activeResources;
        emitSteps = [&](const QJsonArray& list, int loops)
        {
            QString code;
            for (auto value : list)
            {
                const auto s = value.toObject(), a = s["args"].toObject();
                const auto sid = s["id"].toString(), type = s["type"].toString();
                auto n = [&](QString k) { return QString::number(a[k].toInt()); };
                auto t = [&](QString k) { return a[k].toString(); };
                code +=
                    internal("Transitions") + " = " + internal("Transitions") +
                    " + 1\nM98 Passert(" + internal("Transitions") + " <= " +
                    QString::number(d.dryRun ? qMin(20000, d.executionLimit) : d.executionLimit) +
                    ", \"Workflow execution limit reached\")\n";
                code += internal("Step") + " = " + quoted(sid) + "\n";
                if (type == "assign")
                    code += "#" + t("variable") + " = " + t("expression") + '\n';
                else if (type == "condition")
                    code += "IF " + t("expression") + '\n' +
                            emitSteps(s["steps"].toArray(), loops) + "ELSE\n" +
                            emitSteps(s["otherwise"].toArray(), loops) + "ENDIF\n";
                else if (type == "repeat")
                {
                    const auto count = internal("Count_" + sid), index = internal("Index_" + sid);
                    code += count + " = " + t("count") + "\nM98 Passert(" + count + " >= 0 AND " +
                            count + " <= " + n("limit") + " AND #floor(" + count + ") == " + count +
                            ", \"Invalid repeat count\")\n";
                    if (d.dryRun)
                        code += count + " = #min(" + count + ", 20)\n";
                    code += "FOR " + index + " = 1 TO " + count + '\n';
                    code += internal("Transitions") + " = " + internal("Transitions") +
                            " + 1\nM98 Passert(" + internal("Transitions") + " <= " +
                            QString::number(d.dryRun ? qMin(20000, d.executionLimit)
                                                     : d.executionLimit) +
                            ", \"Workflow execution limit reached\")\n";
                    code += emitSteps(s["steps"].toArray(), loops + 1) + "ENDFOR\n";
                }
                else if (type == "break")
                {
                    for (auto depth : activeResources)
                        if (depth >= loops)
                            error(sid + ": Break cannot leave a Resource block; put the Resource "
                                        "inside the loop or branch within the lock");
                    code += "BREAK\n";
                }
                else if (type == "wait")
                {
                    if (d.dryRun)
                        code += "#" + t("result") + " = " +
                                QString::number(a["previewReady"].toBool()) + '\n';
                    else
                        code += "M98 PwaitUntil(" + t("expression") + ", " + n("timeoutMs") + ", " +
                                n("pollMs") + ", \"Signal timeout\", #" + t("result") + ")\n";
                    code += "IF #" + t("result") + " == 1\n" +
                            emitSteps(s["steps"].toArray(), loops) + "ELSE\n";
                    if (s["otherwise"].toArray().isEmpty())
                        code += "M98 Passert(0, \"Signal timeout: " + sid + "\")\n";
                    else
                        code += emitSteps(s["otherwise"].toArray(), loops);
                    code += "ENDIF\n";
                }
                else if (type == "delay")
                {
                    if (!d.dryRun)
                        code += "M98 Pdelay(" + n("ms") + ")\n";
                }
                else if (type == "output")
                {
                    if (d.dryRun)
                        code += "M98 PlogMessage(\"Preview output: " + t("device") + "\")\n";
                    else
                        code += "M98 Psend(" + t("device") + ", " + quoted(t("command")) + ", " +
                                internal("Reply") + ", " + n("timeoutMs") + ")\n";
                }
                else if (type == "detect")
                {
                    if (d.dryRun)
                    {
                        const bool ready = a["previewReady"].toBool();
                        code += "#" + t("result") + ".Ready = " + QString::number(ready) + '\n';
                        code += "#" + t("result") +
                                ".Pass = " + QString::number(ready && a["previewPass"].toBool()) +
                                '\n';
                        for (auto field : {"Count", "TrackCount"})
                            code += "#" + t("result") + "." + field + " = " +
                                    QString::number(ready ? a["previewCount"].toInt() : 0) + '\n';
                        code += "#" + t("result") + ".QueueFault = \"\"\n";
                    }
                    else
                        code += "M98 PvisionWait(" + quoted(t("camera")) + ", #" + t("result") +
                                ", " + n("timeoutMs") + ")\n";
                }
                else if (type == "resource")
                {
                    const auto resource = t("name");
                    if (activeResources.contains(resource))
                        error(sid + ": nested acquisition of the same resource");
                    activeResources.insert(resource, loops);
                    if (!d.dryRun)
                        code +=
                            "M98 PresourceLock(" + quoted(resource) + ", " + n("timeoutMs") + ")\n";
                    code += emitSteps(s["steps"].toArray(), loops);
                    activeResources.remove(resource);
                    if (!d.dryRun)
                        code += "M98 PresourceUnlock(" + quoted(resource) + ")\n";
                }
                else if (type == "call")
                {
                    const auto procedure = t("procedure");
                    if (!usedProcedures.contains(procedure))
                    {
                        usedProcedures.insert(procedure);
                        // Break in a procedure exits its own loop, never a caller's lock.
                        // Transitive resource acquisition was checked before generation.
                        const auto callerResources = activeResources;
                        activeResources.clear();
                        const auto body = emitSteps(d.procedures[procedure], 0);
                        activeResources = callerResources;
                        definitions += "FUNCTION " + ns + "_Proc_" + procedure + "()\n" + body +
                                       "ENDFUNCTION\n";
                    }
                    code += ns + "_Proc_" + procedure + "()\n";
                }
                else if (type == "assert")
                    code += "M98 Passert(" + t("expression") + ", " + quoted(t("message")) + ")\n";
                else if (type == "log")
                    code += "M98 PlogMessage(" + quoted(t("message")) + ")\n";
                else if (type == "operation")
                {
                    const auto func = operation(t("operation"), t("role"));
                    if (!func.isEmpty())
                        code += func + "()\n";
                }
            }
            return code;
        };
        const auto main = emitSteps(w.steps, 0);
        QString code = "; Automation workflow " + d.id + " / " + w.id + " / " + w.stage + '\n';
        code += "; @workflow " +
                QString::fromLatin1(
                    QJsonDocument(d.toJson()).toJson(QJsonDocument::Compact).toBase64()) +
                '\n' + guards;
        code += definitions + internal("Transitions") + " = 0\n" + initialization + main +
                internal("Step") + " = \"completed\"\n";
        code += "; @calibration-source " + Calibration::digest(code) + '\n';
        const auto analysis = GScriptAnalyzer::analyze(code);
        for (const auto& diagnostic : analysis.diagnostics)
            if (diagnostic.severity == GScriptDiagnostic::Error)
                error(w.id + ": " + diagnostic.message);
        out.programs.append({d.name + " · " + w.name, code, w.robot});
    }
    out.errors.removeDuplicates();
    out.requirements
        << "Prepare and Shutdown run separately; select only production workers for a job."
        << "Device faults use controlled Stop and Recovery. Timeout branches do not reconcile a "
           "held object automatically.";
    return out;
}
bool save(const QString& path, const Document& d, QString* error)
{
    QSaveFile file(path);
    const auto bytes = QJsonDocument(d.toJson()).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}
bool load(const QString& path, Document* result, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 8 * 1024 * 1024)
    {
        if (error)
            *error = "Cannot read workflow (maximum 8 MB)";
        return false;
    }
    QJsonParseError parse;
    const auto json = QJsonDocument::fromJson(file.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError)
    {
        if (error)
            *error = parse.errorString();
        return false;
    }
    Document d;
    if (!Document::fromJson(json.object(), &d, error))
        return false;
    d.dryRun = true;
    *result = d;
    return true;
}
bool checkProgram(const QString& source, QString* error)
{
    const auto lines = source.split('\n').filter(QRegularExpression("^; @workflow "));
    if (lines.isEmpty())
        return true;
    auto fail = [&](QString s)
    {
        if (error)
            *error = s;
        return false;
    };
    if (lines.size() != 1)
        return fail("Invalid workflow metadata");
    Document d;
    QString problem;
    if (!Document::fromJson(
            QJsonDocument::fromJson(QByteArray::fromBase64(lines.first().mid(12).toLatin1()))
                .object(),
            &d, &problem))
        return fail(problem);
    const auto b = compile(d);
    if (!b.valid())
        return fail("Workflow requires changes: " + b.errors.join("; "));
    for (const auto& p : b.programs)
        if (p.source == source)
            return true;
    return fail("Workflow program changed; regenerate it in Workflow Composer");
}
QHash<QString, QStringList> stopCommands(const QString& source)
{
    QHash<QString, QStringList> out;
    const auto records = source.split('\n').filter(QRegularExpression("^; @workflow "));
    if (records.size() != 1)
        return out;
    Document d;
    QString error;
    if (!Document::fromJson(
            QJsonDocument::fromJson(QByteArray::fromBase64(records.first().mid(12).toLatin1()))
                .object(),
            &d, &error))
        return out;
    const auto marker =
        QRegularExpression("^; Automation workflow [A-Za-z0-9_]+ / ([A-Za-z0-9_]+) /",
                           QRegularExpression::MultilineOption)
            .match(source);
    QSet<QString> visited;
    std::function<void(const QJsonArray&)> collect = [&](const QJsonArray& list)
    {
        for (auto value : list)
        {
            const auto s = value.toObject(), a = s["args"].toObject();
            const auto type = s["type"].toString();
            if (type == "output" && !a["retainOnStop"].toBool())
                out[a["device"].toString()].append(a["stopCommand"].toString());
            if (type == "call")
            {
                const auto p = a["procedure"].toString();
                if (!visited.contains(p))
                {
                    visited.insert(p);
                    collect(d.procedures.value(p));
                }
            }
            collect(s["steps"].toArray());
            collect(s["otherwise"].toArray());
        }
    };
    for (const auto& w : d.workers)
        if (w.id == marker.captured(1))
            collect(w.steps);
    for (auto it = out.begin(); it != out.end(); ++it)
        it.value().removeDuplicates();
    return out;
}

} // namespace Automation::Workflow
