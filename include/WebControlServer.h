#pragma once

#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QPointer>
#include <QHash>
#include <QQueue>
#include <QJsonObject>
#include <QUrl>
#include <QTimer>
#include <atomic>

// Cell-scoped HTTP transport. Device/workspace decisions stay in the GUI adapter.
class WebControlServer final : public QObject
{
    Q_OBJECT
public:
    explicit WebControlServer(QObject* parent = nullptr);
    QTcpServer* server() const { return m_server; }
    bool listen(const QHostAddress& address, quint16 firstPort = 5000);
    QUrl accessUrl(const QString& advertisedHost) const;
    static qint64 monotonicMs();
    quint64 generation() const { return m_generation.load(); }

public slots:
    void finish(QString request, int status, QJsonObject result);
    void resetAccess();
    void shutdown();

signals:
    void stateRequested(QString request);
    void actionRequested(QString request, QJsonObject action, qint64 dispatchDeadline);
    void legacyRequest(QTcpSocket* socket, QByteArray method, QByteArray target, QByteArray body);

private:
    struct Pending {
        QPointer<QTcpSocket> socket;
        QByteArray fingerprint;
        bool action = false;
        QPointer<QTimer> timeout;
    };
    struct Result { int status; QJsonObject body; QByteArray fingerprint; };
    void accept();
    void route(QTcpSocket* socket, const QByteArray& method, const QByteArray& target,
               const QByteArray& body, const QHash<QByteArray, QByteArray>& headers);
    void reply(QTcpSocket* socket, int status, const QByteArray& body,
               const QByteArray& type = "application/json; charset=utf-8");
    void error(QTcpSocket* socket, int status, const QString& message);
    QTcpServer* m_server;
    QByteArray m_token;
    QHash<QString, Pending> m_pending;
    QHash<QString, Result> m_results;
    QQueue<QString> m_resultOrder;
    QHash<QString, qint64> m_sequences;
    int m_connections = 0;
    std::atomic<quint64> m_generation{0};
};
