#include <QtTest>
#include <QTcpSocket>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QThread>
#include <QScopeGuard>
#include <atomic>

#include "SocketConnectionManager.h"
#include "HttpRequestParser.h"
#include "WebControlServer.h"
#include "SocketControlApi.h"
#include <QElapsedTimer>
#include <QStandardPaths>
#include <QUuid>

namespace {

class ControlPeer {
public:
    QTcpSocket socket;
    QByteArray input;
    quint64 sequence=0;
    bool open(quint16 port) {
        socket.connectToHost(QHostAddress::LocalHost,port);
        if(!socket.waitForConnected(1000))return false;
        QElapsedTimer timer;timer.start();
        while(!input.contains('\n') && timer.elapsed()<2000) {QTest::qWait(1);input+=socket.readAll();}
        if(!input.startsWith("deltax\n"))return false;
        input.remove(0,7);return true;
    }
    QJsonObject receive() {
        QElapsedTimer timer;timer.start();
        while(timer.elapsed()<4000) {
            input+=socket.readAll();const auto newline=input.indexOf('\n');
            if(newline>=0 && input.startsWith("DXS1 ")) {
                const int size=input.mid(5,newline-5).toInt();
                if(input.size()>=newline+1+size) {
                    const auto object=QJsonDocument::fromJson(input.mid(newline+1,size)).object();
                    input.remove(0,newline+1+size);return object;
                }
            }
            QTest::qWait(1);
        }
        return {};
    }
    QJsonObject call(QString method,QJsonObject params={}) {
        const auto id=QString::number(++sequence);
        socket.write(SocketControlApi::frame({{"id",id},{"method",method},{"params",params}}));socket.flush();
        QElapsedTimer timer;timer.start();
        while(timer.elapsed()<4000) {const auto r=receive();if(r.contains("event"))continue;return r;}
        return {};
    }
};

QByteArray webRequest(WebControlServer& server, QByteArray method, QByteArray path,
                      QByteArray body={}, QByteArray token={}, QByteArray extra={})
{
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost,server.server()->serverPort());
    if(!socket.waitForConnected(1000)) return {};
    socket.write(method+" "+path+" HTTP/1.1\r\nHost: 127.0.0.1:"+QByteArray::number(server.server()->serverPort())+
        "\r\nAuthorization: Bearer "+token+"\r\nContent-Type: application/json\r\n"+extra+
        "Content-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body);
    socket.flush();QElapsedTimer clock;clock.start();QByteArray result;
    while(socket.state()!=QAbstractSocket::UnconnectedState && clock.elapsed()<2000) {
        QTest::qWait(1);result+=socket.readAll();
    }
    return result+socket.readAll();
}
QByteArray webToken(const WebControlServer& server) { return server.accessUrl("127.0.0.1").fragment().mid(7).toLatin1(); }
QByteArray framed(const QJsonObject& object)
{
    const QByteArray payload = QJsonDocument(object).toJson(QJsonDocument::Compact);
    return "DXV1 " + QByteArray::number(payload.size()) + "\n" + payload;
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
    root.insert("coordinateSpace", "image");
    root.insert("frameId", QString::number(frameId));
    root.insert("requestId", QString::number(requestId));
    root.insert("trackingId", trackingId);
    root.insert("list", QJsonArray{item});
    return root;
}
}

class SocketVisionProtocolTest : public QObject
{
    Q_OBJECT

private slots:
    void controlApiAuthenticatesFragmentsAndPermissions()
    {
        SocketConnectionManager manager("127.0.0.1",0);auto* api=manager.socketApi();
        QSignalSpy requests(api,&SocketControlApi::requested);
        connect(api,&SocketControlApi::requested,api,[api](QString ticket,QString,QString,QJsonObject,qint64,quint64){api->finish(ticket,{{"accepted",true}});});
        ControlPeer peer;QVERIFY(peer.open(manager.endpoint().visionPort));
        QCOMPARE(peer.call("cell.state")["error"].toObject()["code"].toString(),QString("unauthorized"));
        const auto auth=SocketControlApi::frame({{"id","2"},{"method","auth"},{"params",QJsonObject{{"token",api->access()["token"]}}}});
        for(const auto& part:QList<QByteArray>{auth.left(2),auth.mid(2,9),auth.mid(11)}){peer.socket.write(part);peer.socket.flush();QTest::qWait(1);}
        QVERIFY(peer.receive()["ok"].toBool());peer.sequence=2;
        QVERIFY(peer.call("cell.state")["ok"].toBool());QCOMPARE(requests.size(),1);
        QCOMPARE(peer.call("devices.command",{{"device","robot0"},{"command","G28"}})["error"].toObject()["code"].toString(),QString("forbidden"));
        QCOMPARE(peer.call("vision.request",{{"action","visionclaim"}})["error"].toObject()["code"].toString(),QString("forbidden"));
        QVERIFY(peer.call("vision.request",{{"action","visionread"}})["ok"].toBool());QCOMPARE(requests.size(),2);
        const auto description=peer.call("api.describe")["result"].toObject();QCOMPARE(description["protocol"].toString(),QString("DXS1"));QVERIFY(description["methods"].toArray().size()>20);
        peer.socket.write("DXS1 1048577\n");peer.socket.flush();QTRY_COMPARE(peer.socket.state(),QAbstractSocket::UnconnectedState);
    }
    void controlApiRetriesDoNotDispatchTwiceAndRevocationCancels()
    {
        SocketConnectionManager manager("127.0.0.1",0);auto* api=manager.socketApi();api->configure("control");
        QSignalSpy requests(api,&SocketControlApi::requested),cancelled(api,&SocketControlApi::cancelled);
        ControlPeer peer;QVERIFY(peer.open(manager.endpoint().visionPort));QVERIFY(peer.call("auth",{{"token",api->access()["token"]}})["ok"].toBool());
        const QJsonObject request{{"id","2"},{"method","devices.command"},{"params",QJsonObject{{"device","robot0"},{"command","G28"}}}};
        peer.socket.write(SocketControlApi::frame(request)+SocketControlApi::frame(request));peer.socket.flush();QTRY_COMPARE(requests.size(),1);
        const auto ticket=requests[0][0].toString();QVERIFY(api->active(ticket));api->finish(ticket,{{"response","Ok"}});QVERIFY(peer.receive()["ok"].toBool());QVERIFY(!api->active(ticket));
        peer.socket.write(SocketControlApi::frame(request));peer.socket.flush();QVERIFY(peer.receive()["ok"].toBool());QCOMPARE(requests.size(),1);
        auto changed=request;changed["params"]=QJsonObject{{"command","G90"}};peer.socket.write(SocketControlApi::frame(changed));peer.socket.flush();QCOMPARE(peer.receive()["error"].toObject()["code"].toString(),QString("id_conflict"));
        peer.sequence=2;QVERIFY(peer.call("events.subscribe",{{"topics",QJsonArray{"state"}}})["ok"].toBool());api->publish("device",{{"x",1}});api->publish("state",{{"x",2}});QCOMPARE(peer.receive()["event"].toString(),QString("state"));
        changed["id"]="4";peer.socket.write(SocketControlApi::frame(changed));peer.socket.flush();QTRY_COMPARE(requests.size(),2);const auto pending=requests[1][0].toString();QVERIFY(api->active(pending));
        const auto old=api->access()["token"];api->configure("read");QTRY_COMPARE(peer.socket.state(),QAbstractSocket::UnconnectedState);QCOMPARE(cancelled.size(),1);QVERIFY(!api->active(pending));QVERIFY(api->access()["token"]!=old);
        api->finish(pending,{{"late",true}});
    }

    void controlApiWriteModeAndStopReserve()
    {
        SocketConnectionManager manager("127.0.0.1",0);auto* api=manager.socketApi();api->configure("write");
        QSignalSpy requests(api,&SocketControlApi::requested);
        ControlPeer peer;QVERIFY(peer.open(manager.endpoint().visionPort));QVERIFY(peer.call("auth",{{"token",api->access()["token"]}})["ok"].toBool());
        QCOMPARE(peer.call("cell.stop")["error"].toObject()["code"].toString(),QString("forbidden"));
        peer.socket.write(SocketControlApi::frame({{"id","3"},{"method","variables.set"},{"params",QJsonObject{{"key","External.Ready"},{"value",true}}}}));peer.socket.flush();QTRY_COMPARE(requests.size(),1);api->finish(requests[0][0].toString(),{{"updated",true}});QVERIFY(peer.receive()["ok"].toBool());
        api->configure("control");QTRY_COMPARE(peer.socket.state(),QAbstractSocket::UnconnectedState);
        ControlPeer full;QVERIFY(full.open(manager.endpoint().visionPort));QVERIFY(full.call("auth",{{"token",api->access()["token"]}})["ok"].toBool());
        QByteArray wire;for(int i=2;i<=65;++i)wire+=SocketControlApi::frame({{"id",QString::number(i)},{"method","cell.state"}});
        full.socket.write(wire);full.socket.flush();QTRY_COMPARE(requests.size(),65);
        full.sequence=65;QCOMPARE(full.call("cell.state")["error"].toObject()["code"].toString(),QString("busy"));
        full.socket.write(SocketControlApi::frame({{"id","67"},{"method","cell.stop"}}));full.socket.flush();QTRY_COMPARE(requests.size(),66);
        QCOMPARE(requests.last()[2].toString(),QString("cell.stop"));api->finish(requests.last()[0].toString(),{{"requested",true}});QVERIFY(full.receive()["ok"].toBool());
        const auto endpoint=manager.endpoint();const auto access=api->access();QSignalSpy changes(&manager,&SocketConnectionManager::socketAccessChanged);
        manager.configureSocketAccess(true,"control","203.0.113.99");QCOMPARE(changes.size(),1);QVERIFY(!changes[0][0].toString().isEmpty());QCOMPARE(manager.endpoint().host,endpoint.host);QCOMPARE(api->access()["token"],access["token"]);
    }
    void controlApiRejectsStaleIdsAfterCacheEviction()
    {
        SocketConnectionManager manager("127.0.0.1",0);ControlPeer peer;auto* api=manager.socketApi();
        QVERIFY(peer.open(manager.endpoint().visionPort));QVERIFY(peer.call("auth",{{"token",api->access()["token"]}})["ok"].toBool());
        for(int i=0;i<260;++i)QVERIFY(peer.call("ping")["ok"].toBool());
        peer.socket.write(SocketControlApi::frame({{"id","2"},{"method","ping"}}));peer.socket.flush();QCOMPARE(peer.receive()["error"].toObject()["code"].toString(),QString("stale_id"));
    }

    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("DeltaXSocketTest");
        QCoreApplication::setApplicationName("socket-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    }
    void phoneApiAuthenticatesAndServesEmbeddedAssets()
    {
        WebControlServer server;QVERIFY(server.listen(QHostAddress::LocalHost,0));
        QSignalSpy states(&server,&WebControlServer::stateRequested);
        connect(&server,&WebControlServer::stateRequested,&server,[&](QString id){server.finish(id,200,{{"ok",true},{"state","Ready"}});});
        const auto token=webToken(server);
        QVERIFY(webRequest(server,"GET","/api/state").startsWith("HTTP/1.1 401"));
        QVERIFY(webRequest(server,"GET","/api/state",{},token,"Origin: http://other.example\r\n").startsWith("HTTP/1.1 403"));
        QVERIFY(webRequest(server,"GET","/api/state",{},token,"Host: attacker.example\r\n").startsWith("HTTP/1.1 400"));
        QVERIFY(webRequest(server,"GET","/api/state",{},token,"Authorization: Bearer bad\r\n").startsWith("HTTP/1.1 400"));
        QCOMPARE(states.size(),0);
        const auto state=webRequest(server,"GET","/api/state",{},token);
        QVERIFY(state.startsWith("HTTP/1.1 200"));QVERIFY(state.contains("Ready"));QVERIFY(!state.contains(token));QVERIFY(!state.contains("Access-Control-Allow-Origin"));
        for(const auto& path:QList<QByteArray>{"/","/control.js","/control.css"}) {
            auto response=webRequest(server,"GET",path);QVERIFY(response.startsWith("HTTP/1.1 200"));QVERIFY(response.contains("Content-Security-Policy"));
        }
        QVERIFY(webRequest(server,"GET","/missing").startsWith("HTTP/1.1 404"));
    }
    void phoneActionsCannotReplayOrMutateSequence()
    {
        WebControlServer server;QVERIFY(server.listen(QHostAddress::LocalHost,0));
        QSignalSpy actions(&server,&WebControlServer::actionRequested);
        connect(&server,&WebControlServer::actionRequested,&server,[&](QString id,QJsonObject action,qint64 deadline){
            QVERIFY(deadline>=WebControlServer::monotonicMs());QCOMPARE(action["_generation"].toString(),QString::number(server.generation()));server.finish(id,200,{{"ok",true}});
        });
        QJsonObject action{{"client",QUuid::createUuid().toString(QUuid::WithoutBraces)},{"sequence",1},{"action","jog"},{"robot",0},{"axis","X"},{"delta",1},{"feed",50}};
        const auto token=webToken(server),body=QJsonDocument(action).toJson(QJsonDocument::Compact);
        QVERIFY(webRequest(server,"POST","/api/action",body,token).startsWith("HTTP/1.1 200"));
        QVERIFY(webRequest(server,"POST","/api/action",body,token).startsWith("HTTP/1.1 200"));QCOMPARE(actions.size(),1);
        action["delta"]=2;QVERIFY(webRequest(server,"POST","/api/action",QJsonDocument(action).toJson(),token).startsWith("HTTP/1.1 409"));QCOMPARE(actions.size(),1);
        for(int i=2;i<=131;++i) {action["sequence"]=i;QVERIFY(webRequest(server,"POST","/api/action",QJsonDocument(action).toJson(),token).startsWith("HTTP/1.1 200"));}
        QVERIFY(webRequest(server,"POST","/api/action",body,token).startsWith("HTTP/1.1 409"));QCOMPARE(actions.size(),131);
        action["sequence"]=132;action["action"]="gscript";
        QVERIFY(webRequest(server,"POST","/api/action",QJsonDocument(action).toJson(),token).startsWith("HTTP/1.1 400"));QCOMPARE(actions.size(),131);
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        QCOMPARE(server.findChildren<QTimer*>(QString(),Qt::FindDirectChildrenOnly).size(),0);
    }
    void stopRetainsQueueCapacityWhenNormalActionsAreFull()
    {
        WebControlServer server;QVERIFY(server.listen(QHostAddress::LocalHost,0));const auto token=webToken(server);
        const auto client=QUuid::createUuid().toString(QUuid::WithoutBraces);QSignalSpy actions(&server,&WebControlServer::actionRequested);
        connect(&server,&WebControlServer::actionRequested,&server,[&](QString id,QJsonObject action,qint64){if(action["action"]=="stop")server.finish(id,200,{{"ok",true}});});
        for(int i=1;i<=64;++i) {
            QTcpSocket peer;peer.connectToHost(QHostAddress::LocalHost,server.server()->serverPort());QVERIFY(peer.waitForConnected(1000));
            const auto body=QJsonDocument(QJsonObject{{"client",client},{"sequence",i},{"action","refresh"},{"robot",0}}).toJson(QJsonDocument::Compact);
            peer.write("POST /api/action HTTP/1.1\r\nHost: 127.0.0.1:"+QByteArray::number(server.server()->serverPort())+"\r\nAuthorization: Bearer "+token+"\r\nContent-Type: application/json\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body);peer.flush();QTRY_COMPARE(actions.size(),i);peer.abort();
        }
        QJsonObject request{{"client",client},{"sequence",65},{"action","refresh"},{"robot",0}};
        QVERIFY(webRequest(server,"POST","/api/action",QJsonDocument(request).toJson(),token).startsWith("HTTP/1.1 429"));QCOMPARE(actions.size(),64);
        request["action"]="stop";QVERIFY(webRequest(server,"POST","/api/action",QJsonDocument(request).toJson(),token).startsWith("HTTP/1.1 200"));QCOMPARE(actions.size(),65);
    }
    void accessResetInvalidatesPendingAndOldPhone()
    {
        WebControlServer server;QVERIFY(server.listen(QHostAddress::LocalHost,0));
        const auto old=webToken(server);const auto generation=server.generation();
        QString previous;
        connect(&server,&WebControlServer::actionRequested,&server,[&](QString id,QJsonObject,qint64){
            if(previous.isEmpty()){previous=id;server.resetAccess();server.finish(id,200,{{"ok",true}});}
            else {QVERIFY(id!=previous);server.finish(previous,200,{{"ok",true},{"stale",true}});server.finish(id,200,{{"ok",true},{"stale",false}});}
        });
        const QJsonObject action{{"client",QUuid::createUuid().toString(QUuid::WithoutBraces)},{"sequence",1},{"action","stop"}};
        QVERIFY(webRequest(server,"POST","/api/action",QJsonDocument(action).toJson(),old).startsWith("HTTP/1.1 401"));
        QVERIFY(server.generation()>generation);QVERIFY(webToken(server)!=old);
        QVERIFY(webRequest(server,"GET","/api/state",{},old).startsWith("HTTP/1.1 401"));
        const auto fresh=webRequest(server,"POST","/api/action",QJsonDocument(action).toJson(),webToken(server));QVERIFY(fresh.startsWith("HTTP/1.1 200"));QVERIFY(fresh.contains("\"stale\":false"));
    }
    void phoneAddressChoiceIsLocalAndSeparateFromVision()
    {
        SocketConnectionManager manager("127.0.0.1",0);QSignalSpy ready(&manager,&SocketConnectionManager::webControlReady);
        const auto endpoint=manager.endpoint();auto* api=manager.webControl();const auto generation=api->generation();
        manager.setWebControlHost("203.0.113.99");QCOMPARE(ready.size(),1);QVERIFY(!ready.last()[1].toString().isEmpty());QCOMPARE(api->generation(),generation);
        const auto addresses = SocketConnectionManager::webControlAddresses();
        if (addresses.isEmpty()) return;
        const auto host = addresses.first().second;
        manager.configureWebControl(true);QVERIFY(ready.last()[1].toString().isEmpty());QCOMPARE(manager.WebServer->serverAddress(),QHostAddress(QHostAddress::AnyIPv4));
        const auto key=webToken(*api);manager.setWebControlHost(host);QVERIFY(ready.last()[1].toString().isEmpty());QCOMPARE(ready.last()[0].toUrl().host(),host);QVERIFY(webToken(*api)!=key);
        manager.WebServer->close();manager.openWebControl();QCOMPARE(ready.last()[0].toUrl().host(),QString("127.0.0.1"));
        manager.configureWebControl(false);QCOMPARE(manager.WebServer->serverAddress(),QHostAddress(QHostAddress::LocalHost));QCOMPARE(ready.last()[0].toUrl().host(),QString("127.0.0.1"));
        QCOMPARE(manager.endpoint().host,endpoint.host);QCOMPARE(manager.endpoint().visionPort,endpoint.visionPort);
    }
    void incrementalHttpRejectsAmbiguityAndBoundsInput()
    {
        HttpRequestParser split;
        QCOMPARE(split.append("POST / HTTP/1.1\r\nContent-Len"), HttpRequestParser::State::Pending);
        QCOMPARE(split.append("gth: 5\r\n\r\n12"), HttpRequestParser::State::Pending);
        QCOMPARE(split.append("345"), HttpRequestParser::State::Complete);
        QCOMPARE(split.body, QByteArray("12345"));
        for (const QByteArray& headers : {
                "Content-Length: 1\r\nContent-Length: 1", "Content-Length: -1",
                "Content-Length: 1\r\nTransfer-Encoding: chunked", "Content-Length: 1048577",
                "Content-Length: 1x", "Content-Length : 1"}) {
            HttpRequestParser parser;
            QCOMPARE(parser.append("POST / HTTP/1.1\r\n" + headers + "\r\n\r\n"), HttpRequestParser::State::Rejected);
        }
        HttpRequestParser huge;
        QCOMPARE(huge.append(QByteArray(HttpRequestParser::MaxHeaderBytes + 1, 'a')), HttpRequestParser::State::Rejected);
        HttpRequestParser pipelined;
        QCOMPARE(pipelined.append("POST / HTTP/1.1\r\nContent-Length: 1\r\n\r\n12"), HttpRequestParser::State::Rejected);
    }
    void incompleteHttpExpiresWithoutDispatch()
    {
        SocketConnectionManager manager("127.0.0.1", 0);
        manager.WebServer->close();
        QVERIFY(manager.WebServer->listen(QHostAddress::LocalHost, 0));
        VariableManager::instance().updateVarScoped(manager.ProjectName, "Network.AllowLegacyRemoteControl", true);
        QSignalSpy editor(&manager, &SocketConnectionManager::gscriptEditorReceived);
        QTcpSocket peer;
        peer.connectToHost(QHostAddress::LocalHost, manager.WebServer->serverPort());
        QVERIFY(peer.waitForConnected(1000));
        peer.write("POST / HTTP/1.1\r\nContent-Length: 100\r\n\r\nGScriptEditor=x"); peer.flush();
        QTRY_COMPARE_WITH_TIMEOUT(peer.state(), QAbstractSocket::UnconnectedState, 12000);
        QCOMPARE(editor.size(), 0);
        QVERIFY(peer.readAll().startsWith("HTTP/1.1 408"));
        QTRY_COMPARE(manager.findChildren<QTcpSocket*>().size(), 0);
    }
    void closedSocketsAreReleasedAndSplitPostIsAtomic()
    {
        SocketConnectionManager manager("127.0.0.1", 0);
        manager.WebServer->close();
        QVERIFY(manager.WebServer->listen(QHostAddress::LocalHost, 0));
        VariableManager::instance().updateVarScoped(manager.ProjectName, "Network.AllowLegacyRemoteControl", true);
        QSignalSpy editor(&manager, &SocketConnectionManager::gscriptEditorReceived);
        for (int i = 0; i < 25; ++i) {
            QTcpSocket peer;
            peer.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
            QVERIFY(peer.waitForConnected(1000));
            QTRY_COMPARE(manager.clients.size(), 1);
            peer.abort();
            QTRY_COMPARE(manager.clients.size(), 0);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
        QCOMPARE(manager.findChildren<QTcpSocket*>().size(), 0);
        QTcpSocket http;
        http.connectToHost(QHostAddress::LocalHost, manager.WebServer->serverPort());
        QVERIFY(http.waitForConnected(1000));
        const QByteArray body("GScriptEditor=#X = 12345");
        http.write("POST / HTTP/1.1\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body.left(body.size()-4));
        QVERIFY(http.waitForBytesWritten(1000)); QTest::qWait(50);
        QCOMPARE(editor.size(), 0); QCOMPARE(http.state(), QAbstractSocket::ConnectedState);
        http.write(body.right(4)); http.flush();
        QTRY_COMPARE(editor.size(), 1); QCOMPARE(editor.first()[0].toString(), QString("#X = 12345"));
        QTRY_COMPARE(http.state(), QAbstractSocket::UnconnectedState);
        QVERIFY(http.readAll().startsWith("HTTP/1.1 200 OK"));
        QTRY_COMPARE(manager.findChildren<QTcpSocket*>().size(), 0);
        // An abandoned partial request has no side effects and no retained socket.
        QTcpSocket abandoned;
        abandoned.connectToHost(QHostAddress::LocalHost, manager.WebServer->serverPort());
        QVERIFY(abandoned.waitForConnected(1000));
        abandoned.write("POST / HTTP/1.1\r\nContent-Length: 100\r\n\r\nGScriptEditor=x"); abandoned.flush();
        QTest::qWait(20); abandoned.abort();
        QTRY_COMPARE(manager.findChildren<QTcpSocket*>().size(), 0);
        QCOMPARE(editor.size(), 1);
    }
    void networkCommandsStayOnWorkerThread()
    {
        QThread thread;
        auto* manager = new SocketConnectionManager("127.0.0.1", 0);
        const auto endpoint = manager->endpoint();
        QVERIFY(endpoint.visionPort > 0);
        manager->moveToThread(&thread);
        connect(&thread, &QThread::finished, manager, &QObject::deleteLater);
        thread.start();
        const auto cleanup = qScopeGuard([&] { thread.quit(); thread.wait(); });
        QSignalSpy web(manager, &SocketConnectionManager::webControlReady);
        QMetaObject::invokeMethod(manager, "setImageSendingMethod", Qt::QueuedConnection, Q_ARG(int, 2));
        QMetaObject::invokeMethod(manager, "updateLatestGscript", Qt::QueuedConnection, Q_ARG(QString, "#Worker = 1"));
        QMetaObject::invokeMethod(manager, "openWebControl", Qt::QueuedConnection);
        std::atomic_bool observed{false};
        QMetaObject::invokeMethod(manager, [&, manager] {
            observed = manager->imageSendingMethod == 2 && manager->latestGscript == "#Worker = 1" &&
                       manager->WebServer->thread() == QThread::currentThread();
        }, Qt::QueuedConnection);
        QTRY_VERIFY(observed.load()); QTRY_COMPARE(web.count(), 1);
        // Port 5000 may be held by the user's app; errors must also arrive asynchronously.
        const auto url = web.first()[0].toUrl();
        QVERIFY(url.isValid() || !web.first()[1].toString().isEmpty());
        QCOMPARE(manager->endpoint().visionPort, endpoint.visionPort);
        QMetaObject::invokeMethod(manager, "shutdown", Qt::BlockingQueuedConnection);
    }
    void splitPrefixAndPayloadAreReassembled();
    void coalescedFramesRemainSeparate();
    void framedMessageRequiresCorrelationMetadata();
    void outgoingFrameUsesCorrelatedDxv1();
    void frameSendFailsWithoutDetector();
    void secondDetectorIsRejected();
    void legacyRemoteExecutionIsDisabledByDefault();
};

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

    const QByteArray wire = QByteArray("ExternalScript\n") + framed(detections(41, 9001, 2));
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

    client.write(framed(detections(51, 101, 0)) + framed(detections(52, 102, 0)));
    QVERIFY(client.waitForBytesWritten(1000));
    QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 2, 2000);
    QCOMPARE(qvariant_cast<VisionDetections>(spy.at(0).at(0)).frameId, quint64(51));
    QCOMPARE(qvariant_cast<VisionDetections>(spy.at(1).at(0)).frameId, quint64(52));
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

    QJsonObject missingMetadata = detections(60, 200, 1);
    missingMetadata.remove("requestId");
    client.write(framed(missingMetadata));
    QVERIFY(client.waitForBytesWritten(1000));
    QTest::qWait(100);
    QCOMPARE(exactSpy.count(), 0);
    QCOMPARE(legacySpy.count(), 0);
}

void SocketVisionProtocolTest::outgoingFrameUsesCorrelatedDxv1()
{
    SocketConnectionManager manager("127.0.0.1", 0);
    QSignalSpy statusSpy(&manager, &SocketConnectionManager::externalVisionStatusChanged);
    QSignalSpy sentSpy(&manager, &SocketConnectionManager::externalVisionFrameSent);
    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(client.waitForConnected(2000));
    QTRY_VERIFY(client.bytesAvailable() > 0);
    client.readAll();
    client.write("ExternalVision DXV1\n");
    QVERIFY(client.waitForBytesWritten(1000));
    QTRY_COMPARE_WITH_TIMEOUT(statusSpy.count(), 1, 2000);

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
    QVERIFY(wire.left(newline).startsWith("DXV1 "));
    bool lengthOk = false;
    const int payloadLength = wire.mid(5, newline - 5).toInt(&lengthOk);
    QVERIFY(lengthOk);
    QCOMPARE(wire.size() - newline - 1, payloadLength);
    const QJsonObject image = QJsonDocument::fromJson(wire.mid(newline + 1)).object();
    QCOMPARE(image.value("type").toString(), QStringLiteral("image"));
    QCOMPARE(image.value("protocol").toString(), QStringLiteral("DXV1"));
    QCOMPARE(image.value("frameId").toString(), QStringLiteral("81"));
    QCOMPARE(image.value("requestId").toString(), QStringLiteral("7001"));
    QCOMPARE(image.value("trackingId").toInt(), 3);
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

void SocketVisionProtocolTest::secondDetectorIsRejected()
{
    SocketConnectionManager manager("127.0.0.1", 0);
    QSignalSpy protocolSpy(&manager, &SocketConnectionManager::externalVisionProtocolError);
    QTcpSocket first;
    first.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(first.waitForConnected(2000));
    QTRY_VERIFY(first.bytesAvailable() > 0);
    first.readAll();
    first.write("ExternalVision DXV1\n");
    QVERIFY(first.waitForBytesWritten(1000));

    QTcpSocket second;
    second.connectToHost(QHostAddress::LocalHost, manager.Server->serverPort());
    QVERIFY(second.waitForConnected(2000));
    QTRY_VERIFY(second.bytesAvailable() > 0);
    second.readAll();
    second.write("ExternalVision DXV1\n");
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
