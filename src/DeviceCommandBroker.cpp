#include "DeviceCommandBroker.h"

#include <QRegularExpression>
#include <QJsonArray>
#include <cmath>

namespace {

bool isRobotHomeCommand(const QString& deviceId, const QString& command)
{
    if (!deviceId.startsWith(QStringLiteral("robot")))
        return false;

    static const QRegularExpression homePattern(
        QStringLiteral("(?:^|\\s)G28(?:\\s|$)"),
        QRegularExpression::CaseInsensitiveOption);
    return homePattern.match(command.simplified()).hasMatch();
}

bool isRobotPositionResponse(const QString& response)
{
    // Delta firmware reports Position as a comma-separated axis vector.
    // Requiring at least three values also matches the G-Script homing gate.
    return response.count(QLatin1Char(',')) >= 2;
}

bool isDeviceErrorResponse(const QString& response)
{
    const QString text = response.trimmed();
    return text.contains(QStringLiteral("error"), Qt::CaseInsensitive) ||
           text.startsWith(QStringLiteral("Unknown:"), Qt::CaseInsensitive) ||
           text.startsWith(QStringLiteral("Delta:EStop"), Qt::CaseInsensitive) ||
           text.compare(QStringLiteral("Delta:Stop"), Qt::CaseInsensitive) == 0 ||
           text.compare(QStringLiteral("Delta:Pause"), Qt::CaseInsensitive) == 0;
}

} // namespace

DeviceCommandBroker::DeviceCommandBroker(QObject* parent)
    : QObject(parent)
{
    qRegisterMetaType<DeviceCommandBroker::Origin>("DeviceCommandBroker::Origin");
    m_clock.start();
    m_timeoutTimer.setInterval(50);
    m_timeoutTimer.setTimerType(Qt::CoarseTimer);
    connect(&m_timeoutTimer, &QTimer::timeout,
            this, &DeviceCommandBroker::expireCommands);
    m_timeoutTimer.start();
}

void DeviceCommandBroker::setOperationGuard(std::function<QString(Origin)> guard)
{ m_operationGuard = std::move(guard); }

QString DeviceCommandBroker::cellState() const
{
    return m_cellState;
}

int DeviceCommandBroker::pendingCommandCount(const QString& deviceId) const
{
    if (!deviceId.trimmed().isEmpty()) {
        const QString device = normalizeDevice(deviceId);
        return m_queues.value(device).size() + m_motionCommands.value(device).size() +
               (m_activeCommands.contains(device) ? 1 : 0);
    }

    int count = m_activeCommands.size();
    for (auto it = m_queues.cbegin(); it != m_queues.cend(); ++it)
        count += it.value().size();
    for (auto it = m_motionCommands.cbegin(); it != m_motionCommands.cend(); ++it)
        count += it.value().size();
    return count;
}

bool DeviceCommandBroker::hasActiveCommand(const QString& deviceId) const
{
    const QString device = normalizeDevice(deviceId);
    return m_activeCommands.contains(device) || !m_motionCommands.value(device).isEmpty();
}

QString DeviceCommandBroker::normalizeDevice(const QString& deviceId) const
{
    const QString text = deviceId.trimmed().toLower();
    static const QRegularExpression native(QStringLiteral("^(robot|slider|device|conveyor|encoder)([0-9]+)$"));
    const auto match = native.match(text);
    bool ok = false; const int index = match.captured(2).toInt(&ok);
    if (match.hasMatch() && ok && index >= 0 && index < 32)
        return match.captured(1) + QString::number(index);
    return text;
}

bool DeviceCommandBroker::setRobotMotionLimits(const QString& deviceId, const QJsonObject& profile, QString* error)
{
    const QString device = normalizeDevice(deviceId);
    auto fail = [&](const QString& reason) { if (error) *error = reason; return false; };
    static const QRegularExpression robot(QStringLiteral("^robot(?:[0-9]|[12][0-9]|3[01])$"));
    if (!robot.match(device).hasMatch()) return fail(QStringLiteral("Select a robot from 0 to 31"));
    if (m_cellState != QStringLiteral("Ready") || pendingCommandCount(device) || m_manualControllers.contains(device))
        return fail(QStringLiteral("Stop work and close mouse control before changing limits"));
    if (!profile.isEmpty() && (!profile["enabled"].isBool() || !profile["axes"].isDouble()))
        return fail(QStringLiteral("Invalid motion limit profile"));
    const double count = profile.value("axes").toDouble(3);
    if (count < 3 || count > 6 || count != std::floor(count)) return fail(QStringLiteral("Robot must have 3 to 6 axes"));
    if (profile.value("enabled").toBool()) {
        const auto min = profile["min"].toArray(), max = profile["max"].toArray();
        if (min.size() != int(count) || max.size() != int(count)) return fail(QStringLiteral("Set bounds for every robot axis"));
        for (int i = 0; i < int(count); ++i)
            if (!min[i].isDouble() || !max[i].isDouble() || !std::isfinite(min[i].toDouble()) ||
                !std::isfinite(max[i].toDouble()) || min[i].toDouble() >= max[i].toDouble() ||
                std::abs(min[i].toDouble()) > 1000000 || std::abs(max[i].toDouble()) > 1000000)
                return fail(QStringLiteral("Each minimum must be smaller than its maximum, within +/-1000000"));
    }
    m_motionLimitErrors.remove(device);
    m_robotMotionLimits.insert(device, profile);
    invalidateCoordinateMode(device);
    return true;
}

void DeviceCommandBroker::blockRobotMotionLimits(const QString& deviceId, const QString& reason)
{
    m_motionLimitErrors.insert(normalizeDevice(deviceId), reason);
    invalidateCoordinateMode(deviceId);
}
QString DeviceCommandBroker::robotMotionLimitsError(const QString& deviceId) const
{ return m_motionLimitErrors.value(normalizeDevice(deviceId)); }

QJsonObject DeviceCommandBroker::robotMotionLimits(const QString& deviceId) const
{ return m_robotMotionLimits.value(normalizeDevice(deviceId)); }
void DeviceCommandBroker::invalidateCoordinateMode(const QString& deviceId)
{ m_absoluteMode.remove(normalizeDevice(deviceId)); }
bool DeviceCommandBroker::absoluteModeConfirmed(const QString& deviceId) const
{ return m_absoluteMode.contains(normalizeDevice(deviceId)); }

bool DeviceCommandBroker::checkMotionLimits(const QString& device, const QString& command, QString& reason) const
{
    if (m_motionLimitErrors.contains(device)) {
        if (isStopCommand(device, command) || (safeStopCommands(device).contains(command.trimmed()) || safeStopCommands(device).contains(command.simplified().toUpper()))) return true;
        reason = QStringLiteral("Invalid saved motion limits: %1; configure Robot > Limits before using this robot").arg(m_motionLimitErrors.value(device));
        return false;
    }
    const auto profile = m_robotMotionLimits.value(device);
    if (!profile.value("enabled").toBool()) return true;
    auto fail = [&](const QString& detail) { reason = QStringLiteral("Motion limits: ") + detail; return false; };
    if (command.contains('\n') || command.contains('\r')) return fail(QStringLiteral("send one command per request"));
    const auto text = command.simplified().toUpper();
    const auto words = text.split(' ');
    const auto opcode = words.first();
    if (text == "JOGGING (0, 0, 0)" || text == "JOGGING (0,0,0)") return true;
    if (opcode.startsWith("G") && opcode != "G0" && opcode != "G00" && opcode != "G1" &&
        opcode != "G01" && opcode != "G90" && opcode != "G28" && opcode != "G4" && opcode != "G04")
        return fail(QStringLiteral("relative, arc and coordinate-transform commands are unsupported; use absolute G01"));
    if (opcode == "G90" || opcode == "G28") {
        if (words.size() != 1) return fail(QStringLiteral("send G90 or G28 without extra words"));
        return true;
    }
    const bool move = opcode == "G0" || opcode == "G00" || opcode == "G1" || opcode == "G01";
    if (!move) {
        static const QRegularExpression mcode(QStringLiteral("^M[0-9]+$"));
        const QStringList queries{"POSITION", "POSITIONOFFSET", "ROBOTMODEL", "FIRMWAREVERSION", "ISDELTA"};
        if (!mcode.match(opcode).hasMatch() && !queries.contains(text))
            return fail(QStringLiteral("unsupported command while limits are enabled"));
        for (int i = 1; i < words.size(); ++i)
            if (words[i].startsWith("G")) return fail(QStringLiteral("send one opcode per request"));
        if (opcode.startsWith("JOGGING") || opcode == "SYNC")
            return fail(QStringLiteral("velocity jogging and driver SYNC are unsupported while endpoint limits are enabled"));
        // Prevent axis words in an unknown command from bypassing endpoint checks.
        static const QRegularExpression axis(QStringLiteral("(?:^|\\s)[XYZWUV]"));
        if (axis.match(text).hasMatch()) return fail(QStringLiteral("axis words require an absolute G01 command"));
        return true;
    }
    static const QRegularExpression numeric(QStringLiteral("^([XYZWUVFAJSE])([+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+))$"));
    const QString names = "XYZWUV";
    QSet<QChar> seen;
    bool hasAxis = false;
    for (int i = 1; i < words.size(); ++i) {
        const auto match = numeric.match(words[i]);
        if (!match.hasMatch()) return fail(QStringLiteral("invalid or transformed move word: ") + words[i]);
        const QChar axis = match.captured(1).at(0);
        if (seen.contains(axis)) return fail(QStringLiteral("duplicate move word: ") + axis);
        seen.insert(axis);
        bool ok = false; const double value = match.captured(2).toDouble(&ok);
        if (!ok || !std::isfinite(value)) return fail(QStringLiteral("non-finite move value"));
        const int index = names.indexOf(axis);
        if (index < 0) continue;
        hasAxis = true;
        if (index >= profile["axes"].toInt()) return fail(QStringLiteral("axis is not configured: ") + axis);
        const double min = profile["min"].toArray()[index].toDouble(), max = profile["max"].toArray()[index].toDouble();
        if (value < min || value > max)
            return fail(QStringLiteral("%1=%2 is outside [%3, %4]").arg(axis).arg(value).arg(min).arg(max));
    }
    if (words.size() == 1) return fail(QStringLiteral("empty move command"));
    if (hasAxis && !absoluteModeConfirmed(device))
        return fail(QStringLiteral("send G90 and wait for Ok before moving; reconnect or homing resets this confirmation"));
    return true;
}

void DeviceCommandBroker::noteDispatch(const QString& device, const QString& command)
{
    const auto opcode = command.simplified().section(' ', 0, 0).toUpper();
    if (opcode == "G90" || opcode == "G91" || opcode == "G92" || opcode == "G28" || opcode == "M85" || opcode == "M112" || opcode == "M999")
        invalidateCoordinateMode(device);
}

bool DeviceCommandBroker::isStopCommand(const QString& deviceId,
                                        const QString& command) const
{
    const QString device = normalizeDevice(deviceId);
    const QString text = command.simplified().toUpper();
    if (device.startsWith(QStringLiteral("robot")))
        return text == QStringLiteral("M84") || text == QStringLiteral("M112") ||
               text == QStringLiteral("M410");
    if (device.startsWith(QStringLiteral("slider")))
        return text == QStringLiteral("M323");
    if (device.startsWith(QStringLiteral("conveyor"))) {
        static const QRegularExpression stopPattern(
            QStringLiteral("^M(311|313)\\s+[-+]?0(?:\\.0+)?$|^M40[12]\\s+C\\d+:0(?:\\.0+)?$"),
            QRegularExpression::CaseInsensitiveOption);
        return stopPattern.match(text).hasMatch();
    }
    return false;
}

bool DeviceCommandBroker::canSubmit(const PendingCommand& command,
                                    QString& reason) const
{
    if (command.latestDispatchMs && m_clock.msecsSinceReference() + m_clock.elapsed() > command.latestDispatchMs) {
        reason = QStringLiteral("Moving target plan expired before dispatch");
        return false;
    }
    if (command.deviceId.isEmpty() || command.command.trimmed().isEmpty()) {
        reason = QStringLiteral("Device and command are required");
        return false;
    }

    if (!checkMotionLimits(command.deviceId, command.command, reason))
        return false;

    if (command.origin == Origin::Safety) {
        if (isStopCommand(command.deviceId, command.command) ||
            (safeStopCommands(command.deviceId).contains(command.command.trimmed()) || safeStopCommands(command.deviceId).contains(command.command.simplified().toUpper())))
            return true;
        reason = QStringLiteral("Safety origin accepts only recognized stop commands");
        return false;
    }

    if (m_operationGuard) { reason = m_operationGuard(command.origin); if (!reason.isEmpty()) return false; }

    if (command.owner.isEmpty() || command.command.size() > MaxCommandLength) {
        reason = QStringLiteral("Command owner is required and payload must be at most 64 KiB");
        return false;
    }
    if (pendingCommandCount(command.deviceId) >= MaxPendingPerDevice ||
        pendingCommandCount() >= MaxPendingTotal) {
        reason = QStringLiteral("Command queue is full; wait for completion before submitting more work");
        return false;
    }
    if (m_cellState.compare(QStringLiteral("Paused"), Qt::CaseInsensitive) == 0 ||
        (m_cellState.compare(QStringLiteral("Recovering"), Qt::CaseInsensitive) == 0 && command.origin != Origin::Manual) ||
        m_cellState.compare(QStringLiteral("Offline"), Qt::CaseInsensitive) == 0) {
        reason = QStringLiteral("Cell is stopped or recovering; only safety commands are accepted");
        return false;
    }

    if (m_motionFaults.contains(command.deviceId) || !m_motionCommands.value(command.deviceId).isEmpty()) {
        reason = QStringLiteral("Device has pending streamed motion or an unresolved stream fault");
        return false;
    }

    const QString controller = m_manualControllers.value(command.deviceId);
    if (!controller.isEmpty() && controller != command.owner) {
        reason = QStringLiteral("Device is reserved by mouse control");
        return false;
    }

    if (m_cellState.compare(QStringLiteral("Faulted"), Qt::CaseInsensitive) == 0) {
        reason = QStringLiteral("Cell is Faulted; only safety commands are accepted");
        return false;
    }

    const bool automationActive =
        m_cellState.compare(QStringLiteral("AutoRunning"), Qt::CaseInsensitive) == 0 ||
        m_cellState.compare(QStringLiteral("Paused"), Qt::CaseInsensitive) == 0;
    if (automationActive &&
        (command.origin == Origin::Manual || command.origin == Origin::Remote)) {
        reason = QStringLiteral("Manual/remote commands are blocked while the cell is in AUTO");
        return false;
    }

    if ((command.origin == Origin::Manual || command.origin == Origin::Remote) &&
        (m_activeCommands.contains(command.deviceId) ||
         !m_queues.value(command.deviceId).isEmpty())) {
        reason = QStringLiteral("Device is reserved by an automation command");
        return false;
    }

    return true;
}

bool DeviceCommandBroker::acquireManualControl(const QString& owner, const QString& deviceId)
{
    const QString device = normalizeDevice(deviceId);
    if (owner.isEmpty() || device.isEmpty() || m_cellState != QStringLiteral("Ready") ||
        pendingCommandCount(device) != 0 || m_manualControllers.contains(device) || m_motionFaults.contains(device))
        return false;
    m_manualControllers.insert(device, owner);
    return true;
}

void DeviceCommandBroker::releaseManualControl(const QString& owner, const QString& deviceId)
{
    const QString device = normalizeDevice(deviceId);
    if (m_manualControllers.value(device) == owner)
        m_manualControllers.remove(device);
}

quint64 DeviceCommandBroker::SubmitMotion(const QString& owner, const QString& deviceId,
                                          const QString& command, int timeoutMs)
{
    const QString device = normalizeDevice(deviceId);
    PendingCommand pending;
    pending.requestId = m_nextRequestId++;
    pending.owner = owner;
    pending.deviceId = device;
    pending.command = command;
    pending.deadlineMs = m_clock.elapsed() + qBound(10, timeoutMs, 120000);
    static const QRegularExpression move(QStringLiteral("^G01(?: [XYZFAJSE]-?[0-9]+(?:\\.[0-9]+)?)+$"));
    if (m_operationGuard) {
        const auto issue = m_operationGuard(Origin::Manual);
        if (!issue.isEmpty()) { rejectCommand(pending, issue); return 0; }
    }
    const bool resetProfile = command == QStringLiteral("M205 S0") && m_motionCommands.value(device).isEmpty();
    if (!device.startsWith(QStringLiteral("robot")) || owner.isEmpty() ||
        m_manualControllers.value(device) != owner || m_cellState != QStringLiteral("Ready") ||
        m_motionFaults.contains(device) || m_activeCommands.contains(device) || !m_queues.value(device).isEmpty() ||
        m_motionCommands.value(device).size() >= 2 || command.size() > 79 ||
        (!move.match(command).hasMatch() && !resetProfile)) {
        rejectCommand(pending, QStringLiteral("Motion stream is unavailable, full, or the G01 command is invalid"));
        return 0;
    }
    QString reason;
    if (!checkMotionLimits(device, command, reason)) {
        rejectCommand(pending, reason);
        return 0;
    }
    m_knownDevices.insert(device);
    m_motionCommands[device].enqueue(pending);
    emit DispatchCommand(device, command);
    emit CommandDispatched(pending.requestId, owner, device, command, Origin::Manual);
    emit QueueDepthChanged(device, pendingCommandCount(device));
    return pending.requestId;
}

void DeviceCommandBroker::faultMotion(const QString& device, const QString& reason)
{
    if (m_motionCommands.value(device).isEmpty()) return;
    // Sent commands cannot be retracted. Do not let late Ok replies acknowledge
    // new work after a timeout, preemption, disconnect, or protocol error.
    m_motionFaults.insert(device);
    const auto commands = m_motionCommands.take(device);
    for (const auto& command : commands)
        emit ResponseForOwner(command.owner, device, QStringLiteral("error: %1; motion stream locked. "
            "Stop/reset the controller and restart the software before resuming.").arg(reason), command.requestId);
    emit QueueDepthChanged(device, pendingCommandCount(device));
}

quint64 DeviceCommandBroker::Submit(const QString& owner, const QString& deviceId,
                                    const QString& command, Origin origin,
                                    bool waitForResponse, int timeoutMs, qint64 latestDispatchMs)
{
    PendingCommand pending;
    pending.requestId = m_nextRequestId++;
    pending.owner = owner.trimmed();
    pending.deviceId = normalizeDevice(deviceId);
    pending.command = command.trimmed();
    pending.origin = origin;
    pending.waitForResponse = waitForResponse;
    pending.latestDispatchMs = latestDispatchMs;
    pending.deadlineMs = m_clock.elapsed() + qBound(10, timeoutMs, 86400000);

    // A stop emitted by the current automation owner is a preemptive safety
    // operation, not another command to place behind the motion being stopped.
    if (isStopCommand(pending.deviceId, pending.command)) {
        const auto active = m_activeCommands.constFind(pending.deviceId);
        if (origin == Origin::Safety || origin == Origin::Manual ||
            (active != m_activeCommands.cend() && active->owner == pending.owner)) {
            pending.origin = Origin::Safety;
            pending.waitForResponse = false;
        }
    }

    QString rejectionReason;
    if (!canSubmit(pending, rejectionReason)) {
        rejectCommand(pending, rejectionReason);
        return 0;
    }

    m_knownDevices.insert(pending.deviceId);
    if (pending.origin == Origin::Safety) {
        submitSafetyCommand(pending);
        return pending.requestId;
    }

    m_queues[pending.deviceId].enqueue(pending);
    emit QueueDepthChanged(pending.deviceId, pendingCommandCount(pending.deviceId));
    dispatchNext(pending.deviceId);
    return pending.requestId;
}

void DeviceCommandBroker::submitSafetyCommand(PendingCommand command)
{
    const QString device = command.deviceId;
    invalidateCoordinateMode(device);
    faultMotion(device, QStringLiteral("preempted by safety stop"));
    if (m_activeCommands.contains(device)) {
        const PendingCommand interrupted = m_activeCommands.take(device);
        emit ResponseForOwner(interrupted.owner, interrupted.deviceId,
                              QStringLiteral("error: command preempted by safety stop"),
                              interrupted.requestId);
    }

    QQueue<PendingCommand>& queue = m_queues[device];
    while (!queue.isEmpty())
        rejectCommand(queue.dequeue(), QStringLiteral("Cancelled by safety stop"));

    noteDispatch(device, command.command);
    emit DispatchCommand(device, command.command);
    emit CommandDispatched(command.requestId, command.owner, device,
                           command.command, command.origin);
    emit QueueDepthChanged(device, 0);
}

void DeviceCommandBroker::dispatchNext(const QString& deviceId)
{
    const QString device = normalizeDevice(deviceId);
    if (m_activeCommands.contains(device))
        return;

    QQueue<PendingCommand>& queue = m_queues[device];
    while (!queue.isEmpty()) {
        PendingCommand command = queue.dequeue();
        QString reason;
        if (!canSubmit(command, reason)) {
            rejectCommand(command, reason);
            continue;
        }

        // Mark the request active before notifying a provider. Native plugin
        // devices may complete synchronously from CommandDispatched; inserting
        // afterwards would misclassify that valid response as unsolicited.
        if (command.waitForResponse)
            m_activeCommands.insert(device, command);
        noteDispatch(device, command.command);
        emit DispatchCommand(device, command.command);
        emit CommandDispatched(command.requestId, command.owner, device,
                               command.command, command.origin);
        if (command.waitForResponse) {
            emit QueueDepthChanged(device, pendingCommandCount(device));
            return;
        }
    }
    emit QueueDepthChanged(device, 0);
}

void DeviceCommandBroker::HandleDeviceResponse(const QString& deviceId,
                                               const QString& response)
{
    const QString device = normalizeDevice(deviceId);
    if (!m_motionCommands.value(device).isEmpty()) {
        if (isDeviceErrorResponse(response)) {
            faultMotion(device, response);
        } else if (response.trimmed().compare(QStringLiteral("Ok"), Qt::CaseInsensitive) == 0) {
            const auto completed = m_motionCommands[device].dequeue();
            if (m_motionCommands[device].isEmpty()) m_motionCommands.remove(device);
            emit ResponseForOwner(completed.owner, device, response, completed.requestId);
            emit QueueDepthChanged(device, pendingCommandCount(device));
        } else {
            emit UnsolicitedResponse(device, response);
        }
        return;
    }
    const auto active = m_activeCommands.find(device);
    if (active == m_activeCommands.end()) {
        emit UnsolicitedResponse(device, response);
        return;
    }

    // G28 is a two-stage transaction in Delta firmware. The robot first
    // acknowledges homing with "Ok", then Robot::ProcessResponse requests
    // Position and publishes the resulting axis vector. Keep the request and
    // device lease active across the acknowledgement so the position cannot
    // become an unsolicited response or race with the next queued command.
    if (isRobotHomeCommand(device, active->command) &&
        !isRobotPositionResponse(response) &&
        !isDeviceErrorResponse(response)) {
        return;
    }

    const PendingCommand completed = active.value();
    m_activeCommands.erase(active);
    if (completed.command.simplified().toUpper() == QStringLiteral("G90") &&
        response.trimmed().compare(QStringLiteral("Ok"), Qt::CaseInsensitive) == 0)
        m_absoluteMode.insert(device);
    emit ResponseForOwner(completed.owner, device, response, completed.requestId);
    dispatchNext(device);
}

void DeviceCommandBroker::HandleDeviceUnavailable(const QString& deviceId,
                                                   const QString& reason)
{
    const QString device = normalizeDevice(deviceId);
    invalidateCoordinateMode(device);
    const QString rejection = reason.trimmed().isEmpty()
        ? QStringLiteral("Device is not connected") : reason.trimmed();
    faultMotion(device, rejection);
    const auto active = m_activeCommands.find(device);
    if (active == m_activeCommands.end())
        return;

    const PendingCommand failed = active.value();
    m_activeCommands.erase(active);
    rejectCommand(failed, rejection);
    emit ResponseForOwner(failed.owner, device,
                          QStringLiteral("error: %1").arg(rejection),
                          failed.requestId);

    QQueue<PendingCommand>& queue = m_queues[device];
    while (!queue.isEmpty())
        rejectCommand(queue.dequeue(), rejection);
    emit QueueDepthChanged(device, 0);
}

void DeviceCommandBroker::CancelOwner(const QString& owner, const QString& reason)
{
    const QString normalizedOwner = owner.trimmed();
    if (normalizedOwner.isEmpty())
        return;

    const QString rejection = reason.trimmed().isEmpty()
        ? QStringLiteral("Command owner stopped") : reason.trimmed();
    const auto motionDevices = m_motionCommands.keys();
    for (const auto& device : motionDevices) {
        const auto pending = m_motionCommands.value(device);
        if (!pending.isEmpty() && pending.head().owner == normalizedOwner) faultMotion(device, rejection);
    }
    QStringList affectedDevices;

    for (auto it = m_activeCommands.begin(); it != m_activeCommands.end();) {
        if (it->owner == normalizedOwner) {
            affectedDevices.append(it.key());
            invalidateCoordinateMode(it.key());
            it = m_activeCommands.erase(it);
        } else {
            ++it;
        }
    }

    for (auto it = m_queues.begin(); it != m_queues.end(); ++it) {
        QQueue<PendingCommand> retained;
        while (!it.value().isEmpty()) {
            const PendingCommand command = it.value().dequeue();
            if (command.owner == normalizedOwner)
                rejectCommand(command, rejection);
            else
                retained.enqueue(command);
        }
        it.value() = retained;
        affectedDevices.append(it.key());
    }

    affectedDevices.removeDuplicates();
    for (const QString& device : affectedDevices)
        dispatchNext(device);
}

void DeviceCommandBroker::SetCellState(const QString& state)
{
    m_cellState = state.trimmed().isEmpty() ? QStringLiteral("Ready") : state.trimmed();
    if (m_cellState != QStringLiteral("Ready")) {
        const auto devices = m_motionCommands.keys();
        for (const auto& device : devices) faultMotion(device, QStringLiteral("Cell left Ready state"));
    }
}

void DeviceCommandBroker::RegisterDevice(const QString& deviceId)
{
    const QString device = normalizeDevice(deviceId);
    if (!device.isEmpty())
        m_knownDevices.insert(device);
}

QStringList DeviceCommandBroker::safeStopCommands(const QString& deviceId) const
{
    if (deviceId.startsWith(QStringLiteral("robot")))
        return QStringList{QStringLiteral("M205 S0")}+m_auxiliaryStops.value(deviceId);
    if (deviceId.startsWith(QStringLiteral("conveyor")))
        return {QStringLiteral("M311 0"), QStringLiteral("M313 0"),
                QStringLiteral("M401 C1:0"), QStringLiteral("M401 C2:0"),
                QStringLiteral("M401 C3:0")};
    if (deviceId.startsWith(QStringLiteral("slider")))
        return {QStringLiteral("M323")};
    return m_auxiliaryStops.value(deviceId);
}
void DeviceCommandBroker::setAuxiliaryStopCommands(const QString& deviceId,const QStringList& commands)
{
    const auto device=normalizeDevice(deviceId);
    QStringList validated;
    for(const auto& command:commands) {
        if(device.startsWith("robot")) {
            if(!QRegularExpression("^M0?(?:5|6)(?:\\s+D[0-9]+)?$").match(command.trimmed().toUpper()).hasMatch())return;
        } else if(device.startsWith("device")) {
            if(command.trimmed().isEmpty()||command.size()>4096||command.contains('\n')||command.contains('\r')||command.contains(QChar(0)))return;
        } else return;
        validated.append(command.trimmed());
    }
    validated.removeDuplicates();
    m_auxiliaryStops[device]=validated;
}

void DeviceCommandBroker::RequestControlledStop(const QString& reason)
{
    m_absoluteMode.clear();
    const QString stopReason = reason.trimmed().isEmpty()
        ? QStringLiteral("Controlled cell stop") : reason.trimmed();

    const auto motionDevices = m_motionCommands.keys();
    for (const auto& device : motionDevices) faultMotion(device, stopReason);

    for (auto it = m_activeCommands.cbegin(); it != m_activeCommands.cend(); ++it) {
        emit ResponseForOwner(it->owner, it->deviceId,
                              QStringLiteral("error: %1").arg(stopReason),
                              it->requestId);
    }
    m_activeCommands.clear();

    for (auto it = m_queues.begin(); it != m_queues.end(); ++it) {
        while (!it.value().isEmpty())
            rejectCommand(it.value().dequeue(), stopReason);
        emit QueueDepthChanged(it.key(), 0);
    }

    QStringList devices = m_knownDevices.values();
    devices.sort();
    for (const QString& device : devices) {
        for (const QString& stopCommand : safeStopCommands(device)) {
            emit DispatchCommand(device, stopCommand);
            emit CommandDispatched(m_nextRequestId++, QStringLiteral("safety/cell"),
                                   device, stopCommand, Origin::Safety);
        }
    }
}

void DeviceCommandBroker::rejectCommand(const PendingCommand& command,
                                        const QString& reason)
{
    emit CommandRejected(command.owner, command.deviceId, command.command, reason);
}

void DeviceCommandBroker::expireCommands()
{
    const qint64 now = m_clock.elapsed();
    const auto motionDevices = m_motionCommands.keys();
    for (const auto& device : motionDevices) {
        const auto pending = m_motionCommands.value(device);
        if (pending.isEmpty()) continue;
        const auto command = pending.head();
        if (command.deadlineMs <= now) {
            // Fault before notifying clients so timeout handlers cannot enqueue.
            faultMotion(device, QStringLiteral("command broker timeout"));
            emit CommandTimedOut(command.requestId, command.owner, device, command.command);
        }
    }
    QStringList expiredDevices;
    for (auto it = m_activeCommands.begin(); it != m_activeCommands.end();) {
        if (it->deadlineMs <= now) {
            const PendingCommand command = it.value();
            expiredDevices.append(it.key());
            invalidateCoordinateMode(it.key());
            it = m_activeCommands.erase(it);
            emit CommandTimedOut(command.requestId, command.owner, command.deviceId,
                                 command.command);
            emit ResponseForOwner(command.owner, command.deviceId,
                                  QStringLiteral("error: command broker timeout"),
                                  command.requestId);
        } else {
            ++it;
        }
    }
    for (const QString& device : expiredDevices) {
        QQueue<PendingCommand>& queue = m_queues[device];
        while (!queue.isEmpty())
            rejectCommand(queue.dequeue(), QStringLiteral("Cancelled after device timeout"));
        emit QueueDepthChanged(device, 0);
    }
}
