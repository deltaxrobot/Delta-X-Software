#pragma once

#include <QObject>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QTimer>
#include <functional>

class DeviceCommandBroker;

// GUI-thread control service. The transport never invokes widgets or device I/O.
class RemoteControlApi final : public QObject {
    Q_OBJECT
public:
    struct Ports {
        std::function<QJsonArray()> devices;
        std::function<float(const QString&)> step;
        std::function<void(const QString&, float)> setStep;
        std::function<void(const QString&, float)> showStep;
        std::function<bool(const QString&)> canJog;
    };
    explicit RemoteControlApi(DeviceCommandBroker* broker, Ports ports, QObject* parent = nullptr);
    QJsonObject handle(const QJsonObject& request, const QString& session = {});
    bool ownsJog(const QString& device) const;
    void cancelJog();
    void endSession(const QString& session);

private:
    enum class Stage { None, Absolute, Position, Move };
    void tick();
    void submit(Stage stage, const QString& command);
    void reply(const QString& response);
    void finishJog(const QString& error = {});
    bool isOnline(const QString& id) const;
    void setJob(const QString& id, const QString& state, const QString& detail = {});
    QJsonObject process(const QJsonObject& request, const QString& session);
    DeviceCommandBroker* m_broker;
    Ports m_ports;
    QElapsedTimer m_clock;
    QTimer m_timer;
    QString m_device, m_lease, m_job;
    QString m_jogSession;
    int m_axis = 0;
    float m_delta = 0, m_position = 0;
    Stage m_stage = Stage::None;
    bool m_hold = false, m_started = false, m_positionKnown = false, m_stopping = false;
    qint64 m_deadline = 0, m_maxDeadline = 0;
    QString m_owner;
    QHash<QString, QJsonObject> m_jobs;
    QHash<QString, QJsonArray> m_jobRequests;
    QStringList m_jobOrder;
};
