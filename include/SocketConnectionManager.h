#ifndef SOCKETCONNECTIONMANAGER_H
#define SOCKETCONNECTIONMANAGER_H

#include <QTcpServer>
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
#include <QReadWriteLock>

#include "VisionTypes.h"
#include "WebControlServer.h"
#include "SocketControlApi.h"

class SocketConnectionManager : public QObject
{
    Q_OBJECT

public:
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
    struct Endpoint { QString host; quint16 visionPort = 0; };
    Endpoint endpoint() const { QReadLocker lock(&endpointLock); return endpointSnapshot; }
    static QString printLocalIpAddresses();
    static QList<QPair<QString, QString>> webControlAddresses();

public:
    SocketConnectionManager(const QString& address = "127.0.0.1", int port = 12345, QObject* parent = nullptr);
    bool Connect(QString address = "127.0.0.1", int port = 8844);
    void setIndexFileName(const QString &fileName);
    WebControlServer* webControl() const { return m_webControl; }
    SocketControlApi* socketApi() const { return m_socketApi; }

private:
    void attachHttpClient(QTcpSocket* socket, bool blockly);
    void respondHttp(QTcpSocket* socket, int status, const QByteArray& body,
                     const QByteArray& contentType = "text/plain; charset=utf-8");
    QString resolveIndexFile(const QString &fileName) const;
    bool extractAssignment(const QString &data, QString &varName, QString &value) const;
    void handleAssignment(const QString &varName, QString value);
    bool startBlocklyServer(quint16 startPort = 5050);
    void reportWebControl(const QString& error = {});

private slots:
    void newClientConnected();
    void newWebClientConnected();
    void newBlocklyClientConnected();

    void readFromClient();
    void processWebPostData(const QString& data);

public slots:
    void configureSocketAccess(bool lan, QString mode, QString address = {});
    void openWebControl();
    void openWebControlPairing();
    void configureWebControl(bool lan);
    void setWebControlHost(QString host);
    void resetWebAccess();
    void setImageSendingMethod(int method);
    void shutdown();
    void sendImageToImageClients(const QImage& image);
    void sendImageToImageClients(cv::Mat);
    void sendImageToExternalScript(cv::Mat input);
    void sendVisionFrame(VisionFrame frame);
    void updateLatestGscript(const QString& script);

signals:
    void socketAccessChanged(QString error);
    void webControlReady(QUrl url, QString error);
    void variableChanged(const QString& varName, const QVariant& value);
    void objectUpdated(QString listName, QList<QStringList> list);
    void blobUpdated(QStringList blobs);
    void externalDetectionsReceived(VisionDetections detections);
    void externalVisionStatusChanged(bool connected, QString peer);
    void externalVisionFrameSent(quint64 frameId, quint64 requestId, int trackingId,
                                 qint64 payloadBytes);
    void externalVisionResultReceived(quint64 frameId, quint64 requestId, int trackingId,
                                      int objectCount, qint64 latencyMs);
    void externalVisionProtocolError(QString peer, QString message);
    void externalVisionFrameFailed(int trackingId, quint64 frameId, quint64 requestId,
                                   QString reason);
    void remoteControlRejected(QString operation, QString reason);
    void gcodeReceived(QString gcode);
    void gscriptEditorReceived(QString gcode);
    void eventReceived(QString type, QString name, QString action);

private:
    WebControlServer* m_webControl = nullptr;
    SocketControlApi* m_socketApi = nullptr;
    QString m_webAdvertisedHost;
    mutable QReadWriteLock endpointLock;
    Endpoint endpointSnapshot;
    void sendImageAsJson(cv::Mat mat);
    bool processDetectionJson(QTcpSocket* socket, const QByteArray& json,
                              bool requireFrameMetadata = false);
    void processClientPayload(QTcpSocket* socket, QByteArray data);
    bool writeFramedJson(QTcpSocket* socket, const QJsonObject& object);
    bool registerExternalVisionClient(QTcpSocket* socket, const QString& protocol);
    void unregisterExternalVisionClient(QTcpSocket* socket);
    QString socketPeerName(const QTcpSocket* socket) const;
    static QString visionFrameKey(quint64 frameId, quint64 requestId, int trackingId);
    void reportExternalVisionError(QTcpSocket* socket, const QString& message);
    QHash<QTcpSocket*, QByteArray> clientBuffers;
    QSet<QTcpSocket*> externalVisionClients;
    QPointer<QTcpSocket> primaryExternalVisionClient;
    QElapsedTimer externalVisionClock;
    QHash<QString, qint64> pendingVisionFrames;
};

#endif // SOCKETCONNECTIONMANAGER_H
