#ifndef DEVICECOMMANDBROKER_H
#define DEVICECOMMANDBROKER_H

#include <QObject>
#include <QDateTime>
#include <QHash>
#include <QQueue>
#include <QSet>
#include <QTimer>

class DeviceCommandBroker final : public QObject
{
    Q_OBJECT
public:
    enum class Origin {
        Manual,
        GScript,
        Tracking,
        Plugin,
        Remote,
        Safety,
        Recovery
    };
    Q_ENUM(Origin)

    explicit DeviceCommandBroker(QObject* parent = nullptr);

    QString cellState() const;
    int pendingCommandCount(const QString& deviceId = QString()) const;
    bool hasActiveCommand(const QString& deviceId) const;
    bool needsQueryReconnect(const QString& deviceId) const;
    bool needsReconnect(const QString& deviceId) const;
    QStringList queryReconnectDevices() const;
    bool acquireManualControl(const QString& owner, const QString& deviceId);
    void releaseManualControl(const QString& owner, const QString& deviceId);
    // Exclusive motion stream: two G01s, or M205 S0 alone after draining.
    quint64 SubmitMotion(const QString& owner, const QString& deviceId,
                         const QString& command, int timeoutMs = 3000);
    // Call only after closing the old transport and establishing a fresh
    // session. A cell fault reset or an uncorrelated reply is not sufficient.
    bool ResetDeviceCommunication(const QString& deviceId);
    int conveyorMode(const QString& deviceId) const;
    bool conveyorPositionMoveActive(const QString& deviceId) const;
    bool conveyorPositionNeedsModeChange(const QString& deviceId) const;
    bool conveyorPositionResetActive(const QString& deviceId) const;
    quint64 resetConveyorPositionOrigin(const QString& owner, const QString& deviceId);
    quint64 requestRobotVacuum(const QString& deviceId, bool on);
    void setConveyorProfile(const QString& deviceId, int profile);
    void setDeltaX2Robot(const QString& deviceId, bool enabled);
    // Robots whose firmware answers DeltaState at any time (Delta X 2 and 3).
    // An overdue command on such a robot is asked about before it times out.
    void setRobotStateQuery(const QString& deviceId, bool supported);
    // True while a locked robot is being checked so it can be unlocked
    // without reconnecting.
    bool isResyncing(const QString& deviceId) const;

public slots:
    quint64 Submit(const QString& owner, const QString& deviceId,
                   const QString& command, DeviceCommandBroker::Origin origin,
                   bool waitForResponse = true, int timeoutMs = 120000);
    void HandleDeviceResponse(const QString& deviceId, const QString& response);
    void HandleDeviceUnavailable(const QString& deviceId, const QString& reason);
    void CancelOwner(const QString& owner, const QString& reason = QString());
    void SetCellState(const QString& state);
    void RegisterDevice(const QString& deviceId);
    void SetDeviceRoute(const QString& deviceId, const QString& transportId, int channel = -1);
    void RequestControlledStop(const QString& reason);

signals:
    void DispatchCommand(QString deviceId, QString command);
    void ResponseForOwner(QString owner, QString deviceId, QString response,
                          quint64 requestId);
    void CommandRejected(QString owner, QString deviceId, QString command,
                         QString reason);
    void CommandDispatched(quint64 requestId, QString owner, QString deviceId,
                           QString command, DeviceCommandBroker::Origin origin);
    void CommandTimedOut(quint64 requestId, QString owner, QString deviceId,
                         QString command);
    void UnsolicitedResponse(QString deviceId, QString response);
    void QueueDepthChanged(QString deviceId, int depth);
    void QueryReconnectChanged();
    void ReconnectRequiredChanged();
    void ConveyorModeChanged(QString deviceId);
    void RobotVacuumConfirmed(QString deviceId, bool on);
    void CommunicationResynced(QString deviceId);

private:
    struct PendingCommand {
        quint64 requestId = 0;
        QString owner;
        QString deviceId;
        QString transportId;
        QString command;
        Origin origin = Origin::Manual;
        bool waitForResponse = true;
        bool homeAcknowledged = false;
        bool conveyorStopFence = false;
        bool conveyorOriginReset = false;
        QString vacuumCommand;
        qint64 positionProbeAtMs = 0;
        bool waitingForDeltaState = false;
        QString positionBeforeState;
        qint64 deadlineMs = 0;
        // Overdue command: when DeltaState was sent (0 = not asked, -1 = do not ask).
        qint64 stateProbeMs = 0;
        qint64 firstDeadlineMs = 0;
    };
    struct Resync {
        enum class Phase { Quiet, Asked, Settling } phase = Phase::Quiet;
        qint64 lastLineMs = 0;
        qint64 askedMs = 0;
        qint64 giveUpMs = 0;
        int unanswered = 0;
    };

    QString normalizeDevice(const QString& deviceId) const;
    quint64 submit(const QString& owner, const QString& deviceId, const QString& command,
                   Origin origin, bool waitForResponse, int timeoutMs, bool conveyorOriginReset,
                   const QString& vacuumCommand = {});
    bool canSubmit(const PendingCommand& command, QString& reason) const;
    bool isStopCommand(const QString& deviceId, const QString& command) const;
    void submitSafetyCommand(PendingCommand command);
    void dispatchNext(const QString& deviceId);
    void rejectCommand(const PendingCommand& command, const QString& reason);
    void expireCommands();
    QStringList safeStopCommands(const QString& deviceId, bool positionMayBeMoving) const;
    void faultMotion(const QString& deviceId, const QString& reason);
    enum class ProtocolFault { Command, ReadOnlyQuery };
    void quarantineDevice(const QString& deviceId, const QString& reason,
                          ProtocolFault fault = ProtocolFault::Command);
    // Locks a transport and remembers the first cause until the device is reset.
    void markProtocolFault(const QString& deviceId, ProtocolFault fault, const QString& reason);
    QString protocolFaultCause(const QString& deviceId) const;
    // A locked robot is unlocked once it reports Free and the line stays quiet:
    // every reply to earlier commands has then arrived and been discarded.
    void startResync(const QString& deviceId);
    void stepResync(const QString& deviceId, qint64 now);
    void feedResync(const QString& deviceId, const QString& line);
    void endResync(const QString& deviceId, bool synced, const QString& why = {});
    // A command left while its DeltaState question was unanswered.
    void noteStrayState(const QString& deviceId, const PendingCommand& command);
    bool consumeStrayState(const QString& deviceId, const QString& line);
    struct ProtocolFaultCause {
        QString reason;
        QDateTime at;
    };

    QHash<QString, QQueue<PendingCommand>> m_queues;
    QHash<QString, PendingCommand> m_activeCommands;
    QHash<QString, QQueue<PendingCommand>> m_motionCommands;
    QSet<QString> m_motionFaults;
    QHash<QString, ProtocolFault> m_protocolFaults;
    QHash<QString, ProtocolFaultCause> m_protocolFaultCauses;
    QSet<QString> m_knownDevices;
    QSet<QString> m_deltaX2Robots;
    QSet<QString> m_stateQueryRobots;
    QHash<QString, Resync> m_resyncs;
    struct Stray { int count = 0; qint64 untilMs = 0; };
    QHash<QString, Stray> m_strayStateReplies;
    QHash<QString, QString> m_manualControllers;
    QHash<QString, QString> m_deviceRoutes;
    QHash<QString, int> m_encoderChannels;
    QHash<QString, int> m_conveyorProfiles;
    QHash<QString, int> m_conveyorModes;
    QSet<QString> m_interruptedConveyorPositions;
    QTimer m_timeoutTimer;
    QString m_cellState = QStringLiteral("Ready");
    quint64 m_nextRequestId = 1;
};

Q_DECLARE_METATYPE(DeviceCommandBroker::Origin)

#endif // DEVICECOMMANDBROKER_H
