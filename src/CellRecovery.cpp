#include "CellRecovery.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>
#include <cmath>
#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <unistd.h>
#endif
#ifdef Q_OS_WIN
#include <io.h>
#endif
namespace
{
QString now()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}
QString sha(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}
QString key(const QJsonObject& record)
{
    return record["robot"].toString() + ":" + QString::number(record["tool"].toInt());
}
bool terminal(const QString& phase)
{
    return phase == "placed" || phase == "completed";
}
QJsonObject fresh(const QString& scope)
{
    return {{"format", "DeltaX.CellRecovery"},
            {"schema", 1},
            {"scope", scope},
            {"revision", 0},
            {"runs", QJsonObject{}},
            {"history", QJsonArray{}},
            {"totals", QJsonObject{}}};
}
void history(QJsonObject& data, QJsonObject event)
{
    auto items = data["history"].toArray();
    event["at"] = now();
    items.append(event);
    while (items.size() > 128)
        items.removeFirst();
    data["history"] = items;
}
bool readOnly(const QString& command)
{
    return QStringList{"POSITION",        "POSITIONOFFSET", "ROBOTMODEL",
                       "FIRMWAREVERSION", "ISDELTA",        "G90"}
        .contains(command.simplified().toUpper());
}
bool isRobotMove(const QString& device, const QString& opcode)
{
    static const QRegularExpression robot("^robot(?:[0-9]|[12][0-9]|3[01])$");
    return robot.match(device).hasMatch() &&
           QStringList{"G0", "G00", "G1", "G01"}.contains(opcode.toUpper());
}
} // namespace
CellRecovery::CellRecovery(const QString& scope, const QString& directory)
    : m_scope(scope), m_data(fresh(scope))
{
    const auto dir =
        directory.isEmpty()
            ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/recovery"
            : directory;
    m_path = dir + "/" + sha(scope.toUtf8()).left(24) + ".json";
    if (!QDir().mkpath(dir))
    {
        m_error = "Cannot create checkpoint directory";
        return;
    }
    m_lock = std::make_unique<QLockFile>(m_path + ".lock");
    m_lock->setStaleLockTime(0);
    m_locked = m_lock->tryLock(0);
    if (!m_locked)
    {
        m_error = "This cell is already open in another process";
        return;
    }
    QFile file(m_path);
    if (!file.exists())
        return;
    if (!file.open(QIODevice::ReadOnly) || file.size() > 262144)
    {
        m_error = "Cannot read bounded checkpoint file";
        m_damaged = true;
        return;
    }
    QJsonParseError parse;
    const auto envelope = QJsonDocument::fromJson(file.readAll(), &parse).object();
    const auto payload = envelope["payload"].toObject();
    if (parse.error != QJsonParseError::NoError || payload["format"] != "DeltaX.CellRecovery" ||
        payload["schema"].toInt() != 1 || payload["scope"].toString() != scope ||
        envelope["sha256"].toString() !=
            sha(QJsonDocument(payload).toJson(QJsonDocument::Compact)) ||
        !payload["runs"].isObject() || payload["runs"].toObject().size() > 64 ||
        !payload["history"].isArray() || payload["history"].toArray().size() > 128 ||
        !payload["totals"].isObject() || !payload["revision"].isDouble() ||
        payload["revision"].toDouble() < 0 ||
        payload["revision"].toDouble() != std::floor(payload["revision"].toDouble()))
    {
        m_error = "Damaged or incompatible checkpoint file";
        m_damaged = true;
        return;
    }
    const auto runs = payload["runs"].toObject();
    for (auto it = runs.begin(); it != runs.end(); ++it)
    {
        const auto run = it.value().toObject();
        const auto tools = run["tools"].toObject();
        if (!it.value().isObject() || !run["tools"].isObject() || tools.size() > 32 ||
            run["worker"].toString().isEmpty())
        {
            m_error = "Invalid checkpoint run record";
            m_damaged = true;
            return;
        }
        for (auto tool = tools.begin(); tool != tools.end(); ++tool)
            if (!tool.value().isObject())
            {
                m_error = "Invalid checkpoint tool record";
                m_damaged = true;
                return;
            }
    }
    m_data = payload;
}
CellRecovery::~CellRecovery() = default;
QString CellRecovery::path() const
{
    return m_path;
}
bool CellRecovery::requiredLocked() const
{
    if (!m_error.isEmpty())
        return true;
    const auto runs = m_data["runs"].toObject();
    for (auto it = runs.begin(); it != runs.end(); ++it)
        if (!m_live.contains(it.key()))
            return true;
    return false;
}
bool CellRecovery::required() const
{
    QMutexLocker lock(&m_mutex);
    return requiredLocked();
}
QJsonObject CellRecovery::snapshotLocked() const
{
    auto out = m_data;
    QJsonArray pending;
    const auto runs = m_data["runs"].toObject();
    for (auto it = runs.begin(); it != runs.end(); ++it)
    {
        if (m_live.contains(it.key()))
            continue;
        const auto run = it.value().toObject();
        const auto tools = run["tools"].toObject();
        if (tools.isEmpty())
        {
            auto row = run;
            row["id"] = it.key() + "/command";
            row["run"] = it.key();
            row["phase"] = run["resources"].toArray().isEmpty() ? "unconfirmed" : "resource-held";
            // Older checkpoints retain only the last command. This option records
            // the operator's inspection, never an inferred physical outcome.
            row["canVerifyEmptyTool"] = run["resources"].toArray().isEmpty() &&
                !run["otherDeviceCommand"].toBool() &&
                isRobotMove(run["lastDevice"].toString(), run["lastOpcode"].toString());
            pending.append(row);
        }
        for (auto tool = tools.begin(); tool != tools.end(); ++tool)
        {
            auto row = tool.value().toObject();
            row["id"] = it.key() + "/" + tool.key();
            row["run"] = it.key();
            row["worker"] = run["worker"];
            row["lastDevice"] = run["lastDevice"];
            row["lastOpcode"] = run["lastOpcode"];
            row["commandTargets"] = run["commandTargets"];
            row["sourceSha256"] = run["sourceSha256"];
            row["resources"] = run["resources"];
            pending.append(row);
        }
    }
    out["pending"] = pending;
    out["required"] = requiredLocked();
    out["activeRuns"] = m_live.size();
    out["ownsCell"] = m_locked;
    out["error"] = m_error;
    out["canArchiveDamaged"] = m_damaged && m_locked;
    out.remove("runs");
    return out;
}
QJsonObject CellRecovery::snapshot() const
{
    QMutexLocker lock(&m_mutex);
    return snapshotLocked();
}
bool CellRecovery::save(const QJsonObject& next, QString* error)
{
    auto data = next;
    data["revision"] = m_data["revision"].toDouble() + 1;
    auto body = QJsonDocument(data).toJson(QJsonDocument::Compact);
    auto events = data["history"].toArray();
    while (body.size() > 245760 && !events.isEmpty())
    {
        events.removeFirst();
        data["history"] = events;
        body = QJsonDocument(data).toJson(QJsonDocument::Compact);
    }
    const auto bytes = QJsonDocument(QJsonObject{{"payload", data}, {"sha256", sha(body)}})
                           .toJson(QJsonDocument::Compact);
    QSaveFile file(m_path);
    file.setDirectWriteFallback(false);
    bool ok = m_locked && bytes.size() <= 262144 && file.open(QIODevice::WriteOnly) &&
              file.write(bytes) == bytes.size() && file.flush();
#ifdef Q_OS_UNIX
    if (ok)
        ok = ::fsync(file.handle()) == 0;
#endif
#ifdef Q_OS_WIN
    if (ok)
        ok = ::_commit(file.handle()) == 0;
#endif
    if (ok)
        ok = file.commit();
    else
        file.cancelWriting();
#ifdef Q_OS_UNIX
    if (ok)
    {
        const int directory =
            ::open(QFile::encodeName(QFileInfo(m_path).absolutePath()).constData(), O_RDONLY);
        ok = directory >= 0;
        if (directory >= 0)
        {
            ok = ::fsync(directory) == 0;
            ::close(directory);
        }
    }
#endif
    if (!ok)
    {
        m_error = "Checkpoint could not be saved; operation is blocked";
        if (error)
            *error = m_error;
        return false;
    }
    m_data = data;
    return true;
}
bool CellRecovery::begin(const QString& run, const QString& worker, const QString& digest,
                         QString* error)
{
    QMutexLocker lock(&m_mutex);
    if (requiredLocked() || run.isEmpty() || run.size() > 128 || worker.isEmpty() ||
        m_live.contains(run) || m_live.size() >= 64 ||
        !QRegularExpression("^[a-f0-9]{64}$").match(digest).hasMatch())
    {
        if (error)
            *error = m_error.isEmpty()
                         ? "Reconcile interrupted operations before starting another run"
                         : m_error;
        return false;
    }
    m_live.insert(run, {{"worker", worker},
                        {"sourceSha256", digest},
                        {"startedAt", now()},
                        {"tools", QJsonObject{}}});
    return true;
}
bool CellRecovery::beforeCommand(const QString& run, const QString& device, const QString& command,
                                 QString* error)
{
    QMutexLocker lock(&m_mutex);
    if (!m_live.contains(run) || !m_error.isEmpty() || requiredLocked())
    {
        if (error)
            *error = m_error.isEmpty() ? "Recovery is required before sending commands" : m_error;
        return false;
    }
    if (readOnly(command) || device.startsWith("vision") || device.startsWith("tracking"))
        return true;
    auto record = m_live.value(run);
    record["lastDevice"] = device.left(128);
    record["lastOpcode"] = command.simplified().section(' ', 0, 0).left(64);
    if (!isRobotMove(device, record["lastOpcode"].toString()))
        record["otherDeviceCommand"] = true;
    record["commandSha256"] = sha(command.toUtf8());
    QJsonObject targets;
    auto coordinates =
        QRegularExpression(
            "(?:^|\\s)([XYZWUV])([+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+))(?:$|(?=\\s))")
            .globalMatch(command.toUpper());
    while (coordinates.hasNext())
    {
        const auto match = coordinates.next();
        bool ok = false;
        const double value = match.captured(2).toDouble(&ok);
        if (ok && std::isfinite(value))
            targets[match.captured(1)] = value;
    }
    record["commandTargets"] = targets;
    record["driverSync"] = command.contains("SYNC", Qt::CaseInsensitive);
    record["updatedAt"] = now();
    auto next = m_data;
    auto runs = next["runs"].toObject();
    runs[run] = record;
    next["runs"] = runs;
    if (!save(next, error))
        return false;
    m_live[run] = record;
    return true;
}
bool CellRecovery::checkpoint(const QString& run, const QJsonObject& input, QString* error)
{
    QMutexLocker lock(&m_mutex);
    const auto phase = input["phase"].toString(), evidence = input["evidence"].toString();
    const double cycle = input["cycle"].toDouble(-1), tool = input["tool"].toDouble(-1);
    if (!m_live.contains(run) || requiredLocked() ||
        !QStringList{"approaching", "gripping", "gripped", "placing", "released", "placed",
                     "processing", "completed"}
             .contains(phase) ||
        !QStringList{"sensor", "timed", "dry-run", "vision", "controller", "simulation"}.contains(evidence) ||
        cycle < 0 || cycle > 1000000000 || cycle != std::floor(cycle) || tool < 0 || tool > 31 ||
        tool != std::floor(tool) || input["uid"].toString().size() > 128 ||
        !QRegularExpression("^robot(?:[0-9]|[12][0-9]|3[01])$")
             .match(input["robot"].toString())
             .hasMatch())
    {
        if (error)
            *error = "Invalid checkpoint or unresolved recovery";
        return false;
    }
    if (evidence == "controller" && phase != "processing" && phase != "completed")
    {
        if (error)
            *error = "Controller evidence is only valid for process paths";
        return false;
    }
    if (evidence == "dry-run")
        return true;
    auto record = m_live.value(run);
    auto tools = record["tools"].toObject();
    auto item = input;
    const auto previous = tools[key(item)].toObject();
    const auto prior = previous["phase"].toString();
    bool transition = previous.isEmpty() && (phase == "approaching" || phase == "processing");
    if (!previous.isEmpty())
    {
        const bool same = previous["cycle"] == item["cycle"] && previous["uid"] == item["uid"];
        transition = terminal(prior) && (phase == "approaching" || phase == "processing");
        if (same)
            transition |= (prior == phase) || (prior == "approaching" && phase == "gripping") ||
                          (prior == "gripping" && (phase == "gripped" || phase == "approaching")) ||
                          (prior == "gripped" && phase == "placing") ||
                          (prior == "placing" && phase == "released") ||
                          (prior == "released" && phase == "placed") ||
                          (prior == "processing" && phase == "completed");
    }
    if (!transition || (tools.size() >= 32 && !tools.contains(key(item))))
    {
        if (error)
            *error = "Checkpoint sequence does not match the held object/tool";
        return false;
    }
    if (!terminal(prior) && previous["cycle"] == item["cycle"] && previous["uid"] == item["uid"])
        for (const auto& pose : {"source", "destination"})
            if (!item.contains(pose) && previous.contains(pose))
                item[pose] = previous[pose];
    item["at"] = now();
    tools[key(item)] = item;
    record["tools"] = tools;
    auto next = m_data;
    auto runs = next["runs"].toObject();
    runs[run] = record;
    next["runs"] = runs;
    if (previous["phase"] != item["phase"] && (phase == "placed" || phase == "completed"))
    {
        auto totals = next["totals"].toObject();
        const auto counter = phase == "placed" ? "placed" : "processed";
        totals[counter] = totals[counter].toDouble() + 1;
        if (phase == "placed")
            totals[evidence + "Placed"] = totals[evidence + "Placed"].toDouble() + 1;
        next["totals"] = totals;
        history(next, {{"event", phase},
                       {"run", run},
                       {"worker", record["worker"]},
                       {"record", item},
                       {"sourceSha256", record["sourceSha256"]}});
    }
    if (!save(next, error))
        return false;
    m_live[run] = record;
    return true;
}
int CellRecovery::lockResource(const QString& run, const QString& name, QString* error)
{
    QMutexLocker lock(&m_mutex);
    if (!m_live.contains(run) || requiredLocked() ||
        !QRegularExpression("^[a-z][a-z0-9_.-]{0,63}$").match(name).hasMatch())
    {
        if (error)
            *error = "Invalid resource name or unresolved recovery";
        return -1;
    }
    auto record = m_live.value(run);
    auto held = record["resources"].toArray();
    if (held.contains(name))
        return 1;
    if (held.size() >= 32 || (!held.isEmpty() && name <= held.last().toString()))
    {
        if (error)
            *error = "Acquire multiple resources in alphabetical order to avoid deadlocks";
        return -1;
    }
    for (auto it = m_live.begin(); it != m_live.end(); ++it)
    {
        if (it.key() != run && it.value()["resources"].toArray().contains(name))
            return 0;
    }
    held.append(name);
    record["resources"] = held;
    record["updatedAt"] = now();
    auto next = m_data;
    auto runs = next["runs"].toObject();
    runs[run] = record;
    next["runs"] = runs;
    if (!save(next, error))
        return -1;
    m_live[run] = record;
    return 1;
}
bool CellRecovery::unlockResource(const QString& run, const QString& name, QString* error)
{
    QMutexLocker lock(&m_mutex);
    auto record = m_live.value(run);
    auto held = record["resources"].toArray();
    if (!m_live.contains(run) || !held.contains(name) || requiredLocked())
    {
        if (error)
            *error = "This run does not own that resource, or recovery is required";
        return false;
    }
    for (int i = held.size() - 1; i >= 0; --i)
        if (held[i].toString() == name)
            held.removeAt(i);
    record["resources"] = held;
    auto next = m_data;
    auto runs = next["runs"].toObject();
    runs[run] = record;
    next["runs"] = runs;
    if (!save(next, error))
        return false;
    m_live[run] = record;
    return true;
}
bool CellRecovery::exportReport(const QString& target, QString* error) const
{
    const auto data = snapshot();
    QByteArray bytes;
    if (target.endsWith(".json", Qt::CaseInsensitive))
    {
        auto report = data;
        report["format"] = "DeltaX.ProductionReport";
        report["exportedAt"] = now();
        bytes = QJsonDocument(report).toJson(QJsonDocument::Indented);
    }
    else if (target.endsWith(".csv", Qt::CaseInsensitive))
    {
        auto csv = [](QString value)
        {
            if (!value.isEmpty() && QString("=+-@\t\r").contains(value[0]))
                value.prepend('\'');
            value.replace('"', "\"\"");
            return '"' + value + '"';
        };
        bytes = "at,event,worker,robot,tool,cycle,uid,evidence,operator,note,sourceSha256,outcome,"
                "reason,durationMs\r\n";
        auto append =
            [&](const QJsonObject& event, const QJsonObject& record, const QString& outcome)
        {
            const QStringList row{
                event["at"].toString(),
                event["event"].toString(),
                record["worker"].toString(event["worker"].toString()),
                record["robot"].toString(),
                record["tool"].isDouble() ? QString::number(record["tool"].toInt()) : QString(),
                record["cycle"].isDouble() ? QString::number(record["cycle"].toDouble(), 'f', 0)
                                           : QString(),
                record["uid"].toString(),
                record["evidence"].toString(),
                event["operator"].toString(),
                event["note"].toString(),
                record["sourceSha256"].toString(event["sourceSha256"].toString()),
                outcome,
                event["reason"].toString(),
                event["durationMs"].isDouble()
                    ? QString::number(event["durationMs"].toDouble(), 'f', 0)
                    : QString()};
            QStringList fields;
            for (const auto& field : row)
                fields << csv(field);
            bytes += fields.join(',').toUtf8() + "\r\n";
        };
        for (const auto& value : data["history"].toArray())
        {
            const auto event = value.toObject();
            const auto resolved = event["resolved"].toArray();
            if (event["event"] == "reconciled" && !resolved.isEmpty())
            {
                for (const auto& item : resolved)
                {
                    const auto record = item.toObject();
                    append(event, record,
                           event["decisions"].toObject()[record["id"].toString()].toString());
                }
            }
            else
                append(event, event["record"].toObject(), {});
        }
    }
    else
    {
        if (error)
            *error = "Choose a CSV or JSON report";
        return false;
    }
    QSaveFile file(target);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    {
        if (error)
            *error = "Cannot save production report";
        return false;
    }
    return true;
}

bool CellRecovery::finish(const QString& run, bool success, const QString& reason, QString* error)
{
    QMutexLocker lock(&m_mutex);
    if (!m_live.contains(run))
        return true;
    const auto record = m_live.take(run);
    auto next = m_data;
    auto runs = next["runs"].toObject();
    if (!runs.contains(run))
        return true; // Pure logic/read-only runs have no physical checkpoint.
    bool settled = record["resources"].toArray().isEmpty();
    const auto tools = record["tools"].toObject();
    for (auto it = tools.begin(); it != tools.end(); ++it)
        settled &= terminal(it.value().toObject()["phase"].toString());
    if (success && settled)
        runs.remove(run);
    else
    {
        auto item = record;
        item["reason"] = reason.left(1000);
        item["status"] = "interrupted";
        runs[run] = item;
    }
    next["runs"] = runs;
    auto totals = next["totals"].toObject();
    const auto counter = success && settled ? "finishedRuns" : "interruptedRuns";
    totals[counter] = totals[counter].toDouble() + 1;
    next["totals"] = totals;
    const qint64 duration =
        qMax<qint64>(0, QDateTime::fromString(record["startedAt"].toString(), Qt::ISODateWithMs)
                            .msecsTo(QDateTime::currentDateTimeUtc()));
    history(next, {{"durationMs", double(duration)},
                   {"reason", reason.left(1000)},
                   {"event", success && settled ? "run.finished" : "run.interrupted"},
                   {"run", run},
                   {"worker", record["worker"]},
                   {"sourceSha256", record["sourceSha256"]}});
    return save(next, error);
}
bool CellRecovery::reconcile(qint64 revision, const QJsonObject& decisions,
                             const QString& operatorName, const QString& note, bool archiveDamaged,
                             QString* error)
{
    QMutexLocker lock(&m_mutex);
    auto fail = [&](const QString& msg)
    {
        if (error)
            *error = msg;
        return false;
    };
    if (!m_locked)
        return fail(m_error);
    if (!m_live.isEmpty() || !requiredLocked())
        return fail("Stop every worker before reconciliation");
    if (revision != qint64(m_data["revision"].toDouble()))
        return fail("Checkpoint changed; review the latest state");
    if (operatorName.trimmed().isEmpty() || operatorName.size() > 64 || note.trimmed().isEmpty() ||
        note.size() > 1000)
        return fail("Enter an operator name and reconciliation note");
    const auto rows = snapshotLocked()["pending"].toArray();
    if (decisions.size() != rows.size())
        return fail("Resolve every interrupted object/tool");
    for (const auto& value : rows)
    {
        const auto row = value.toObject();
        const auto outcome = decisions[row["id"].toString()].toString();
        if (outcome == "empty-tool-verified" && row["canVerifyEmptyTool"].toBool())
            continue;
        if (!QStringList{"removed", "placement-verified", "input-restored"}.contains(outcome))
            return fail("Choose a verified physical outcome for every row");
    }
    if (!m_error.isEmpty())
    {
        if (!m_damaged)
            return fail("Repair checkpoint storage and reopen this cell before reconciliation");
        if (!archiveDamaged)
            return fail("Archive the damaged checkpoint after inspecting the complete cell");
        const auto backup =
            m_path + ".damaged-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (QFileInfo::exists(m_path) && !QFile::copy(m_path, backup))
            return fail("Cannot archive damaged checkpoint; recovery remains blocked");
    }
    auto next = m_data;
    history(next, {{"event", "reconciled"},
                   {"operator", operatorName.trimmed()},
                   {"note", note.trimmed()},
                   {"decisions", decisions},
                   {"resolved", rows},
                   {"archivedDamaged", m_damaged}});
    next["runs"] = QJsonObject{};
    if (!save(next, error))
        return false;
    m_error.clear();
    m_damaged = false;
    return true;
}
