#pragma once

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QQueue>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

// A deliberately narrow, read-only Socket.IO /nextjs client. Uses Engine.IO v4
// polling so no additional runtime or camera SDK is required on the desktop.
class OrangePiCameraClient : public QObject
{
    Q_OBJECT
public:
    explicit OrangePiCameraClient(QObject* parent = nullptr);
    static bool validEndpoint(const QUrl& endpoint);
    void start(const QUrl& endpoint);
    void stop();
    void requestFrame(); // Coalesces requests while a cached original is pending.

signals:
    void frameReady(QImage image);
    void failed(QString reason);

private:
    void poll();
    void postNext();
    void enqueue(const QByteArray& packet, bool priority = false);
    void receive(const QByteArray& packet);
    void receiveImage(const QString& encoded);
    void fail(const QString& reason);
    QUrl requestUrl() const;
    void watch(QNetworkReply* reply, bool posting);

    QNetworkAccessManager* m_network;
    QPointer<QNetworkReply> m_get, m_post;
    QTimer *m_openTimeout, *m_frameTimeout, *m_heartbeat;
    QUrl m_endpoint;
    QString m_sid;
    QQueue<QByteArray> m_outgoing;
    quint64 m_generation = 0;
    int m_heartbeatMs = 45000;
    bool m_active = false, m_joined = false, m_pending = false;
};
