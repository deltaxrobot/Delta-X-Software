#ifndef SOCKETCONNECTIONMANAGER_H
#define SOCKETCONNECTIONMANAGER_H

#include <QTcpServer>
#include <QTimer>
#include <QTcpSocket>
#include <QImage>
#include <QBuffer>
#include <QMetaObject>
#include <QNetworkInterface>
#include <VariableManager.h>
#include <opencv2/opencv.hpp>
#include <QFile>
#include <QJsonObject>
#include <QJsonDocument>
#include <QByteArray>
#include <QJsonArray>
#include <QHash>
#include <QSet>
#include <QPointer>
#include <QElapsedTimer>
#include <QUrl>
#include <QDateTime>

#include "VisionTypes.h"

class SocketConnectionManager : public QObject
{
    Q_OBJECT

public:
    static constexpr int ControlPairingLifetimeMs = 120000;
    QTcpServer* Server = nullptr;
    QTcpServer* WebServer = nullptr;
    QTcpServer* BlocklyServer = nullptr;
    QList<QTcpSocket*> clients;
    QString hostAddress;
    int port;

    QString ProjectName = "project0";

    int imageSendingMethod = 0;
    QString indexPath = "Jogging.html";
    quint16 blocklyPort = 0;
    QString latestGscript;

    ~SocketConnectionManager();
    bool IsServerOpen();
    static QString printLocalIpAddresses();

public:
    SocketConnectionManager(const QString& address = "127.0.0.1", int port = 12345,
                            QObject* parent = nullptr, quint16 webPort = 5000,
                            const QString& webAddress = {});
    bool Connect(QString address = "127.0.0.1", int port = 8844);
    void setIndexFileName(const QString &fileName);
    QUrl controlUrl() const { return m_localWeb.url; }
    // Call on the socket thread. The phone listener never exposes the legacy APIs.
    QUrl enablePhoneControl(const QHostAddress& address);
    void disablePhoneControl();
    bool phoneControlActive() const { return !m_phoneWeb.url.isEmpty(); }
    // Call on the socket thread. Paired phones, oldest first, as {id, name,
    // address, paired} objects. The id identifies a phone, never its session.
    QJsonArray phoneControlDevices() const;
    // Call on the socket thread. Disconnects one paired phone.
    bool endPhoneSession(const QString& id);
    // Call on the socket thread. Only the latest unredeemed link remains valid.
    QUrl issueControlPairingLink(bool phone = false);
    static bool isPrivateWebAddress(const QHostAddress& address);

private:
    QByteArray visionSession;
    QString resolveIndexFile(const QString &fileName) const;
    bool extractAssignment(const QString &data, QString &varName, QString &value) const;
    void handleAssignment(const QString &varName, QString value);
    bool startBlocklyServer(quint16 startPort = 5050);

private slots:
    void newClientConnected();
    void newBlocklyClientConnected();

    void readFromClient();
    void processWebPostData(const QString& data);

public slots:
    void sendImageToImageClients(const QImage& image);
    void sendImageToImageClients(cv::Mat);
    void sendImageToExternalScript(cv::Mat input);
    void setVisionSession(const QByteArray& token);
    void sendVisionFrame(VisionFrame frame, int yoloConfidencePercent = -1, QJsonObject pickRules = {});
    void retireVisionFrame(quint64 frameId, quint64 requestId, int trackingId);
    void updateLatestGscript(const QString& script);
    void completeControlRequest(quint64 ticket, const QJsonObject& response);

signals:
    void variableChanged(const QString& varName, const QVariant& value);
    void objectUpdated(QString listName, QList<QStringList> list);
    void blobUpdated(QStringList blobs);
    void externalDetectionsReceived(VisionDetections detections);
    void externalVisionStatusChanged(bool connected, QString peer);
    void externalVisionFrameSent(quint64 frameId, quint64 requestId, int trackingId,
                                 qint64 payloadBytes);
    void externalVisionResultReceived(quint64 frameId, quint64 requestId, int trackingId,
                                      int objectCount, qint64 latencyMs);
    void externalVisionReplyIgnored(quint64 frameId, quint64 requestId, int trackingId, QString reason);
    void externalVisionProtocolError(QString peer, QString message);
    void externalVisionFrameFailed(int trackingId, quint64 frameId, quint64 requestId,
                                   QString reason);
    void remoteControlRejected(QString operation, QString reason);
    void gcodeReceived(QString gcode);
    void gscriptEditorReceived(QString gcode);
    void eventReceived(QString type, QString name, QString action);
    void controlRequest(quint64 ticket, const QJsonObject& request, qint64 deadlineNs, const QString& session);
    void controlSessionEnded(const QString& session);
    void controlPairingRedeemed(bool phone);
    // Phone access turned on or off, or a phone paired, disconnected or expired.
    void phoneControlChanged(bool active, const QJsonArray& devices);

private:
    void sendImageAsJson(cv::Mat mat);
    bool processDetectionJson(QTcpSocket* socket, const QByteArray& json,
                              bool requireFrameMetadata = false);
    void processClientPayload(QTcpSocket* socket, QByteArray data);
    bool writeVisionMessage(QTcpSocket* socket, QJsonObject metadata, const QByteArray& binary = {});
    bool registerExternalVisionClient(QTcpSocket* socket);
    void unregisterExternalVisionClient(QTcpSocket* socket);
    QString socketPeerName(const QTcpSocket* socket) const;
    static QString visionFrameKey(quint64 frameId, quint64 requestId, int trackingId);
    void reportExternalVisionError(QTcpSocket* socket, const QString& message);
    QHash<QTcpSocket*, QByteArray> clientBuffers;
    QSet<QTcpSocket*> externalVisionClients;
    QPointer<QTcpSocket> primaryExternalVisionClient;
    QTimer* visionReplyDeadline = nullptr;
    QString pendingVisionKey;
    QElapsedTimer visionRoundTrip;
    bool pendingVisionRetired = false;
    struct WebSession {
        qint64 expiry = 0;
        quint64 id = 0;
        QString name;
        QString address;
        QDateTime paired;
    };
    struct WebEndpoint {
        QUrl url;
        QString pairingCode;
        qint64 pairingExpiry = 0;
        QHash<QString, WebSession> sessions;
    };
    void pruneWebSessions(bool phone);
    void notifyPhoneControl();
    static QUrl startWebEndpoint(QTcpServer* server, const QHostAddress& address, quint16 port);
    void newWebClientConnected(QTcpServer* server, bool phone);
    QTcpServer* m_phoneServer = nullptr;
    QTimer* m_phoneExpiry = nullptr;
    quint64 m_webSessionId = 0;
    WebEndpoint m_localWeb;
    WebEndpoint m_phoneWeb;
    QElapsedTimer m_webClock;
    int m_webClients = 0;
    quint64 m_webTicket = 0;
    QHash<quint64, QPointer<QTcpSocket>> m_webRequests;
};

#endif // SOCKETCONNECTIONMANAGER_H
