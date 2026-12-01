#pragma once
#include <QObject>
#include <QTcpSocket>
#include <QJsonObject>
#include <QHash>
#include <QSet>
#include <QPointer>
#include <QTimer>
#include <QReadWriteLock>
#include <atomic>

// DXS1 transport only. Cell decisions are queued to the owning UI/controller.
class SocketControlApi final : public QObject
{
    Q_OBJECT
public:
    explicit SocketControlApi(QObject* parent = nullptr);
    static constexpr int MaxMessageBytes = 1024 * 1024;
    static QByteArray frame(const QJsonObject& object);
    static QJsonObject description();
    static QString permission(const QString& method, const QJsonObject& params);
    QJsonObject access() const;
    quint64 generation() const { return m_generation.load(); }
    bool active(const QString& ticket) const;
    bool hasStateSubscribers() const { return m_stateSubscribers.load(); }
    void consume(QTcpSocket* socket, const QByteArray& bytes);
    void remove(QTcpSocket* socket);
public slots:
    void configure(QString mode);
    void finish(QString ticket, QJsonObject result, QString code = {}, QString message = {});
    void publish(QString topic, QJsonObject data);
signals:
    void requested(QString ticket, QString owner, QString method, QJsonObject params,
                   qint64 deadline, quint64 generation);
    void cancelled(QString owner);
    void accessChanged();
private:
    struct Cached { QByteArray fingerprint; QJsonObject response; };
    struct Session {
        QByteArray buffer;
        QString owner;
        bool authenticated = false;
        quint64 sequence = 0;
        QHash<QString, Cached> results;
        QHash<QString, QString> inflight;
        QSet<QString> topics;
        int failures = 0;
        qint64 partialSince = 0;
        qint64 cachedBytes = 0;
    };
    struct Pending {
        QPointer<QTcpSocket> socket;
        QString id;
        QByteArray fingerprint;
        qint64 deadline = 0;
    };
    void request(QTcpSocket* socket, const QByteArray& payload);
    void send(QTcpSocket* socket, const QJsonObject& response);
    void poll();
    void updateSubscriptions();
    void cache(Session& session, const QString& id, const QByteArray& fingerprint, const QJsonObject& output);
    QHash<QTcpSocket*, Session> m_sessions;
    QHash<QString, Pending> m_pending;
    QTimer m_timer;
    mutable QReadWriteLock m_accessLock;
    QSet<QString> m_liveTickets;
    QString m_token, m_mode = QStringLiteral("read");
    std::atomic<quint64> m_generation{1};
    std::atomic<bool> m_stateSubscribers{false};
};
