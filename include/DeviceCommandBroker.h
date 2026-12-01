#ifndef DEVICECOMMANDBROKER_H
#define DEVICECOMMANDBROKER_H

#include <QObject>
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
        Safety
    };
    Q_ENUM(Origin)

    explicit DeviceCommandBroker(QObject* parent = nullptr);

    QString cellState() const;
    int pendingCommandCount(const QString& deviceId = QString()) const;
    bool hasActiveCommand(const QString& deviceId) const;
    bool needsQueryReconnect(const QString& deviceId) const;
    QStringList queryReconnectDevices() const;
    bool acquireManualControl(const QString& owner, const QString& deviceId);
    void releaseManualControl(const QString& owner, const QString& deviceId);
    // Exclusive motion stream: two G01s, or M205 S0 alone after draining.
    quint64 SubmitMotion(const QString& owner, const QString& deviceId,
                         const QString& command, int timeoutMs = 3000);
    // Call only after closing the old transport and establishing a fresh
    // session. A cell fault reset or an uncorrelated reply is not sufficient.
    bool ResetDeviceCommunication(const QString& deviceId);

public slots:
    quint64 Submit(const QString& owner, const QString& deviceId,
                   const QString& command, DeviceCommandBroker::Origin origin,
                   bool waitForResponse = true, int timeoutMs = 120000);
    void HandleDeviceResponse(const QString& deviceId, const QString& response);
    void HandleDeviceUnavailable(const QString& deviceId, const QString& reason);
    void CancelOwner(const QString& owner, const QString& reason = QString());
    void SetCellState(const QString& state);
    void RegisterDevice(const QString& deviceId);
    void SetDeviceRoute(const QString& deviceId, const QString& transportId, int channel = 0);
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
        qint64 deadlineMs = 0;
    };

    QString normalizeDevice(const QString& deviceId) const;
    bool canSubmit(const PendingCommand& command, QString& reason) const;
    bool isStopCommand(const QString& deviceId, const QString& command) const;
    void submitSafetyCommand(PendingCommand command);
    void dispatchNext(const QString& deviceId);
    void rejectCommand(const PendingCommand& command, const QString& reason);
    void expireCommands();
    QStringList safeStopCommands(const QString& deviceId) const;
    void faultMotion(const QString& deviceId, const QString& reason);
    enum class ProtocolFault { Command, ReadOnlyQuery };
    void quarantineDevice(const QString& deviceId, const QString& reason,
                          ProtocolFault fault = ProtocolFault::Command);

    QHash<QString, QQueue<PendingCommand>> m_queues;
    QHash<QString, PendingCommand> m_activeCommands;
    QHash<QString, QQueue<PendingCommand>> m_motionCommands;
    QSet<QString> m_motionFaults;
    QHash<QString, ProtocolFault> m_protocolFaults;
    QSet<QString> m_knownDevices;
    QHash<QString, QString> m_manualControllers;
    QHash<QString, QString> m_deviceRoutes;
    QHash<QString, int> m_encoderChannels;
    QTimer m_timeoutTimer;
    QString m_cellState = QStringLiteral("Ready");
    quint64 m_nextRequestId = 1;
};

Q_DECLARE_METATYPE(DeviceCommandBroker::Origin)

#endif // DEVICECOMMANDBROKER_H
