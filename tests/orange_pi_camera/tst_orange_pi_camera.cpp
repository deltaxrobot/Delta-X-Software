#include <QtTest>
#include <QBuffer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrlQuery>
#include "OrangePiCameraClient.h"
#include "device/camera.h"

class CameraServer : public QTcpServer
{
public:
    QList<QByteArray> posts;
    QPointer<QTcpSocket> waiting;
    QList<QByteArray> packets;
    QByteArray acknowledgement = "OK"; // python-engineio uses uppercase.
    bool sendImages = true;
    bool corruptImage = false;
    int sessions = 0;

    CameraServer()
    {
        if (!listen(QHostAddress::LocalHost)) qFatal("Could not start mock server");
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (hasPendingConnections()) {
                auto* socket = nextPendingConnection();
                auto data = QSharedPointer<QByteArray>::create();
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, data] {
                    data->append(socket->readAll());
                    const auto end = data->indexOf("\r\n\r\n");
                    if (end < 0) return;
                    const auto header = data->left(end);
                    int length = 0;
                    for (const auto& line : header.split('\n'))
                        if (line.toLower().startsWith("content-length:"))
                            length = line.mid(15).trimmed().toInt();
                    if (data->size() < end + 4 + length) return;
                    disconnect(socket, &QTcpSocket::readyRead, this, nullptr);
                    const auto url = QUrl::fromEncoded(header.split(' ').at(1));
                    const auto body = data->mid(end + 4, length);
                    if (header.startsWith("GET")) {
                        if (!QUrlQuery(url).hasQueryItem("sid")) {
                            ++sessions;
                            reply(socket, "0{\"sid\":\"test\",\"pingInterval\":25000,\"pingTimeout\":20000}");
                        } else {
                            waiting = socket;
                            flush();
                        }
                    } else {
                        posts.append(body);
                        reply(socket, acknowledgement);
                        if (body == "40/nextjs,")
                            queue("40/nextjs,{\"sid\":\"namespace-test\"}");
                        if (body == "42/nextjs,[\"get_original_image\",\"\"]" && sendImages)
                            queue(imagePacket(corruptImage));
                    }
                });
            }
        });
    }
    QUrl endpoint() const { return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(serverPort())); }
    static QByteArray imagePacket(bool corrupt = false)
    {
        QImage image(80, 60, QImage::Format_RGB32);
        image.fill(Qt::green);
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "JPEG");
        QJsonObject object{{"image", corrupt ? QStringLiteral("invalid!!") : QString::fromLatin1(jpeg.toBase64())}};
        return "42/nextjs," + QJsonDocument(QJsonArray{"original_image", object}).toJson(QJsonDocument::Compact);
    }
    void queue(const QByteArray& packet) { packets.append(packet); flush(); }
    void flush()
    {
        if (!waiting || packets.isEmpty()) return;
        auto socket = waiting;
        waiting.clear();
        reply(socket, packets.takeFirst());
    }
    static void reply(QTcpSocket* socket, const QByteArray& body)
    {
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: "
                      + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        socket->disconnectFromHost();
    }
};

class OrangePiCameraTest : public QObject
{
    Q_OBJECT
private slots:
    void endpointValidation()
    {
        QVERIFY(OrangePiCameraClient::validEndpoint(QUrl("http://192.168.50.69:54321")));
        QVERIFY(OrangePiCameraClient::validEndpoint(QUrl("https://camera.local/")));
        for (const auto& value : {"file:///tmp/test", "http://host/path", "http://user:pass@host", "http://host/?query=1", "192.168.1.1"})
            QVERIFY(!OrangePiCameraClient::validEndpoint(QUrl(value)));
    }
    void imageAndHeartbeat_data()
    {
        QTest::addColumn<QByteArray>("acknowledgement");
        QTest::newRow("python-engineio") << QByteArray("OK");
        QTest::newRow("protocol-example") << QByteArray("ok");
    }
    void imageAndHeartbeat()
    {
        QFETCH(QByteArray, acknowledgement);
        CameraServer server;
        server.acknowledgement = acknowledgement;
        OrangePiCameraClient client;
        QSignalSpy frames(&client, &OrangePiCameraClient::frameReady);
        QSignalSpy errors(&client, &OrangePiCameraClient::failed);
        client.start(server.endpoint());
        QTRY_COMPARE(frames.size(), 1);
        QCOMPARE(qvariant_cast<QImage>(frames.first().first()).size(), QSize(80, 60));
        server.queue(QByteArray("42/nextjs,[\"detected_image\",{}]\x1e") + "2");
        QTRY_VERIFY(server.posts.contains("3"));
        QCOMPARE(errors.size(), 0);
        for (const auto& post : server.posts)
            QVERIFY(post == "3" || post == "40/nextjs," || post == "42/nextjs,[\"get_original_image\",\"\"]");
        client.stop();
    }
    void coalescesRequestsAndIgnoresUnsolicitedImages()
    {
        CameraServer server;
        server.sendImages = false;
        OrangePiCameraClient client;
        QSignalSpy frames(&client, &OrangePiCameraClient::frameReady);
        client.start(server.endpoint());
        QTRY_COMPARE(server.posts.size(), 2);
        for (int i = 0; i < 30; ++i) client.requestFrame();
        QTest::qWait(100);
        QCOMPARE(server.posts.size(), 2);
        server.queue(CameraServer::imagePacket() + '\x1e' + CameraServer::imagePacket());
        QTRY_COMPARE(frames.size(), 1);
        client.requestFrame();
        QTRY_COMPARE(server.posts.size(), 3);
        client.stop();
    }
    void invalidImageDisconnects()
    {
        CameraServer server;
        server.corruptImage = true;
        OrangePiCameraClient client;
        QSignalSpy errors(&client, &OrangePiCameraClient::failed);
        QSignalSpy frames(&client, &OrangePiCameraClient::frameReady);
        client.start(server.endpoint());
        QTRY_COMPARE(errors.size(), 1);
        QCOMPARE(frames.size(), 0);
    }
    void missingImageTimesOut()
    {
        CameraServer server;
        server.sendImages = false;
        OrangePiCameraClient client;
        QSignalSpy errors(&client, &OrangePiCameraClient::failed);
        client.start(server.endpoint());
        QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 1, 6500);
        QVERIFY(errors.first().first().toString().contains("no original image"));
    }
    void stopAndReconnect()
    {
        CameraServer oldServer, newServer;
        oldServer.sendImages = false;
        OrangePiCameraClient client;
        QSignalSpy frames(&client, &OrangePiCameraClient::frameReady);
        QSignalSpy errors(&client, &OrangePiCameraClient::failed);
        client.start(oldServer.endpoint());
        QTRY_COMPARE(oldServer.posts.size(), 2);
        client.stop();
        oldServer.queue(CameraServer::imagePacket());
        client.start(newServer.endpoint());
        QTRY_COMPARE(frames.size(), 1);
        QCOMPARE(errors.size(), 0);
        newServer.queue("1");
        QTRY_COMPARE(errors.size(), 1);
        client.start(newServer.endpoint());
        QTRY_COMPARE(frames.size(), 2);
        client.stop();
    }
    void oversizedResponseDisconnects()
    {
        CameraServer server;
        server.sendImages = false;
        OrangePiCameraClient client;
        QSignalSpy errors(&client, &OrangePiCameraClient::failed);
        client.start(server.endpoint());
        QTRY_COMPARE(server.posts.size(), 2);
        server.queue(QByteArray(17 * 1024 * 1024, 'x'));
        QTRY_COMPARE(errors.size(), 1);
        QVERIFY(errors.first().first().toString().contains("size limit"));
    }
    void cameraSourceIsolation()
    {
        CameraServer server;
        Camera camera;
        QSignalSpy preview(&camera, &Camera::RemotePreviewReady);
        QSignalSpy pipeline(&camera, &Camera::FrameCaptured);
        QSignalSpy snapshots(&camera, &Camera::StartedCapture);
        QSignalSpy industrial(&camera, &Camera::RequestCapture);
        QSignalSpy failures(&camera, &Camera::CaptureFailed);
        camera.OpenRemoteCamera(server.endpoint(), 123);
        QTRY_COMPARE(preview.size(), 1);
        QCOMPARE(preview.first().at(1).toInt(), 123);
        QCOMPARE(pipeline.size(), 0);
        camera.GetImageFromExternal(cv::Mat(10, 12, CV_8UC3));
        camera.CaptureAndDetect(77, 3);
        camera.CaptureAndDetect(0, 3);
        QCOMPARE(failures.size(), 2);
        QCOMPARE(pipeline.size(), 0);
        QCOMPARE(snapshots.size(), 0);
        QCOMPARE(industrial.size(), 0);
        server.sendImages = false;
        camera.GeneralCapture();
        QTRY_COMPARE(server.posts.size(), 3);
        camera.SetImages({cv::Mat(10, 12, CV_8UC3, cv::Scalar(1, 2, 3))});
        server.queue(CameraServer::imagePacket());
        camera.GeneralCapture();
        QCOMPARE(pipeline.size(), 1);
        QCOMPARE(snapshots.size(), 1);
        QTest::qWait(100);
        QCOMPARE(preview.size(), 1);
        camera.ReleaseCamera();
    }
    void liveReadOnly()
    {
        const QString endpoint = qEnvironmentVariable("DELTAX_ORANGE_PI_TEST_URL");
        if (endpoint.isEmpty()) QSKIP("Set DELTAX_ORANGE_PI_TEST_URL for opt-in read-only hardware verification");
        QThread worker;
        auto* camera = new Camera;
        camera->moveToThread(&worker);
        connect(&worker, &QThread::finished, camera, &QObject::deleteLater);
        QSignalSpy frames(camera, &Camera::RemotePreviewReady);
        QSignalSpy errors(camera, &Camera::RemoteCameraFailed);
        QSignalSpy pipeline(camera, &Camera::FrameCaptured);
        QSignalSpy industrial(camera, &Camera::RequestCapture);
        worker.start();
        QMetaObject::invokeMethod(camera, [camera, endpoint] { camera->OpenRemoteCamera(QUrl(endpoint), 1); });
        QElapsedTimer elapsed;
        elapsed.start();
        while (frames.size() < 5 && errors.isEmpty() && elapsed.elapsed() < 14000) {
            QTest::qWait(800);
            QMetaObject::invokeMethod(camera, &Camera::GeneralCapture);
        }
        QMetaObject::invokeMethod(camera, &Camera::ReleaseCamera, Qt::BlockingQueuedConnection);
        worker.quit();
        QVERIFY(worker.wait(3000));
        QVERIFY2(errors.isEmpty(), errors.isEmpty() ? "" : qPrintable(errors.first().first().toString()));
        QVERIFY(frames.size() >= 5);
        QCOMPARE(pipeline.size(), 0);
        QCOMPARE(industrial.size(), 0);
        const auto image = qvariant_cast<QImage>(frames.first().first());
        qInfo() << "Read-only Orange Pi preview:" << frames.size() << "frames," << image.size();
    }
};
QTEST_MAIN(OrangePiCameraTest)
#include "tst_orange_pi_camera.moc"
