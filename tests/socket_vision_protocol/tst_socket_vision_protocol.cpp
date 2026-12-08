#include <QtTest>
#include <opencv2/imgcodecs.hpp>
#include <QTcpSocket>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QProcess>

#include "SocketConnectionManager.h"

namespace {
QByteArray framed(const QJsonObject& object)
{
    const QByteArray payload = QJsonDocument(object).toJson(QJsonDocument::Compact);
    return "DXV2 " + QByteArray::number(payload.size()) + " 0\n" + payload;
}

QJsonObject detections(quint64 frameId, quint64 requestId, int trackingId)
{
    QJsonObject item;
    item.insert("type", 2);
    item.insert("x", 12.5);
    item.insert("y", 31.25);
    item.insert("w", 10.0);
    item.insert("h", 20.0);
    item.insert("angle", 45.0);
    item.insert("confidence", 0.93);
    item.insert("label", "product-A");
    item.insert("externalId", "det-7");

    QJsonObject root;
    root.insert("type", "objects");
    root.insert("protocol", "DXV2");
    root.insert("schemaVersion", 2);
    root.insert("coordinateSpace", "image");
    root.insert("frameId", QString::number(frameId));
    root.insert("requestId", QString::number(requestId));
    root.insert("trackingId", trackingId);
    root.insert("list", QJsonArray{item});
    return root;
}

void registerDetector(SocketConnectionManager& manager, QTcpSocket& socket,
                      QByteArray hello = "ExternalVision DXV2\n")
{
    QSignalSpy registered(&manager, &SocketConnectionManager::externalVisionStatusChanged);
    socket.write(hello);
    QTRY_COMPARE_WITH_TIMEOUT(registered.size(), 1, 2000);
}

void sendFrame(SocketConnectionManager& manager, quint64 frameId, quint64 requestId, int target)
{
    VisionFrame frame;
    frame.frameId = frameId;
    frame.requestId = requestId;
    frame.trackingId = target;
    frame.image = cv::Mat::zeros(8, 12, CV_8UC3);
    manager.sendVisionFrame(frame);
}

}

class SocketVisionProtocolTest : public QObject
{
    Q_OBJECT

private slots:
    void splitPrefixAndPayloadAreReassembled();
    void coalescedFramesRemainSeparate();
    void framedMessageRequiresCorrelationMetadata();
    void previewReplyMustUseUncorrelatedRequestId();
    void outgoingFrameUsesCorrelatedDxv2();
    void retiredFramesAndErrorsReleaseExactlyOneSlot();
    void stalledWorkerDisconnectsAndNewSessionStartsClean();
    void frameSendFailsWithoutDetector();
    void secondDetectorIsRejected();
    void unsupportedVersionAndUnexpectedResultBodyAreRejected();
    void pythonYoloReconnectsAndKeepsFrameIdentity();
    void legacyRemoteExecutionIsDisabledByDefault();
    void webControlRejectsUnpairedAndCrossOriginRequests();
    void webControlPairsOnceAndRevokesSession();
    void webControlReassemblesBodyAndReturnsServiceResult();
    void webControlPhoneListenerIsExplicitAndIsolated();
    void webControlListsAndDisconnectsPhones();
    void feederServesTabletAssetsWithoutPairing();
};

namespace {
QByteArray webRequest(const QUrl& endpoint, const QByteArray& path, const QByteArray& body,
                      const QByteArray& cookie = {}, const QByteArray& origin = {})
{
    return "POST /api/v1/" + path + " HTTP/1.1\r\nHost: " +
           endpoint.authority().toLatin1() + "\r\nContent-Type: application/json" +
           (cookie.isEmpty() ? QByteArray() : "\r\nCookie: " + cookie) +
           (origin.isEmpty() ? QByteArray() : "\r\nOrigin: " + origin) +
           "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
}

QByteArray webRequest(const SocketConnectionManager& manager, const QByteArray& path, const QByteArray& body,
                      const QByteArray& cookie = {}, const QByteArray& origin = {})
{
    return webRequest(manager.controlUrl(), path, body, cookie, origin);
}

QByteArray webExchange(const QUrl& endpoint, const QByteArray& request)
{
    QTcpSocket peer;
    peer.connectToHost(QHostAddress(endpoint.host()), endpoint.port());
    if (!peer.waitForConnected(1000)) return {};
    peer.write(request);
    QElapsedTimer clock;
    clock.start();
    while (peer.state() != QAbstractSocket::UnconnectedState && clock.elapsed() < 1500)
        QTest::qWait(5);
    return peer.readAll();
}

QByteArray webExchange(const SocketConnectionManager& manager, const QByteArray& request)
{
    return webExchange(manager.controlUrl(), request);
}

QByteArray pairingBody(SocketConnectionManager& manager, bool phone = false)
{
    const auto fragment = manager.issueControlPairingLink(phone).fragment();
    return QJsonDocument(QJsonObject{{"code", fragment.mid(5)}}).toJson(QJsonDocument::Compact);
}

QByteArray sessionCookie(const QByteArray& response)
{
    for (auto field : response.split('\n')) {
        if (field.startsWith("Set-Cookie: ")) return field.mid(12).split(';').value(0);
    }
    return {};
}
}

void SocketVisionProtocolTest::webControlRejectsUnpairedAndCrossOriginRequests()
{
    SocketConnectionManager manager("127.0.0.1", 0, nullptr, 0);
    QVERIFY(manager.WebServer->isListening());
    QSignalSpy service(&manager, &SocketConnectionManager::controlRequest);
    const auto response = webExchange(manager, webRequest(manager, "control", R"({"op":"status"})"));
    QVERIFY(response.startsWith("HTTP/1.1 401"));
    const auto body = pairingBody(manager);
    const auto crossOrigin = webExchange(manager, webRequest(manager, "pair", body, {}, "http://other.invalid"));
    QVERIFY(crossOrigin.startsWith("HTTP/1.1 403"));
    QVERIFY(!crossOrigin.contains("Access-Control-Allow-Origin"));
    QVERIFY(!crossOrigin.contains("Set-Cookie:"));
    QCOMPARE(service.count(), 0);
}

void SocketVisionProtocolTest::feederServesTabletAssetsWithoutPairing()
{
    SocketConnectionManager manager("127.0.0.1", 0, nullptr, 0);
    QVERIFY(manager.WebServer->isListening());
    QSignalSpy requests(&manager, &SocketConnectionManager::controlRequest);
    const auto get = [&](const QByteArray& path) {
        return webExchange(manager, "GET " + path + " HTTP/1.1\r\nHost: " +
                           manager.controlUrl().authority().toLatin1() + "\r\n\r\n");
    };
    const auto chooser = get("/");
    QVERIFY(chooser.startsWith("HTTP/1.1 200"));
    QVERIFY(chooser.contains("id=\"robot-tool\""));
    QVERIFY(chooser.contains("id=\"feeder-tool\""));
    QVERIFY(!chooser.contains("Set-Cookie:"));
    const auto redirect = get("/feeder");
    QVERIFY(redirect.startsWith("HTTP/1.1 308"));
    QVERIFY(redirect.contains("Location: /feeder/"));
    const auto page = get("/feeder/");
    QVERIFY(page.startsWith("HTTP/1.1 200"));
    QVERIFY(page.contains("Content-Type: text/html"));
    QVERIFY(page.contains("Content-Security-Policy: default-src 'none'"));
    QVERIFY(page.contains("Feeder tray"));
    QVERIFY(!page.contains("Set-Cookie:"));
    const auto script = get("/feeder/feeder.js");
    QVERIFY(script.startsWith("HTTP/1.1 200"));
    QVERIFY(script.contains("Content-Type: application/javascript"));
    QVERIFY(script.contains("function partAt"));
    const auto style = get("/feeder/feeder.css");
    QVERIFY(style.startsWith("HTTP/1.1 200"));
    QVERIFY(style.contains("Content-Type: text/css"));
    QVERIFY(chooser.contains("/web/control-theme.css"));
    QVERIFY(style.contains("control-theme.css"));
    const auto theme = get("/web/control-theme.css");
    QVERIFY(theme.startsWith("HTTP/1.1 200"));
    QVERIFY(theme.contains("Content-Type: text/css"));
    QVERIFY(theme.contains("prefers-color-scheme: dark"));
    for (const QByteArray& path : {QByteArray("/feeder/feeder-physics.mjs"),
                                  QByteArray("/feeder/feeder-view.mjs"),
                                  QByteArray("/feeder/vendor/cannon-es-0.20.0.mjs")}) {
        const auto dependency = get(path);
        QVERIFY(dependency.startsWith("HTTP/1.1 200"));
        QVERIFY(dependency.contains("Content-Type: application/javascript"));
    }
    QVERIFY(get("/feeder/vendor/Cannon-LICENSE.txt").startsWith("HTTP/1.1 200"));
    QVERIFY(get("/feeder/missing.js").startsWith("HTTP/1.1 404"));
    QVERIFY(webExchange(manager, webRequest(manager, "control", "{}")).startsWith("HTTP/1.1 401"));
    QCOMPARE(requests.count(), 0);
}

void SocketVisionProtocolTest::webControlPairsOnceAndRevokesSession()
{
    SocketConnectionManager manager("127.0.0.1", 0, nullptr, 0);
    QSignalSpy revoked(&manager, &SocketConnectionManager::controlSessionEnded);
    QSignalSpy requests(&manager, &SocketConnectionManager::controlRequest);
    QSignalSpy paired(&manager, &SocketConnectionManager::controlPairingRedeemed);
    const auto oldCode = pairingBody(manager);
    const auto code = pairingBody(manager);
    QVERIFY(webExchange(manager, webRequest(manager, "pair", oldCode)).startsWith("HTTP/1.1 401"));
    const auto response = webExchange(manager, webRequest(manager, "pair", code));
    QVERIFY(response.startsWith("HTTP/1.1 200"));
    QVERIFY(response.contains("HttpOnly; SameSite=Strict; Max-Age=1800"));
    const auto cookie = sessionCookie(response);
    QVERIFY(cookie.startsWith("DeltaWeb_"));
    QCOMPARE(paired.count(), 1);
    QCOMPARE(requests.count(), 0); // Pairing never dispatches device control.
    QVERIFY(webExchange(manager, webRequest(manager, "pair", code)).startsWith("HTTP/1.1 401"));
    QVERIFY(webExchange(manager, webRequest(manager, "session/end", "{}", cookie)).contains("Max-Age=0"));
    QCOMPARE(revoked.count(), 1);
    QVERIFY(webExchange(manager, webRequest(manager, "control", R"({"op":"status"})", cookie))
                .startsWith("HTTP/1.1 401"));
}

void SocketVisionProtocolTest::webControlReassemblesBodyAndReturnsServiceResult()
{
    SocketConnectionManager manager("127.0.0.1", 0, nullptr, 0);
    QVERIFY(manager.WebServer->isListening());
    const auto cookie = sessionCookie(webExchange(manager, webRequest(manager, "pair", pairingBody(manager))));
    QVERIFY(!cookie.isEmpty());
    QSignalSpy service(&manager, &SocketConnectionManager::controlRequest);
    connect(&manager, &SocketConnectionManager::controlRequest, &manager,
            [&manager](quint64 ticket, const QJsonObject& request, qint64, const QString&) {
        manager.completeControlRequest(ticket, {{"version", 1}, {"id", request.value("id")},
                                                {"ok", true}, {"result", QJsonObject{{"cell", "Ready"}}}});
    });
    QTcpSocket peer;
    peer.connectToHost(QHostAddress::LocalHost, manager.controlUrl().port());
    QVERIFY(peer.waitForConnected(1000));
    const auto wire = webRequest(manager, "control", R"({"op":"status","id":"read-1"})", cookie);
    peer.write(wire.left(wire.size() - 5));
    QTest::qWait(25);
    QCOMPARE(service.count(), 0);
    peer.write(wire.right(5));
    QTRY_COMPARE(service.count(), 1);
    QTRY_VERIFY(peer.bytesAvailable() > 0);
    const auto response = peer.readAll();
    QVERIFY(response.startsWith("HTTP/1.1 200"));
    const auto json = QJsonDocument::fromJson(response.mid(response.indexOf("\r\n\r\n") + 4)).object();
    QCOMPARE(json.value("id").toString(), QString("read-1"));
    QCOMPARE(json.value("result").toObject().value("cell").toString(), QString("Ready"));
}

void SocketVisionProtocolTest::webControlPhoneListenerIsExplicitAndIsolated()
{
    SocketConnectionManager manager("127.0.0.1", 0, nullptr, 0);
    const QUrl local = manager.controlUrl();
    QVERIFY(!local.isEmpty());
    QVERIFY(!manager.phoneControlActive());
    QVERIFY(!manager.issueControlPairingLink().isEmpty());
    QVERIFY(!manager.phoneControlActive());
    QVERIFY(manager.issueControlPairingLink(true).isEmpty());
    QVERIFY(manager.enablePhoneControl(QHostAddress(QHostAddress::AnyIPv4)).isEmpty());
    QVERIFY(manager.enablePhoneControl(QHostAddress("203.0.113.10")).isEmpty());
    QHostAddress address;
    for (const auto& localAddress : QNetworkInterface::allAddresses()) {
        if (SocketConnectionManager::isPrivateWebAddress(localAddress)) {
            address = localAddress;
            break;
        }
    }
    if (address.isNull())
        QSKIP("No private IPv4 address available for a LAN listener");

    QSignalSpy paired(&manager, &SocketConnectionManager::controlPairingRedeemed);
    QSignalSpy ended(&manager, &SocketConnectionManager::controlSessionEnded);
    QSignalSpy requests(&manager, &SocketConnectionManager::controlRequest);
    const auto phone = manager.enablePhoneControl(address);
    QVERIFY(!phone.isEmpty());
    QVERIFY(manager.phoneControlActive());
    QCOMPARE(QHostAddress(phone.host()), address);
    QCOMPARE(manager.controlUrl(), local);
    QCOMPARE(manager.enablePhoneControl(address), phone);
    const auto feeder = webExchange(phone, "GET /feeder/ HTTP/1.1\r\nHost: " +
                                    phone.authority().toLatin1() + "\r\n\r\n");
    QVERIFY(feeder.startsWith("HTTP/1.1 200"));
    QVERIFY(feeder.contains("Feeder tray"));
    QVERIFY(!feeder.contains("Set-Cookie:"));
    const auto phoneCode = pairingBody(manager, true);
    const auto desktopCode = pairingBody(manager);
    QVERIFY(webExchange(phone, webRequest(phone, "pair", desktopCode)).startsWith("HTTP/1.1 401"));
    QVERIFY(webExchange(local, webRequest(local, "pair", phoneCode)).startsWith("HTTP/1.1 401"));
    const auto phoneCookie = sessionCookie(webExchange(phone, webRequest(phone, "pair", phoneCode)));
    QVERIFY(!phoneCookie.isEmpty());
    QCOMPARE(paired.count(), 1);
    QCOMPARE(paired.first().at(0).toBool(), true);
    QVERIFY(webExchange(phone, webRequest(phone, "pair", phoneCode)).startsWith("HTTP/1.1 401"));
    const auto desktopCookie = sessionCookie(webExchange(local, webRequest(local, "pair", desktopCode)));
    QVERIFY(!desktopCookie.isEmpty());
    QCOMPARE(paired.count(), 2);
    QCOMPARE(paired.last().at(0).toBool(), false);
    QCOMPARE(requests.count(), 0);

    manager.disablePhoneControl();
    QVERIFY(!manager.phoneControlActive());
    QVERIFY(manager.issueControlPairingLink(true).isEmpty());
    QCOMPARE(ended.count(), 1);
    QCOMPARE(manager.controlUrl(), local);
    QVERIFY(webExchange(local, webRequest(local, "session/end", "{}", desktopCookie)).contains("Max-Age=0"));
    QCOMPARE(ended.count(), 2);
}

void SocketVisionProtocolTest::webControlListsAndDisconnectsPhones()
{
    SocketConnectionManager manager("127.0.0.1", 0, nullptr, 0);
    QHostAddress address;
    for (const auto& localAddress : QNetworkInterface::allAddresses()) {
        if (SocketConnectionManager::isPrivateWebAddress(localAddress)) {
            address = localAddress;
            break;
        }
    }
    if (address.isNull())
        QSKIP("No private IPv4 address available for a LAN listener");

    QSignalSpy changed(&manager, &SocketConnectionManager::phoneControlChanged);
    QSignalSpy ended(&manager, &SocketConnectionManager::controlSessionEnded);
    const auto phone = manager.enablePhoneControl(address);
    QVERIFY(!phone.isEmpty());
    QCOMPARE(changed.count(), 1);
    QCOMPARE(changed.last().at(0).toBool(), true);
    QVERIFY(changed.last().at(1).toJsonArray().isEmpty());

    const auto pairAs = [&](const QByteArray& agent) {
        auto request = webRequest(phone, "pair", pairingBody(manager, true));
        request.replace("\r\nContent-Type:", "\r\nUser-Agent: " + agent + "\r\nContent-Type:");
        return sessionCookie(webExchange(phone, request));
    };
    const auto first = pairAs("Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X)");
    const auto second = pairAs("Mozilla/5.0 (Linux; Android 15; Pixel 9)");
    QVERIFY(!first.isEmpty() && !second.isEmpty());
    QCOMPARE(changed.count(), 3);
    const auto devices = manager.phoneControlDevices();
    QCOMPARE(devices, changed.last().at(1).toJsonArray());
    QCOMPARE(devices.size(), 2);
    QCOMPARE(devices.at(0).toObject().value("name").toString(), QString("iPhone"));
    QCOMPARE(devices.at(1).toObject().value("name").toString(), QString("Android"));
    QCOMPARE(devices.at(0).toObject().value("address").toString(), address.toString());
    QVERIFY(QDateTime::fromString(devices.at(0).toObject().value("paired").toString(), Qt::ISODate).isValid());
    const auto firstId = devices.at(0).toObject().value("id").toString();
    QVERIFY(!first.contains(firstId.toLatin1() + ';'));

    QVERIFY(!manager.endPhoneSession("unknown"));
    QVERIFY(manager.endPhoneSession(firstId));
    QVERIFY(!manager.endPhoneSession(firstId));
    QCOMPARE(ended.count(), 1);
    QCOMPARE(changed.count(), 4);
    QCOMPARE(manager.phoneControlDevices().size(), 1);
    QCOMPARE(manager.phoneControlDevices().at(0).toObject().value("name").toString(), QString("Android"));
    QVERIFY(webExchange(phone, webRequest(phone, "control", R"({"op":"status"})", first))
                .startsWith("HTTP/1.1 401"));
    QVERIFY(manager.phoneControlActive());

    QVERIFY(webExchange(phone, webRequest(phone, "session/end", "{}", second)).contains("Max-Age=0"));
    QCOMPARE(changed.count(), 5);
    QVERIFY(changed.last().at(1).toJsonArray().isEmpty());
    manager.disablePhoneControl();
    QCOMPARE(changed.count(), 6);
    QCOMPARE(changed.last().at(0).toBool(), false);
    manager.disablePhoneControl();
    QCOMPARE(changed.count(), 6);
}

void SocketVisionProtocolTest::splitPrefixAndPayloadAreReassembled()
{
    SocketConnectionManager manager("127.0.0.1", 0);
    QVERIFY(manager.Server->isListening());
    QSignalSpy spy(&manager, &SocketConnectionManager::externalDetectionsReceived);

    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(client.waitForConnected(2000));
    QTRY_VERIFY(client.bytesAvailable() > 0);
    client.readAll();

    registerDetector(manager, client);
    sendFrame(manager, 41, 9001, 2);
    auto reply = detections(41, 9001, 2);
    auto item = reply.value("list").toArray().first().toObject();
    const QPolygonF quad{{6, 9}, {14, 4}, {18, 12}, {10, 17}};
    QJsonArray corners;
    for (const auto& point : quad)
        corners.append(QJsonArray{point.x(), point.y()});
    item.insert("corners", corners);
    item.insert("heading", QJsonObject{{"tail", QJsonArray{11, 15}}, {"head", QJsonArray{11, 5}}});
    reply.insert("list", QJsonArray{item});
    auto excluded = item;
    excluded.remove("corners");
    excluded.insert("outline", QJsonArray{QJsonArray{4, 6}, QJsonArray{9, 7}, QJsonArray{5, 11}});
    excluded.insert("reason", "Hole unclear");
    reply.insert("measurementRejected", QJsonArray{excluded});
    const QByteArray wire = framed(reply);
    client.write(wire.left(3));
    QVERIFY(client.waitForBytesWritten(1000));
    QTest::qWait(10);
    QCOMPARE(spy.count(), 0);
    client.write(wire.mid(3, 11));
    QVERIFY(client.waitForBytesWritten(1000));
    client.write(wire.mid(14));
    QVERIFY(client.waitForBytesWritten(1000));

    QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
    const VisionDetections result = qvariant_cast<VisionDetections>(spy.takeFirst().at(0));
    QCOMPARE(result.frameId, quint64(41));
    QCOMPARE(result.requestId, quint64(9001));
    QCOMPARE(result.trackingId, 2);
    QCOMPARE(result.objects.size(), 1);
    QCOMPARE(result.objects.first().confidence, 0.93);
    QCOMPARE(result.previewRejected.size(), 1);
    QCOMPARE(result.previewRejected.first().rejectionReason, QStringLiteral("Hole unclear"));
    QCOMPARE(result.previewRejected.first().imageCorners.size(), 3);
    QCOMPARE(result.objects.first().imageCorners, quad);
    QVERIFY(result.objects.first().angleDirected);
    QCOMPARE(result.objects.first().imageHeading, QLineF(11, 15, 11, 5));
    QCOMPARE(result.objects.first().angle, 270.0);
    QCOMPARE(result.objects.first().label, QStringLiteral("product-A"));
    QCOMPARE(result.objects.first().externalId, QStringLiteral("det-7"));
}

void SocketVisionProtocolTest::coalescedFramesRemainSeparate()
{
    SocketConnectionManager manager("127.0.0.1", 0);
    QSignalSpy spy(&manager, &SocketConnectionManager::externalDetectionsReceived);
    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(client.waitForConnected(2000));
    QTRY_VERIFY(client.bytesAvailable() > 0);
    client.readAll();

    registerDetector(manager, client);
    sendFrame(manager, 52, 102, 0);
    QSignalSpy ignored(&manager, &SocketConnectionManager::externalVisionReplyIgnored);
    QSignalSpy activity(&manager, &SocketConnectionManager::externalVisionResultReceived);
    const auto reply = framed(detections(52, 102, 0));
    client.write(framed(detections(51, 101, 0)) + reply + reply);
    QTRY_COMPARE(ignored.count(), 2);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(activity.count(), 1);
    QCOMPARE(qvariant_cast<VisionDetections>(spy.first().at(0)).frameId, quint64(52));
}

void SocketVisionProtocolTest::framedMessageRequiresCorrelationMetadata()
{
    SocketConnectionManager manager("127.0.0.1", 0);
    QSignalSpy exactSpy(&manager, &SocketConnectionManager::externalDetectionsReceived);
    QSignalSpy legacySpy(&manager, &SocketConnectionManager::blobUpdated);
    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(client.waitForConnected(2000));
    QTRY_VERIFY(client.bytesAvailable() > 0);
    client.readAll();

    registerDetector(manager, client);
    QJsonObject missingMetadata = detections(60, 200, 1);
    missingMetadata.remove("requestId");
    client.write(framed(missingMetadata));
    QVERIFY(client.waitForBytesWritten(1000));
    QTest::qWait(100);
    QCOMPARE(exactSpy.count(), 0);
    QCOMPARE(legacySpy.count(), 0);
}

void SocketVisionProtocolTest::previewReplyMustUseUncorrelatedRequestId()
{
    SocketConnectionManager manager("127.0.0.1", 0);
    QSignalSpy received(&manager, &SocketConnectionManager::externalDetectionsReceived);
    QSignalSpy legacy(&manager, &SocketConnectionManager::blobUpdated);
    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(client.waitForConnected(2000));
    QTRY_VERIFY(client.bytesAvailable() > 0);
    client.readAll();

    registerDetector(manager, client);
    sendFrame(manager, 61, 0, -1);
    auto reply = detections(61, 0, -1);
    reply.insert("previewRejected", reply.value("list"));
    reply.insert("list", QJsonArray{});
    QSignalSpy activity(&manager, &SocketConnectionManager::externalVisionResultReceived);
    client.write(framed(reply));
    QVERIFY(client.waitForBytesWritten(1000));
    QTRY_COMPARE(received.size(), 1);
    const auto preview = qvariant_cast<VisionDetections>(received.first().at(0));
    QCOMPARE(preview.trackingId, -1);
    QCOMPARE(preview.requestId, quint64(0));
    QVERIFY(preview.objects.isEmpty());
    QCOMPARE(preview.previewRejected.size(), 1);
    QCOMPARE(preview.previewRejected.first().label, QStringLiteral("product-A"));
    QCOMPARE(preview.previewRejected.first().confidence, 0.93);
    QCOMPARE(activity.size(), 1);
    QCOMPARE(activity.first().at(3).toInt(), 0);
    client.write(framed(detections(62, 100, -1)));
    QVERIFY(client.waitForBytesWritten(1000));
    QTest::qWait(100);
    QCOMPARE(received.size(), 1);
    QCOMPARE(legacy.size(), 0);
    sendFrame(manager, 64, 101, VisionFrame::DetectionRequest);
    client.write(framed(detections(63, 0, VisionFrame::DetectionRequest)) +
                 framed(detections(64, 101, VisionFrame::DetectionRequest)));
    QVERIFY(client.waitForBytesWritten(1000));
    QTRY_COMPARE(received.size(), 2);
    const auto list = qvariant_cast<VisionDetections>(received.last().at(0));
    QCOMPARE(list.trackingId, VisionFrame::DetectionRequest);
    QCOMPARE(list.requestId, quint64(101));
    QCOMPARE(legacy.size(), 0);
}

void SocketVisionProtocolTest::outgoingFrameUsesCorrelatedDxv2()
{
    SocketConnectionManager manager("127.0.0.1", 0);
    QSignalSpy statusSpy(&manager, &SocketConnectionManager::externalVisionStatusChanged);
    QSignalSpy sentSpy(&manager, &SocketConnectionManager::externalVisionFrameSent);
    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(client.waitForConnected(2000));
    QTRY_VERIFY(client.bytesAvailable() > 0);
    client.readAll();
    client.write("ExternalVision DXV2\n");
    QVERIFY(client.waitForBytesWritten(1000));
    QTRY_COMPARE_WITH_TIMEOUT(statusSpy.count(), 1, 2000);

    QTRY_VERIFY(client.bytesAvailable() > 0);
    const QByteArray ready = client.readAll();
    QVERIFY(ready.contains("\"type\":\"ready\""));

    VisionFrame frame;
    frame.frameId = 81;
    frame.requestId = 7001;
    frame.trackingId = 3;
    frame.source = QStringLiteral("test");
    frame.image = cv::Mat::zeros(8, 12, CV_8UC3);
    manager.sendVisionFrame(frame);

    QTRY_COMPARE_WITH_TIMEOUT(sentSpy.count(), 1, 2000);
    QTRY_VERIFY(client.bytesAvailable() > 0);
    const QByteArray wire = client.readAll();
    const int newline = wire.indexOf('\n');
    QVERIFY(newline > 5);
    QVERIFY(wire.left(newline).startsWith("DXV2 "));
    const auto sizes = wire.left(newline).split(' ');
    QCOMPARE(sizes.size(), 3);
    const int jsonSize = sizes[1].toInt();
    const int jpegSize = sizes[2].toInt();
    QCOMPARE(wire.size(), newline + 1 + jsonSize + jpegSize);
    const auto jpeg = wire.right(jpegSize);
    QVERIFY(jpeg.startsWith(QByteArray::fromHex("ffd8")));
    const auto decoded = cv::imdecode(std::vector<uchar>(jpeg.begin(), jpeg.end()), cv::IMREAD_COLOR);
    QCOMPARE(decoded.cols, 12);
    QCOMPARE(decoded.rows, 8);
    const QJsonObject image = QJsonDocument::fromJson(wire.mid(newline + 1, jsonSize)).object();
    QVERIFY(!image.contains("payload"));
    QCOMPARE(image.value("schemaVersion").toInt(), 2);
    QCOMPARE(image.value("type").toString(), QStringLiteral("image"));
    QCOMPARE(image.value("protocol").toString(), QStringLiteral("DXV2"));
    QCOMPARE(image.value("frameId").toString(), QStringLiteral("81"));
    QCOMPARE(image.value("requestId").toString(), QStringLiteral("7001"));
    QCOMPARE(image.value("trackingId").toInt(), 3);
}

void SocketVisionProtocolTest::retiredFramesAndErrorsReleaseExactlyOneSlot()
{
    SocketConnectionManager manager("127.0.0.1", 0);
    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(client.waitForConnected(2000));
    registerDetector(manager, client);
    QSignalSpy ignored(&manager, &SocketConnectionManager::externalVisionReplyIgnored);
    QSignalSpy failed(&manager, &SocketConnectionManager::externalVisionFrameFailed);
    QSignalSpy results(&manager, &SocketConnectionManager::externalDetectionsReceived);
    QSignalSpy sent(&manager, &SocketConnectionManager::externalVisionFrameSent);
    sendFrame(manager, 1, 0, -1);
    manager.retireVisionFrame(1, 0, -1);
    sendFrame(manager, 2, 0, -1);
    QCOMPARE(sent.size(), 1);
    QCOMPARE(failed.size(), 1);
    client.write(framed(detections(1, 0, -1)));
    QTRY_COMPARE(ignored.size(), 1);
    QCOMPARE(results.size(), 0);

    sendFrame(manager, 3, 7, VisionFrame::DetectionRequest);
    auto error = detections(3, 7, VisionFrame::DetectionRequest);
    error.remove("list");
    error["type"] = "error";
    error["message"] = "Model inference failed";
    client.write(framed(error) + framed(error));
    QTRY_COMPARE(ignored.size(), 2);
    QCOMPARE(failed.size(), 2);
    QCOMPARE(failed.last()[3].toString(), QString("Model inference failed"));
    QCOMPARE(results.size(), 0);

    sendFrame(manager, 4, 0, -1);
    auto empty = detections(4, 0, -1);
    empty["list"] = QJsonArray{};
    client.write(framed(empty));
    QTRY_COMPARE(results.size(), 1);
    QVERIFY(results.first()[0].value<VisionDetections>().objects.isEmpty());
}

void SocketVisionProtocolTest::stalledWorkerDisconnectsAndNewSessionStartsClean()
{
    SocketConnectionManager manager("127.0.0.1", 0);
    QTcpSocket stalled;
    stalled.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(stalled.waitForConnected(2000));
    registerDetector(manager, stalled);
    sendFrame(manager, 1, 100, 0);
    QTRY_COMPARE_WITH_TIMEOUT(stalled.state(), QAbstractSocket::UnconnectedState, 12000);
    QTcpSocket replacement;
    replacement.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(replacement.waitForConnected(2000));
    registerDetector(manager, replacement);
    QSignalSpy results(&manager, &SocketConnectionManager::externalDetectionsReceived);
    QSignalSpy ignored(&manager, &SocketConnectionManager::externalVisionReplyIgnored);
    sendFrame(manager, 2, 110, 0);
    replacement.write(framed(detections(1, 100, 0)) + framed(detections(2, 110, 0)));
    QTRY_COMPARE(results.size(), 1);
    QCOMPARE(ignored.size(), 1);
    QCOMPARE(results.first()[0].value<VisionDetections>().frameId, quint64(2));
}

void SocketVisionProtocolTest::frameSendFailsWithoutDetector()
{
    SocketConnectionManager manager("127.0.0.1", 0);
    QSignalSpy failedSpy(&manager, &SocketConnectionManager::externalVisionFrameFailed);
    VisionFrame frame;
    frame.frameId = 91;
    frame.requestId = 8001;
    frame.trackingId = 0;
    frame.image = cv::Mat::zeros(4, 4, CV_8UC3);
    manager.sendVisionFrame(frame);
    QCOMPARE(failedSpy.count(), 1);
    QVERIFY(failedSpy.takeFirst().at(3).toString().contains("not connected"));
}

void SocketVisionProtocolTest::pythonYoloReconnectsAndKeepsFrameIdentity()
{
    const auto python = qEnvironmentVariable("DELTAX_TEST_YOLO_PYTHON");
    if (python.isEmpty())
        QSKIP("Set DELTAX_TEST_YOLO_PYTHON to an interpreter with Ultralytics");
    const auto script = QFINDTESTDATA("../../script-example/yolov8_detect.py");
    const auto weights = QFINDTESTDATA("../../script-example/yolov8n.pt");
    QVERIFY(!script.isEmpty() && !weights.isEmpty());
    SocketConnectionManager manager("127.0.0.1", 0);
    QSignalSpy sessions(&manager, &SocketConnectionManager::externalVisionStatusChanged);
    QSignalSpy results(&manager, &SocketConnectionManager::externalDetectionsReceived);
    QProcess worker;
    worker.start(python, {"-B", script, "--model-path", weights, "--device", "cpu",
                          "--host", "127.0.0.1", "--port", QString::number(manager.Server->serverPort()),
                          "--retry-seconds", "0.2"});
    QVERIFY(worker.waitForStarted());
    QTRY_COMPARE_WITH_TIMEOUT(sessions.size(), 1, 30000);
    constexpr quint64 firstId = (quint64(1) << 54) + 1;
    sendFrame(manager, firstId, 0, -1);
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 10000);
    QCOMPARE(results.first()[0].value<VisionDetections>().frameId, firstId);
    QVERIFY(results.first()[0].value<VisionDetections>().objects.isEmpty());
    QCOMPARE(manager.clients.size(), 1);
    manager.clients.first()->abort();
    QTRY_COMPARE_WITH_TIMEOUT(sessions.size(), 3, 10000);
    QCOMPARE(worker.state(), QProcess::Running);
    QVERIFY(!sessions[1][0].toBool() && sessions[2][0].toBool());
    sendFrame(manager, firstId + 1, firstId + 2, VisionFrame::DetectionRequest);
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 2, 10000);
    const auto list = results.last()[0].value<VisionDetections>();
    QCOMPARE(list.frameId, firstId + 1);
    QCOMPARE(list.requestId, firstId + 2);
    QCOMPARE(list.trackingId, VisionFrame::DetectionRequest);
    worker.terminate();
    QVERIFY(worker.waitForFinished(5000));
}

void SocketVisionProtocolTest::unsupportedVersionAndUnexpectedResultBodyAreRejected()
{
    SocketConnectionManager manager("127.0.0.1", 0);
    QSignalSpy sessions(&manager, &SocketConnectionManager::externalVisionStatusChanged);
    QSignalSpy results(&manager, &SocketConnectionManager::externalDetectionsReceived);
    QTcpSocket old;
    old.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QTRY_VERIFY(old.canReadLine());
    old.readLine();
    old.write("ExternalVision DXV1\n");
    QTRY_COMPARE(old.state(), QAbstractSocket::UnconnectedState);
    QVERIFY(old.readAll().contains("ExternalVision DXV2"));
    QCOMPARE(sessions.size(), 0);

    QTcpSocket current;
    current.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QTRY_VERIFY(current.canReadLine());
    current.readLine();
    current.write("ExternalVis");
    QTest::qWait(10);
    QCOMPARE(sessions.size(), 0);
    current.write("ion DXV2\n");
    QTRY_COMPARE(sessions.size(), 1);
    current.write("DXV2 123 1\n");
    QTRY_COMPARE(current.state(), QAbstractSocket::UnconnectedState);
    QCOMPARE(results.size(), 0);
}

void SocketVisionProtocolTest::secondDetectorIsRejected()
{
    SocketConnectionManager manager("127.0.0.1", 0);
    QSignalSpy protocolSpy(&manager, &SocketConnectionManager::externalVisionProtocolError);
    QTcpSocket first;
    first.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(first.waitForConnected(2000));
    QTRY_VERIFY(first.bytesAvailable() > 0);
    first.readAll();
    first.write("ExternalVision DXV2\n");
    QVERIFY(first.waitForBytesWritten(1000));

    QTcpSocket second;
    second.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(second.waitForConnected(2000));
    QTRY_VERIFY(second.bytesAvailable() > 0);
    second.readAll();
    second.write("ExternalVision DXV2\n");
    QVERIFY(second.waitForBytesWritten(1000));

    QTRY_COMPARE_WITH_TIMEOUT(protocolSpy.count(), 1, 2000);
    QTRY_VERIFY_WITH_TIMEOUT(second.state() != QAbstractSocket::ConnectedState, 2000);
    QCOMPARE(first.state(), QAbstractSocket::ConnectedState);
}

void SocketVisionProtocolTest::legacyRemoteExecutionIsDisabledByDefault()
{
    SocketConnectionManager manager("127.0.0.1", 0);
    manager.ProjectName = QStringLiteral("socket-security-test");
    QSignalSpy commandSpy(&manager, &SocketConnectionManager::gcodeReceived);
    QSignalSpy rejectedSpy(&manager, &SocketConnectionManager::remoteControlRejected);

    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(client.waitForConnected(2000));
    QTRY_VERIFY(client.bytesAvailable() > 0);
    client.readAll();

    client.write("GScript=robot0 G28");
    QVERIFY(client.waitForBytesWritten(1000));
    QTRY_COMPARE_WITH_TIMEOUT(rejectedSpy.count(), 1, 2000);
    QCOMPARE(commandSpy.count(), 0);
    QCOMPARE(rejectedSpy.at(0).at(0).toString(), QStringLiteral("GScript"));
}

QTEST_MAIN(SocketVisionProtocolTest)
#include "tst_socket_vision_protocol.moc"
