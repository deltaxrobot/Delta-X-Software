#include "DeviceCommandBroker.h"
#include "DeviceReplies.h"
#include "ConveyorProtocol.h"

#include <QDateTime>
#include <QRegularExpression>

namespace {

int conveyorModeReply(const QString& response)
{
    static const QRegularExpression pattern(
        QStringLiteral("^M:\\s*([0-3])\\s+S:\\s*[-+]?\\d+(?:\\.\\d+)?\\s+R:\\s*[01]$"));
    const auto match = pattern.match(response.trimmed().toUpper());
    return match.hasMatch() ? match.captured(1).toInt() : -1;
}

bool isRobotHomeCommand(const QString& deviceId, const QString& command)
{
    if (!deviceId.startsWith(QStringLiteral("robot")))
        return false;

    static const QRegularExpression homePattern(
        QStringLiteral("(?:^|\\s)G28(?:\\s|$)"),
        QRegularExpression::CaseInsensitiveOption);
    return homePattern.match(command.simplified()).hasMatch();
}

bool matchesResponse(const QString& device, const QString& command, const QString& response)
{
    const auto words = command.simplified().toUpper().split(' ');
    const QString code = words.value(0);
    const QString reply = response.trimmed().toUpper();
    const bool ack = reply == QStringLiteral("OK");
    if (device.startsWith(QStringLiteral("robot"))) {
        if (code == "POSITION" || code == "POSITIONOFFSET" || code == "ANGLE" ||
            code == "G93" || code == "M114" || code == "M85")
            return DeviceReplies::position(reply);
        static const QRegularExpression io(QStringLiteral("^([IA]\\d+)\\s+V[-+]?[0-9]+(?:\\.[0-9]+)?$"));
        const auto ioMatch = io.match(reply);
        if (code == "M07" || code == "M7")
            return ioMatch.hasMatch() && words.mid(1).contains(ioMatch.captured(1));
        static const QRegularExpression gcode(QStringLiteral("^G\\d+$"));
        if (gcode.match(code).hasMatch())
            return ack;
        if (code == "ISDELTA")
            return reply == "YESDELTA";
        if (code == "ROBOTMODEL")
            return reply.startsWith("MODEL:");
        if (code == "FIRMWAREVERSION")
            return reply.startsWith("FIRMWAREVERSION:");
        static const QRegularExpression ackCommand(
            QStringLiteral("^M0*(?:3|4|5|6|8|9|84|203|204|205|206|207|210|360|361|500|501|502)$"));
        if (ackCommand.match(code).hasMatch())
            return ack;
        // Keep legacy queries and custom replies, but never retire them on
        // unsolicited I/O or a position from another operation.
        return !ioMatch.hasMatch() && !DeviceReplies::position(reply);
    }
    if (device.startsWith(QStringLiteral("conveyor"))) {
        int channel = -1;
        if (code == "M422")
            return DeviceReplies::encoder(reply, nullptr, &channel) &&
                   channel >= 0 &&
                   words.contains(QStringLiteral("C%1").arg(channel + 1));
        if (code == "M317")
            return words.size() == 1
                ? DeviceReplies::encoder(reply, nullptr, &channel) && channel == -1
                : ack;
        if (code == "M315" && words.size() == 1)
            return conveyorModeReply(reply) >= 0;
        if (code == "ISXCONVEYOR")
            return reply == "YESXCONVEYOR";
        if (code == "FIRMWAREVERSION")
            return reply.startsWith("FIRMWAREVERSION:");
        if (code == "M318") {
            if (words.size() > 1)
                return ack;
            static const QRegularExpression config(
                QStringLiteral("^M:[0-2]\\s+C:[124]\\s+S:[0-9.]+\\s+R:[01]\\s+T:\\d+$"));
            return config.match(reply).hasMatch();
        }
        if (code == "M319") {
            if (!words.value(1).startsWith('V'))
                return ack;
            return reply == QStringLiteral("I%1 V0").arg(words.at(1).mid(1)) ||
                   reply == QStringLiteral("I%1 V1").arg(words.at(1).mid(1));
        }
        static const QStringList setters{"M310", "M311", "M312", "M313", "M314", "M315",
                                         "M316", "M330", "M400", "M401", "M402", "M403",
                                         "M421", "M423"};
        if (setters.contains(code))
            return ack;
        static const QRegularExpression io(QStringLiteral("^I\\d+\\s+V[01]$"));
        return !DeviceReplies::encoder(reply, nullptr, &channel) && !io.match(reply).hasMatch();
    }
    if (device.startsWith(QStringLiteral("encoder"))) {
        if (code == "M317")
            return DeviceReplies::encoder(reply) || DeviceReplies::number(reply) ||
                   (words.size() > 1 && ack);
        return !DeviceReplies::encoder(reply);
    }
    return true;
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
    m_timeoutTimer.setInterval(50);
    m_timeoutTimer.setTimerType(Qt::CoarseTimer);
    connect(&m_timeoutTimer, &QTimer::timeout,
            this, &DeviceCommandBroker::expireCommands);
    m_timeoutTimer.start();
}

QString DeviceCommandBroker::cellState() const
{
    return m_cellState;
}

int DeviceCommandBroker::pendingCommandCount(const QString& deviceId) const
{
    if (!deviceId.trimmed().isEmpty()) {
        const QString id = normalizeDevice(deviceId);
        const QString device = m_deviceRoutes.value(id, id);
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
    const QString id = normalizeDevice(deviceId);
    const QString device = m_deviceRoutes.value(id, id);
    return m_activeCommands.contains(device) || !m_motionCommands.value(device).isEmpty();
}

bool DeviceCommandBroker::needsQueryReconnect(const QString& deviceId) const
{
    const QString id = normalizeDevice(deviceId);
    return m_protocolFaults.value(m_deviceRoutes.value(id, id), ProtocolFault::Command)
        == ProtocolFault::ReadOnlyQuery;
}

bool DeviceCommandBroker::needsReconnect(const QString& deviceId) const
{
    const QString id = normalizeDevice(deviceId);
    const QString transport = m_deviceRoutes.value(id, id);
    return m_protocolFaults.contains(transport) || m_motionFaults.contains(transport);
}

QStringList DeviceCommandBroker::queryReconnectDevices() const
{
    auto devices = m_protocolFaults.keys(ProtocolFault::ReadOnlyQuery);
    devices.sort();
    return devices;
}

QString DeviceCommandBroker::normalizeDevice(const QString& deviceId) const
{
    return deviceId.trimmed().toLower();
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
        const int profile = m_conveyorProfiles.value(device, -1);
        if (ConveyorProtocol::hasModeQuery(profile) || profile == ConveyorProtocol::Desktop)
            return false; // Normal controller stops are correlated transactions.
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
    const auto& transport = command.transportId;
    if (command.deviceId.isEmpty() || command.command.trimmed().isEmpty()) {
        reason = QStringLiteral("Device and command are required");
        return false;
    }

    if (command.origin == Origin::Safety)
        return true;

    const bool recovery = command.origin == Origin::Recovery;
    if (recovery && (command.command.compare("Position", Qt::CaseInsensitive) != 0 ||
                     !DeviceReplies::isRobotInfoQuery(command.deviceId, command.command) ||
                     !command.waitForResponse)) {
        reason = tr("Robot recovery only permits a correlated position check.");
        return false;
    }

    if (m_protocolFaults.contains(transport)) {
        // Say why and since when: the command being rejected is usually not
        // what caused the lock, so the bare instruction looks like its fault.
        const QString cause = protocolFaultCause(transport);
        const QString locked = cause.isEmpty() ? QString() : tr("%1 is locked %2. ").arg(transport, cause);
        if (transport.startsWith("robot"))
            reason = locked + tr("Use the recovery button in Device or Program to reconnect %1.").arg(transport);
        else
            reason = locked + tr("Device response correlation was lost. Stop/reset the controller, then disconnect and reconnect the device.");
        return false;
    }
    const auto activeRecovery = m_activeCommands.constFind(transport);
    if (!recovery && activeRecovery != m_activeCommands.cend() &&
        activeRecovery->origin == Origin::Recovery) {
        reason = tr("Wait for the robot position check to finish.");
        return false;
    }

    if (ConveyorProtocol::hasModeQuery(m_conveyorProfiles.value(transport, -1)) &&
        command.command.simplified().section(' ', 0, 0).toUpper() == "M312") {
        if (conveyorPositionNeedsModeChange(transport)) {
            reason = tr("Change to another conveyor mode and back to Position. The motor origin will reset.");
            return false;
        }
        const int mode = conveyorMode(transport);
        if (mode >= 0 && mode != 1) {
            reason = tr("Select Position mode before moving the conveyor to a target.");
            return false;
        }
    }

    if (m_motionFaults.contains(transport) || !m_motionCommands.value(transport).isEmpty()) {
        reason = QStringLiteral("Device has pending streamed motion or an unresolved stream fault");
        return false;
    }

    const QString controller = m_manualControllers.value(transport);
    if (!controller.isEmpty() && controller != command.owner) {
        reason = QStringLiteral("Device is reserved by mouse control");
        return false;
    }

    if (!recovery && m_cellState.compare(QStringLiteral("Faulted"), Qt::CaseInsensitive) == 0) {
        reason = QStringLiteral("Cell is Faulted; only safety commands are accepted");
        return false;
    }

    const bool automationActive =
        m_cellState.compare(QStringLiteral("AutoRunning"), Qt::CaseInsensitive) == 0 ||
        m_cellState.compare(QStringLiteral("Paused"), Qt::CaseInsensitive) == 0;
    if (automationActive &&
        (command.origin == Origin::Manual || command.origin == Origin::Remote || recovery)) {
        reason = QStringLiteral("Manual/remote commands are blocked while the cell is in AUTO");
        return false;
    }

    if ((command.origin == Origin::Manual || command.origin == Origin::Remote || recovery) &&
        (m_activeCommands.contains(transport) || !m_queues.value(transport).isEmpty())) {
        const auto active = m_activeCommands.value(transport);
        const auto motionCode = active.command.section(' ', 0, 0).toUpper();
        const int profile = m_conveyorProfiles.value(transport, -1);
        if ((ConveyorProtocol::hasModeQuery(profile) &&
             command.command.simplified().toUpper() == "M315 P" && motionCode == "M312") ||
            ((ConveyorProtocol::hasModeQuery(profile) || profile == ConveyorProtocol::Desktop) &&
             command.command.simplified().toUpper() == "M311 0" && motionCode == "M311"))
            return true;
        reason = QStringLiteral("Device is reserved by an automation command");
        return false;
    }

    return true;
}

bool DeviceCommandBroker::acquireManualControl(const QString& owner, const QString& deviceId)
{
    const QString device = normalizeDevice(deviceId);
    if (owner.isEmpty() || device.isEmpty() || m_cellState != QStringLiteral("Ready") ||
        pendingCommandCount(device) != 0 || m_manualControllers.contains(device) ||
        m_motionFaults.contains(device) || m_protocolFaults.contains(device))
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
    pending.transportId = device;
    pending.command = command;
    pending.deadlineMs = QDateTime::currentMSecsSinceEpoch() + qBound(10, timeoutMs, 120000);
    static const QRegularExpression move(QStringLiteral("^G01(?: [XYZFAJSE]-?[0-9]+(?:\\.[0-9]+)?)+$"));
    const bool resetProfile = command == QStringLiteral("M205 S0") && m_motionCommands.value(device).isEmpty();
    if (!device.startsWith(QStringLiteral("robot")) || owner.isEmpty() ||
        m_manualControllers.value(device) != owner || m_cellState != QStringLiteral("Ready") ||
        m_motionFaults.contains(device) || m_protocolFaults.contains(device) ||
        m_activeCommands.contains(device) || !m_queues.value(device).isEmpty() ||
        m_motionCommands.value(device).size() >= 2 || command.size() > 79 ||
        (!move.match(command).hasMatch() && !resetProfile)) {
        rejectCommand(pending, QStringLiteral("Motion stream is unavailable, full, or the G01 command is invalid"));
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
    const bool wasFenced = needsReconnect(device);
    m_motionFaults.insert(device);
    const auto commands = m_motionCommands.take(device);
    for (const auto& command : commands)
        emit ResponseForOwner(command.owner, device, QStringLiteral("error: %1; motion stream locked. "
            "Stop/reset the controller, then disconnect and reconnect the device before resuming.").arg(reason), command.requestId);
    if (!wasFenced)
        emit ReconnectRequiredChanged();
    emit QueueDepthChanged(device, pendingCommandCount(device));
}

bool DeviceCommandBroker::ResetDeviceCommunication(const QString& deviceId)
{
    const QString device = normalizeDevice(deviceId);
    if (device.isEmpty() || m_activeCommands.contains(device) ||
        !m_queues.value(device).isEmpty() || !m_motionCommands.value(device).isEmpty())
        return false;
    const bool queryReconnect = needsQueryReconnect(device);
    const bool wasFenced = needsReconnect(device);
    m_protocolFaults.remove(device);
    m_protocolFaultCauses.remove(device);
    m_motionFaults.remove(device);
    m_conveyorModes.remove(device);
    if (queryReconnect)
        emit QueryReconnectChanged();
    if (wasFenced)
        emit ReconnectRequiredChanged();
    return true;
}

void DeviceCommandBroker::markProtocolFault(const QString& device, ProtocolFault fault, const QString& reason)
{
    // Keep the first cause: later stops and rejections only repeat the lock.
    if (!m_protocolFaults.contains(device))
        m_protocolFaultCauses.insert(device, {reason.trimmed(), QDateTime::currentDateTime()});
    if (!m_protocolFaults.contains(device) || fault == ProtocolFault::Command)
        m_protocolFaults.insert(device, fault);
}

QString DeviceCommandBroker::protocolFaultCause(const QString& device) const
{
    const auto cause = m_protocolFaultCauses.constFind(device);
    if (cause == m_protocolFaultCauses.cend())
        return {};
    const QString when = cause->at.toString(QStringLiteral("HH:mm:ss"));
    return cause->reason.isEmpty() ? tr("since %1").arg(when)
                                   : tr("since %1 (%2)").arg(when, cause->reason);
}

void DeviceCommandBroker::quarantineDevice(const QString& device, const QString& reason, ProtocolFault fault)
{
    // Mark the transport ambiguous before notifying clients. A direct timeout
    // or rejection handler may attempt to submit new work synchronously.
    const bool hadQueryReconnect = needsQueryReconnect(device);
    const bool wasFenced = needsReconnect(device);
    markProtocolFault(device, fault, reason);
    const bool needsReconnect = needsQueryReconnect(device);
    const auto cancelled = m_queues.take(device);
    for (const auto& command : cancelled)
        rejectCommand(command, needsReconnect
            ? tr("Reconnect %1 to clear an interrupted robot query.").arg(device) : reason);
    if (hadQueryReconnect != needsReconnect)
        emit QueryReconnectChanged();
    if (!wasFenced)
        emit ReconnectRequiredChanged();
}

quint64 DeviceCommandBroker::Submit(const QString& owner, const QString& deviceId,
                                    const QString& command, Origin origin,
                                    bool waitForResponse, int timeoutMs)
{
    return submit(owner, deviceId, command, origin, waitForResponse, timeoutMs, false);
}

quint64 DeviceCommandBroker::submit(const QString& owner, const QString& deviceId,
                                    const QString& command, Origin origin,
                                    bool waitForResponse, int timeoutMs, bool conveyorOriginReset)
{
    PendingCommand pending;
    pending.requestId = m_nextRequestId++;
    pending.owner = owner.trimmed();
    pending.deviceId = normalizeDevice(deviceId);
    pending.transportId = m_deviceRoutes.value(pending.deviceId, pending.deviceId);
    pending.command = command.trimmed();
    if (m_encoderChannels.contains(pending.deviceId))
        pending.command = ConveyorProtocol::encoderCommand(m_encoderChannels.value(pending.deviceId),
                                                           pending.command);
    pending.origin = origin;
    pending.waitForResponse = waitForResponse;
    pending.conveyorOriginReset = conveyorOriginReset;
    pending.deadlineMs = QDateTime::currentMSecsSinceEpoch() + qBound(10, timeoutMs, 86400000);

    // A stop emitted by the current automation owner is a preemptive safety
    // operation, not another command to place behind the motion being stopped.
    const bool idleMotorRelease = origin == Origin::Manual && pending.waitForResponse &&
        pending.deviceId.startsWith("robot") && pending.command.compare("M84", Qt::CaseInsensitive) == 0 &&
        m_cellState == "Ready" && !needsReconnect(pending.deviceId) &&
        pendingCommandCount(pending.deviceId) == 0;
    if (!idleMotorRelease && origin != Origin::Recovery && isStopCommand(pending.deviceId, pending.command)) {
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

    m_knownDevices.insert(pending.transportId);
    if (pending.origin == Origin::Safety) {
        submitSafetyCommand(pending);
        return pending.requestId;
    }

    const QString device = pending.transportId;
    if (ConveyorProtocol::hasModeQuery(m_conveyorProfiles.value(device, -1)) &&
        pending.command.simplified().section(' ', 0, 0).toUpper() == "M312")
        pending.waitForResponse = true;
    if (ConveyorProtocol::hasModeQuery(m_conveyorProfiles.value(device, -1)) &&
        pending.command.simplified().toUpper() == "M315 P" &&
        m_activeCommands.value(device).command.simplified().section(' ', 0, 0).toUpper() == "M312") {
        const PendingCommand interrupted = m_activeCommands.take(device);
        const auto queued = m_queues.take(device);
        // If the move finished just before the stop, either operation can send
        // the first Ok. A typed M315 reply fences both acknowledgements.
        pending.waitForResponse = true;
        m_activeCommands.insert(device, pending);
        m_interruptedConveyorPositions.insert(device);
        emit DispatchCommand(device, pending.command);
        emit CommandDispatched(pending.requestId, pending.owner, device, pending.command, pending.origin);
        for (const auto& cancelled : queued)
            rejectCommand(cancelled, tr("Cancelled by conveyor stop"));
        emit ResponseForOwner(interrupted.owner, interrupted.deviceId,
                              QStringLiteral("error: conveyor position move stopped"), interrupted.requestId);
        emit QueueDepthChanged(device, pendingCommandCount(device));
        return pending.requestId;
    }

    m_queues[pending.transportId].enqueue(pending);
    emit QueueDepthChanged(pending.transportId, pendingCommandCount(pending.transportId));
    dispatchNext(pending.transportId);
    return pending.requestId;
}

void DeviceCommandBroker::submitSafetyCommand(PendingCommand command)
{
    const QString device = command.transportId;
    quarantineDevice(device, QStringLiteral("Cancelled by safety stop"));
    faultMotion(device, QStringLiteral("preempted by safety stop"));
    if (m_activeCommands.contains(device)) {
        const PendingCommand interrupted = m_activeCommands.take(device);
        emit ResponseForOwner(interrupted.owner, interrupted.deviceId,
                              QStringLiteral("error: command preempted by safety stop"),
                              interrupted.requestId);
    }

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
    if (m_protocolFaults.contains(device) || m_motionFaults.contains(device)) {
        emit UnsolicitedResponse(device, response);
        return;
    }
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

    const QString activeLine = active->command.simplified().toUpper();
    QString deliveredResponse = response;
    if (activeLine == "M315 P" &&
        ConveyorProtocol::hasModeQuery(m_conveyorProfiles.value(device, -1)) &&
        !isDeviceErrorResponse(response)) {
        if (!active->conveyorStopFence && response.trimmed().compare("Ok", Qt::CaseInsensitive) == 0) {
            active->conveyorStopFence = true;
            emit DispatchCommand(device, QStringLiteral("M315"));
            return;
        }
        if (!active->conveyorStopFence || conveyorModeReply(response) < 0) {
            emit UnsolicitedResponse(device, response);
            return;
        }
        deliveredResponse = QStringLiteral("Ok");
    }

    // G28 is a two-stage transaction in Delta firmware. The robot first
    // acknowledges homing with "Ok", then Robot::ProcessResponse requests
    // Position and publishes the resulting axis vector. Keep the request and
    // device lease active across the acknowledgement so the position cannot
    // become an unsolicited response or race with the next queued command.
    if (!isDeviceErrorResponse(response)) {
        const auto code = active->command.simplified().section(' ', 0, 0);
        const bool home = isRobotHomeCommand(device, active->command);
        const bool twoStage = home || (device.startsWith("robot") && code.compare("M85", Qt::CaseInsensitive) == 0);
        if (twoStage && !active->homeAcknowledged) {
            if (response.trimmed().compare("Ok", Qt::CaseInsensitive) == 0)
                active->homeAcknowledged = true;
            else
                emit UnsolicitedResponse(device, response);
            return;
        }
        if (!(twoStage ? DeviceReplies::position(response)
                       : matchesResponse(device, active->conveyorStopFence
                                               ? QStringLiteral("M315") : active->command, response))) {
            emit UnsolicitedResponse(device, response);
            return;
        }
    }

    if (active->conveyorOriginReset && activeLine == "M310 2" &&
        !isDeviceErrorResponse(response)) {
        // Firmware requires a real mode change after M315 P. Keep the
        // transport reserved across both writes and never send a move.
        m_conveyorModes.insert(device, 2);
        if (m_cellState == "Ready") {
            active->command = QStringLiteral("M310 1");
            active->deadlineMs = QDateTime::currentMSecsSinceEpoch() + 5000;
            const PendingCommand next = active.value();
            emit DispatchCommand(device, next.command);
            emit CommandDispatched(next.requestId, next.owner, device, next.command, next.origin);
            return;
        }
        deliveredResponse = QStringLiteral("error: cell is no longer ready");
    }

    const PendingCommand completed = active.value();
    m_activeCommands.erase(active);
    if (m_conveyorProfiles.contains(device)) {
        if (!isDeviceErrorResponse(deliveredResponse)) {
            int mode = conveyorModeReply(response);
            if (activeLine.startsWith("M310 ") && response.trimmed().compare("Ok", Qt::CaseInsensitive) == 0) {
                bool ok = false;
                const int requested = activeLine.section(' ', 1, 1).toInt(&ok);
                if (ok && requested >= 0 && requested <= 3)
                    mode = requested;
            }
            if (mode >= 0)
                m_conveyorModes.insert(device, mode);
            if (mode >= 0 && (mode != 1 || completed.conveyorOriginReset))
                m_interruptedConveyorPositions.remove(device);
            if (completed.conveyorStopFence && mode == 1)
                m_interruptedConveyorPositions.insert(device);
            if (mode >= 0)
                emit ConveyorModeChanged(device);
        } else if (completed.conveyorOriginReset) {
            emit ConveyorModeChanged(device);
        }
    }
    emit ResponseForOwner(completed.owner, completed.deviceId, deliveredResponse, completed.requestId);
    dispatchNext(device);
}

void DeviceCommandBroker::HandleDeviceUnavailable(const QString& deviceId,
                                                   const QString& reason)
{
    const QString device = normalizeDevice(deviceId);
    if (m_conveyorModes.remove(device))
        emit ConveyorModeChanged(device);
    const QString rejection = reason.trimmed().isEmpty()
        ? QStringLiteral("Device is not connected") : reason.trimmed();
    quarantineDevice(device, rejection, m_protocolFaults.value(device, ProtocolFault::Command));
    faultMotion(device, rejection);
    const auto active = m_activeCommands.find(device);
    if (active == m_activeCommands.end())
        return;

    const PendingCommand failed = active.value();
    m_activeCommands.erase(active);
    rejectCommand(failed, rejection);
    emit ResponseForOwner(failed.owner, failed.deviceId,
                          QStringLiteral("error: %1").arg(rejection),
                          failed.requestId);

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

    const auto activeDevices = m_activeCommands.keys();
    for (const auto& device : activeDevices) {
        const auto active = m_activeCommands.constFind(device);
        if (active == m_activeCommands.cend() || active->owner != normalizedOwner)
            continue;
        const bool readOnly = DeviceReplies::isRobotInfoQuery(active->deviceId, active->command);
        m_activeCommands.remove(device);
        quarantineDevice(device, rejection, readOnly ? ProtocolFault::ReadOnlyQuery : ProtocolFault::Command);
        affectedDevices.append(device);
    }

    const auto queuedDevices = m_queues.keys();
    for (const auto& device : queuedDevices) {
        const auto queued = m_queues.value(device);
        QQueue<PendingCommand> retained;
        QVector<PendingCommand> cancelled;
        for (const auto& command : queued) {
            if (command.owner == normalizedOwner)
                cancelled.append(command);
            else
                retained.enqueue(command);
        }
        m_queues[device] = retained;
        for (const auto& command : cancelled)
            rejectCommand(command, rejection);
        affectedDevices.append(device);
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

void DeviceCommandBroker::SetDeviceRoute(const QString& deviceId, const QString& transportId, int channel)
{
    const QString device = normalizeDevice(deviceId);
    const QString transport = normalizeDevice(transportId);
    if (transport.isEmpty() || transport == device)
        m_deviceRoutes.remove(device);
    else
        m_deviceRoutes.insert(device, transport);
    m_encoderChannels.remove(device);
    if (device.startsWith("encoder") && transport.startsWith("conveyor")) {
        bool valid = false;
        const int index = device.mid(7).toInt(&valid);
        if (channel >= 0 || (valid && index >= 0 && index < 3))
            m_encoderChannels.insert(device, channel >= 0 ? channel : index + 1);
    }
}

int DeviceCommandBroker::conveyorMode(const QString& deviceId) const
{
    return m_conveyorModes.value(deviceId, -1);
}

bool DeviceCommandBroker::conveyorPositionMoveActive(const QString& deviceId) const
{
    return m_activeCommands.value(deviceId).command.simplified().section(' ', 0, 0).toUpper() == "M312";
}

bool DeviceCommandBroker::conveyorPositionNeedsModeChange(const QString& deviceId) const
{
    return m_interruptedConveyorPositions.contains(deviceId);
}

bool DeviceCommandBroker::conveyorPositionResetActive(const QString& deviceId) const
{
    return m_activeCommands.value(deviceId).conveyorOriginReset;
}

quint64 DeviceCommandBroker::resetConveyorPositionOrigin(const QString& owner, const QString& deviceId)
{
    const QString device = normalizeDevice(deviceId);
    if (m_cellState != "Ready" ||
        !ConveyorProtocol::hasModeQuery(m_conveyorProfiles.value(device, -1)) ||
        !conveyorPositionNeedsModeChange(device) || hasActiveCommand(device))
        return 0;
    return submit(owner, device, QStringLiteral("M310 2"), Origin::Manual, true, 5000, true);
}

void DeviceCommandBroker::setConveyorProfile(const QString& deviceId, int profile)
{
    if (m_conveyorProfiles.value(deviceId, -1) == profile)
        return;
    m_conveyorProfiles.insert(deviceId, profile);
    m_conveyorModes.remove(deviceId);
}

QStringList DeviceCommandBroker::safeStopCommands(const QString& deviceId, bool positionMayBeMoving) const
{
    if (deviceId.startsWith(QStringLiteral("robot")))
        return {QStringLiteral("M05"), QStringLiteral("M84")};
    if (deviceId.startsWith(QStringLiteral("conveyor"))) {
        const int profile = m_conveyorProfiles.value(deviceId, -1);
        if (ConveyorProtocol::hasModeQuery(profile))
            return positionMayBeMoving ? QStringList{QStringLiteral("M315 P")}
                                       : QStringList{QStringLiteral("M311 0")};
        return {QStringLiteral("M311 0"), QStringLiteral("M313 0"),
                QStringLiteral("M401 C1:0"), QStringLiteral("M401 C2:0"),
                QStringLiteral("M401 C3:0")};
    }
    if (deviceId.startsWith(QStringLiteral("slider")))
        return {QStringLiteral("M323")};
    return {};
}

void DeviceCommandBroker::RequestControlledStop(const QString& reason)
{
    const QString stopReason = reason.trimmed().isEmpty()
        ? QStringLiteral("Controlled cell stop") : reason.trimmed();

    const auto motionDevices = m_motionCommands.keys();
    for (const auto& device : motionDevices) faultMotion(device, stopReason);

    const auto activeCommands = m_activeCommands;
    m_activeCommands.clear();
    // Stop commands can also produce replies when no request was active.
    const bool hadQueryReconnect = !queryReconnectDevices().isEmpty();
    QStringList devices = m_knownDevices.values();
    devices.sort();
    QHash<QString, QStringList> stops;
    for (const auto& device : std::as_const(devices)) {
        const bool positionMayBeMoving =
            activeCommands.value(device).command.simplified().section(' ', 0, 0).toUpper() == "M312" ||
            (conveyorMode(device) == 1 && m_protocolFaults.contains(device));
        const auto commands = safeStopCommands(device, positionMayBeMoving);
        if (!commands.isEmpty()) {
            stops.insert(device, commands);
            if (commands.contains(QStringLiteral("M315 P")))
                m_interruptedConveyorPositions.insert(device);
        }
        if (!commands.isEmpty() || activeCommands.contains(device))
            markProtocolFault(device, ProtocolFault::Command, stopReason);
    }
    if (hadQueryReconnect)
        emit QueryReconnectChanged();
    emit ReconnectRequiredChanged();
    for (auto it = activeCommands.cbegin(); it != activeCommands.cend(); ++it) {
        emit ResponseForOwner(it->owner, it->deviceId,
                              QStringLiteral("error: %1").arg(stopReason),
                              it->requestId);
    }
    const auto queuedCommands = m_queues;
    m_queues.clear();
    for (auto it = queuedCommands.cbegin(); it != queuedCommands.cend(); ++it) {
        for (const auto& command : it.value())
            rejectCommand(command, stopReason);
        emit QueueDepthChanged(it.key(), 0);
    }

    for (const QString& device : std::as_const(devices)) {
        for (const QString& stopCommand : stops.value(device)) {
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
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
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
    const auto devices = m_activeCommands.keys();
    for (const QString& device : devices) {
        const auto active = m_activeCommands.constFind(device);
        if (active == m_activeCommands.cend() || active->deadlineMs > now)
            continue;
        const PendingCommand command = active.value();
        m_activeCommands.remove(device);
        const bool readOnly = DeviceReplies::isRobotInfoQuery(command.deviceId, command.command);
        quarantineDevice(device, QStringLiteral("Cancelled after device timeout"),
                         readOnly ? ProtocolFault::ReadOnlyQuery : ProtocolFault::Command);
        emit CommandTimedOut(command.requestId, command.owner, command.deviceId,
                             command.command);
        emit ResponseForOwner(command.owner, command.deviceId,
                              QStringLiteral("error: command broker timeout"),
                              command.requestId);
        emit QueueDepthChanged(device, 0);
    }
}
