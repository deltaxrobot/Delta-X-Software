#include "RemoteControlApi.h"

#include "DeviceCommandBroker.h"
#include "DeviceReplies.h"
#include <QDeadlineTimer>
#include <QRegularExpression>
#include <QUuid>
#include <cmath>
#include <utility>

namespace {
constexpr int holdTimeout = 450;
constexpr int maximumHold = 30000;
constexpr int maxJobs = 128;
constexpr float holdStepMm = 1.0f;

QJsonObject fail(const QString& code, const QString& message)
{
    return {{"ok", false}, {"error", QJsonObject{{"code", code}, {"message", message}}}};
}

QJsonObject ok(const QJsonObject& result = {})
{
    return {{"ok", true}, {"result", result}};
}

bool commandError(const QString& reply)
{
    const auto value = reply.trimmed().toLower();
    return value.contains("error") || value.startsWith("unknown") ||
           value.startsWith("delta:stop") || value.startsWith("delta:estop") ||
           value.startsWith("delta:pause");
}
}

RemoteControlApi::RemoteControlApi(DeviceCommandBroker* broker, Ports ports, QObject* parent)
    : QObject(parent), m_broker(broker), m_ports(std::move(ports)),
      m_owner(QStringLiteral("remote/jog/") + QUuid::createUuid().toString(QUuid::WithoutBraces))
{
    m_clock.start();
    m_timer.setInterval(20);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &RemoteControlApi::tick);
    m_stepReplyTimer.setSingleShot(true);
    m_stepReplyTimer.setInterval(600);
    connect(&m_stepReplyTimer, &QTimer::timeout, this, &RemoteControlApi::sendStepReply);
    connect(broker, &DeviceCommandBroker::ResponseForOwner, this,
            [this](const QString& owner, const QString& device, const QString& response, quint64) {
        if (owner == m_owner && device == m_device && !m_device.isEmpty()) reply(response);
        else if (owner.startsWith("remote/api/") && m_jobs.contains(owner.mid(11)))
            setJob(owner.mid(11), commandError(response) ? "failed" : "completed", response);
    });
    connect(broker, &DeviceCommandBroker::CommandRejected, this,
            [this](const QString& owner, const QString& device, const QString&, const QString& reason) {
        if (owner == m_owner && device == m_device && !m_device.isEmpty()) finishJog(reason);
        else if (owner.startsWith("remote/api/") && m_jobs.contains(owner.mid(11)))
            setJob(owner.mid(11), "failed", reason);
    });
}

bool RemoteControlApi::ownsJog(const QString& device) const
{
    return !m_device.isEmpty() && device == m_device;
}

bool RemoteControlApi::isOnline(const QString& id) const
{
    for (const auto& device : m_ports.devices()) {
        const auto data = device.toObject();
        if (data.value("id").toString() == id) return data.value("connected").toBool();
    }
    return false;
}

QJsonObject RemoteControlApi::handle(const QJsonObject& request, const QString& session)
{
    auto result = process(request, session);
    result.insert("version", 1);
    if (request.value("id").isString() && request.value("id").toString().size() <= 80)
        result.insert("id", request.value("id"));
    return result;
}

void RemoteControlApi::handleWebRequest(quint64 ticket, const QJsonObject& request,
                                        qint64 deadlineNs, const QString& session)
{
    const QString op = request.value("op").toString();
    if (op != "jog.stop" && QDeadlineTimer::current(Qt::PreciseTimer).deadlineNSecs() >= deadlineNs) {
        auto response = fail("request_expired", "The control request arrived too late.");
        response.insert("version", 1);
        emit webReply(ticket, response);
        return;
    }
    auto response = handle(request, session);
    auto result = response.value("result").toObject();
    if (op == "jog.step" && request.value("waitForCompletion").toBool() && result.contains("commandId")) {
        const auto job = m_jobs.value(result.value("commandId").toString());
        if (job.value("state") == "pending" && !result.value("duplicate").toBool()) {
            // Only one jog can own the robot. Return early for long moves so HTTP
            // stays bounded and the phone can follow the same job by ID.
            m_stepTicket = ticket;
            m_stepReply = response;
            m_stepReplyTimer.start();
            return;
        }
        for (auto it = job.begin(); it != job.end(); ++it) result.insert(it.key(), it.value());
        response.insert("result", result);
    }
    emit webReply(ticket, response);
}

void RemoteControlApi::sendStepReply()
{
    if (m_stepReply.isEmpty()) return;
    m_stepReplyTimer.stop();
    auto response = std::exchange(m_stepReply, QJsonObject{});
    auto result = response.value("result").toObject();
    const auto job = m_jobs.value(result.value("commandId").toString());
    for (auto it = job.begin(); it != job.end(); ++it) result.insert(it.key(), it.value());
    response.insert("result", result);
    emit webReply(m_stepTicket, response);
}

void RemoteControlApi::setJob(const QString& id, const QString& state, const QString& detail)
{
    if (!m_jobs.contains(id)) {
        // Never evict an in-flight command. The caller bounds admission.
        for (auto it = m_jobOrder.begin(); m_jobOrder.size() >= maxJobs && it != m_jobOrder.end(); ++it) {
            if (m_jobs.value(*it).value("state").toString() == "pending") continue;
            m_jobs.remove(*it);
            m_jobRequests.remove(*it);
            m_jobOrder.erase(it);
            break;
        }
        m_jobOrder.append(id);
    }
    m_jobs.insert(id, {{"state", state}, {"detail", detail}});
}

QJsonObject RemoteControlApi::process(const QJsonObject& request, const QString& session)
{
    const QString op = request.value("op").toString();
    const QString device = request.value("device").toString();
    const QString id = request.value("id").toString();
    if (op == "status") {
        return ok({{"cell", m_broker->cellState()}, {"devices", m_ports.devices()}, {"holdStepMm", holdStepMm},
                   {"holdTimeoutMs", holdTimeout}, {"maximumHoldMs", maximumHold},
                   {"jogBusy", !m_device.isEmpty()}});
    }
    if (op == "command.status") {
        const QString commandId = request.value("commandId").toString();
        if (!m_jobs.contains(commandId)) return fail("not_found", "Command ID is unknown or expired.");
        return ok(m_jobs.value(commandId));
    }
    if (op == "jog.pulse" || op == "jog.stop") {
        const bool ownsLease = !m_lease.isEmpty() && m_jogSession == session &&
                               m_lease == request.value("lease").toString();
        if (op == "jog.stop" && !ownsLease)
            return ok({{"state", "stopped"}}); // Idempotent, does not stop another lease.
        if (!m_hold || !ownsLease)
            return fail("lease_expired", "Start a new hold.");
        if (op == "jog.stop") {
            cancelJog();
            return ok({{"state", m_device.isEmpty() ? "stopped" : "draining"}});
        }
        if (m_stopping || m_clock.elapsed() >= m_deadline || m_clock.elapsed() >= m_maxDeadline ||
            m_broker->cellState() != "Ready" || !isOnline(m_device)) {
            cancelJog();
            return fail("lease_expired", "Start a new hold.");
        }
        m_deadline = qMin(m_clock.elapsed() + holdTimeout, m_maxDeadline);
        m_started = true;
        tick();
        return ok({{"state", "held"}});
    }
    if (op != "step.set" && op != "jog.prepare" && op != "jog.step" && op != "device.command")
        return fail("unknown_operation", "Operation is not supported by Control API v1.");
    QJsonArray fingerprint{op, device, request.value(op == "device.command" ? "command" : "direction")};
    if (op == "jog.step" && request.contains("expectedStep"))
        fingerprint.append(request.value("expectedStep"));
    if ((op == "jog.step" || op == "device.command") && m_jobs.contains(id)) {
        if (m_jobRequests.value(id) != fingerprint)
            return fail("id_conflict", "Command ID already belongs to a different operation.");
        return ok({{"commandId", id}, {"duplicate", true}});
    }
    if (!isOnline(device)) return fail("offline", "Select a connected device from status.");
    if (m_broker->cellState() != "Ready") return fail("not_ready", "The cell is not Ready.");
    const bool isRobot = device.startsWith("robot");
    if (isRobot && !m_ports.canJog(device))
        return fail("busy", "Release local jogging before using Web Control.");

    if (op == "step.set") {
        const double value = request.value("mm").toDouble(-1);
        if (!isRobot || (value != 0.1 && value != 0.5 && value != 1 && value != 5 &&
                        value != 10 && value != 50 && value != 100))
            return fail("invalid_argument", "Choose a supported robot step preset.");
        if (ownsJog(device)) return fail("busy", "Release Hold before changing the step.");
        m_ports.setStep(device, float(value));
        return ok({{"step", value}});
    }

    const bool tracked = op != "jog.prepare";
    static const QRegularExpression requestId(QStringLiteral("^[A-Za-z0-9_-]{12,80}$"));
    if (tracked && !requestId.match(id).hasMatch())
        return fail("invalid_argument", "A unique request ID (12–80 ASCII letters, digits, _ or -) is required.");
    if (tracked && m_jobs.size() >= maxJobs) {
        bool hasSpace = false;
        for (const auto& job : std::as_const(m_jobs))
            if (job.value("state").toString() != "pending") { hasSpace = true; break; }
        if (!hasSpace) return fail("busy", "Too many pending commands.");
    }
    if (op == "device.command") {
        const QString command = request.value("command").toString();
        // Only a single explicit G/M command; never widget events, host macros or scripts.
        static const QRegularExpression line(QStringLiteral(R"(\A[GM][0-9]{1,4}(?: [A-Z]?[+-]?[0-9]+(?:\.[0-9]+)?(?::[+-]?[0-9]+(?:\.[0-9]+)?)?)*\z)"));
        if (command.size() > 79 || !line.match(command).hasMatch())
            return fail("invalid_argument", "Supply one uppercase G/M command with space-separated arguments.");
        m_jobRequests.insert(id, fingerprint);
        setJob(id, "pending");
        if (!m_broker->Submit("remote/api/" + id, device, command,
                              DeviceCommandBroker::Origin::Remote, true, 120000)) {
            return fail("rejected", m_jobs.value(id).value("detail").toString());
        }
        return ok({{"commandId", id}});
    }
    const bool hold = op == "jog.prepare";
    const QString direction = request.value("direction").toString();
    const int axis = direction.size() == 2 ? QStringLiteral("XYZWUV").indexOf(direction.at(0)) : -1;
    QString rotaryAxes;
    if (!hold && axis >= 3) {
        for (const auto& value : m_ports.devices()) {
            const auto item = value.toObject();
            if (item.value("id").toString() == device) rotaryAxes = item.value("rotaryAxes").toString();
        }
    }
    if (!isRobot || axis < 0 || (direction.at(1) != '+' && direction.at(1) != '-') ||
        (axis >= 3 && !rotaryAxes.contains(direction.at(0))))
        return fail("invalid_argument", "Choose a supported axis and direction; Hold is XYZ only.");
    const float step = hold ? holdStepMm : m_ports.step(device);
    if (!std::isfinite(step) || step <= 0 || step > 100)
        return fail("invalid_argument", "Configured step is outside the supported range.");
    if (!hold && request.contains("expectedStep") && float(request.value("expectedStep").toDouble(-1)) != step)
        return fail("step_changed", "The step size changed. Check the new value and tap again.");
    if (!m_device.isEmpty() || !m_broker->acquireManualControl(m_owner, device))
        return fail("busy", "Robot is reserved, busy, or requires recovery.");

    m_device = device;
    m_jogSession = session;
    m_axis = axis;
    m_delta = direction.at(1) == '+' ? step : -step;
    m_hold = hold;
    m_started = !hold;
    m_positionKnown = m_stopping = false;
    m_lease = hold ? QUuid::createUuid().toString(QUuid::WithoutBraces) : QString();
    m_job = hold ? QString() : id;
    m_deadline = m_clock.elapsed() + holdTimeout;
    m_maxDeadline = m_clock.elapsed() + maximumHold;
    m_ports.showStep(device, step);
    m_timer.start();
    if (hold) return ok({{"lease", m_lease}, {"step", step}, {"expiresInMs", holdTimeout}});
    m_jobRequests.insert(id, fingerprint);
    setJob(id, "pending");
    tick();
    return ok({{"commandId", id}, {"step", step}});
}

void RemoteControlApi::submit(Stage stage, const QString& command)
{
    m_stage = stage;
    m_broker->Submit(m_owner, m_device, command, DeviceCommandBroker::Origin::Remote, true, 5000);
}

void RemoteControlApi::tick()
{
    if (m_device.isEmpty()) return;
    if (m_stopping || m_broker->cellState() != "Ready" || !isOnline(m_device) ||
        (m_hold && m_clock.elapsed() >= m_deadline)) {
        cancelJog();
        return;
    }
    if (!m_started || m_stage != Stage::None) return;
    if (!m_positionKnown) {
        submit(Stage::Absolute, "G90");
        return;
    }
    m_position += m_delta;
    if (!std::isfinite(m_position) || std::abs(m_position) > 10000) {
        finishJog("Position is outside the supported range.");
        return;
    }
    submit(Stage::Move, QStringLiteral("G01 %1%2").arg(QStringLiteral("XYZWUV").at(m_axis))
            .arg(m_position, 0, 'f', 4));
}

void RemoteControlApi::reply(const QString& response)
{
    const Stage completed = m_stage;
    m_stage = Stage::None;
    if (commandError(response)) { finishJog(response); return; }
    if (m_stopping || m_broker->cellState() != "Ready" ||
        (m_hold && m_clock.elapsed() >= m_deadline)) {
        finishJog(m_hold ? QString() : QStringLiteral("Step cancelled."));
        return;
    }
    if (completed == Stage::Absolute && response.trimmed().compare("Ok", Qt::CaseInsensitive) == 0) {
        submit(Stage::Position, "PositionOffset");
        return;
    }
    if (completed == Stage::Position && DeviceReplies::position(response)) {
        bool valid = false;
        m_position = response.split(',').value(m_axis).trimmed().toFloat(&valid);
        if (valid && std::isfinite(m_position)) {
            m_positionKnown = true;
            if (!m_hold) tick();
            return;
        }
    }
    if (completed == Stage::Move && response.trimmed().compare("Ok", Qt::CaseInsensitive) == 0) {
        if (!m_hold) finishJog();
        return;
    }
    finishJog("Unexpected controller response.");
}

void RemoteControlApi::cancelJog()
{
    if (m_device.isEmpty()) return;
    m_stopping = true;
    if (m_stage == Stage::None) finishJog(m_hold ? QString() : QStringLiteral("Step cancelled."));
}

void RemoteControlApi::endSession(const QString& session)
{
    if (!session.isEmpty() && m_jogSession == session) cancelJog();
}

void RemoteControlApi::finishJog(const QString& error)
{
    if (!m_job.isEmpty()) setJob(m_job, error.isEmpty() ? "completed" : "failed", error);
    m_timer.stop();
    m_broker->releaseManualControl(m_owner, m_device);
    m_device.clear();
    m_jogSession.clear();
    m_job.clear();
    m_lease.clear();
    m_stage = Stage::None;
    sendStepReply();
}
