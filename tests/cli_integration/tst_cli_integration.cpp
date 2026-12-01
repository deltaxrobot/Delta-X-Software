#include <QStatusBar>
#include "CameraCaptureProcess.h"
#include <QtTest>
#include "StorageFiles.h"
#include <QCloseEvent>
#include <QClipboard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QLocalSocket>
#include <QTcpServer>
#include "CellRecovery.h"
#include <QUuid>
#include <QScopeGuard>
#include "RobotWindow.h"
#include "MainWindow.h"
#include "SettingsManager.h"
#include <QMessageBox>
#include <QStandardPaths>
#include "AutomationSetupDialog.h"
#include "AutomationWorkflowDialog.h"
#include "AutomationWorkflow.h"
#include "CellPackage.h"
#include <QTreeWidget>
#include "AutomationCalibrationPanel.h"
#include "../automation_setup/CalibrationFixtures.h"
#include <QTableWidget>
#include <QPlainTextEdit>
#include <QListWidget>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>
#include <QPainter>
#include <QDialogButtonBox>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include "ProjectManager.h"
#include "GScriptCliBridge.h"
#include "CliProtocol.h"
#include "ui_RobotWindow.h"
#include "CustomerWorkspace.h"
#include "UiTheme.h"
#include "FeederTrayDialog.h"
#include "CellSimulation.h"
#include "WorkcellLayoutWidget.h"
#include "WorkcellProjection.h"
#include <QMimeData>
#include <QNativeGestureEvent>
#include <QWheelEvent>
#include <QDropEvent>
#include "AutomationCalibration.h"
#include "CameraSetupPanel.h"
#include "VisionCameraSession.h"
#include "ExternalDetector.h"
#include "PhoneCameraDialog.h"
#include <thread>
#include <atomic>
#include "VisionScriptBridge.h"
#include "MultiCameraVisionWorkspace.h"
#include <QTextBrowser>
#include <QTextBlock>
#include <QTableWidget>
#include <QToolButton>
#include <QTabWidget>
#include <QStackedWidget>
#include "WebControlServer.h"
#include "SocketControlApi.h"
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QUrlQuery>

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

QUrl phoneAccess(RobotWindow* cell) {
    QUrl url;auto* api=cell->ConnectionManager->webControl();
    QMetaObject::invokeMethod(api,[&]{url=api->accessUrl("127.0.0.1");},Qt::BlockingQueuedConnection);return url;
}
QJsonObject phoneRequest(QUrl url, QJsonObject action={}, int* status=nullptr) {
    const auto token=url.fragment().mid(7);url.setFragment({});url.setPath(action.isEmpty()?"/api/state":"/api/action");
    QNetworkAccessManager network;QNetworkRequest request(url);request.setRawHeader("Authorization",("Bearer "+token).toLatin1());request.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    auto* reply=action.isEmpty()?network.get(request):network.post(request,QJsonDocument(action).toJson(QJsonDocument::Compact));
    QEventLoop loop;QTimer timer;timer.setSingleShot(true);QObject::connect(&timer,&QTimer::timeout,&loop,&QEventLoop::quit);QObject::connect(reply,&QNetworkReply::finished,&loop,&QEventLoop::quit);timer.start(4000);loop.exec();
    if(status)*status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    return QJsonDocument::fromJson(reply->readAll()).object();
}
}
class CliIntegrationTest : public QObject
{
    Q_OBJECT
    QString m_testDataRoot;
private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("DeltaXCliTest");
        QCoreApplication::setApplicationName("cli-integration-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        m_testDataRoot = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    }
    void cleanupTestCase()
    {
        VariableManager::instance().saveToQSettings();
        QVERIFY(QDir(m_testDataRoot).removeRecursively());
    }


    void startupConnectionsReuseSavedSourcesWithoutCommands()
    {
        auto& variables = VariableManager::instance();
        variables.loadFromQSettings();
        const auto id = "cell_" + QUuid::createUuid().toString(QUuid::Id128);
        const auto previous = variables.getVar("Workspace.Projects");
        const auto cleanup = qScopeGuard([&] {
            variables.updateVar("Workspace.Projects", previous);
            variables.removeVarScoped(id);
        });
        variables.updateVar("Workspace.Projects", QStringList{id});
        QTemporaryDir media;
        QVERIFY(media.isValid());
        const auto framePath = media.filePath("frame.png");
        QImage frame(64, 48, QImage::Format_RGB888);
        frame.fill(Qt::white);
        QVERIFY(frame.save(framePath));
        MultiVision::Config camera;
        camera.id = "camera0";
        camera.name = "Startup camera";
        camera.source = "Image / video";
        camera.address = framePath;
        camera.blobs = true;
        camera.startOnStartup = true;
        auto disabledCamera = camera;
        disabledCamera.id = "camera1";
        disabledCamera.startOnStartup = false;
        variables.updateVarScoped(id, "Vision.Cameras", QString::fromUtf8(
            QJsonDocument(QJsonArray{camera.toJson(), disabledCamera.toJson()}).toJson(QJsonDocument::Compact)));
        variables.updateTypedVarScoped(id, "Programs.Sources",
            QVariantList{QVariantMap{{"source", "#UnexpectedStartup = 1"}, {"name", "Manual"}}});

        QTcpServer robot, relay, conveyor, encoder, unused;
        QVERIFY(robot.listen(QHostAddress::LocalHost));
        QVERIFY(relay.listen(QHostAddress::LocalHost));
        QByteArray relayCommands;
        connect(&relay, &QTcpServer::newConnection, this, [&] {
            auto* peer = relay.nextPendingConnection();
            connect(peer, &QTcpSocket::readyRead, peer, [&, peer] {
                relayCommands += peer->readAll();
                if (relayCommands == "IsDelta\n") peer->write("YesDelta\n");
            });
        });
        QVERIFY(conveyor.listen(QHostAddress::LocalHost));
        QVERIFY(encoder.listen(QHostAddress::LocalHost));
        QVERIFY(unused.listen(QHostAddress::LocalHost));
        auto address = [](const QTcpServer& server) { return "127.0.0.1:" + QString::number(server.serverPort()); };
        variables.updateTypedBatchScoped(id, {
            {"robot0.COM.Address", address(robot)}, {"robot0.COM.ConnectOnStartup", true},
            {"robot1.COM.Address", "serial+tcp://" + address(relay)}, {"robot1.COM.ConnectOnStartup", true},
            {"conveyor0.COM.Name", address(conveyor)}, {"conveyor0.COM.ConnectOnStartup", true},
            {"encoder0.COM.Address", address(encoder)}, {"encoder0.COM.ConnectOnStartup", true},
            {"slider0.COM.Address", address(unused)}, {"slider0.COM.ConnectOnStartup", false},
            {"device0.COM.ConnectOnStartup", true}
        });
        {
            CellRecovery recovery(id);
            QString error;
            QVERIFY2(recovery.begin("stopped", "thread0", QString(64, 'a'), &error), qPrintable(error));
            QVERIFY2(recovery.beforeCommand("stopped", "robot0", "G01 X0", &error), qPrintable(error));
            QVERIFY2(recovery.finish("stopped", false, "Interrupted test", &error), qPrintable(error));
        }

        MainWindow main;
        auto* cell = main.findChild<RobotWindow*>();
        QVERIFY(cell);
        QCOMPARE(cell->ProjectName, id);
        QSignalSpy connects(cell, &RobotWindow::ChangeDeviceState);
        QSignalSpy commands(cell->GcodeScripts.first(), &GcodeScript::SendGcodeToDevice);
        QTRY_VERIFY_WITH_TIMEOUT(cell->robotConnected() && conveyor.hasPendingConnections() &&
                                 encoder.hasPendingConnections(), 5000);
        QVERIFY(robot.hasPendingConnections());
        QTRY_VERIFY(variables.getVarScoped(id, "robot1.Connected").toBool());
        QCOMPARE(connects.size(), 4);
        QCOMPARE(variables.getVarScoped(id, "robot1.COM.Address").toString(), "serial+tcp://" + address(relay));
        QTRY_COMPARE(variables.getVarScoped(id, "conveyor0.COM.Address").toString(), address(conveyor));
        QVERIFY(!unused.hasPendingConnections());

        auto* vision = cell->findChild<MultiCameraVisionWorkspace*>();
        QVERIFY(vision);
        QTRY_VERIFY_WITH_TIMEOUT(vision->scriptBridge()->cameraStatus("camera0")["Ready"].toBool(), 8000);
        QVERIFY(!vision->scriptBridge()->cameraStatus("camera1")["Ready"].toBool());
        QVERIFY(!vision->calibrationContext().value("camera0").toObject().contains("startOnStartup"));
        auto* option = cell->findChild<QCheckBox*>("deviceConnectOnStartup");
        QVERIFY(option && option->isChecked());
        option->setChecked(false);
        QVERIFY(!variables.getVarScoped(id, "robot0.COM.ConnectOnStartup").toBool());
        QVERIFY(variables.getVarScoped(id, "conveyor0.COM.ConnectOnStartup").toBool());

        QCOMPARE(cell->cellStateName(), QString("Faulted"));
        QVERIFY(cell->recoveryStatus()["required"].toBool());
        QVERIFY(commands.isEmpty());
        QCOMPARE(relayCommands, QByteArray("IsDelta\n"));
        QVERIFY(!variables.containsFullKeyScoped(id, "UnexpectedStartup"));
        for (auto* server : {&robot, &conveyor, &encoder}) {
            auto* peer = server->nextPendingConnection();
            QVERIFY(peer);
            QVERIFY(peer->readAll().isEmpty());
        }
    }

    void robotConnectionRejectionAndCancellationRecoverControls()
    {
        auto& vm = VariableManager::instance();
        const QString scope = "connection-" + QUuid::createUuid().toString(QUuid::Id128);
        const auto priorTraining = qApp->property("deltaTraining");
        const auto cleanup = qScopeGuard([&] { qApp->setProperty("deltaTraining", priorTraining); vm.removeVarScoped(scope); });
        RobotWindow cell(nullptr, scope);
        auto* button = cell.ui->pbConnectRobot;
        qApp->setProperty("deltaTraining", true);
        QSignalSpy requests(&cell, &RobotWindow::ChangeDeviceState);
        button->click();
        QCOMPARE(button->text(), QString("Connect")); QVERIFY(button->isEnabled()); QVERIFY(!button->isChecked());
        QVERIFY(button->toolTip().contains("Training")); QVERIFY(requests.isEmpty());
        QVERIFY(!cell.lbLoadingPopup->isVisible());

        qApp->setProperty("deltaTraining", false);
        cell.ui->tbAutoScanRobot->setChecked(true);
        vm.updateVarScoped(scope, "robot0.COM.Baudrate", 0);
        button->click();
        QTRY_COMPARE(button->text(), QString("Connect"));
        QVERIFY(button->isEnabled()); QVERIFY(!button->isChecked());
        QVERIFY(button->toolTip().contains("baudrate"));

        // Model an unresponsive adapter without scanning physical serial ports.
        QObject::disconnect(&cell, SIGNAL(ChangeDeviceState(QString,bool,QString)),
            cell.DeviceManagerInstance, SLOT(SetDeviceState(QString,bool,QString)));
        button->click(); QCOMPARE(button->text(), QString("Cancel")); QVERIFY(button->isEnabled());
        QTimer* watchdog = nullptr;
        for (auto* t : cell.findChildren<QTimer*>()) if (t->isActive() && t->interval() == 6000) watchdog = t;
        QVERIFY(watchdog); watchdog->start(100);
        button->click(); QCOMPARE(button->text(), QString("Cancelling…"));
        QTRY_COMPARE(button->text(), QString("Connect")); QVERIFY(button->isEnabled()); QVERIFY(!button->isChecked());
        QVERIFY(requests.size() >= 4);
        QCOMPARE(requests.last()[1].toBool(), false);

        auto* message = cell.findChild<QLabel*>("robotConnectionMessage");
        QVERIFY(message);
        button->click();
        QVERIFY(message->isHidden());
        const auto noPorts = QStringLiteral(R"({"id":0,"device":"robot","state":"close","gcode":"connect","connection_error":"no_serial_ports"})");
        QVERIFY(QMetaObject::invokeMethod(&cell, "GetDeviceInfo", Qt::DirectConnection, Q_ARG(QString, noPorts)));
        QCOMPARE(button->text(), QStringLiteral("Connect"));
        QVERIFY(!message->isHidden());
        QVERIFY(message->text().contains("No serial port"));
        QVERIFY(message->text().contains("USB data cable"));
    }

    void externalLocalExampleSurvivesTestAndResume()
    {
        const auto python=QStandardPaths::findExecutable("python3");if(python.isEmpty())QSKIP("Python 3 is unavailable");
        const auto script=QFINDTESTDATA("../../script-example/socket-api/detector_example.py");QVERIFY(!script.isEmpty());
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});
        MainWindow main;auto* cell=main.createSimulationCell();auto scope=cell->ProjectName;
        const auto cleanup=qScopeGuard([&]{vm.removeVarScoped(scope);vm.updateVar("Workspace.Projects",QStringList{});});
        cell->ShowFeederTraySetup();QString error;QVERIFY2(cell->findChild<FeederTrayDialog*>()->calibrateSimulation(&error),qPrintable(error));
        auto* vision=cell->findChild<MultiCameraVisionWorkspace*>();auto* session=vision->findChild<VisionCameraSession*>();QVERIFY(session);
        auto c=session->config();c.external={{"enabled",true},{"mode","app"},{"program",python},{"arguments",'"'+script+'"'}};vision->setCameraConfiguration(c);
        auto* api=cell->ConnectionManager->socketApi();QMetaObject::invokeMethod(api,[api]{api->configure("write");},Qt::BlockingQueuedConnection);QCoreApplication::processEvents();
        auto* run=vision->findChild<QPushButton*>("visionExternalRun");QVERIFY(run);run->click();
        auto* detector=session->externalDetector();QTRY_VERIFY2_WITH_TIMEOUT(detector->status()["results"].toString().toULongLong()>=2,qPrintable(QJsonDocument(detector->status()).toJson()),10000);
        QVERIFY(detector->status()["connected"].toBool());QVERIFY(detector->status()["processRunning"].toBool());
        const auto before=detector->status()["results"].toString().toULongLong();
        vision->findChild<QPushButton*>("visionExternalTest")->click();QTRY_VERIFY_WITH_TIMEOUT(detector->status()["results"].toString().toULongLong()>before,5000);
        QVERIFY(session->paused());QVERIFY(!vision->scriptBridge()->cameraStatus(c.id)["Ready"].toBool());
        QVERIFY(detector->status()["processRunning"].toBool());QVERIFY(detector->status()["connected"].toBool());
        session->setPaused(false);QTRY_VERIFY_WITH_TIMEOUT(vision->scriptBridge()->cameraStatus(c.id)["Ready"].toBool(),5000);
        vision->findChild<QPushButton*>("visionExternalStop")->click();QTRY_VERIFY(!detector->status()["processRunning"].toBool());QVERIFY(!session->running());
    }

    void socketExternalDetectorsFeedIndependentCameraPipelines()
    {
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});
        MainWindow main;auto* cell=main.createSimulationCell();auto scope=cell->ProjectName;
        const auto cleanup=qScopeGuard([&]{vm.removeVarScoped(scope);vm.updateVar("Workspace.Projects",QStringList{});});
        cell->ShowFeederTraySetup();QString error;QVERIFY2(cell->findChild<FeederTrayDialog*>()->calibrateSimulation(&error),qPrintable(error));
        auto* vision=cell->findChild<MultiCameraVisionWorkspace*>();QVERIFY(vision);auto* session=vision->findChild<VisionCameraSession*>();QVERIFY(session);
        auto c=session->config();
        c.blobs = c.circles = c.templates = c.yolo = c.qr = false;
        c.external={{"enabled",true},{"mode","app"}};vision->setCameraConfiguration(c);session->start();
        auto other=c;other.id="second";other.name="Second camera";vision->setCameraConfiguration(other);
        VisionCameraSession* secondSession=nullptr;for(auto s:vision->findChildren<VisionCameraSession*>())if(s->config().id=="second")secondSession=s;QVERIFY(secondSession);secondSession->start();
        auto* api=cell->ConnectionManager->socketApi();ControlPeer reader;QVERIFY(reader.open(cell->ConnectionManager->endpoint().visionPort));QVERIFY(reader.call("auth",{{"token",api->access()["token"]}})["ok"].toBool());
        QCOMPARE(reader.call("vision.external.bind",{{"camera",c.id},{"mode","app"}})["error"].toObject()["code"].toString(),QString("forbidden"));
        QMetaObject::invokeMethod(api,[api]{api->configure("control");},Qt::BlockingQueuedConnection);
        ControlPeer first,second;QVERIFY(first.open(cell->ConnectionManager->endpoint().visionPort));QVERIFY(second.open(cell->ConnectionManager->endpoint().visionPort));
        QVERIFY(first.call("auth",{{"token",api->access()["token"]}})["ok"].toBool());QVERIFY(second.call("auth",{{"token",api->access()["token"]}})["ok"].toBool());
        QVERIFY(first.call("vision.external.bind",{{"camera",c.id},{"mode","app"}})["ok"].toBool());
        QVERIFY(!second.call("vision.external.bind",{{"camera",c.id},{"mode","app"}})["ok"].toBool());
        QVERIFY(second.call("vision.external.bind",{{"camera","second"},{"mode","app"}})["ok"].toBool());
        auto submit=[&](ControlPeer& peer,const QString& camera){
            QJsonObject frame;
            auto receive=[&]{if(frame["available"].toBool())return true;frame=peer.call("vision.external.next",{{"camera",camera}})["result"].toObject();return frame["available"].toBool();};
            QTRY_VERIFY(receive());QVERIFY(frame.contains("payload"));QVERIFY(frame["review"].isBool());
            frame["camera"]=camera;frame["objects"]=QJsonArray{QJsonObject{{"type",7},{"label","part"},{"confidence",.95},{"x",200},{"y",200},{"w",30},{"h",20},{"angle",30},{"angleAxial",false}}};
            auto response=peer.call("vision.external.submit",frame);QVERIFY2(response["ok"].toBool(),qPrintable(QJsonDocument(response).toJson()));
            QVERIFY(!peer.call("vision.external.submit",frame)["ok"].toBool());
        };
        for(int i=0;i<3;++i){submit(first,c.id);submit(second,"second");QTest::qWait(60);}
        QTRY_VERIFY(vision->scriptBridge()->cameraStatus(c.id)["Ready"].toBool());QTRY_VERIFY(vision->scriptBridge()->cameraStatus("second")["Ready"].toBool());
        auto result=first.call("vision.request",{{"action","visionclaim"},{"camera",c.id},{"arguments",QJsonObject{{"algorithm","External"},{"classId",7}}}});
        QVERIFY2(result["ok"].toBool(),qPrintable(QJsonDocument(result).toJson()));auto claim=result["result"].toObject();QVERIFY2(claim["Found"].toVariant().toBool(),qPrintable(QJsonDocument(claim).toJson()));QVERIFY(claim["WorldValid"].toVariant().toBool());QCOMPARE(claim["Algorithm"].toString(),QString("External"));
        first.socket.disconnectFromHost();QTRY_VERIFY(!session->externalDetector()->status()["connected"].toBool());QTRY_VERIFY(!vision->scriptBridge()->cameraStatus(c.id)["Ready"].toBool());
        QVERIFY(secondSession->externalDetector()->status()["connected"].toBool());
        secondSession->setPaused(true);QTRY_VERIFY(!vision->scriptBridge()->cameraStatus("second")["Ready"].toBool());
    }

    void socketVisionSessionsShareDetectorWithoutDuplicateClaims()
    {
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});
        MainWindow main;auto* cell=main.createSimulationCell();const auto scope=cell->ProjectName;
        const auto cleanup=qScopeGuard([&]{vm.removeVarScoped(scope);vm.updateVar("Workspace.Projects",QStringList{});});
        cell->ShowFeederTraySetup();auto* setup=cell->findChild<FeederTrayDialog*>();QVERIFY(setup);QString error;
        QVERIFY2(setup->calibrateSimulation(&error),qPrintable(error));auto* vision=cell->findChild<MultiCameraVisionWorkspace*>();QVERIFY(vision);
        QTRY_VERIFY(vision->scriptBridge()->cameraStatus("feeder")["Ready"].toInt() != 0);
        auto* api=cell->ConnectionManager->socketApi();QMetaObject::invokeMethod(api,[api]{api->configure("control");},Qt::BlockingQueuedConnection);
        ControlPeer first,second;QVERIFY(first.open(cell->ConnectionManager->endpoint().visionPort));QVERIFY(second.open(cell->ConnectionManager->endpoint().visionPort));
        QVERIFY(first.call("auth",{{"token",api->access()["token"]}})["ok"].toBool());QVERIFY(second.call("auth",{{"token",api->access()["token"]}})["ok"].toBool());
        auto request=[](ControlPeer& peer,QString action,QJsonObject arguments={}) {return peer.call("vision.request",{{"action",action},{"camera","feeder"},{"arguments",arguments}});};
        auto read=request(first,"visionread");QVERIFY(read["ok"].toBool());QVERIFY(read["result"].toObject()["Ready"].toInt() != 0);
        auto object=request(first,"visionobject",{{"index",0}});QVERIFY(object["result"].toObject()["Found"].toInt() != 0);
        QJsonObject firstClaim,secondClaim,claimReply;
        // QTRY evaluates its condition again after success: retain the acquired token
        // instead of issuing another ownership-changing request.
        auto claim=[&](ControlPeer& peer,QJsonObject& result) {
            if(!result["Token"].toString().isEmpty())return true;
            claimReply=request(peer,"visionclaim");result=claimReply["result"].toObject();
            return result["Found"].toVariant().toBool();
        };
        QTRY_VERIFY2(claim(first,firstClaim),qPrintable(QJsonDocument(claimReply).toJson()));
        QTRY_VERIFY2(claim(second,secondClaim),qPrintable(QJsonDocument(claimReply).toJson()));
        QVERIFY(firstClaim["UID"]!=secondClaim["UID"]);QVERIFY(!firstClaim["Token"].toString().isEmpty());
        QVERIFY(!request(second,"visionrelease",{{"token",firstClaim["Token"]}})["ok"].toBool());
        QVERIFY(request(first,"visionrelease",{{"token",firstClaim["Token"]}})["ok"].toBool());
        QSignalSpy cycles(vision->scriptBridge(),&VisionScriptBridge::cycleEvent);
        second.socket.disconnectFromHost();QTRY_VERIFY(!cycles.isEmpty());QCOMPARE(cycles.last()[0].toJsonObject()["phase"].toString(),QString("abandoned"));
    }
    void socketApiControlsSimulationAndProtectsPrograms()
    {
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});
        MainWindow main;auto* cell=main.createSimulationCell(true);const auto scope=cell->ProjectName;
        const auto cleanup=qScopeGuard([&]{vm.removeVarScoped(scope);vm.updateVar("Workspace.Projects",QStringList{});});
        auto* api=cell->ConnectionManager->socketApi();QMetaObject::invokeMethod(api,[api]{api->configure("control");},Qt::BlockingQueuedConnection);
        ControlPeer peer;QVERIFY(peer.open(cell->ConnectionManager->endpoint().visionPort));QVERIFY(peer.call("auth",{{"token",api->access()["token"]}})["ok"].toBool());
        QVERIFY(peer.call("cell.state")["result"].toObject()["simulation"].toBool());QVERIFY(!peer.call("devices.list")["result"].toObject()["devices"].toArray().isEmpty());
        auto result=peer.call("variables.set",{{"key","External.Text"},{"value","12,34"}});QVERIFY(result["ok"].toBool());QCOMPARE(vm.getVarScoped(scope,"External.Text").toString(),QString("12,34"));
        result=peer.call("variables.setBatch",{{"values",QJsonObject{{"External.Count",1},{"External.Ready",true}}}});QVERIFY(result["ok"].toBool());QCOMPARE(vm.getVarScoped(scope,"External.Count").toInt(),1);
        result=peer.call("variables.setBatch",{{"values",QJsonObject{{"External.Count",2},{"Network.AllowLegacyRemoteControl",true}}}});QVERIFY(!result["ok"].toBool());QCOMPARE(vm.getVarScoped(scope,"External.Count").toInt(),1);
        result=peer.call("variables.compareExchange",{{"key","External.Count"},{"expected",1},{"value",2}});QVERIFY(result["result"].toObject()["changed"].toBool());
        QCOMPARE(peer.call("variables.get",{{"key","External.Count"}})["result"].toObject()["value"].toInt(),2);
        const auto oldCount = peer.call("variables.get", {{"key", "External.Count"}})["result"].toObject();
        QVERIFY(peer.call("variables.add", {{"key", "External.Count"}, {"delta", 3}})["ok"].toBool());
        auto stale = peer.call("variables.set", {{"key", "External.Count"}, {"value", 9},
                                                  {"revision", oldCount["revision"]}});
        QCOMPARE(stale["error"].toObject()["code"].toString(), QString("conflict"));
        const auto liveCount = peer.call("variables.get", {{"key", "External.Count"}})["result"].toObject();
        QCOMPARE(liveCount["value"].toInt(), 5);
        QVERIFY(peer.call("variables.set", {{"key", "External.Count"}, {"value", 9},
                                            {"revision", liveCount["revision"]}})["ok"].toBool());
        const auto ready = peer.call("variables.get", {{"key", "External.Ready"}})["result"].toObject();
        auto batch = peer.call("variables.setBatch", {
            {"values", QJsonObject{{"External.Count", 19}, {"External.Ready", false}}},
            {"revisions", QJsonObject{{"External.Count", oldCount["revision"]}, {"External.Ready", ready["revision"]}}}
        });
        QCOMPARE(batch["error"].toObject()["code"].toString(), QString("conflict"));
        QVERIFY(vm.getVarScoped(scope, "External.Ready").toBool());
        const auto written = peer.call("variables.get", {{"key", "External.Count"}})["result"].toObject();
        QVERIFY(peer.call("variables.setBatch", {
            {"values", QJsonObject{{"External.Count", 19}, {"External.Ready", false}}},
            {"revisions", QJsonObject{{"External.Count", written["revision"]}, {"External.Ready", ready["revision"]}}}
        })["ok"].toBool());
        QVERIFY(!vm.getVarScoped(scope, "External.Ready").toBool());
        const auto staleDelete = peer.call("variables.remove", {{"key", "External.Count"}, {"revision", written["revision"]}});
        QCOMPARE(staleDelete["error"].toObject()["code"].toString(), QString("conflict"));
        QCOMPARE(vm.getVarScoped(scope, "External.Count").toInt(), 19);
        result=peer.call("devices.command",{{"device","robot0"},{"command","G90"}});QVERIFY2(result["ok"].toBool(),qPrintable(QJsonDocument(result).toJson()));
        result=peer.call("devices.command",{{"device","robot0"},{"command","G01 X2 F50"}});QVERIFY(result["ok"].toBool());QCOMPARE(cell->DeviceManagerInstance->simulation()->snapshot()["x"].toDouble(),2);
        result=peer.call("devices.command",{{"device","robot0"},{"command","Position"}});QVERIFY(result["ok"].toBool());QVERIFY(result["result"].toObject()["response"].toString().startsWith("2,"));
        result=peer.call("devices.command",{{"device","robot0"},{"command","G90\nG28"}});QVERIFY(!result["ok"].toBool());
        vm.updateTypedVarScoped(scope,"Vector",QVariant::fromValue(QVector3D(1,2,3)));
        QCOMPARE(peer.call("variables.get",{{"key","Vector"}})["result"].toObject()["value"].toArray(),QJsonArray({1,2,3}));
        const auto before=peer.call("programs.list")["result"].toObject();const auto rev=before["revision"].toString();
        result=peer.call("programs.validate",{{"source","#External.Done = 1\n"}});QVERIFY(result["result"].toObject()["valid"].toBool());
        result=peer.call("programs.set",{{"index",0},{"revision","old"},{"source","#External.Done = 1\n"}});QCOMPARE(result["error"].toObject()["code"].toString(),QString("conflict"));
        result=peer.call("programs.set",{{"index",0},{"revision",rev},{"source","#External.Done = 1\n"}});QVERIFY2(result["ok"].toBool(),qPrintable(QJsonDocument(result).toJson()));
        result=peer.call("programs.get",{{"index",0}});QVERIFY(result["result"].toObject()["source"].toString().contains("External.Done"));
        const auto updated=peer.call("programs.list")["result"].toObject();QVERIFY(updated["saved"].toBool());
        result=peer.call("programs.start",{{"indices",QJsonArray{0}},{"revision",updated["revision"]}});QVERIFY2(result["ok"].toBool(),qPrintable(QJsonDocument(result).toJson()));QTRY_COMPARE(vm.getVarScoped(scope,"External.Done").toInt(),1);
        QVERIFY(peer.call("cell.stop")["ok"].toBool());QCOMPARE(cell->cellStateName(),QString("Paused"));
        QVERIFY(!peer.call("devices.command",{{"device","robot0"},{"command","G28"}})["ok"].toBool());
        QVERIFY(!peer.call("cell.acknowledge",{{"confirmed",false}})["ok"].toBool());QVERIFY(peer.call("cell.acknowledge",{{"confirmed",true}})["ok"].toBool());
        const auto creationRevision=peer.call("programs.list")["result"].toObject()["revision"].toString();
        result=peer.call("programs.create",{{"revision",creationRevision},{"name","External worker"},{"source","#External.Created = 1\n"}});QVERIFY(result["ok"].toBool());QVERIFY(result["result"].toObject()["index"].toInt()>0);
        QVERIFY(peer.call("variables.remove",{{"key","External.Text"}})["ok"].toBool());QVERIFY(!vm.containsFullKeyScoped(scope,"External.Text"));
        QVERIFY(peer.call("vision.status")["ok"].toBool());
        QVERIFY(peer.call("events.subscribe",{{"topics",QJsonArray{"state"}}})["ok"].toBool());QCOMPARE(peer.receive()["event"].toString(),QString("state"));
        cell->showSocketAccess();QVERIFY(cell->findChild<QDialog*>("socketAccessDialog"));QCOMPARE(cell->findChild<QLineEdit*>("socketAddress")->text(),cell->ui->lbVisionEndpoint->text());
    }
    void phoneControlUsesBrokerAndSimulationFeedback()
    {
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});
        MainWindow main;auto* cell=main.createSimulationCell(true);const auto scope=cell->ProjectName;
        const auto cleanup=qScopeGuard([&]{vm.removeVarScoped(scope);vm.updateVar("Workspace.Projects",QStringList{});});
        const auto url=phoneAccess(cell);QVERIFY(url.port()>0);
        auto* broker=cell->findChild<DeviceCommandBroker*>();QVERIFY(broker);
        QSignalSpy dispatched(broker,&DeviceCommandBroker::CommandDispatched);
        const auto client=QUuid::createUuid().toString(QUuid::WithoutBraces);int sequence=0,status=0;
        auto action=[&](QString type,QJsonObject values={}){values["action"]=type;values["client"]=client;values["sequence"]=++sequence;return values;};
        const auto initial=phoneRequest(url);QVERIFY(initial["simulation"].toBool());QCOMPARE(initial["robots"].toArray()[0].toObject()["axes"].toInt(),3);
        const auto jog=action("jog",{{"robot",0},{"axis","X"},{"delta",.5},{"feed",50}});
        auto result=phoneRequest(url,jog,&status);QVERIFY2(result["ok"].toBool(),qPrintable(result["message"].toString()));QCOMPARE(status,200);
        QCOMPARE(cell->DeviceManagerInstance->simulation()->snapshot()["x"].toDouble(),.5);
        auto delayed=jog;delayed["_generation"]=QString::number(cell->ConnectionManager->webControl()->generation());
        cell->handleWebControlAction("expired-test",delayed,WebControlServer::monotonicMs()-1);QCOMPARE(dispatched.size(),4);
        delayed["_generation"]="0";cell->handleWebControlAction("revoked-test",delayed,WebControlServer::monotonicMs()+3000);QCOMPARE(dispatched.size(),4);
        QCOMPARE(dispatched.size(),4);QCOMPARE(dispatched[0][3].toString(),QString("Position"));QCOMPARE(dispatched[1][3].toString(),QString("G90"));QVERIFY(dispatched[2][3].toString().startsWith("G01 X0.5"));
        QVERIFY(phoneRequest(url,jog)["ok"].toBool());QCOMPARE(dispatched.size(),4);QCOMPARE(cell->DeviceManagerInstance->simulation()->snapshot()["x"].toDouble(),.5);
        result=phoneRequest(url,action("jog",{{"robot",0},{"axis","W"},{"delta",1},{"feed",50}}),&status);QCOMPARE(status,400);QVERIFY(!result["ok"].toBool());QCOMPARE(dispatched.size(),4);
        result=phoneRequest(url,action("jog",{{"robot",0},{"axis","X"},{"delta",11},{"feed",50}}),&status);QCOMPARE(status,400);QCOMPARE(dispatched.size(),4);
        result=phoneRequest(url,action("output",{{"robot",0},{"channel",1},{"value",true}}));QVERIFY(result["ok"].toBool());QVERIFY(cell->DeviceManagerInstance->simulation()->snapshot()["vibrating"].toBool());QVERIFY(result["state"].toObject()["robots"].toArray()[0].toObject()["outputState"].toObject()["D1"].toBool());
        result=phoneRequest(url,action("input",{{"robot",0},{"channel",0}}));QVERIFY(result["ok"].toBool());QCOMPARE(result["inputResponse"].toString(),QString("0"));
        result=phoneRequest(url,action("home",{{"robot",0},{"confirmed",false}}),&status);QCOMPARE(status,400);
        result=phoneRequest(url,action("home",{{"robot",0},{"confirmed",true}}));QVERIFY2(result["ok"].toBool(),qPrintable(result["message"].toString()));QCOMPARE(cell->DeviceManagerInstance->simulation()->snapshot()["x"].toDouble(),0);
        QVERIFY(phoneRequest(url,action("stop"))["ok"].toBool());QCOMPARE(cell->cellStateName(),QString("Paused"));
        QVERIFY(!phoneRequest(url,action("jog",{{"robot",0},{"axis","X"},{"delta",1},{"feed",50}}))["ok"].toBool());
        result=phoneRequest(url,action("acknowledge",{{"confirmed",false}}),&status);QCOMPARE(status,400);
        QVERIFY(phoneRequest(url,action("acknowledge",{{"confirmed",true}}))["ok"].toBool());QCOMPARE(cell->cellStateName(),QString("Ready"));
    }
    void phoneRejectsMissingAcknowledgementAndStopPreemptsHome()
    {
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});MainWindow main;auto* cell=main.createSimulationCell(true);const auto scope=cell->ProjectName;
        const auto cleanup=qScopeGuard([&]{vm.removeVarScoped(scope);vm.updateVar("Workspace.Projects",QStringList{});});
        auto* broker=cell->findChild<DeviceCommandBroker*>();QVERIFY(broker);
        // Replace only the simulation's transport with delayed device responses.
        QObject::disconnect(broker,&DeviceCommandBroker::DispatchCommand,nullptr,nullptr);
        connect(broker,&DeviceCommandBroker::DispatchCommand,broker,[broker](QString device,QString command){
            const auto response=command=="Position"?"0,0,-200":command=="G90"?"Unexpected":"Ok";
            QTimer::singleShot(0,broker,[broker,device,response]{broker->HandleDeviceResponse(device,response);});
        });
        const auto url=phoneAccess(cell);const auto client=QUuid::createUuid().toString(QUuid::WithoutBraces);QSignalSpy commands(broker,&DeviceCommandBroker::CommandDispatched);
        auto result=phoneRequest(url,{{"client",client},{"sequence",1},{"action","jog"},{"robot",0},{"axis","X"},{"delta",1},{"feed",50}});
        QVERIFY(!result["ok"].toBool());QVERIFY(result["message"].toString().contains("Absolute mode"));QCOMPARE(commands.size(),2);QVERIFY(!phoneRequest(url)["manualBusy"].toBool());
        result=phoneRequest(url,{{"client",client},{"sequence",2},{"action","input"},{"robot",0},{"channel",0}});QVERIFY(!result["ok"].toBool());QVERIFY(result["message"].toString().contains("No input value"));QCOMPARE(commands.size(),3);
        auto endpoint=url;const auto token=endpoint.fragment().mid(7);endpoint.setFragment({});endpoint.setPath("/api/action");QNetworkAccessManager network;QNetworkRequest request(endpoint);request.setRawHeader("Authorization",("Bearer "+token).toLatin1());request.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
        auto* home=network.post(request,QJsonDocument(QJsonObject{{"client",client},{"sequence",3},{"action","home"},{"robot",0},{"confirmed",true}}).toJson());
        QTRY_COMPARE(commands.size(),4);QCOMPARE(commands[3][3].toString(),QString("G28"));QVERIFY(phoneRequest(url)["manualBusy"].toBool());QVERIFY(!home->isFinished());
        QVERIFY(phoneRequest(url,{{"client",client},{"sequence",4},{"action","stop"}})["ok"].toBool());QTRY_VERIFY(home->isFinished());
        QVERIFY(!QJsonDocument::fromJson(home->readAll()).object()["ok"].toBool());QVERIFY(!phoneRequest(url)["manualBusy"].toBool());QCOMPARE(cell->cellStateName(),QString("Paused"));
    }
    void phoneAccessDialogUsesSelectedCellAndRevokesLinks()
    {
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});MainWindow main;auto* cell=main.createSimulationCell();const auto scope=cell->ProjectName;
        const auto cleanup=qScopeGuard([&]{vm.removeVarScoped(scope);vm.updateVar("Workspace.Projects",QStringList{});});
        auto* workspace=main.findChild<CustomerWorkspace*>();workspace->selectCell(scope);
        QVERIFY(QHostAddress(phoneAccess(cell).host()).isLoopback());
        auto* webControl = workspace->findChild<QPushButton*>("operateWebControl");
        webControl->click();
        QTRY_VERIFY(cell->findChild<QDialog*>("webControlAccessDialog"));
        auto* dialog = cell->findChild<QDialog*>("webControlAccessDialog");
        auto* lan = dialog->findChild<QCheckBox*>("webControlLan");
        auto* address = dialog->findChild<QLineEdit*>("webControlUrl");
        auto* qr = dialog->findChild<QLabel*>("webControlQr");
        const auto networks = SocketConnectionManager::webControlAddresses();
        const QUrl old(address->text());
        QCOMPARE(lan->isChecked(), !networks.isEmpty());
        QCOMPARE(old.host(), networks.isEmpty() ? QString("127.0.0.1") : networks.first().second);
        QCOMPARE(qr->isHidden(), networks.isEmpty());
        QCOMPARE(qr->pixmap().isNull(), networks.isEmpty());
        QVERIFY(phoneRequest(old)["ok"].toBool());
        const auto directory=qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");if(!directory.isEmpty()){QDir().mkpath(directory);QVERIFY(dialog->grab().save(directory+"/phone-access.png"));}
        dialog->close();
        QTRY_VERIFY(!cell->findChild<QDialog*>("webControlAccessDialog"));
        cell->ui->pbOpenWebControl->click();
        QTRY_VERIFY(cell->findChild<QDialog*>("webControlAccessDialog"));
        dialog = cell->findChild<QDialog*>("webControlAccessDialog");
        address = dialog->findChild<QLineEdit*>("webControlUrl");
        QCOMPARE(QUrl(address->text()), old);
        for(auto* button:dialog->findChildren<QPushButton*>())if(button->text()=="Reset access")button->click();
        QTRY_VERIFY(address->text()!=old.toString());int status=0;phoneRequest(old,{},&status);QCOMPARE(status,401);QVERIFY(phoneRequest(QUrl(address->text()))["ok"].toBool());
        if (!networks.isEmpty()) {
            const QUrl active(address->text());
            dialog->findChild<QCheckBox*>("webControlLan")->setChecked(false);
            QTRY_COMPARE(QUrl(address->text()).host(), QString("127.0.0.1"));
            QVERIFY(dialog->findChild<QLabel*>("webControlQr")->isHidden());
            QUrl oldKeyOnLocalhost = active;
            oldKeyOnLocalhost.setHost("127.0.0.1");
            phoneRequest(oldKeyOnLocalhost, {}, &status);
            QCOMPARE(status, 401);
        }
        main.findChild<QToolButton*>("tbDocument")->click();auto* topic=main.findChild<QComboBox*>("customerHelpTopic");QVERIFY(topic->findData("web-control.md")>=0);topic->setCurrentIndex(topic->findData("web-control.md"));QVERIFY(main.findChild<QTextBrowser*>("customerHelpBrowser")->toPlainText().contains("Phone control"));
    }
    void phoneJobRejectsChangedOrUnsavedPrograms()
    {
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});MainWindow main;auto* cell=main.createSimulationCell();const auto scope=cell->ProjectName;
        const auto cleanup=qScopeGuard([&]{vm.removeVarScoped(scope);vm.updateVar("Workspace.Projects",QStringList{});});
        cell->restorePrograms(QJsonArray{QJsonObject{{"name","Phone QA"},{"source","#PhoneProbe = 1"}}});cell->saveWorkspace();QVERIFY(vm.saveNow());
        const auto url=phoneAccess(cell);const auto client=QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto revision=phoneRequest(url).value("programRevision");
        QJsonObject job{{"action","start"},{"client",client},{"sequence",1},{"programs",QJsonArray{0}},{"names",QJsonArray{"Phone QA"}},{"revision",revision}};
        cell->ui->pteGcodeArea->setPlainText("#PhoneProbe = 2");
        auto result=phoneRequest(url,job);QVERIFY(!result["ok"].toBool());QVERIFY(result["message"].toString().contains("changed"));
        job["sequence"]=2;job["revision"]=phoneRequest(url)["programRevision"];
        result=phoneRequest(url,job);QVERIFY(!result["ok"].toBool());QVERIFY(result["message"].toString().contains("Save"));
        cell->saveWorkspace();QVERIFY(vm.saveNow());job["sequence"]=3;result=phoneRequest(url,job);QVERIFY2(result["ok"].toBool(),qPrintable(result["message"].toString()));
        QTRY_COMPARE(vm.getVarScoped(scope,"PhoneProbe").toInt(),2);
    }
    void workflowHelpStarterAndPortableCellRoundTrip()
    {
        auto& vm=VariableManager::instance();vm.loadFromQSettings();vm.updateVar("Workspace.Projects",QStringList{});MainWindow main;auto* cell=main.AddNewProjectAndRobot(0);const auto scope=cell->ProjectName,imported="cell_"+QUuid::createUuid().toString(QUuid::Id128);const auto cleanup=qScopeGuard([&]{vm.removeVarScoped(scope);vm.removeVarScoped(imported);vm.updateVar("Workspace.Projects",QStringList{});});
        main.show();main.findChild<CustomerWorkspace*>()->selectCell(scope);main.findChild<QToolButton*>("tbDocument")->click();auto* topic=main.findChild<QComboBox*>("customerHelpTopic");topic->setCurrentIndex(topic->findData("workflow-composer.md"));auto* browser=main.findChild<QTextBrowser*>("customerHelpBrowser");QVERIFY(browser->toPlainText().contains("Workflow Composer"));
        QMetaObject::invokeMethod(browser,"anchorClicked",Qt::DirectConnection,Q_ARG(QUrl,QUrl("examples/inspection-station.workflow.json")));auto* composer=cell->findChild<AutomationWorkflowDialog*>();QVERIFY(composer);QCOMPARE(composer->document().id,QString("inspection_station"));QVERIFY(composer->document().dryRun);QVERIFY(composer->result().valid());
        QString error;cell->saveWorkspace();QTemporaryDir dir;const auto path=dir.filePath("cell.dxcell");QVERIFY2(CellPackage::save(path,scope,"Inspection",cell->programSnapshot(),vm.automationDraft(scope),&error),qPrintable(error));CellPackage::Contents read;QVERIFY2(CellPackage::read(path,&read,&error),qPrintable(error));QVERIFY2(CellPackage::install(read,imported,dir.filePath("assets"),&error),qPrintable(error));
        AutomationWorkflowDialog restored(imported,{},nullptr);QCOMPARE(restored.document().id,QString("inspection_station"));QCOMPARE(restored.document().workers[0].robot,-1);QVERIFY(restored.document().dryRun);QVERIFY(restored.result().valid());
    }

    void workflowComposerInstallsRegeneratesAndRunsSafePreview()
    {
        namespace W=Automation::Workflow;auto& vm=VariableManager::instance();vm.loadFromQSettings();vm.updateVar("Workspace.Projects",QStringList{});
        RobotWindow cell;const auto scope=cell.ProjectName;const auto cleanup=qScopeGuard([&]{vm.removeVarScoped(scope);});
        cell.ui->pteGcodeArea->setPlainText("; Existing operator draft\n#Existing = 12");const int before=cell.GcodeScripts.size();
        cell.findChild<QPushButton*>("workflowComposerButton")->click();auto* composer=cell.findChild<AutomationWorkflowDialog*>();QVERIFY(composer);
        composer->importRecipe(Automation::defaults(Automation::Kind::Fixed));
        composer->findChild<QPushButton*>("workflowAddOperation")->click();auto* operation=composer->findChild<AutomationSetupDialog*>();QVERIFY(operation);QCOMPARE(operation->windowTitle(),QString("Operation Setup"));
        auto* use=operation->findChild<QPushButton*>("automationCreatePrograms");QCOMPARE(use->text(),QString("Use operation"));use->click();QTRY_COMPARE(composer->document().operations.size(),2);QCOMPARE(cell.GcodeScripts.size(),before);
        auto document=composer->document();document.name="Camera inspection and placement";auto detection=W::step("detect"),branch=W::step("condition");branch["args"]=QJsonObject{{"expression","#Inspection.Ready == 1 AND #Inspection.Count > 0"}};branch["steps"]=document.workers[0].steps;branch["otherwise"]=QJsonArray{W::step("log")};document.workers[0].steps={detection,branch};composer->setDocument(document);
        for(const auto& theme:QStringList{"Dark","Light"}) {
            UiTheme::apply(*qApp,theme);composer->resize(1180,760);composer->show();QTest::qWait(30);
            QVERIFY(composer->width()<=1280);QVERIFY(composer->height()<=800);auto* tree=composer->findChild<QTreeWidget*>("workflowSteps");tree->setCurrentItem(tree->topLevelItem(0));
            const auto directory=qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");if(!directory.isEmpty()){QDir().mkpath(directory);QVERIFY(composer->grab().save(directory+"/workflow-"+theme.toLower()+".png"));}
        }
        QVERIFY2(composer->result().valid(),qPrintable(composer->result().errors.join(';')));composer->findChild<QPushButton*>("workflowCreatePrograms")->click();QTRY_COMPARE(cell.GcodeScripts.size(),before+1);
        QCOMPARE(cell.GcodeScripts[0]->GetGcodeScript(),QString("; Existing operator draft\n#Existing = 12"));auto* generated=cell.GcodeScripts[before];QVERIFY(generated->GetGcodeScript().contains("; @workflow "));
        QSignalSpy ended(generated,&GcodeScript::ExecutionFinished),hardware(generated,&GcodeScript::SendGcodeToDevice),detector(generated,&GcodeScript::DetectorRequest);
        QMetaObject::invokeMethod(generated,"ExecuteGcode",Qt::QueuedConnection,Q_ARG(QString,generated->GetGcodeScript()),Q_ARG(int,GcodeScript::BEGIN));QTRY_COMPARE_WITH_TIMEOUT(ended.count(),1,3000);QVERIFY2(ended.first().first().toBool(),qPrintable(ended.first()[1].toString()));QVERIFY(hardware.isEmpty());QVERIFY(detector.isEmpty());
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);cell.ShowWorkflowComposer();composer=cell.findChild<AutomationWorkflowDialog*>();QVERIFY(composer);QCOMPARE(composer->document().id,document.id);QVERIFY(composer->document().dryRun);
        auto revised=composer->document();auto log=W::step("log");log["args"]=QJsonObject{{"message","Revised workflow"}};revised.workers[0].steps.append(log);composer->setDocument(revised);composer->findChild<QPushButton*>("workflowCreatePrograms")->click();QTRY_COMPARE(cell.GcodeScripts.size(),before+1);QVERIFY(generated->GetGcodeScript().contains("Revised workflow"));
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);cell.ShowWorkflowComposer();composer=cell.findChild<AutomationWorkflowDialog*>();QVERIFY(composer);auto oldId=composer->document().id;cell.ShowAutomationSetup();auto* setup=cell.findChild<AutomationSetupDialog*>();QVERIFY(setup);setup->setRecipe(Automation::defaults(Automation::Kind::Tray));setup->findChild<QPushButton*>("automationCompose")->click();QVERIFY(composer->findChild<QComboBox*>("workflowLibrary")->findData(oldId)>=0);cell.saveWorkspace();QVERIFY(!vm.getVarScoped(scope,"Workflow.Documents").toByteArray().isEmpty());composer->reject();
    }

    void spoonGuideOpensSafeStarterAndPreservesExistingProgram()
    {
        auto& variables=VariableManager::instance();
        variables.loadFromQSettings();variables.updateVar("Workspace.Projects",QStringList{});
        MainWindow main;
        auto* cell=main.AddNewProjectAndRobot(0);
        const auto scope=cell->ProjectName;
        const auto cleanup=qScopeGuard([&]{variables.removeVarScoped(scope);variables.updateVar("Workspace.Projects",QStringList{});});
        auto capture=[&](QWidget* widget,const QString& name) {
            const auto directory=qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");
            if(directory.isEmpty())return true;
            QDir().mkpath(directory);return widget->grab().save(directory+'/'+name);
        };
        main.resize(1280,800);main.show();
        main.findChild<CustomerWorkspace*>()->selectCell(scope);
        const QString existing="; Keep operator draft\n#Existing = 12";
        cell->ui->pteGcodeArea->setPlainText(existing);
        const int count=cell->GcodeScripts.size();
        main.findChild<QToolButton*>("tbDocument")->click();
        auto* topic=main.findChild<QComboBox*>("customerHelpTopic");QVERIFY(topic);
        auto* starter=main.findChild<QPushButton*>("spoonGuideUseRecipe");QVERIFY(starter);QVERIFY(starter->isHidden());
        const int index=topic->findData("spoon-two-belts-operator-guide.md");QVERIFY(index>=0);topic->setCurrentIndex(index);
        QVERIFY(!starter->isHidden());
        auto* browser=main.findChild<QTextBrowser*>("customerHelpBrowser");QVERIFY(browser);
        QVERIFY(browser->toPlainText().contains("Register empty box phase"));
        QVERIFY(browser->toPlainText().contains("Claim → release"));
        QVERIFY(capture(&main,"spoons-help.png"));
        starter->click();
        auto* dialog=cell->findChild<AutomationSetupDialog*>();QVERIFY(dialog);
        const auto recipe=dialog->recipe();
        auto edited=recipe;edited.name="Temporary draft";dialog->setRecipe(edited);
        QMetaObject::invokeMethod(browser,"anchorClicked",Qt::DirectConnection,Q_ARG(QUrl,QUrl("examples/spoon-two-belts.recipe.json")));
        QCOMPARE(dialog->recipe().name,recipe.name);
        QVERIFY(recipe.dryRun);QVERIFY(recipe.movingPockets);QVERIFY(recipe.controlBelts);QVERIFY(recipe.orientParts);
        QCOMPARE(recipe.workers.size(),2);QVERIFY(recipe.inputBelt.tracking!=recipe.outputBelt.tracking);
        QVERIFY(!Automation::Calibration::pending(recipe).isEmpty());
        const auto build=dialog->result();QVERIFY2(build.valid(),qPrintable(build.errors.join(';')));QCOMPARE(build.programs.size(),5);
        auto* tabs=dialog->findChild<QTabWidget*>();QVERIFY(tabs);
        for(int i=0;i<tabs->count();++i)if(tabs->tabText(i)=="Output")tabs->setCurrentIndex(i);
        auto* moving=dialog->findChild<QCheckBox*>("automation_movingPockets");QVERIFY(moving);QVERIFY(moving->isVisibleTo(dialog));
        QVERIFY(capture(dialog,"spoons-output.png"));
        for(int i=0;i<tabs->count();++i)if(tabs->tabText(i)=="Workers")tabs->setCurrentIndex(i);
        QVERIFY(capture(dialog,"spoons-workers.png"));
        for(int i=0;i<tabs->count();++i)if(tabs->tabText(i)=="Calibrate")tabs->setCurrentIndex(i);
        QVERIFY(capture(dialog,"spoons-calibration.png"));
        QSignalSpy hardware(cell->GcodeScripts[0],&GcodeScript::SendGcodeToDevice);
        dialog->findChild<QPushButton*>("automationCreatePrograms")->click();
        QTRY_COMPARE(cell->GcodeScripts.size(),count+5);
        QCOMPARE(cell->GcodeScripts[0]->GetGcodeScript(),existing);
        QVERIFY(hardware.isEmpty());
        QString startError;QVERIFY(!cell->startCustomerPrograms({count,count+1,count+2,count+3,count+4},&startError));
        QVERIFY2(startError.contains("separately"),qPrintable(startError));
        for(int i=count;i<cell->GcodeScripts.size();++i) {
            auto* created=cell->GcodeScripts[i];QVERIFY(!created->IsRunning());
            QSignalSpy emitted(created,&GcodeScript::SendGcodeToDevice);
            QSignalSpy detector(created,&GcodeScript::DetectorRequest);
            QSignalSpy ended(created,&GcodeScript::ExecutionFinished);
            QMetaObject::invokeMethod(created,"ExecuteGcode",Qt::QueuedConnection,
                                      Q_ARG(QString,created->GetGcodeScript()),Q_ARG(int,GcodeScript::BEGIN));
            QTRY_COMPARE_WITH_TIMEOUT(ended.count(),1,3000);
            QVERIFY(ended.first().first().toBool());QVERIFY(emitted.isEmpty());QVERIFY(detector.isEmpty());
        }
    }

    void customerSetupFitsLaptop()
    {
        auto& variables=VariableManager::instance();
        variables.loadFromQSettings();variables.updateVar("Workspace.Projects",QStringList{});
        const auto originalFont=qApp->font();
        const auto fontCleanup=qScopeGuard([&]{qApp->setFont(originalFont);});
        UiTheme::apply(*qApp,"Dark");
        auto nativeFont=qApp->font();nativeFont.setPointSize(13);qApp->setFont(nativeFont);
        MainWindow main;
        auto* cell=main.AddNewProjectAndRobot(0);
        const auto cleanup=qScopeGuard([&]{variables.removeVarScoped(cell->ProjectName);});
        for(const auto& theme:QStringList{"Dark","Light"}) {
            UiTheme::apply(*qApp,theme);
            qApp->setFont(nativeFont);
            for(int width:{1280,1440,1512,1920}) {
                main.resize(width,800);main.show();
                main.findChild<QToolButton*>("tbProject")->click();
                cell->openCustomerSetup("camera-devices");
                auto* visionStack = cell->findChild<QStackedWidget*>("visionWorkspaceStack");
                auto* setup = cell->findChild<CameraSetupPanel*>();
                QVERIFY(visionStack && setup);
                auto* cameraDevices = cell->ui->twDevices->currentWidget();
                QCOMPARE(cameraDevices->objectName(), QString("cameraDevices"));
                auto* cameraSetup = cameraDevices->findChild<QToolButton*>("cameraDeviceSetup");
                QVERIFY(cameraSetup && cameraSetup->isVisible());
                cameraSetup->click();
                QTest::qWait(50);
                QVERIFY(setup->isVisible());
                QVERIFY2(main.width()<=width,"The composed workspace cannot fit a laptop window");
                QVERIFY2(cell->parentWidget()->rect().contains(cell->geometry()),"Cell workspace overflows its host");
                if(!cell->ui->DeviceTabManagerWidget->isHidden()) {
                    auto* header=cell->ui->pbConnectRobot->parentWidget();
                    QVERIFY2(header->rect().contains(QRect(cell->ui->pbConnectRobot->mapTo(header,QPoint()),cell->ui->pbConnectRobot->size())),
                             "Robot connection control is clipped in the composed workspace");
                }
                auto* apply=cell->findChild<QPushButton*>("setupApply");QVERIFY(apply);
                QVERIFY2(setup->rect().contains(QRect(apply->mapTo(setup,QPoint()),apply->size())),
                         "Camera commit actions are outside the visible setup area");
                auto* scroll=cell->findChild<QScrollArea*>("setupFormScroll");QVERIFY(scroll);
                QVERIFY(!scroll->isAncestorOf(apply));
                cell->openCustomerSetup("devices");
                QTest::qWait(50);
                QVERIFY(!cell->ui->DeviceTabManagerWidget->isHidden());
                QVERIFY2(cell->ui->twModule->width() >= 300,"Device navigation hides the module's return controls");
                QVERIFY2(main.width()<=width,"Opening Devices expands beyond the laptop window");
                auto* dock=cell->ui->DeviceTabManagerWidget;
                QVERIFY2(dock->width() <= 480, "Default device dock reserves too much workspace width");
                QVERIFY2(dock->rect().contains(QRect(cell->ui->pbConnectRobot->mapTo(dock,QPoint()),cell->ui->pbConnectRobot->size())),
                         "Explicitly opened device panel clips its connection button");
                for (int deviceTab=0;deviceTab<cell->ui->twDevices->count();++deviceTab) {
                    cell->ui->twDevices->setCurrentIndex(deviceTab);QTest::qWait(20);
                    auto* page=cell->ui->twDevices->currentWidget();
                    QVERIFY2(dock->rect().contains(QRect(page->mapTo(dock,QPoint()),page->size())),
                             qPrintable(QString("Device tab overflows: ")+cell->ui->twDevices->tabText(deviceTab)));
                }
                cell->ui->twDevices->setCurrentIndex(0);
                cell->openCustomerSetup("programs");QTest::qWait(20);
                QCOMPARE(cell->ui->twModule->currentIndex(),0);
                for (const auto& name : {"pbExecuteGcodes", "gscriptValidateButton", "gscriptCreateMenu", "gscriptFilesToggle"}) {
                    auto* control=cell->findChild<QAbstractButton*>(name);QVERIFY(control);
                    QVERIFY(control->isVisible());
                    QVERIFY2(cell->ui->twModule->rect().contains(QRect(control->mapTo(cell->ui->twModule,QPoint()),control->size())),
                             qPrintable(QString("Program control is clipped: ")+name));
                }
                const auto directory=qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");
                if(!directory.isEmpty()){QDir().mkpath(directory);QVERIFY(main.grab().save(directory+QString("/%1-program-devices-%2.png").arg(theme).arg(width)));}
                auto* filesToggle=cell->findChild<QToolButton*>("gscriptFilesToggle");
                const bool filesNeedWorkspace = cell->ui->twModule->width() < 1000;
                filesToggle->setChecked(true);QTest::qWait(20); // Accessibility can toggle without clicked().
                QVERIFY(cell->ui->tvGcodeExplorer->isVisible());
                QVERIFY(cell->ui->tvGcodeExplorer->width()>40);
                QCOMPARE(cell->ui->DeviceTabManagerWidget->isHidden(), filesNeedWorkspace);
                auto* validate=cell->findChild<QPushButton*>("gscriptValidateButton");
                QVERIFY(cell->ui->twModule->rect().contains(QRect(validate->mapTo(cell->ui->twModule,QPoint()),validate->size())));
                filesToggle->setChecked(false);
                cell->findChild<QWidget*>("gscriptExplorerPanel")->setProperty("userVisibilityOverride",false);
                cell->openCustomerSetup("camera-devices");QTest::qWait(20);
                cameraSetup->click();QCoreApplication::processEvents();
                if(!directory.isEmpty()){QDir().mkpath(directory);QVERIFY(main.grab().save(directory+QString("/%1-setup-%2.png").arg(theme).arg(width)));}
            }
        }
    }
    void cameraCoordinatesReadTheSelectedRobotWithoutMotion()
    {
        auto& variables = VariableManager::instance();
        variables.updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        auto* cell = main.createSimulationCell();
        const auto cleanup = qScopeGuard([&] { variables.removeVarScoped(cell->ProjectName); });
        main.show();
        main.SetDefaultPage(MainWindow::PAGE_PROJECT);
        cell->openCustomerSetup("camera-devices");
        auto* panel = cell->findChild<CameraSetupPanel*>();
        auto* sections = panel->findChild<QTabWidget*>("setupSections");
        cell->ui->twDevices->currentWidget()->findChild<QToolButton*>("cameraDeviceSetup")->click();
        sections->setCurrentIndex(3);
        auto* session = cell->findChild<VisionCameraSession*>();
        session->start();
        auto* pick = panel->findChild<QPushButton*>("setupPickPoint");
        QTRY_VERIFY(pick->isEnabled());
        pick->click();
        auto* canvas = panel->findChild<QWidget*>("setupCanvas");
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, canvas->rect().center());
        auto* table = panel->findChild<QTableWidget*>("setupMappingPoints");
        QCOMPARE(table->rowCount(), 1);
        auto* broker = cell->findChild<DeviceCommandBroker*>();
        QVERIFY(broker);
        QSignalSpy commands(broker, &DeviceCommandBroker::DispatchCommand);
        panel->findChild<QPushButton*>("setupReadRobotXY")->click();
        QTRY_VERIFY(!table->item(0, 3)->text().isEmpty());
        QCOMPARE(commands.size(), 1);
        QCOMPARE(commands.first().at(0).toString(), QString("robot0"));
        QCOMPARE(commands.first().at(1).toString(), QString("Position"));
        const auto scene = cell->DeviceManagerInstance->simulation()->snapshot();
        QCOMPARE(table->item(0, 2)->text().toDouble(), scene["x"].toDouble());
        QCOMPARE(table->item(0, 3)->text().toDouble(), scene["y"].toDouble());
    }

    void guidedDetectorDetourPreservesSetup()
    {
        auto& variables=VariableManager::instance();
        variables.updateVar("Workspace.Projects",QStringList{});
        MainWindow main;auto* cell=main.createSimulationCell();
        const auto cleanup=qScopeGuard([&]{variables.removeVarScoped(cell->ProjectName);});
        main.show();
        main.SetDefaultPage(MainWindow::PAGE_PROJECT);
        cell->ShowFeederTraySetup();
        QPointer<FeederTrayDialog> dialog=cell->findChild<FeederTrayDialog*>();QVERIFY(dialog);
        auto* minX=dialog->findChild<QDoubleSpinBox*>("feederMinX");QVERIFY(minX);
        minX->setValue(-120);
        dialog->findChild<QPushButton*>("feederStep3")->click();
        const auto recipe=dialog->recipe();
        dialog->findChild<QPushButton*>("feederDetector")->click();
        QCoreApplication::processEvents();
        QVERIFY(dialog);QVERIFY(dialog->isHidden());
        auto* vision=cell->findChild<MultiCameraVisionWorkspace*>();
        QCOMPARE(cell->findChild<QStackedWidget*>("visionWorkspaceStack")->currentWidget(), vision);
        QVERIFY(vision->findChild<QPushButton*>("visionOpenCameraDevices")->isVisible());
        QVERIFY(!vision->findChild<QPushButton*>("visionUsbCameras"));
        auto* session=vision->findChildren<VisionCameraSession*>().first();
        auto config=session->config();config.name="Renamed camera";
        vision->setCameraConfiguration(config);
        cell->findChild<QToolButton*>("workflowSetupButton")->click();
        QCOMPARE(cell->findChild<FeederTrayDialog*>(),dialog.data());
        QVERIFY(dialog->isVisible());QVERIFY(dialog->findChild<QPushButton*>("feederStep3")->isChecked());
        QCOMPARE(dialog->recipe().sourceZone.minX,recipe.sourceZone.minX);
        QCOMPARE(dialog->findChild<QComboBox*>("feederCameraChoice")->currentText(),config.name);
        dialog->close();QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        QVERIFY(!dialog);
    }
    void cellServicesStayVisibleAcrossModules()
    {
        auto& variables = VariableManager::instance();
        variables.updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        auto* cell = main.createSimulationCell();
        const auto cleanup = qScopeGuard([&] { variables.removeVarScoped(cell->ProjectName); });
        main.resize(1512, 864);
        main.show();
        main.findChild<QToolButton*>("tbProject")->click();
        for (const auto& theme : QStringList{"Dark", "Light"}) {
            UiTheme::apply(*qApp, theme);
            for (int width : {1280, 1512, 1920}) {
                main.resize(width, 864);
                cell->ui->twModule->setCurrentIndex(0);
                QTest::qWait(30);
                const int top = cell->ui->tabManagerLayout->y();
                const int height = cell->ui->SocketFrame->height();
                for (int tab = 0; tab < cell->ui->twModule->count(); ++tab) {
                    cell->ui->twModule->setCurrentIndex(tab);
                    QTest::qWait(30);
                    QVERIFY(cell->ui->SocketFrame->isVisible());
                    QCOMPARE(cell->ui->SocketFrame->height(), height);
                    QCOMPARE(cell->ui->tabManagerLayout->y(), top);
                    for (QWidget* control : QList<QWidget*>{cell->ui->label_161,
                        cell->ui->lbVisionEndpoint, cell->ui->tbCopyVisionEndpoint,
                        cell->ui->pbOpenWebControl}) {
                        QVERIFY(control->isVisible());
                        QVERIFY(cell->ui->SocketFrame->rect().contains(QRect(
                            control->mapTo(cell->ui->SocketFrame, QPoint()), control->size())));
                    }
                }
            }
        }
        const QString clipboard = QApplication::clipboard()->text();
        const auto clipboardCleanup = qScopeGuard([&] { QApplication::clipboard()->setText(clipboard); });
        QVERIFY(cell->ui->tbCopyVisionEndpoint->isEnabled());
        cell->ui->tbCopyVisionEndpoint->click();
        QCOMPARE(QApplication::clipboard()->text(), cell->ui->lbVisionEndpoint->text());
        QVERIFY(!cell->findChild<QToolButton*>("systemBarToggle"));
    }
    void robotPanelStopTargetsItsCell()
    {
        auto& variables = VariableManager::instance();
        variables.updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        auto* first = main.createSimulationCell();
        auto* second = main.createSimulationCell();
        const auto cleanup = qScopeGuard([&] {
            variables.removeVarScoped(first->ProjectName);
            variables.removeVarScoped(second->ProjectName);
        });
        main.SoftwareProjectManager->CurrentRobotWindow = second;
        auto* stop = first->findChild<QPushButton*>("pbRobotStopCell");
        QVERIFY(stop);
        stop->click();
        QTRY_COMPARE(first->cellStateName(), QString("Paused"));
        QCOMPARE(second->cellStateName(), QString("Ready"));
    }
    void stopShortcutTargetsFocusedCell()
    {
        auto& variables=VariableManager::instance();
        variables.updateVar("Workspace.Projects",QStringList{});
        MainWindow main;auto* first=main.createSimulationCell();auto* second=main.createSimulationCell();
        const auto cleanup=qScopeGuard([&]{variables.removeVarScoped(first->ProjectName);variables.removeVarScoped(second->ProjectName);});
        main.show();main.SoftwareProjectManager->CurrentRobotWindow=second;
        QCOMPARE(first->cellStateName(),QString("Ready"));QCOMPARE(second->cellStateName(),QString("Ready"));
        first->ShowFeederTraySetup();auto* dialog=first->findChild<FeederTrayDialog*>();QVERIFY(dialog);
        QString error;
        QVERIFY2(dialog->calibrateSimulation(&error),qPrintable(error));
        auto* vision=first->findChild<MultiCameraVisionWorkspace*>();
        QTRY_VERIFY(vision->scriptBridge()->cameraStatus("feeder")["Ready"].toBool());
        QTest::keyClick(dialog,Qt::Key_F8);
        QTRY_COMPARE(first->cellStateName(),QString("Paused"));
        QCOMPARE(second->cellStateName(),QString("Ready"));
        dialog->findChild<QPushButton*>("feederStep4")->click();
        auto* run=dialog->findChild<QPushButton*>("feederRun");QVERIFY(run);
        QVERIFY(!run->isEnabled());
        QVERIFY2(run->toolTip().contains("Reset scene"),qPrintable(run->toolTip()));
        dialog->hide();second->openCustomerSetup("cameras");
        second->openCustomerSetup("camera-devices");
        second->ui->twDevices->currentWidget()->findChild<QToolButton*>("cameraDeviceSetup")->click();
        auto* field=second->findChild<QLineEdit*>("setupName");QVERIFY(field);
        QTest::keyClick(field,Qt::Key_F8,Qt::ControlModifier);
        QCOMPARE(second->cellStateName(),QString("Ready"));
        QTest::keyClick(field,Qt::Key_F8);
        QTRY_COMPARE(second->cellStateName(),QString("Paused"));
        auto* clear = second->findChild<QPushButton*>("cellResetButton");
        QVERIFY(clear && !clear->isHidden());
        QCOMPARE(clear->parentWidget(), second->ui->SocketFrame);
        QCOMPARE(clear->text(), QString("Clear stop…"));
        second->openCustomerSetup("programs");
        QVERIFY(!clear->isHidden());
        auto* broker = second->findChild<DeviceCommandBroker*>();
        QSignalSpy commands(broker, &DeviceCommandBroker::DispatchCommand);
        QTimer::singleShot(0, &main, [] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                box->reject();
        });
        clear->click();
        QCOMPARE(second->cellStateName(), QString("Paused"));
        QTimer::singleShot(0, &main, [] {
            if (auto* box = QApplication::activeModalWidget()) {
                auto* confirm = box->findChild<QPushButton*>("clearCellStopConfirm");
                if (confirm) confirm->click();
                else box->close();
            }
        });
        clear->click();
        QCOMPARE(second->cellStateName(), QString("Ready"));
        QVERIFY(clear->isHidden());
        QVERIFY(commands.isEmpty());
        QCOMPARE(first->cellStateName(), QString("Paused"));
    }
    void spatialWorkcellTracksLiftAndDrop()
    {
        auto layout = WorkcellScene::starter();
        // Layouts saved before camera height was configurable still work.
        auto camera = layout["camera0"].toObject();
        camera.remove("height");
        layout["camera0"] = camera;
        QVERIFY(WorkcellScene::validate(layout).isEmpty());
        WorkcellScene scene(layout);
        QVERIFY(scene.setConnected("robot0", true));
        const int index = 2;
        auto part = [&]() { return scene.snapshot()["parts"].toArray()[index].toObject(); };
        const auto target = WorkcellScene::local(layout["robot0"].toObject(),
                                                {part()["x"].toDouble(), part()["y"].toDouble()});
        QCOMPARE(part()["z"].toDouble(), -280.);
        QCOMPARE(scene.command("robot0", QString("G1 X%1 Y%2 Z-280").arg(target.x()).arg(target.y())), "Ok");
        scene.advance(3);
        QCOMPARE(scene.command("robot0", "M03 D0"), "Ok");
        QCOMPARE(scene.snapshot()["heldIndex"].toInt(), index);
        QCOMPARE(scene.command("robot0","G1 Z-220 F100"), "Ok");
        scene.advance(.2);
        QVERIFY(part()["z"].toDouble() > -280. && part()["z"].toDouble() < -255.);
        scene.advance(1);
        QCOMPARE(scene.command("robot0","M05 D0"), "Ok");
        scene.advance(.02);
        QVERIFY(part()["z"].toDouble() < -220. && part()["z"].toDouble() > -280.);
        scene.advance(1);
        QCOMPARE(part()["z"].toDouble(), -280.);
        QVERIFY(scene.setConnected("conveyor0", true));
        QCOMPARE(scene.command("conveyor0","M311 20"), "Ok");
        const auto initialX = part()["x"].toDouble();
        scene.advance(.5);
        QCOMPARE(part()["x"].toDouble(), initialX+10);
        QCOMPARE(scene.snapshot()["travel"].toDouble(), 10.);
    }
    void firmwareTimingReference()
    {
        using namespace FirmwareMotion;
        Rates rates;
        for (int i = 0; i < 2; ++i)
        {
            const float half = i ? 50 : 10;
            const Pose start{{-half, 0, -300}, 0}, end{{half, 0, -300}, 0};
            const QList<Model> models{Model::X1, Model::X2, Model::XS, Model::XS6};
            const double ms[2][4] = {{176.9184, 172.2004, 163.3351, 163.3351},
                                     {357.7231, 375.4773, 367, 367}};
            for (int j = 0; j < models.size(); ++j)
            {
                const auto motion = plan(models[j], start, end, rates);
                QVERIFY(motion.valid);
                QVERIFY2(std::abs(motion.seconds * 1000 - ms[i][j]) < .15,
                         qPrintable(QString::number(motion.seconds * 1000)));
            }
        }
        Pose start{{0, 0, -300}, 0}, end{{1, 0, -300}, 145}, contact;
        const auto rotating = plan(Model::XS6, start, end, rates);
        QVERIFY(rotating.seconds > plan(Model::XS6, start, {end.xyz, 0}, rates).seconds);
        for (auto model : {Model::XS4, Model::XS, Model::XS6})
        {
            const auto turn = plan(model, start, {start.xyz, 145}, defaults(model));
            QVERIFY(turn.valid);
            const double reference = model == Model::XS4 ? 0.269940 : 0.309623;
            QVERIFY(std::abs(turn.seconds - reference) < .00001);
        }
        auto heavy = defaults(Model::XS6);
        QVERIFY(updateControllerRates(Model::XS6, "M214 P1.9", heavy));
        auto unloaded = heavy;
        unloaded.payloadKg = 0;
        heavy.f = unloaded.f = 3100;
        heavy.j = unloaded.j = 1700000;
        const Pose across{{110, 0, -300}, 0};
        QVERIFY(plan(Model::XS6, start, across, heavy).seconds >
                plan(Model::XS6, start, across, unloaded).seconds);
        Plan legacy;
        QVERIFY(!intercept(Model::X2, start, end, {10, 0, 0}, rates, contact, legacy));
    }

    void movingPartRequiresLead()
    {
        const auto layout = WorkcellScene::starter();
        for (bool sync : {false, true})
        {
            WorkcellScene scene(layout);
            QVERIFY(scene.setConnected("robot0", true));
            QVERIFY(scene.setConnected("conveyor0", true));
            QCOMPARE(scene.command("conveyor0", "M311 35"), "Ok");
            QCOMPARE(scene.command("robot0", "SYNC (35,0,0)"), "Ok");
            const int id = 2;
            const auto part = scene.snapshot()["parts"].toArray()[id].toObject();
            const auto xy = WorkcellScene::local(layout["robot0"].toObject(),
                                                 {part["x"].toDouble(), part["y"].toDouble()});
            auto command = QString("G01 X%1 Y%2 Z-280 W45 F170").arg(xy.x()).arg(xy.y());
            QCOMPARE(scene.command("robot0", sync ? command + " SYNC" : command), "Ok");
            scene.advance(scene.snapshot()["plannedSeconds"].toDouble());
            QCOMPARE(scene.command("robot0", "M03 D0"), "Ok");
            QCOMPARE(scene.snapshot()["heldIndex"].toInt(), sync ? id : -1);
        }
    }
    void workcellViewNavigation()
    {
        const auto layout = WorkcellScene::orientedStarter();
        const QSize size(900, 600);
        WorkcellView3D view;
        view.fit(layout);
        const QPointF anchor(510, 380), delta(85, -40);
        const auto before = view.beltPoint(anchor, size);
        QVERIFY(before);
        view.zoom(.32, anchor, size);
        const auto after = view.beltPoint(anchor, size);
        QVERIFY(after && QLineF(*before, *after).length() < .01);
        view.pan(delta, size);
        const auto shifted = view.beltPoint(anchor + delta, size);
        QVERIFY(shifted && QLineF(*before, *shifted).length() < .01);
        view.orbit({0, -23 / .38});
        QVERIFY(!view.beltPoint(anchor, size));
        view.orbit({0, -100});
        QVERIFY(view.beltPoint(anchor, size));

        WorkcellCanvas canvas;
        canvas.resize(size);
        canvas.layoutData = layout;
        canvas.editable = true;
        canvas.fit();
        canvas.show();
        const auto initial = canvas.grab().toImage();
        QTest::mousePress(&canvas, Qt::LeftButton, Qt::ShiftModifier, anchor.toPoint());
        QTest::mouseMove(&canvas, (anchor + delta).toPoint());
        QTest::mouseRelease(&canvas, Qt::LeftButton, Qt::ShiftModifier, (anchor + delta).toPoint());
        QVERIFY(canvas.grab().toImage() != initial);
        QCOMPARE(canvas.layoutData, layout);
        canvas.findChild<QToolButton*>("viewFit")->click();
        QCOMPARE(canvas.grab().toImage(), initial);

        const QPointF global = canvas.mapToGlobal(anchor.toPoint());
        QWheelEvent scroll(anchor, global, {32,-22}, {}, Qt::NoButton, Qt::NoModifier,
                           Qt::ScrollUpdate, false);
        QApplication::sendEvent(&canvas, &scroll);
        const auto panned = canvas.grab().toImage();
        QVERIFY(panned != initial);
        QNativeGestureEvent pinch(Qt::ZoomNativeGesture, QPointingDevice::primaryPointingDevice(),
                                  2, anchor, anchor, global, .3, {});
        QApplication::sendEvent(&canvas, &pinch);
        QVERIFY(canvas.grab().toImage() != panned);
        QCOMPARE(canvas.layoutData, layout);
    }
    void deltaX2CadMeshFollowsSimulation()
    {
        const auto layout = WorkcellScene::orientedStarter();
        WorkcellView3D view;
        view.fit(layout);
        const QSize viewport(900, 600);
        const auto home = WorkcellScene(layout).snapshot();
        auto countWhiteHousing = [&](const QImage& image) {
            int count = 0;
            for (int y = 0; y < viewport.height() / 2; ++y)
                for (int x = 0; x < viewport.width(); ++x)
                {
                    const auto pixel = image.pixel(2*x, 2*y);
                    if (qRed(pixel) > 155 && qRed(pixel) == qGreen(pixel) &&
                        qRed(pixel) >= qBlue(pixel) && view.deviceAt({x,y}) == "robot0")
                        ++count;
                }
            return count;
        };
        const auto first = view.render(viewport, layout, home, {}).copy();
        QVERIFY(countWhiteHousing(first) > 1000);
        for (const auto& xy : {QPointF(-50,-95), QPointF(65,20), QPointF(15,65)})
        {
            auto pose = home;
            pose["x"] = xy.x();
            pose["y"] = xy.y();
            pose["z"] = -280;
            pose["w"] = 25;
            const auto moving = view.render(viewport, layout, pose, {}).copy();
            QVERIFY(countWhiteHousing(moving) > 1000);
            QVERIFY(moving != first);
            pose["w"] = 110;
            QVERIFY(view.render(viewport, layout, pose, {}) != moving);
        }
        auto differentRobot = layout;
        auto robot = differentRobot["robot0"].toObject();
        robot["model"] = "Delta X 1";
        differentRobot["robot0"] = robot;
        QVERIFY(countWhiteHousing(view.render(viewport, differentRobot, home, {})) == 0);
    }
    void commissionOrientedConveyorThroughSetup()
    {
        using namespace Automation;
        VariableManager::instance().updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        main.resize(1280, 800);
        main.show();
        // Install each device in an empty builder. No example program, mapping or recipe.
        QTimer::singleShot(0, &main, [&] {
            auto* builder = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(builder);
            auto dismiss = qScopeGuard([&] { builder->reject(); });
            auto* add = builder->findChild<QPushButton*>("sceneAddDevice");
            auto number = [&](QString name, double value) {
                auto* field = builder->findChild<QDoubleSpinBox*>("scene_" + name);
                QVERIFY(field && field->isVisible());
                field->setValue(value);
            };
            add->click();
            builder->findChild<QCheckBox*>("sceneDropTray")->click();
            add->click();
            number("angle", 30);
            builder->findChild<QCheckBox*>("sceneContinuousFeed")->click();
            builder->findChild<QCheckBox*>("sceneRandomAngles")->click();
            add->click();
            const auto upstream = WorkcellScene::orientedStarter()["camera0"].toObject();
            number("x", upstream["x"].toDouble());
            number("y", upstream["y"].toDouble());
            number("fieldWidth", 96);
            number("tilt", 24);
            dismiss.dismiss();
            builder->findChild<QPushButton*>("sceneApply")->click();
        });
        main.findChild<QPushButton*>("operateBuildCell")->click();
        auto* cell = main.SoftwareProjectManager->CurrentRobotWindow;
        QVERIFY(cell);
        auto sim = cell->DeviceManagerInstance->simulation();
        QVERIFY(sim);
        const auto layout = sim->snapshot()["layout"].toObject();
        WorkcellProjection projection(layout);
        auto capture = [](QWidget* widget, QString name) {
            const auto path = qEnvironmentVariable("DELTA_CONVEYOR_TUTORIAL_IMAGES");
            if (!path.isEmpty()) {
                QVERIFY(QDir().mkpath(path));
                QVERIFY(widget->grab().save(path + '/' + name + ".png"));
            }
        };
        capture(cell->findChild<QWidget*>("workcellLayoutTab"), "install");
        cell->openCustomerSetup("devices");
        cell->ui->pbConnectRobot->click();
        cell->ui->pbConveyorConnect->click();
        QTRY_COMPARE(sim->snapshot()["connected"].toArray().size(), 2);
        cell->openCustomerSetup("cameras");
        auto* vision = cell->findChild<MultiCameraVisionWorkspace*>();
        QVERIFY(vision);
        auto* session = vision->findChild<VisionCameraSession*>();
        QVERIFY(session);
        QString error;
        QVERIFY(!session->config().geometry.contains("mapping"));
        QVERIFY(session->config().orientation);
        vision->deviceWidget()->findChild<QToolButton*>("visionCameraRun")->click();
        QTRY_VERIFY(vision->scriptBridge()->cameraStatus("camera0")["Ready"].toBool());
        cell->openCustomerSetup("layout");
        cell->findChild<QPushButton*>("layoutSetupPicking")->click();
        auto* dialog = cell->findChild<AutomationSetupDialog*>();
        QVERIFY(dialog);
        auto* pages = dialog->findChild<QTabWidget*>();
        auto page = [pages](const QString& title) {
            for (int i = 0; i < pages->count(); ++i)
                if (pages->tabText(i) == title) pages->setCurrentIndex(i);
        };
        auto decimal = [&](QString key, double value) {
            auto* field = dialog->findChild<QDoubleSpinBox*>("automation_" + key);
            QVERIFY2(field, qPrintable(key));
            field->setValue(value);
        };
        page("Cell");
        decimal("safeZ",-238); decimal("travelFeed",170); decimal("processFeed",100);
        decimal("approachMm",12);
        dialog->findChild<QSpinBox*>("automation_timeoutMs")->setValue(3000);
        page("Workers");
        decimal("queueTravelMm",400);
        dialog->findChild<QSpinBox*>("automation_queueMaxAgeMs")->setValue(14000);
        auto* view = dialog->findChild<QComboBox*>("automationWorkerView");
        decimal("workers_0_zone.minX",-50); decimal("workers_0_zone.maxX",80);
        decimal("workers_0_zone.minY",-95); decimal("workers_0_zone.maxY",25);
        view->setCurrentText("Place");
        decimal("workers_0_destination.x",15); decimal("workers_0_destination.y",65);
        decimal("workers_0_destination.z",-275); decimal("workers_0_destination.w",90);
        view->setCurrentText("Tool");
        for (auto pair : {qMakePair("on","M03 D0"),qMakePair("off","M05 D0"),qMakePair("feedback","Sim.Grip")})
            dialog->findChild<QLineEdit*>("automation_workers_0_" + QString(pair.first))->setText(pair.second);
        view->setCurrentText("Pickup");
        capture(pages->currentWidget(), "workers");
        dialog->findChild<QPushButton*>("automationStartCalibration")->click();
        auto* panel = pages->currentWidget();
        auto* tasks = panel->findChild<QListWidget*>("calibrationTasks");
        auto* samples = panel->findChild<QTabWidget*>();
        auto* fit = panel->findChild<QTableWidget*>("calibrationFit");
        auto* check = panel->findChild<QTableWidget*>("calibrationCheck");
        auto* paste = panel->findChild<QPushButton*>("calibrationPaste");
        auto* apply = panel->findChild<QPushButton*>("calibrationApply");
        auto* result = panel->findChild<QLabel*>("calibrationResult");
        QWidget* cameraPreview = nullptr;
        for (auto* widget : vision->findChildren<QWidget*>())
            if (widget->accessibleName() == "Camera preview") cameraPreview = widget;
        QVERIFY(cameraPreview);
        for (const auto& key : QStringList{"joint/0/W","tool/0/0","io/0/0","pose/worker0",
                                            "camera/camera0","frame/conveyor0","belt/input",
                                            "latency/input","angle/0","trial/0"}) {
            const auto list = Calibration::tasks(dialog->recipe());
            auto task = std::find_if(list.begin(),list.end(),[&](const auto& t) { return t.key == key; });
            QVERIFY2(task != list.end(), qPrintable(key));
            tasks->setCurrentRow(int(task - list.begin()));
            auto data = CalibrationFixtures::record(*task);
            if (key == "angle/0")
                for (auto set : {"fit","check"}) {
                    QJsonArray rows;
                    for (auto value : data[set].toArray()) {
                        auto pair = value.toArray();
                        pair[1] = pair[0].toDouble() + 30.;
                        rows.append(pair);
                    }
                    data[set] = rows;
                }
            if (key == "frame/conveyor0") {
                for (auto set : {"fit","check"}) {
                    QJsonArray rows;
                    for (auto value : data[set].toArray()) {
                        auto row = value.toArray();
                        auto xyz = projection.surface(row[0].toDouble(), row[1].toDouble());
                        row[3] = xyz.x(); row[4] = xyz.y() - 45.; row[5] = -280.;
                        rows.append(row);
                    }
                    data[set] = rows;
                }
            }
            if (task->method == "trial") {
                QJsonArray observations;
                for (auto pose : {QJsonArray{-25,-55,-280,30}, QJsonArray{45,0,-280,135},
                                  QJsonArray{15,65,-275,90}}) {
                    const auto cmd = QString("G01 X%1 Y%2 Z%3 W%4 F170")
                        .arg(pose[0].toInt()).arg(pose[1].toInt()).arg(pose[2].toInt()).arg(pose[3].toInt());
                    QCOMPARE(sim->command("robot0", cmd), QString("Ok"));
                    QTRY_VERIFY(!sim->snapshot()["moving"].toBool());
                    const auto seen = sim->snapshot();
                    pose.append(0); pose.append(0);
                    for (auto axis : {"x","y","z","w"}) pose.append(seen[axis]);
                    pose.append(0); pose.append(0);
                    observations.append(pose);
                }
                data["check"] = observations;
            }
            if (key == "camera/camera0") {
                QVERIFY(!panel->findChild<QPushButton*>("calibrationCapture")->isEnabled());
                auto* picker = panel->findChild<QPushButton*>("calibrationPickMarks");
                QVERIFY(picker && picker->isVisibleTo(dialog));
                QTimer::singleShot(0,dialog,[&] {
                    auto* wizard = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    QVERIFY(wizard);
                    auto* image = wizard->findChild<QWidget*>("markImage");
                    auto* add = wizard->findChild<QPushButton*>("markAdd");
                    QVERIFY(image && add);
                    // A failed assertion must not strand the test in the modal event loop.
                    auto dismiss = qScopeGuard([&] { wizard->reject(); });
                    const auto size = QSizeF(640,480).scaled(image->size(),Qt::KeepAspectRatio);
                    const QPointF origin((image->width()-size.width())/2.,(image->height()-size.height())/2.);
                    const QList<QPointF> marks{{-155,-13},{-103,-13},{-103,16},{-155,16},{-142,4},{-120,-5}};
                    for (int i = 0; i < marks.size(); ++i) {
                        QCOMPARE(samples->currentWidget(),i < 4 ? fit : check);
                        QVERIFY(!add->isEnabled());
                        const auto mark = marks[i];
                        const auto px = projection.pixel(projection.surface(mark.x(),mark.y()));
                        QTest::mouseClick(image,Qt::LeftButton,Qt::NoModifier,(origin + px * (size.width()/640.)).toPoint());
                        wizard->findChild<QLineEdit*>("markCoordinate0")->setText(QString::number(mark.x()));
                        QVERIFY(!add->isEnabled());
                        wizard->findChild<QLineEdit*>("markCoordinate1")->setText(QString::number(mark.y()));
                        QVERIFY(add->isEnabled());
                        if (i == 2) capture(wizard, "pick-marks");
                        add->click();
                    }
                    QCOMPARE(fit->rowCount(),4);
                    QCOMPARE(check->rowCount(),2);
                    dismiss.dismiss();
                });
                picker->click();
                QVERIFY2(result->text().startsWith("Max"),qPrintable(result->text()));
                QTest::mouseClick(cameraPreview,Qt::LeftButton,Qt::ShiftModifier,cameraPreview->rect().center());
                QVERIFY(QApplication::clipboard()->mimeData()->hasFormat("application/x-deltax-camera-pixel"));
                // A pixel from a different camera must never create a row even in a camera task.
                const auto* oldMime = QApplication::clipboard()->mimeData();
                const auto format = QStringLiteral("application/x-deltax-camera-pixel");
                auto wrongSource = QJsonDocument::fromJson(oldMime->data(format)).object();
                wrongSource["camera"] = "camera1";
                auto* wrongMime = new QMimeData;
                wrongMime->setText(oldMime->text());
                wrongMime->setData(format,QJsonDocument(wrongSource).toJson());
                QApplication::clipboard()->setMimeData(wrongMime);
                paste->click();
                QCOMPARE(check->rowCount(),2);
                tasks->setCurrentRow(0);
                const int before = fit->rowCount();
                paste->click();
                QCOMPARE(fit->rowCount(),before);
                tasks->setCurrentRow(int(task-list.begin()));
            } else {
                for (auto set : {"fit","check"}) {
                    auto* table = QString(set) == "fit" ? fit : check;
                    const auto rows = data[set].toArray();
                    table->setRowCount(rows.size());
                    for (int i = 0; i < rows.size(); ++i) {
                        const auto row = rows[i].toArray();
                        for (int j = 0; j < row.size(); ++j)
                            table->setItem(i,j,new QTableWidgetItem(row[j].toVariant().toString()));
                    }
                }
            }
            panel->findChild<QPushButton*>("calibrationSolve")->click();
            QVERIFY2(result->text().startsWith("Max"),qPrintable(key + " " + result->text()));
            if (key == "camera/camera0" || key == "belt/input" || key == "frame/conveyor0")
                capture(panel, key.section('/',0,0));
            apply->click();
            QCOMPARE(result->text(),QString("Applied"));
        }
        auto ready = dialog->recipe();
        QVERIFY2(Calibration::pending(ready).isEmpty(),qPrintable(Calibration::pending(ready).join(';')));
        dialog->findChild<QCheckBox*>("automation_dryRun")->setChecked(false);
        QTRY_VERIFY(!dialog->result().programs.isEmpty() && dialog->result().programs.first().source.startsWith("; @calibration "));
        QVERIFY2(dialog->result().valid(), qPrintable(dialog->result().errors.join(';')));
        const auto source = dialog->result().programs.first().source;
        QVERIFY(source.contains("ConveyorAngle"));
        QVERIFY(!dialog->findChild<QPlainTextEdit*>("automationSourcePreview")->toPlainText().startsWith("; @calibration "));
        dialog->findChild<QPushButton*>("automationCreatePrograms")->click();
        const int index = cell->ui->cbProgramThreadID->currentIndex();
        QCOMPARE(cell->programSnapshot()[index].toObject()["source"].toString(),source);
        QSignalSpy ended(cell->GcodeScripts[index], &GcodeScript::ExecutionFinished);
        // The one-belt recipe uses an independently controlled continuous conveyor.
        bool sawHeading = false;
        QObject captureLifetime;
        connect(session, &VisionCameraSession::resultReady, &captureLifetime, [&](const MultiVision::Result& result) {
            if (sawHeading) return;
            for (const auto& track : result.tracks)
                if (track.confirmed && !track.missed && track.worldAngleValid && !track.angleAxial &&
                    QRectF(45,45,550,390).contains(track.box)) {
                    sawHeading = true;
                    capture(cameraPreview, "detector");
                    break;
                }
        });
        cell->ui->pbHome->click();
        QTRY_VERIFY(cell->ui->leZ->text().toDouble() < -200);
        cell->ui->cbConveyorMode->setCurrentIndex(1);
        QTRY_VERIFY(cell->ui->pbSetConveyorSpeed->isEnabled());
        cell->ui->leConveyorXSpeed->setText("35");
        cell->ui->pbSetConveyorSpeed->click();
        QTRY_COMPARE(sim->snapshot()["speed"].toDouble(),35.);
        QVERIFY(cell->ui->pbExecuteGcodes->isVisible());
        cell->ui->pbExecuteGcodes->click();
        QTRY_VERIFY_WITH_TIMEOUT(!ended.isEmpty(),20000);
        QVERIFY2(ended.first()[0].toBool(),qPrintable(ended.first()[1].toString()));
        QVERIFY(sawHeading);
        const auto state = sim->snapshot();
        QCOMPARE(state["placedCount"].toInt(),1);
        QVERIFY(std::abs(std::remainder(state["lastPlacedHeading"].toDouble()-90.,360.)) < 2.);
        qInfo() << "Commissioned worker: grip error (mm)" << state["lastGripError"]
                << "placed heading (deg)" << state["lastPlacedHeading"];
        cell->openCustomerSetup("layout");
        QTest::qWait(100);
        capture(cell->findChild<QWidget*>("workcellLayoutTab"),"placed");
    }
    void objectDetectorPracticeRunsWithoutDeviceCommands()
    {
        auto& variables = VariableManager::instance();
        variables.updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        auto* cell = main.createSimulationCell();
        const auto scope = cell->ProjectName;
        const auto cleanup = qScopeGuard([&] {
            variables.removeVarScoped(scope);
            variables.updateVar("Workspace.Projects", QStringList{});
        });
        auto* workspace = cell->findChild<MultiCameraVisionWorkspace*>();
        QVERIFY(workspace);
        auto* guide = workspace->findChild<QToolButton*>("visionGuide");
        QVERIFY(guide);
        guide->click();
        auto* topic = main.findChild<QComboBox*>("customerHelpTopic");
        auto* help = main.findChild<QTextBrowser*>("customerHelpBrowser");
        QVERIFY(topic && help);
        QCOMPARE(topic->currentData().toString(), QString("multi-camera-vision.md"));
        QVERIFY(help->toPlainText().contains("Practice with three parts"));

        QTemporaryDir files;
        QVERIFY(files.isValid());
        const auto imagePath = files.filePath("parts.png");
        QVERIFY(QFile::copy(":/docs/assets/object-detector-parts.png", imagePath));
        main.SetDefaultPage(MainWindow::PAGE_PROJECT);
        cell->openCustomerSetup("cameras");
        workspace->findChild<QPushButton*>("visionOpenCameraDevices")->click();
        QCOMPARE(cell->ui->twDevices->currentWidget(), workspace->deviceWidget());
        QTimer::singleShot(0, workspace, [&] {
            auto* dialog = workspace->findChild<QDialog*>("visionAddCameraDialog");
            if (!dialog) {
                if (auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget())) modal->reject();
                return;
            }
            dialog->findChild<QLineEdit*>("visionAddCameraName")->setText("Practice");
            dialog->findChild<QLineEdit*>("visionAddCameraAddress")->setText(imagePath);
            dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        });
        workspace->deviceWidget()->findChild<QPushButton*>("visionAddCamera")->click();
        QString cameraId;
        for (auto* session : workspace->findChildren<VisionCameraSession*>())
            if (session->config().name == "Practice") cameraId = session->config().id;
        QVERIFY(!cameraId.isEmpty());
        auto status = [&] { return workspace->scriptBridge()->cameraStatus(cameraId); };
        QTRY_COMPARE(status()["State"].toString(), QString("Live"));
        QCOMPARE(status()["Ready"].toInt(), 0);
        const auto labels = workspace->findChildren<QLabel*>("visionCameraStatus");
        QVERIFY(std::any_of(labels.cbegin(), labels.cend(), [](auto* label) {
            return label->text().contains("Preview only");
        }));

        auto* picker = workspace->findChild<QComboBox*>("visionActiveCamera");
        QCOMPARE(picker->currentData().toString(), cameraId);
        auto* options = workspace->findChild<QTabWidget*>("visionDetectorOptions");
        QVERIFY(options->isHidden());
        workspace->findChild<QCheckBox*>("visionBlobEnabled")->setChecked(true);
        QVERIFY(!options->isHidden() && options->isTabVisible(0));
        QVERIFY(!options->isTabVisible(1));
        workspace->deviceWidget()->findChildren<QToolButton*>("cameraDeviceView").last()->click();
        QCOMPARE(picker->currentData().toString(), cameraId);
        auto* focus = workspace->findChild<QPushButton*>("visionFocusCamera");
        QVERIFY(focus->isChecked());
        focus->click();
        QVERIFY(!focus->isChecked());
        QTRY_COMPARE(status()["Count"].toInt(), 3);
        QTRY_COMPARE(status()["TrackCount"].toInt(), 3);
        QTRY_COMPARE(workspace->findChild<QTableWidget*>("visionObjects")->rowCount(), 3);
        const auto screenshotDir = qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");
        if (!screenshotDir.isEmpty()) {
            QVERIFY(QDir().mkpath(screenshotDir));
            main.resize(1400, 800);
            main.show();
            focus->click();
            QTest::qWait(50);
            QVERIFY(main.grab().save(screenshotDir + "/camera-devices-detector.png"));
            focus->click();
        }
        workspace->findChild<QCheckBox*>("visionInspectionEnabled")->setChecked(true);
        workspace->findChild<QComboBox*>("visionInspectionAlgorithm")->setCurrentText("Blob");
        auto* minimum = workspace->findChild<QSpinBox*>("visionMinimumCount");
        auto* maximum = workspace->findChild<QSpinBox*>("visionMaximumCount");
        minimum->setValue(3);
        QTRY_COMPARE(status()["Verdict"].toString(), QString("OK"));
        maximum->setValue(2);
        QTRY_COMPARE(status()["Verdict"].toString(), QString("NG"));
        minimum->setValue(3);
        QTRY_COMPARE(status()["Verdict"].toString(), QString("OK"));

        auto* review = workspace->findChild<QPushButton*>("visionReview");
        review->click();
        QTRY_COMPARE(status()["State"].toString(), QString("Review"));
        QCOMPARE(status()["Ready"].toInt(), 0);
        review->click();
        QTRY_VERIFY(status()["Ready"].toBool());

        auto* program = cell->GcodeScripts.first();
        QSignalSpy finished(program, &GcodeScript::ExecutionFinished);
        QSignalSpy deviceCommands(program, &GcodeScript::SendGcodeToDevice);
        const auto script = QString("M98 PvisionWait(\"%1\", #Practice, 5000)\n"
                                    "M98 PvisionObject(\"%1\", 0, #Part)\n").arg(cameraId);
        QString error;
        QVERIFY2(cell->startGScript(0, script, &error, false, true), qPrintable(error));
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(finished.first().first().toBool());
        QCOMPARE(variables.getVarScoped(scope, "Practice.Count").toInt(), 3);
        QCOMPARE(variables.getVarScoped(scope, "Part.Found").toInt(), 1);
        QCOMPARE(variables.getVarScoped(scope, "Part.WorldValid").toInt(), 0);
        QVERIFY(deviceCommands.isEmpty());
    }
    void conveyorTutorialLoadsItsFigures_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("heading");
        QTest::newRow("en") << QString("delta-x2-conveyor-tutorial.md") << QString("Generate, read and run the GScript");
        QTest::newRow("vi") << QString("delta-x2-conveyor-tutorial-vi.md") << QString("Tạo GScript và chạy một vật");
    }
    void conveyorTutorialLoadsItsFigures()
    {
        VariableManager::instance().updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        auto* topic = main.findChild<QComboBox*>("customerHelpTopic");
        auto* browser = main.findChild<QTextBrowser*>("customerHelpBrowser");
        QVERIFY(topic && browser);
        QFETCH(QString, file);
        QFETCH(QString, heading);
        const int index = topic->findData(file);
        QVERIFY(index >= 0);
        topic->setCurrentIndex(index);
        QVERIFY(browser->toPlainText().contains(heading));
        QSet<QString> figures;
        auto* document = browser->document();
        for (auto block = document->begin(); block.isValid(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const auto format = it.fragment().charFormat();
                if (!format.isImageFormat()) continue;
                const auto name = format.toImageFormat().name();
                const auto resource = document->resource(QTextDocument::ImageResource, QUrl(name));
                QVERIFY2(!resource.value<QPixmap>().isNull() || !resource.value<QImage>().isNull(),qPrintable(name));
                figures.insert(name);
            }
        }
        QCOMPARE(figures.size(),8);
    }
    void beginnerBuildsConveyorAndRunsPreview()
    {
        VariableManager::instance().updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        main.show();
        auto* build = main.findChild<QPushButton*>("operateBuildCell");
        QVERIFY(build && build->isVisible());
        QTimer::singleShot(0, &main, [&] {
            auto* builder = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(builder);
            auto dismiss = qScopeGuard([&] { builder->reject(); });
            auto* add = builder->findChild<QPushButton*>("sceneAddDevice");
            auto* create = builder->findChild<QPushButton*>("sceneApply");
            QVERIFY(add && create);
            for (const auto name : {"Add Delta X 2", "Add Conveyor", "Add Camera"}) {
                QCOMPARE(add->text(), QString(name));
                QVERIFY(!create->isEnabled());
                QTest::mouseClick(add, Qt::LeftButton);
            }
            QVERIFY(create->isEnabled());
            dismiss.dismiss();
            QTest::mouseClick(create, Qt::LeftButton);
        });
        QTest::mouseClick(build, Qt::LeftButton);
        auto* cell = main.SoftwareProjectManager->CurrentRobotWindow;
        QVERIFY(cell);
        auto sim = cell->DeviceManagerInstance->simulation();
        QVERIFY(sim);
        QCOMPARE(sim->snapshot()["layout"].toObject(), WorkcellScene::starter());
        auto* setup = cell->findChild<QPushButton*>("layoutSetupPicking");
        QVERIFY(setup && setup->isVisible());
        QTest::mouseClick(setup, Qt::LeftButton);
        auto* dialog = cell->findChild<AutomationSetupDialog*>();
        QVERIFY(dialog && dialog->isVisible());
        auto* measure = dialog->findChild<QPushButton*>("automationStartCalibration");
        QVERIFY(measure && measure->isVisible());
        QTest::mouseClick(measure, Qt::LeftButton);
        auto* tasks = dialog->findChild<QListWidget*>("calibrationTasks");
        QVERIFY(tasks && tasks->isVisible() && tasks->currentRow() == 0);
        auto* create = dialog->findChild<QPushButton*>("automationCreatePrograms");
        QCOMPARE(create->text(), QString("Create preview program"));
        QVERIFY2(create->isEnabled(), qPrintable(dialog->result().errors.join(", ")));
        QTest::mouseClick(create, Qt::LeftButton);
        auto* run = cell->ui->pbExecuteGcodes;
        QVERIFY(run->isVisible());
        const int index = cell->ui->cbProgramThreadID->currentIndex();
        QSignalSpy finished(cell->GcodeScripts[index], &GcodeScript::ExecutionFinished);
        QSignalSpy commands(cell->GcodeScripts[index], &GcodeScript::SendGcodeToDevice);
        QTest::mouseClick(run, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);
        QVERIFY2(finished.first()[0].toBool(), qPrintable(finished.first()[1].toString()));
        QCOMPARE(commands.size(), 0);
    }
    void welcomeStartsAnIsolatedConveyorDemo()
    {
        VariableManager::instance().updateVar("Workspace.Projects",QStringList{});
        MainWindow main;
        main.show();
        auto* operate = main.findChild<CustomerWorkspace*>();
        auto* demo = operate->findChild<QPushButton*>("operateRunDemo");
        QVERIFY(demo && demo->isVisibleTo(operate));
        demo->click();
        auto* cell = main.SoftwareProjectManager->CurrentRobotWindow;
        QVERIFY(cell);
        auto sim = cell->DeviceManagerInstance->simulation();
        QVERIFY(sim);
        QCOMPARE(sim->snapshot()["layout"].toObject(),WorkcellScene::orientedStarter());
        QTRY_VERIFY_WITH_TIMEOUT(sim->snapshot()["placedCount"].toInt() >= 1,16000);
        auto* stop = cell->findChild<QPushButton*>("runInclinedPick");
        QCOMPARE(stop->text(),QString("Stop after pick"));
        QSignalSpy finished(cell->GcodeScripts[0],&GcodeScript::ExecutionFinished);
        stop->click();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,8000);
        QVERIFY(finished.first()[0].toBool());
    }
    void layoutRunsEditedPickProgram()
    {
        VariableManager::instance().updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        auto* cell = main.createLayoutCell(WorkcellScene::orientedStarter(), nullptr, false, true);
        QVERIFY(cell);
        const QString edited = "#Tutorial.Edited = 17\n";
        cell->ui->pteGcodeArea->setPlainText(edited);
        QSignalSpy finished(cell->GcodeScripts[0],&GcodeScript::ExecutionFinished);
        auto* run = cell->findChild<QPushButton*>("runInclinedPick");
        run->click();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,8000);
        QVERIFY2(finished.first()[0].toBool(),qPrintable(finished.first()[1].toString()));
        QCOMPARE(cell->ui->pteGcodeArea->toPlainText(),edited);
        QCOMPARE(VariableManager::instance().getVarScoped(cell->ProjectName,"Tutorial.Edited").toInt(),17);
        QCOMPARE(run->text(),QString("Start picking"));
    }
    void continuousOrientedPlacement()
    {
        VariableManager::instance().updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        main.show();
        auto* cell = main.createLayoutCell(WorkcellScene::orientedStarter(), nullptr, false, true);
        QVERIFY(cell);
        auto sim = cell->DeviceManagerInstance->simulation();
        auto* run = cell->findChild<QPushButton*>("runInclinedPick");
        QVERIFY(run);
        QSignalSpy finished(cell->GcodeScripts[0], &GcodeScript::ExecutionFinished);
        run->click();
        QSet<int> headings;
        double maxError = 0;
        for (int n = 1; n <= 10; ++n) {
            QTRY_VERIFY_WITH_TIMEOUT(sim->snapshot()["placedCount"].toInt() >= n || !finished.isEmpty(), 12000);
            QVERIFY2(finished.isEmpty(), qPrintable(finished.value(0).value(1).toString()));
            const auto state = sim->snapshot();
            QCOMPARE(state["placedCount"].toInt(), n);
            headings.insert(state["lastGripW"].toInt());
            const double error = std::abs(std::remainder(state["lastPlacedHeading"].toDouble() - 90., 360.));
            maxError = qMax(maxError, error);
            QVERIFY2(error < 2., qPrintable(QString("Placement %1: directed error %2 degrees").arg(n).arg(error)));
        }
        QVERIFY(headings.size() >= 3);
        run->click();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 6000);
        QVERIFY2(finished.first()[0].toBool(), qPrintable(finished.first()[1].toString()));
        qInfo() << "Distinct pick headings" << headings << "largest placement error (deg)" << maxError;
    }
    void diagonalContinuousPick()
    {
        VariableManager::instance().updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        main.show();
        const auto layout = WorkcellScene::diagonalStarter();
        const WorkcellProjection projection(layout);
        const auto pixels = projection.pixel(projection.surface(-120, 0)) -
                            projection.pixel(projection.surface(-130, 0));
        QVERIFY(pixels.x() > 10 && pixels.y() < -10);
        QCOMPARE(projection.along.z(), 0.f);
        auto* cell = main.createLayoutCell(layout, nullptr, false, true);
        QVERIFY(cell);
        auto sim = cell->DeviceManagerInstance->simulation();
        auto* run = cell->findChild<QPushButton*>("runInclinedPick");
        QVERIFY(run);
        QSignalSpy finished(cell->GcodeScripts[0], &GcodeScript::ExecutionFinished);
        QSignalSpy checkpoints(cell->GcodeScripts[0], &GcodeScript::CheckpointSaved);
        run->click();
        QTRY_VERIFY_WITH_TIMEOUT(sim->snapshot()["placedCount"].toInt() >= 8 || !finished.isEmpty(), 45000);
        QVERIFY2(finished.isEmpty(), qPrintable(finished.value(0).value(1).toString()));
        QTRY_VERIFY_WITH_TIMEOUT(sim->snapshot()["held"].toBool(), 6000);
        run->click(); // Finish the transfer already in progress.
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 6000);
        QVERIFY2(finished.first()[0].toBool(), qPrintable(finished.first()[1].toString()));
        QSet<QString> items;
        for (const auto& signal : checkpoints) {
            const auto event = signal.first().toJsonObject();
            if (event["phase"] != "placed") continue;
            items.insert(event["uid"].toString());
            QCOMPARE(event["cycle"].toInt(), items.size());
        }
        QVERIFY(items.size() >= 9);
        const auto state = sim->snapshot();
        QCOMPARE(state["placedCount"].toInt(), items.size());
        QCOMPARE(state["parts"].toArray().size(), 6);
        QVERIFY(!state["held"].toBool());
        QCOMPARE(state["z"].toDouble(), -238.);
        QCOMPARE(state["lastGripW"].toDouble(), 45.);
        QCOMPARE(state["w"].toDouble(), 90.);
        QCOMPARE(run->text(), QString("Start picking"));
    }
    void inclinedPickPresentation()
    {
        VariableManager::instance().updateVar("Workspace.Projects",QStringList{});
        MainWindow main;
        main.show();
        const auto layout=WorkcellScene::inclinedStarter();
        auto* cell=main.createLayoutCell(layout,nullptr,false,true);
        QVERIFY(cell);
        auto sim=cell->DeviceManagerInstance->simulation();
        auto* run=cell->findChild<QPushButton*>("runInclinedPick");
        QVERIFY(run);
        QSignalSpy finished(cell->GcodeScripts[0],&GcodeScript::ExecutionFinished);
        struct Frame { qint64 time; QJsonObject state; };
        QList<Frame> frames;
        QElapsedTimer clock;clock.start();
        auto sample=[&]{frames.append({clock.elapsed(),sim->snapshot()});};
        QTimer tick;connect(&tick,&QTimer::timeout,&tick,sample);tick.start(33);
        sample();run->click();
        QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty(),16000);
        QVERIFY2(finished.first()[0].toBool(),qPrintable(finished.first()[1].toString()));
        QTest::qWait(200);tick.stop();sample();
        int held=-1;
        for (const auto& f:frames) if(f.state["held"].toBool()) held=f.state["heldIndex"].toInt();
        QVERIFY(held>=0);
        const auto last=frames.last().state;
        auto placed=last["parts"].toArray()[held].toObject();
        QVERIFY(std::abs(placed["x"].toDouble()-15)<.1 && std::abs(placed["y"].toDouble()-110)<.1);
        QCOMPARE(placed["z"].toDouble(),-275.);
        QCOMPARE(last["lastGripW"].toDouble(),45.);
        QCOMPARE(last["w"].toDouble(),90.);
        QVERIFY(last["lastGripError"].toDouble(-1)>=0 && last["lastGripError"].toDouble()<3.);
        QVERIFY(run->isEnabled());
        qInfo()<<"inclined pick error (mm)"<<last["lastGripError"].toDouble()<<"observed frames"<<frames.size();
        const auto directory=qEnvironmentVariable("DELTA_INCLINED_TRACE");
        if(directory.isEmpty())return;
        QVERIFY(QDir().mkpath(directory));
        QFile list(directory+"/frames.ffconcat"); QVERIFY(list.open(QIODevice::WriteOnly));
        QTextStream stream(&list);stream<<"ffconcat version 1.0\n";
        WorkcellView3D view; view.fit(layout);
        bool lifted=false;
        for(int i=0;i<frames.size();++i){
            const auto& f=frames[i];auto state=f.state;
            auto image=view.render({920,620},layout,state,{}).copy();
            QPainter painter(&image);
            const auto w=state["w"].toDouble(), z=state["z"].toDouble();
            const bool holding=state["held"].toBool();
            const QString phase=holding ? (w>46 ? "Transfer and turn" : "Grip and lift") :
                lifted ? "Placed" : w>0 ? "Intercept" : "Track";
            lifted |= holding;
            painter.fillRect(0,0,image.width(),65,QColor("#182730"));
            painter.setPen(Qt::white);painter.setFont(QFont("Helvetica",15));
            painter.drawText(18,25,"Delta X 2   |   "+phase);
            painter.setFont(QFont("Helvetica",12));painter.setPen(QColor("#bee2df"));
            painter.drawText(18,50,QString("Camera 24°    Belt 8°    %1 mm/s    W %2°    Z %3 mm    %4 s")
                .arg(state["speed"].toDouble(),0,'f',0).arg(w,0,'f',1).arg(z,0,'f',1).arg(f.time/1000.,0,'f',2));
            painter.end();
            auto name=QString("frame-%1.png").arg(i,4,10,QChar('0'));
            QVERIFY(image.save(directory+"/"+name));
            stream<<"file "<<name<<"\nduration "<<(i+1<frames.size() ? qMax(qint64(1),frames[i+1].time-f.time)/1000. : 1.)<<"\n";
            if(i+1==frames.size())stream<<"file "<<name<<"\n";
        }
    }
    void beltControlsOnSimulatedRobot()
    {
        VariableManager::instance().updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        main.show();
        auto* cell = main.createLayoutCell(WorkcellScene::upstreamStarter(), nullptr, false, true);
        QVERIFY(cell && cell->DeviceManagerInstance->simulation());
        auto sim = cell->DeviceManagerInstance->simulation();
        cell->openCustomerSetup("devices");
        cell->ui->pbConnectRobot->click();
        QTRY_VERIFY(sim->snapshot()["connected"].toArray().contains("robot0"));
        cell->openCustomerSetup("programs");
        QFile file(":/script-example/object-detector-pick-place/belt-speed-tune.gcode");
        QVERIFY(file.open(QIODevice::ReadOnly));
        QString program = QString::fromUtf8(file.readAll());
        program.replace("#BeltTune.Move = 0", "#BeltTune.Move = 1");
        auto* worker = cell->GcodeScripts[0];
        auto* out = cell->findChild<QDoubleSpinBox*>("beltOutbound");
        auto* back = cell->findChild<QDoubleSpinBox*>("beltReturn");
        auto* apply = cell->findChild<QPushButton*>("beltApply");
        auto* stop = cell->findChild<QPushButton*>("beltStopAtA");
        QVERIFY(out && back && apply && stop);
        QSignalSpy ended(worker, &GcodeScript::ExecutionFinished);
        QStringList moves;
        connect(worker, &GcodeScript::SendGcodeToDevice, cell, [&](const QString&, const QString& cmd) {
            if (cmd.startsWith("G01")) moves.append(cmd);
        });
        cell->ui->pteGcodeArea->setPlainText(program);
        cell->ui->pbExecuteGcodes->click();
        QTRY_VERIFY_WITH_TIMEOUT(moves.size() >= 2, 6000);
        QVERIFY(stop->isVisibleTo(cell));
        out->setValue(80);
        back->setValue(150);
        QVERIFY(apply->isEnabled());
        apply->click();
        QCOMPARE(apply->text(), QString("Queued"));
        QTRY_VERIFY_WITH_TIMEOUT(moves.size() >= 4, 6000);
        stop->click();
        QVERIFY(!stop->isEnabled());
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 6000);
        QVERIFY2(ended.first()[0].toBool(), qPrintable(ended.first()[1].toString()));
        QCOMPARE(moves.size(), 5);
        QVERIFY(moves[2].endsWith("F90"));
        QVERIFY(moves[3].endsWith("F80"));
        QVERIFY(moves[4].endsWith("F150"));
        QCOMPARE(sim->snapshot()["x"].toDouble(), 0.);
        QCOMPARE(sim->snapshot()["y"].toDouble(), 0.);
        QCOMPARE(sim->snapshot()["z"].toDouble(), -238.);
        QVERIFY(!cell->recoveryStatus()["required"].toBool());
        QTRY_COMPARE(cell->cellStateName(), QString("Ready"));
        cell->ui->pteGcodeArea->setPlainText("#AfterStopAtA = 1");
        cell->ui->pbExecuteGcodes->click();
        QTRY_COMPARE(ended.size(), 2);
        QVERIFY(ended.last()[0].toBool());
    }

    void upstreamEncoderlessPick_data()
    {
        QTest::addColumn<bool>("interrupt");
        QTest::newRow("place") << false;
        QTest::newRow("interrupted-with-part") << true;
    }
    void upstreamEncoderlessPick()
    {
        VariableManager::instance().updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        main.show();
        auto* cell = main.createLayoutCell(WorkcellScene::upstreamStarter(), nullptr, false, true);
        QVERIFY(cell);
        auto sim = cell->DeviceManagerInstance->simulation();
        QVERIFY(sim);
        cell->openCustomerSetup("devices");
        cell->ui->pbConnectRobot->click();
        cell->ui->pbConveyorConnect->click();
        QTRY_COMPARE(sim->snapshot()["connected"].toArray().size(), 2);
        auto* vision = cell->findChild<MultiCameraVisionWorkspace*>();
        QVERIFY(vision);
        cell->openCustomerSetup("cameras");
        vision->deviceWidget()->findChild<QToolButton*>("visionCameraRun")->click();
        QTRY_VERIFY(vision->scriptBridge()->cameraStatus("camera0")["Ready"].toBool());
        QFETCH(bool, interrupt);
        auto program = cell->programSnapshot().first().toObject()["source"].toString();
        QVERIFY(program.contains("PvisionMove"));
        if (interrupt)
            program.replace(" M98 PvisionComplete", " M98 Passert(0, \"Interrupted with part\")\n M98 PvisionComplete");
        QSignalSpy ended(cell->GcodeScripts[0], &GcodeScript::ExecutionFinished);
        QString error;
        QVERIFY2(cell->startGScript(0, program, &error, true, true, true), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(!ended.isEmpty(), 15000);
        if (interrupt) {
            QVERIFY(!ended.first()[0].toBool());
            QVERIFY2(ended.first()[1].toString().contains("Interrupted with part"),qPrintable(ended.first()[1].toString()));
            QVERIFY(sim->snapshot()["held"].toBool());
            QVERIFY(cell->recoveryStatus()["required"].toBool());
            QVERIFY(!cell->startGScript(0,program,&error,true,true,true));
            QVERIFY(sim->snapshot()["held"].toBool());
            return;
        }
        if (!ended.first()[0].toBool()) {
            qInfo() << "Scene at fault" << sim->snapshot();
            for (const auto key : {"Part.ContactMs","Part.X","Part.Y","Part.Z","Part.ObservationAgeMs","Part.ExtrapolatedMm","Part.VelocityX","Job.On","Sim.Grip"})
                qInfo() << key << VariableManager::instance().getVarScoped(cell->ProjectName,key);
        }
        QVERIFY2(ended.first()[0].toBool(), qPrintable(ended.first()[1].toString()));
        const auto state = sim->snapshot();
        QCOMPARE(state["speed"].toDouble(), 35.);
        QCOMPARE(state["lastGripW"].toDouble(), 45.);
        QVERIFY(state["lastGripError"].toDouble(-1) >= 0 && state["lastGripError"].toDouble() < 3.);
        QVERIFY(!state["held"].toBool());
        auto& variables = VariableManager::instance();
        QCOMPARE(variables.getVarScoped(cell->ProjectName,"Part.MotionSource").toString(), "EstimatedSpeed");
        QVERIFY(variables.getVarScoped(cell->ProjectName,"Part.ObservationAgeMs").toDouble() > 500);
        QVERIFY(variables.getVarScoped(cell->ProjectName,"Part.ExtrapolatedMm").toDouble() > 20);
        QCOMPARE(cell->recoveryStatus()["totals"].toObject()["simulationPlaced"].toInt(), 1);
        qInfo() << "Upstream grip error (mm)" << state["lastGripError"].toDouble();
    }
    void rotatingConveyorPick_data()
    {
        QTest::addColumn<QString>("family");
        for (auto family :
             QStringList{"Delta X 1", "Delta X 2", "Delta X S", "Delta X S V6", "Delta X S V4"})
            QTest::newRow(qPrintable(family)) << family;
    }
    void rotatingConveyorPick()
    {
        QFETCH(QString, family);
        auto layout = WorkcellScene::starter();
        auto robot = layout["robot0"].toObject();
        robot["model"] = family;
        layout["robot0"] = robot;
        layout["encoder0"] = WorkcellScene::defaults("encoder0");
        VariableManager::instance().updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        main.show();
        auto* cell = main.createLayoutCell(layout, nullptr, true);
        QVERIFY(cell);
        auto sim = cell->DeviceManagerInstance->simulation();
        QVERIFY(sim);
        cell->openCustomerSetup("devices");
        cell->ui->pbConnectRobot->click();
        cell->ui->pbConveyorConnect->click();
        cell->ui->pbConnectEncoder->click();
        QTRY_COMPARE(sim->snapshot()["connected"].toArray().size(), 3);
        auto* vision = cell->findChild<MultiCameraVisionWorkspace*>();

        QString error;
        cell->openCustomerSetup("cameras");
        vision->deviceWidget()->findChild<QToolButton*>("visionCameraRun")->click();
        QTRY_VERIFY(vision->scriptBridge()->cameraStatus("camera0")["Ready"].toBool());
        const auto program = cell->programSnapshot().first().toObject()["source"].toString();
        QVERIFY(program.contains("W45"));
        QSignalSpy ended(cell->GcodeScripts[0], &GcodeScript::ExecutionFinished);
        const QString traceDir = qEnvironmentVariable("DELTA_PICK_TRACE_DIR");
        QList<QJsonObject> frames;
        QElapsedTimer traceClock;
        QTimer sampler;
        auto sample = [&]
        {
            auto state = sim->snapshot();
            state["ms"] = traceClock.elapsed();
            frames.append(state);
        };
        if (!traceDir.isEmpty() && family == "Delta X S V6")
        {
            traceClock.start();
            sample();
            connect(&sampler, &QTimer::timeout, &sampler, sample);
            sampler.start(20);
        }
        QVERIFY2(cell->startGScript(0, program, &error, true, true, true), qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(), 1, 10000);
        QVERIFY2(ended.first()[0].toBool(),
                 qPrintable(ended.first()[1].toString() + " / " +
                            VariableManager::instance()
                                .getVarScoped(cell->ProjectName, "Pick.Reason")
                                .toString()));
        const auto s = sim->snapshot();
        QCOMPARE(s["speed"].toDouble(), 35.);
        QVERIFY(s["encoder"].toDouble() > 20.);
        QVERIFY(s["held"].toBool());
        QCOMPARE(s["lastGripW"].toDouble(), 45.);
        QVERIFY(s["lastGripError"].toDouble() >= 0 && s["lastGripError"].toDouble() < 3.);
        const auto part = s["parts"].toArray()[s["heldIndex"].toInt()].toObject();
        QCOMPARE(part["angle"].toDouble(), 45.);
        QCOMPARE(part["z"].toDouble(), -238.);
        const auto images = qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");
        if (!images.isEmpty())
        {
            WorkcellView3D view;
            view.fit(layout);
            QDir().mkpath(images);
            QVERIFY(view.render({1000, 640}, layout, s, {})
                        .save(images + "/moving-pick-" + family.simplified().replace(' ', '-') +
                              ".png"));
        }
        if (sampler.isActive())
        {
            sampler.stop();
            sample();
            QDir().mkpath(traceDir);
            WorkcellView3D view;
            view.fit(layout);
            QFile manifest(traceDir + "/frames.ffconcat");
            QVERIFY(manifest.open(QIODevice::WriteOnly));
            QTextStream list(&manifest);
            list << "ffconcat version 1.0\n";
            for (int i = 0; i < frames.size(); ++i)
            {
                const auto& f = frames[i];
                QImage image = view.render({960, 600}, layout, f, {}).copy();
                QPainter painter(&image);
                painter.fillRect(0, 0, 960, 44, QColor("#15212c"));
                painter.setPen(Qt::white);
                painter.setFont(QFont("Helvetica", 15));
                painter.drawText(QRect(18, 0, 930, 44), Qt::AlignVCenter,
                                 QString("%1 ms     Belt %2 mm/s     W %3°     Z %4 mm     %5")
                                     .arg(f["ms"].toInt())
                                     .arg(f["speed"].toDouble())
                                     .arg(f["w"].toDouble(), 0, 'f', 1)
                                     .arg(f["z"].toDouble(), 0, 'f', 1)
                                     .arg(f["held"].toBool()
                                              ? QString("Holding part  ·  Grip error %1 mm")
                                                    .arg(f["lastGripError"].toDouble(), 0, 'f', 2)
                                              : QString("Gripper open")));
                painter.end();
                const auto file = QString("frame-%1.png").arg(i, 4, 10, QChar('0'));
                QVERIFY(image.save(traceDir + "/" + file));
                list << "file " << file << "\n";
                if (i + 1 < frames.size())
                    list << "duration "
                         << qMax(1, frames[i + 1]["ms"].toInt() - f["ms"].toInt()) / 1000. << "\n";
            }
        }
        qInfo().noquote() << family << "contact error (mm)" << s["lastGripError"].toDouble()
                          << "W at grip" << s["lastGripW"].toDouble() << "encoder (mm)"
                          << s["encoder"].toDouble();
    }
    void customLayoutUsesDeviceCameraAndProgramPaths()
    {
        auto& vars=VariableManager::instance();
        vars.updateVar("Workspace.Projects",QStringList{});
        MainWindow main;main.show();
        WorkcellLayoutDialog builder({},&main);builder.show();
        auto* apply=builder.findChild<QPushButton*>("sceneApply");
        QVERIFY(!apply->isEnabled());
        auto* starter = builder.findChild<QPushButton*>("sceneStarter");
        QVERIFY(builder.scene().isEmpty());
        QVERIFY(starter->isVisible());
        WorkcellLayoutDialog manual({}, &main);
        auto* palette = manual.findChild<QListWidget*>("scenePalette");
        for (int i = 0; i < 3; ++i) {
            palette->setCurrentRow(i);
            QVERIFY(QMetaObject::invokeMethod(palette, "itemDoubleClicked", Qt::DirectConnection, Q_ARG(QListWidgetItem*, palette->currentItem())));
            QCOMPARE(manual.scene().size(), i + 1);
        }
        QVERIFY(manual.findChild<QPushButton*>("sceneApply")->isEnabled());
        starter->click();
        auto* view=builder.findChild<QWidget*>("workcellCanvas");
        auto* spatial = view->findChild<QToolButton*>("view3D");
        QVERIFY(spatial->isChecked());
        const auto initialView = view->grab().toImage();
        WorkcellView3D picker;
        picker.fit(builder.scene());
        picker.render(view->size(),builder.scene(),WorkcellScene(builder.scene()).snapshot(),{});
        QPoint cameraPixel(-1,-1);
        for (int y=50; y<view->height() && cameraPixel.x()<0; y+=2)
            for (int x=0; x<view->width(); x+=2)
                if (picker.deviceAt({x,y})=="camera0") { cameraPixel={x,y}; break; }
        QVERIFY(cameraPixel.x()>=0);
        const auto originalCamera=builder.scene()["camera0"].toObject();
        QTest::mousePress(view,Qt::LeftButton,Qt::NoModifier,cameraPixel);
        QTest::mouseMove(view,cameraPixel+QPoint(20,0));
        QTest::mouseRelease(view,Qt::LeftButton,Qt::NoModifier,cameraPixel+QPoint(20,0));
        QVERIFY(builder.scene()["camera0"].toObject()["x"]!=originalCamera["x"]);
        static_cast<WorkcellCanvas*>(view)->updateMount("camera0", originalCamera);
        const auto sceneBeforeOrbit = builder.scene();
        QTest::mousePress(view, Qt::RightButton, Qt::NoModifier, {200,150});
        QTest::mouseMove(view, {295,175});
        QTest::mouseRelease(view, Qt::RightButton, Qt::NoModifier, {295,175});
        QVERIFY(initialView != view->grab().toImage());
        QCOMPARE(builder.scene(),sceneBeforeOrbit);
        view->findChild<QToolButton*>("viewFit")->click();
        auto* top = view->findChild<QToolButton*>("viewTop");
        top->click();
        QVERIFY(top->isChecked() && !spatial->isChecked());
        spatial->click();
        const auto images = qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");
        if (!images.isEmpty()) {
            QDir().mkpath(images);
            QVERIFY(builder.grab().save(images+"/cell-builder-3d.png"));
        }
        QMimeData mime;mime.setData("application/x-deltax-layout-device","encoder0");
        QDragEnterEvent enter(QPoint(50,55),Qt::CopyAction,&mime,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(view,&enter);QVERIFY(enter.isAccepted());
        QDropEvent drop(QPointF(50,55),Qt::CopyAction,&mime,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(view,&drop);QVERIFY(drop.isAccepted());
        QVERIFY(builder.scene().contains("encoder0"));QVERIFY(apply->isEnabled());apply->click();
        auto* cell=main.createLayoutCell(builder.scene());QVERIFY(cell);
        const auto model=cell->DeviceManagerInstance->simulation();QVERIFY(model && model->customScene());
        QCOMPARE(model->snapshot()["layout"].toObject(),builder.scene());
        QVERIFY(model->command("robot0","G28").startsWith("error"));
        cell->openCustomerSetup("devices");
        cell->ui->pbConnectRobot->click();
        QTRY_VERIFY(cell->robotConnected());
        cell->ui->pbConveyorConnect->click();cell->ui->pbConnectEncoder->click();
        QTRY_COMPARE(model->snapshot()["connected"].toArray().size(),3);
        for(auto* device:cell->DeviceManagerInstance->Robots) QVERIFY(!device->IsOpen());
        cell->openCustomerSetup("cameras");
        auto* vision=cell->findChild<MultiCameraVisionWorkspace*>();
        auto* session=vision->findChild<VisionCameraSession*>();QVERIFY(session);
        QCOMPARE(session->config().id,QString("camera0"));
        QSignalSpy frames(session,&VisionCameraSession::resultReady);
        vision->deviceWidget()->findChild<QToolButton*>("visionCameraRun")->click();
        QTRY_VERIFY(!frames.isEmpty() && !qvariant_cast<MultiVision::Result>(frames.last()[0]).detections.isEmpty());
        const auto before=model->snapshot()["parts"].toArray();
        cell->openCustomerSetup("programs");
        const QString program="G90\nG01 X12 Y5 Z-250 F60\nM98 Psend(conveyor0, \"M311 40\", #Reply, 1000)\nM98 Pdelay(250)\nM98 Psend(encoder0, \"M317\", #Reply, 1000)\nM98 Psend(conveyor0, \"M311 0\", #Reply, 1000)";
        cell->restorePrograms(QJsonArray{QJsonObject{{"name","Belt test"},{"source",program}}});
        QSignalSpy ended(cell->GcodeScripts[0],&GcodeScript::ExecutionFinished);
        QString error;QVERIFY2(cell->startGScript(0,program,&error,true,true,true),qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(),1,6000);QVERIFY2(ended.first()[0].toBool(),qPrintable(ended.first()[1].toString()));
        QCOMPARE(model->snapshot()["x"].toDouble(),12.);QCOMPARE(model->snapshot()["speed"].toDouble(),0.);
        QVERIFY(model->snapshot()["encoder"].toDouble()>1);QVERIFY(model->snapshot()["parts"].toArray()!=before);
        // Calibrate through the same geometry service as Camera Setup, then consume
        // the detector's measured XY in a G-Script pick and release.
        auto geometry=session->config().geometry;
        geometry["mapping"]=QJsonObject{{"matrix",QJsonArray{.375,0,-185,0,-.375,45,0,0,1}},
            {"width",640},{"height",480},{"target","robot0"}};
        QVERIFY(vision->applyCalibrationGeometry("camera0",geometry,&error));
        QTRY_VERIFY(vision->scriptBridge()->cameraStatus("camera0")["Ready"].toBool());
        const QString pick=QStringLiteral(
            "SELECT robot0\nG90\nM98 PvisionWait(\"camera0\", #Frame, 3000)\n"
            "M98 PvisionPick(\"camera0\", #Part, robot0, -110, 100, -90, 0, Blob, -1, 5000)\n"
            "M98 Passert(#Part.Found == 1, \"No part\")\nG01 X[#Part.X] Y[#Part.Y] Z-280 F50\n"
            "M03 D0\n"
            "M98 PvisionComplete(\"camera0\", #Part.Token)\nG01 Z-238 F60\n"
            "G01 X0 Y50 Z-280 F60\nM05 D0\nG01 Z-238 F60");
        cell->restorePrograms(QJsonArray{QJsonObject{{"name","Pick"},{"source",pick}}});
        QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
        QVERIFY2(cell->startGScript(0,pick,&error,true,true,true),qPrintable(error));
        QTRY_COMPARE_WITH_TIMEOUT(ended.size(),2,8000);
        QVERIFY2(ended.last()[0].toBool(),qPrintable(ended.last()[1].toString()));
        QVERIFY(!model->snapshot()["held"].toBool());
        bool placed=false;
        for(const auto& value:model->snapshot()["parts"].toArray()){
            const auto part=value.toObject();placed|=(part["x"].toDouble()==0 && part["y"].toDouble()==95);
        }
        QVERIFY(placed);
        cell->ui->pbConnectRobot->click();QTRY_VERIFY(!cell->robotConnected());
        QVERIFY(model->command("robot0","Position").startsWith("error"));
        auto* hardware=main.createLayoutCell(builder.scene(),cell);QVERIFY(hardware);
        QVERIFY(!hardware->DeviceManagerInstance->simulation());QVERIFY(!hardware->robotConnected());
        QCOMPARE(hardware->programSnapshot()[0].toObject()["source"],QJsonValue(pick));
        auto hwCamera=hardware->findChild<VisionCameraSession*>()->config();
        QCOMPARE(hwCamera.id,session->config().id);QCOMPARE(hwCamera.source,QString("USB camera"));
        QVERIFY(!hwCamera.geometry.contains("mapping"));
        QVERIFY(main.saveWorkspaceNow(&error));
        QCOMPARE(vars.savedVarScoped(cell->ProjectName,"Simulation.Layout").toJsonObject(),builder.scene());
        QTemporaryDir directory;
        const auto file = directory.filePath("Layout.dxcell");
        const auto imported = "cell_" + QUuid::createUuid().toString(QUuid::Id128);
        const auto cleanup = qScopeGuard([&] { vars.removeVarScoped(imported); });
        CellPackage::Contents saved;
        QVERIFY2(CellPackage::save(file, cell->ProjectName, "Layout", cell->programSnapshot(), {}, &error), qPrintable(error));
        QVERIFY2(CellPackage::read(file, &saved, &error), qPrintable(error));
        QVERIFY2(CellPackage::install(saved, imported, directory.filePath("assets"), &error), qPrintable(error));
        QCOMPARE(vars.getVarScoped(imported, "Simulation.Layout").toJsonObject(), builder.scene());
        const auto cameraJson = vars.getVarScoped(imported, "Vision.Cameras").toString().toUtf8();
        QCOMPARE(QJsonDocument::fromJson(cameraJson).array().first().toObject()["address"].toString(), imported);
    }
    void firstUseProgramSelectionAndRobotFeedback()
    {
        auto& variables = VariableManager::instance();
        variables.updateVar("Workspace.Projects", QStringList{});
        MainWindow main;
        auto* cell = main.createSimulationCell();
        const auto cleanup = qScopeGuard([&] { variables.removeVarScoped(cell->ProjectName); });
        cell->restorePrograms(QJsonArray{QJsonObject{{"name", "Demo"}, {"source", "#A = 1"}}});
        main.show();
        auto* operate = main.findChild<CustomerWorkspace*>();
        operate->selectCell(cell->ProjectName);
        operate->refresh();
        auto* action = operate->findChild<QPushButton*>("operateSetupAction");
        QCOMPARE(action->text(), QString("Select program"));
        QCOMPARE(operate->findChild<QLabel*>("operateState")->text(), QString("Ready"));
        action->click();
        auto* programs = operate->findChild<QTableWidget*>("operatePrograms");
        QCOMPARE(programs->item(0, 0)->checkState(), Qt::Checked);
        cell->ui->twDevices->setCurrentIndex(1);
        auto* tabs = cell->findChild<QTabWidget*>("robotControlTabs");
        tabs->setCurrentIndex(1);
        operate->findChild<QPushButton*>("operateSetup_devices")->click();
        QCOMPARE(cell->ui->twDevices->currentWidget(), cell->ui->tRobot);
        QCOMPARE(tabs->currentIndex(), 0);
        QVERIFY(!cell->ui->pbConnectRobot->isCheckable());
        // Exercise the panel commands through the virtual controller.
        QVERIFY(cell->ui->tbRequestPosition->isEnabled());
        cell->ui->tbRequestPosition->click();
        QTRY_VERIFY(main.statusBar()->currentMessage().contains("Position updated"));
        QVERIFY2(cell->ui->pbHome->isEnabled(), qPrintable(QString("%1, robot %2, %3, refresh enabled=%4")
            .arg(cell->cellStateName()).arg(cell->ui->cbSelectedRobot->currentIndex())
            .arg(cell->ui->pbHome->toolTip()).arg(cell->ui->tbRequestPosition->isEnabled())));
        cell->ui->pbHome->click();
        QTRY_VERIFY(main.statusBar()->currentMessage().contains("Home complete"));
    }
    void emptyOperateCellHasActionableSetup()
    {
        auto& variables=VariableManager::instance();
        variables.updateVar("Workspace.Projects",QStringList{});
        MainWindow main;auto* cell=main.AddNewProjectAndRobot(0);
        const auto cleanup=qScopeGuard([&]{variables.removeVarScoped(cell->ProjectName);});
        for (auto* worker : cell->GcodeScripts) worker->SetGcodeScript(QString());
        cell->ui->pteGcodeArea->clear();
        auto* operate=main.findChild<CustomerWorkspace*>();QVERIFY(operate);
        operate->selectCell(cell->ProjectName);operate->refresh();
        auto* action=operate->findChild<QPushButton*>("operateSetupAction");QVERIFY(action);
        QVERIFY(!action->isHidden());QCOMPARE(action->text(),QString("Create program…"));
        QVERIFY(!operate->findChild<QPushButton*>("operateStart")->isEnabled());
        QSignalSpy setup(operate,&CustomerWorkspace::setupRequested);
        action->click();QCOMPARE(setup.size(),1);QCOMPARE(setup.first().at(1).toString(),QString("workflow"));
    }
    void saveButtonConfirmsSavedWorkspace()
    {
        auto& variables=VariableManager::instance();variables.updateVar("Workspace.Projects",QStringList{});
        MainWindow main;auto* first=main.createSimulationCell();auto* second=main.createSimulationCell();
        const auto cleanup=qScopeGuard([&]{variables.removeVarScoped(first->ProjectName);variables.removeVarScoped(second->ProjectName);});
        main.show();QTest::qWait(100);
        auto* save=main.findChild<QToolButton*>("tbSaveProject");QVERIFY(save->isEnabled());
        save->click();
        auto* status=main.findChild<QLabel*>("workspaceSaveStatus");QVERIFY(status);
        QTRY_COMPARE(status->text(),QString("Saved"));
        variables.updateBatchScoped(first->ProjectName, {{"Review.RuntimeStatus", "Ready"}}, VariableManager::Persistence::Runtime);
        QTest::qWait(1000);QCOMPARE(status->text(),QString("Saved"));
        first->ui->pteGcodeArea->setPlainText("#Edited = 1");
        QTRY_COMPARE(status->text(),QString("Unsaved"));
    }
    void switchingProgramsPreservesDraftAndSavedState()
    {
        auto& variables=VariableManager::instance();variables.updateVar("Workspace.Projects",QStringList{});
        MainWindow main;auto* cell=main.AddNewProjectAndRobot(0);
        const auto cleanup=qScopeGuard([&]{variables.removeVarScoped(cell->ProjectName);});
        cell->restorePrograms(QJsonArray{QJsonObject{{"name","First"},{"source","#A = 1"}},
                                        QJsonObject{{"name","Second"},{"source","#B = 2"}}});
        QTest::qWait(200); // Drain asynchronous device initialization before the edit/save flow.
        cell->ui->pteGcodeArea->setPlainText("#A = 42");
        cell->ui->cbProgramThreadID->setCurrentIndex(1);
        QCOMPARE(cell->ui->pteGcodeArea->toPlainText(),QString("#B = 2"));
        QCOMPARE(cell->programSnapshot().at(0).toObject().value("source").toString(),QString("#A = 42"));
        QString error;QVERIFY2(main.saveWorkspaceNow(&error),qPrintable(error));
        auto* status=main.findChild<QLabel*>("workspaceSaveStatus");
        QTRY_COMPARE(status->text(),QString("Saved"));
        cell->ui->cbProgramThreadID->setCurrentIndex(0);
        QCOMPARE(cell->ui->pteGcodeArea->toPlainText(),QString("#A = 42"));
        QTest::qWait(100);QCOMPARE(status->text(),QString("Saved"));
        const auto stored=variables.savedVarScoped(cell->ProjectName,"Programs.Sources").toList();
        QCOMPARE(stored.at(0).toMap().value("source").toString(),QString("#A = 42"));
    }
    void phonePairingCancelDoesNotWaitForBusyCamera()
    {
        RobotWindow cell(nullptr, "phone-pairing-busy");
        QSemaphore entered, release;
        QMetaObject::invokeMethod(cell.CameraInstance, [&] { entered.release(); release.acquire(); }, Qt::QueuedConnection);
        // A timed release also makes the pre-fix blocking behavior fail promptly.
        std::thread unblock([&] { QThread::msleep(1000); release.release(); });
        const auto cleanup = qScopeGuard([&] {
            release.release(); unblock.join();
            QString error; cell.prepareForDestruction(&error, 5000);
            VariableManager::instance().removeVarScoped("phone-pairing-busy");
        });
        QVERIFY(entered.tryAcquire(1, 2000));
        auto dialog = std::make_unique<PhoneCameraDialog>(cell.CameraInstance->phoneServer, &cell);
        auto* network = dialog->findChild<QComboBox*>("phoneCameraNetwork");
        auto* start = dialog->findChild<QPushButton*>("phoneCameraStart");
        QVERIFY(network); QVERIFY(start);
        network->addItem("Loopback test", "127.0.0.1"); network->setCurrentIndex(network->count()-1);
        QElapsedTimer elapsed; elapsed.start(); start->click();
        QVERIFY(elapsed.elapsed() < 250);
        QVERIFY(!start->isEnabled());
        dialog->reject(); dialog.reset(); // Pending reply must not access deleted UI.
        release.release();
        std::atomic_bool responsive{false};
        QMetaObject::invokeMethod(cell.CameraInstance, [&] { responsive = true; }, Qt::QueuedConnection);
        QTRY_VERIFY(responsive.load());
        // Retry receives a normal asynchronous result and restores its controls.
        dialog = std::make_unique<PhoneCameraDialog>(cell.CameraInstance->phoneServer, &cell);
        network = dialog->findChild<QComboBox*>("phoneCameraNetwork");
        start = dialog->findChild<QPushButton*>("phoneCameraStart");
        network->addItem("Loopback test", "127.0.0.1"); network->setCurrentIndex(network->count()-1);
        dialog->findChild<QLineEdit*>("phoneCameraCertificate")->clear();
        dialog->findChild<QLineEdit*>("phoneCameraKey")->clear();
        start->click(); QTRY_VERIFY(start->isEnabled());
        QVERIFY(dialog->findChild<QPushButton*>("phoneCameraStart")->text().contains("Start"));
        dialog->reject(); dialog.reset();
        QString error; QVERIFY2(cell.prepareForDestruction(&error, 5000), qPrintable(error));
    }
    void cameraUiConsumesDetachedFrameMetadata()
    {
        RobotWindow cell(nullptr, "camera-payload");
        auto* source = cell.findChild<QComboBox*>("cbSourceForImageProvider");
        auto* dimensions = cell.findChild<QLabel*>("lbMatSize");
        QVERIFY(source); QVERIFY(dimensions);
        source->setCurrentIndex(source->findText("Images"));
        cv::Mat image(160, 240, CV_8UC3, cv::Scalar(20, 30, 40));
        QSignalSpy frames(cell.CameraInstance, &Camera::FrameCaptured);
        QMetaObject::invokeMethod(cell.CameraInstance, [camera = cell.CameraInstance, image] {
            camera->SetImages({image}); camera->GeneralCapture();
        }, Qt::QueuedConnection);
        QTRY_VERIFY(!frames.isEmpty());
        QTRY_VERIFY(dimensions->text().contains("240x160"));
        const auto frame = qvariant_cast<VisionFrame>(frames.first()[0]);
        image.setTo(cv::Scalar());
        QCOMPARE(frame.image.at<cv::Vec3b>(0, 0), cv::Vec3b(20, 30, 40));
        cell.StopCapture();
        QVERIFY(dimensions->text().contains("0x0"));
        QString error; QVERIFY2(cell.prepareForDestruction(&error, 5000), qPrintable(error));
        VariableManager::instance().removeVarScoped("camera-payload");
    }
    void stalledCaptureVetoesDestructionWithoutFreezingGui()
    {
        auto* cell = new RobotWindow(nullptr, "stalled_capture");
        QSemaphore entered, release;
        const auto cleanup = qScopeGuard([&] {
            release.release();
            QString ignored; cell->prepareForDestruction(&ignored, 5000);
            delete cell;
            VariableManager::instance().removeVarScoped("stalled_capture");
        });
        QMetaObject::invokeMethod(cell->CameraInstance, [&] { entered.release(); release.acquire(); }, Qt::QueuedConnection);
        QVERIFY(entered.tryAcquire(1, 2000));
        // Source switching and Stop must return while the capture driver is busy.
        QElapsedTimer switchTime; switchTime.start();
        auto* source = cell->findChild<QComboBox*>("cbSourceForImageProvider");
        QVERIFY(source);
        source->setCurrentIndex(source->findText("Images"));
        cell->StopCapture();
        QVERIFY(switchTime.elapsed() < 250);
        int beats = 0; QTimer heartbeat;
        connect(&heartbeat, &QTimer::timeout, this, [&] { ++beats; }); heartbeat.start(5);
        QString error; QElapsedTimer time; time.start();
        QVERIFY(!cell->prepareForDestruction(&error, 500));
        QVERIFY(time.elapsed() < 2000);
        // Qt coalesces overdue timers under load: require progress, not a tick rate.
        QVERIFY(beats > 0);
        QVERIFY2(error.contains("camera", Qt::CaseInsensitive), qPrintable(error));
        QVERIFY(cell->customerStatus()["closing"].toBool());
        QVERIFY(!cell->startGScript(0, "#NoLateStart = 1", &error, true, true));
        release.release();
        QVERIFY2(cell->prepareForDestruction(&error, 5000), qPrintable(error));
    }
    void activeCellShutdownJoinsEveryWorker()
    {
        for (int iteration = 0; iteration < 12; ++iteration) {
            const QString scope = "shutdown_" + QString::number(iteration);
            auto* cell = new RobotWindow(nullptr, scope);
            auto* script = cell->GcodeScripts.first();
            // Signals originate on the script thread; camera UI timer stays on GUI.
            cell->findChild<QLineEdit*>("leCaptureInterval")->setText("60000");
            QMetaObject::invokeMethod(script, [script] { emit script->ResumeCamera(); }, Qt::QueuedConnection);
            QTRY_VERIFY(cell->CameraTimer.isActive());
            QMetaObject::invokeMethod(script, [script] { emit script->PauseCamera(); }, Qt::QueuedConnection);
            QTRY_VERIFY(!cell->CameraTimer.isActive());
            QString error;
            QVERIFY2(cell->startGScript(0, "WHILE 1\n#Tick = 1\nENDWHILE", &error, true, true), qPrintable(error));
            QTRY_VERIFY(script->IsRunning());
            QList<QPointer<QThread>> threads;
            for (auto* thread : cell->findChildren<QThread*>()) threads.append(thread);
            QVERIFY(threads.size() >= 5);
            QPointer<GcodeScript> worker = script;
            delete cell; // Also covers teardown without a preceding closeEvent.
            QVERIFY(worker.isNull());
            for (const auto& thread : threads) QVERIFY(thread.isNull());
            VariableManager::instance().removeVarScoped(scope);
        }
    }
    void openAutomationDraftSurvivesImmediateWorkspaceSave() {
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});QString scope,error;
        {
            MainWindow main;auto* cell=main.AddNewProjectAndRobot(0);scope=cell->ProjectName;
            cell->ShowAutomationSetup();auto* dialog=cell->findChild<AutomationSetupDialog*>();QVERIFY(dialog);
            auto r=Automation::defaults(Automation::Kind::MultiRobot);r.sharedConveyor=true;r.camera="shared";
            r.workers[1].conveyorFrame={{"rotation",QJsonArray{1,0,0,0,1,0,0,0,1}},{"origin",QJsonArray{0,-300,-250}}};
            dialog->setRecipe(r);
            dialog->findChild<QDoubleSpinBox*>("automation_queueTravelMm")->setValue(3210);
            // Do not close the dialog or wait for its debounce timer.
            QVERIFY2(main.saveWorkspaceNow(&error),qPrintable(error));
            QCOMPARE(vm.automationDraft(scope)["queueTravelMm"].toDouble(),3210.);
        }
        {
            MainWindow main;auto* cell=main.SoftwareProjectManager->GetProject(scope);QVERIFY(cell);
            cell->ShowAutomationSetup();auto* dialog=cell->findChild<AutomationSetupDialog*>();QVERIFY(dialog);
            QVERIFY(dialog->recipe().sharedConveyor);QCOMPARE(dialog->recipe().camera,QString("shared"));
            QCOMPARE(dialog->recipe().queueTravelMm,3210.);
            QCOMPARE(dialog->recipe().workers[1].conveyorFrame["origin"].toArray(),QJsonArray({0,-300,-250}));
        }
        vm.removeVarScoped(scope);vm.updateVar("Workspace.Projects",QStringList{});QVERIFY(vm.saveNow());
    }
    void workspaceSaveDuringRunAndVersionRestoreRebuildsEditors()
    {
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});
        QString scope;
        {
            MainWindow main;auto* cell=main.AddNewProjectAndRobot(0);scope=cell->ProjectName;
            auto* editor=cell->findChild<CodeEditor*>("pteGcodeArea");QVERIFY(editor);
            editor->setPlainText("#Saved = 10");QString error;QVERIFY2(main.saveWorkspaceNow(&error),qPrintable(error));
            editor->setPlainText("#Saved = 20");QVERIFY(main.saveWorkspaceNow(&error));
            QVERIFY(!main.restoreWorkspaceVersion("missing-backup.ini", &error));
            QVERIFY(cell->isEnabled());
            QVERIFY(!cell->customerStatus()["closing"].toBool());
            const auto version=QDir(StorageFiles::historyDirectory(vm.storagePath())).filePath(StorageFiles::versions(vm.storagePath()).first());
            auto* worker=cell->GcodeScripts.first();QSignalSpy finished(worker,&GcodeScript::ExecutionFinished);
            QSignalSpy hardware(worker,&GcodeScript::SendGcodeToDevice);
            QVERIFY2(cell->startGScript(0,"M98 Pdelay(5000)",&error,true,true),qPrintable(error));QTRY_VERIFY(worker->IsRunning());
            editor->setPlainText("#Saved = 30");main.SaveProjectToFile();
            QCOMPARE(main.findChild<QLabel*>("workspaceSaveStatus")->text(),QString("Saved"));
            QCOMPARE(vm.getVarScoped(scope,"Programs.Sources").toList().first().toMap()["source"].toString(),QString("#Saved = 30"));
            QVERIFY(!main.restoreWorkspaceVersion(version,&error));
            QVERIFY(QMetaObject::invokeMethod(worker,"Stop",Qt::QueuedConnection));QTRY_COMPARE(finished.size(),1);QVERIFY(hardware.isEmpty());
            QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            QVERIFY2(main.restoreWorkspaceVersion(version,&error),qPrintable(error));
            auto* restored=main.SoftwareProjectManager->GetProject(scope);QVERIFY(restored);
            QCOMPARE(restored->findChild<CodeEditor*>("pteGcodeArea")->toPlainText(),QString("#Saved = 10"));
            QVERIFY(main.saveWorkspaceNow(&error));
            QCOMPARE(vm.getVarScoped(scope,"Programs.Sources").toList().first().toMap()["source"].toString(),QString("#Saved = 10"));
            QTimer::singleShot(0,&main,[&]{auto* dialog=main.findChild<QDialog*>("workspaceHistoryDialog");QVERIFY(dialog);QVERIFY(dialog->findChild<QListWidget*>("workspaceVersions")->count()>0);const auto images=qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");if(!images.isEmpty()){QDir().mkpath(images);QVERIFY(dialog->grab().save(images+"/09-workspace-history.png"));}dialog->reject();});
            main.showWorkspaceHistory();
        }
        vm.removeVarScoped(scope);vm.updateVar("Workspace.Projects",QStringList{});QVERIFY(vm.saveNow());
    }
    void workspaceRestoreDiskConflictRetainsEdits()
    {
        auto& vm = VariableManager::instance();
        vm.updateVar("Workspace.Projects", QStringList{});
        QString scope, error;
        {
            MainWindow main;
            auto* cell = main.AddNewProjectAndRobot(0); scope = cell->ProjectName;
            auto* editor = cell->findChild<CodeEditor*>("pteGcodeArea");
            editor->setPlainText("#Original = 1"); QVERIFY(main.saveWorkspaceNow(&error));
            editor->setPlainText("#Current = 2"); QVERIFY(main.saveWorkspaceNow(&error));
            const auto version = QDir(StorageFiles::historyDirectory(vm.storagePath()))
                .filePath(StorageFiles::versions(vm.storagePath()).first());
            QByteArray original; QVERIFY(StorageFiles::read(vm.storagePath(), &original, &error));
            const auto restoreDisk = qScopeGuard([&] { StorageFiles::atomic(vm.storagePath(), original, nullptr); });
            QVERIFY(StorageFiles::atomic(vm.storagePath(), original + "\n; concurrent external edit\n", &error));
            editor->setPlainText("#Unsaved = 3");
            QVERIFY(!main.restoreWorkspaceVersion(version, &error));
            QVERIFY2(error.contains("changed", Qt::CaseInsensitive), qPrintable(error));
            auto* restored = main.SoftwareProjectManager->GetProject(scope); QVERIFY(restored);
            QVERIFY(restored->isEnabled());
            QVERIFY(!restored->customerStatus()["closing"].toBool());
            QCOMPARE(restored->findChild<CodeEditor*>("pteGcodeArea")->toPlainText(), QString("#Unsaved = 3"));
        }
        vm.removeVarScoped(scope); vm.updateVar("Workspace.Projects", QStringList{}); QVERIFY(vm.saveNow());
    }
    void hardwareFeederGuideRetainsFeedbackAndOutputDraft()
    {
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});QString scope;
        {
            MainWindow main;auto* cell=main.AddNewProjectAndRobot(0);scope=cell->ProjectName;
            auto r=Automation::defaults(Automation::Kind::Pack);r.name="Feeder to tray";r.feederEnabled=true;r.feederOn="M03 D7";r.feederOff="M05 D7";r.tools[0]={"M03 D4","M05 D4","robot0.Input0",0,0,0};
            vm.setAutomationDraft(scope,r.toJson());cell->ShowFeederTraySetup();auto* guide=cell->findChild<FeederTrayDialog*>();QVERIFY(guide);
            QCOMPARE(guide->recipe().tools[0].feedback,QString("robot0.Input0"));QCOMPARE(guide->recipe().feederOn,QString("M03 D7"));QCOMPARE(guide->recipe().tools[0].on,QString("M03 D4"));
            QVERIFY(!guide->recipe().camera.isEmpty());QVERIFY(!guide->calibrateSimulation());
            for(auto* robot:cell->DeviceManagerInstance->Robots)QVERIFY(!robot->IsOpen());
        }
        vm.removeVarScoped(scope);vm.updateVar("Workspace.Projects",QStringList{});QVERIFY(vm.saveNow());
    }
    void conveyorCalibrationSurvivesWorkspaceReopen_data() {
        QTest::addColumn<bool>("inclined");QTest::newRow("level")<<false;QTest::newRow("inclined")<<true;
    }
    void conveyorCalibrationSurvivesWorkspaceReopen()
    {
        QFETCH(bool,inclined);
        auto& vm=VariableManager::instance(); vm.updateVar("Workspace.Projects",QStringList{}); QString scope,source,error;
        {
            MainWindow main; auto* cell=main.createSimulationCell(true); scope=cell->ProjectName; cell->ShowFeederTraySetup();
            auto* dialog=cell->findChild<FeederTrayDialog*>(); auto* vision=cell->findChild<MultiCameraVisionWorkspace*>();
            if(inclined) dialog->findChild<QCheckBox*>("feederTiltedPlane")->setChecked(true);
            QTRY_VERIFY(vision->scriptBridge()->cameraStatus("feeder")["Ready"].toBool());
            QVERIFY2(dialog->calibrateSimulation(&error),qPrintable(error));
            QTRY_VERIFY(vision->scriptBridge()->cameraStatus("feeder")["Ready"].toBool());
            QVERIFY2(dialog->createProgram(&error),qPrintable(error)); source=cell->GcodeScripts.last()->GetGcodeScript();
            QVERIFY2(main.saveWorkspaceNow(&error),qPrintable(error));
            // Reproduce scalar values from old INI readers without changing their meaning.
            for(auto key:{"IsValid","Scale","RawReference","WorldReference"}) {
                const auto name=QString("encoder0.Calibration.")+key;
                vm.updateTypedVarScoped(scope,name,vm.getVarScoped(scope,name).toString());
            }
        }
        {
            MainWindow reopened; auto* cell=reopened.SoftwareProjectManager->GetProject(scope); QVERIFY(cell);
            cell->ShowFeederTraySetup(); auto* dialog=cell->findChild<FeederTrayDialog*>(); QVERIFY(dialog);
            QVERIFY2(Automation::Calibration::pending(dialog->recipe()).isEmpty(),qPrintable(Automation::Calibration::pending(dialog->recipe()).join('\n')));
            QCOMPARE(dialog->findChild<QPlainTextEdit*>("feederProgramPreview")->toPlainText(),source);
            QVERIFY(dialog->findChild<QPushButton*>("feederStep4")->isChecked());
            QCOMPARE(cell->DeviceManagerInstance->simulation()->snapshot()["totalPlaced"].toInt(),0);
            QCOMPARE(dialog->recipe().tiltedPlane,inclined);
            QCOMPARE(cell->DeviceManagerInstance->simulation()->snapshot()["inclined"].toBool(),inclined);
        }
        vm.removeVarScoped(scope); vm.updateVar("Workspace.Projects",QStringList{}); QVERIFY(vm.saveNow());
    }
    void conveyorBoxesUseMovingVisionEncoderAndIndexedSensor_data() {
        QTest::addColumn<bool>("inclined"); QTest::newRow("level")<<false; QTest::newRow("inclined-robot-oblique-camera")<<true;
    }
    void conveyorBoxesUseMovingVisionEncoderAndIndexedSensor()
    {
        QFETCH(bool,inclined);
        auto& vm=VariableManager::instance(); vm.updateVar("Workspace.Projects",QStringList{}); QString scope;
        {
            MainWindow main; auto* cell=main.createSimulationCell(true); scope=cell->ProjectName;
            cell->ShowFeederTraySetup(); auto* dialog=cell->findChild<FeederTrayDialog*>(); QVERIFY(dialog);
            const auto model=cell->DeviceManagerInstance->simulation(); QVERIFY(model->snapshot()["conveyorPacking"].toBool());
            if(inclined) dialog->findChild<QCheckBox*>("feederTiltedPlane")->setChecked(true);
            auto* vision=cell->findChild<MultiCameraVisionWorkspace*>(); QString error;
            QTRY_VERIFY(vision->scriptBridge()->cameraStatus("feeder")["Ready"].toBool());
            QVERIFY2(dialog->calibrateSimulation(&error),qPrintable(error));
            QVERIFY2(Automation::Calibration::pending(dialog->recipe()).isEmpty(),qPrintable(Automation::Calibration::pending(dialog->recipe()).join('\n')));
            QTRY_VERIFY(vision->scriptBridge()->cameraStatus("feeder")["Ready"].toBool());
            QVERIFY2(dialog->createProgram(&error),qPrintable(error));
            auto* worker=cell->GcodeScripts.last(); QSignalSpy finished(worker,&GcodeScript::ExecutionFinished);
            QSignalSpy visionCycles(vision->scriptBridge(), &VisionScriptBridge::cycleEvent);
            bool cakeStarted=false, unexpectedCakeStop=false; QTimer beltMonitor;
            QObject::connect(&beltMonitor,&QTimer::timeout,&main,[&]{ const auto s=model->snapshot();
                if(s["cakeSpeed"].toDouble()>0) cakeStarted=true;
                if(cakeStarted && s["cakeSpeed"].toDouble()==0 && s["boxesCompleted"].toInt()<3) unexpectedCakeStop=true;
            }); beltMonitor.start(10);
            QVERIFY2(dialog->runProgram(&error),qPrintable(error));
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,120000);
            QVERIFY2(finished.last().first().toBool(),qPrintable(finished.last()[1].toString()+" / "+QString::fromUtf8(QJsonDocument(model->snapshot()).toJson(QJsonDocument::Compact))));
            QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            beltMonitor.stop(); QVERIFY(cakeStarted); QVERIFY(!unexpectedCakeStop);
            QSet<QString> completedUids; int completedCount=0;
            for (const auto& args : visionCycles) { const auto event=args.first().toJsonObject();
                if(event["phase"].toString()=="completed") { ++completedCount; completedUids.insert(event["uid"].toString()); }
            }
            QCOMPARE(completedCount,18); QCOMPARE(completedUids.size(),18);
            QCOMPARE(model->snapshot()["boxesCompleted"].toInt(),3);
            QCOMPARE(model->snapshot()["totalPlaced"].toInt(),18);
            QCOMPARE(model->snapshot()["completedBoxes"].toArray(),(QJsonArray{6,6,6}));
            QVERIFY(model->snapshot()["encoder"].toDouble()>10);
            QCOMPARE(model->snapshot()["cakeSpeed"].toDouble(),0.); QCOMPARE(model->snapshot()["boxSpeed"].toDouble(),0.);
            QVERIFY(!model->snapshot()["held"].toBool());
            for(auto* robot:cell->DeviceManagerInstance->Robots) QVERIFY(!robot->IsOpen());
            QCOMPARE(cell->recoveryStatus()["totals"].toObject()["simulationPlaced"].toInt(),18);
            QVERIFY(!dialog->runProgram(&error)); // Restart cannot reuse completed transaction IDs.
            if(inclined) {
                QVERIFY(model->snapshot()["inclined"].toBool());
                QVERIFY(std::abs(dialog->recipe().inputBelt.dz)>.079);
                const auto map=dialog->recipe().calibrationContext["cameras"].toObject()["feeder"].toObject()["geometry"].toObject()["mapping"].toObject();
                QVERIFY(map["plane"].toArray()[0].toDouble()>.119);
                QVERIFY(std::abs(model->snapshot()["followingZ"].toDouble())>.1);
                const auto images=qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");
                if(!images.isEmpty()) {QDir().mkpath(images);dialog->findChild<QPushButton*>("feederStep4")->click();QVERIFY(dialog->grab().save(images+"/23-tilted-conveyor-complete.png"));}
                const auto source=worker->GetGcodeScript();
                dialog->close();QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);cell->ShowFeederTraySetup();dialog=cell->findChild<FeederTrayDialog*>();
                QVERIFY(dialog->recipe().tiltedPlane);
                QVERIFY2(Automation::Calibration::pending(dialog->recipe()).isEmpty(),qPrintable(Automation::Calibration::pending(dialog->recipe()).join(';')));
                QCOMPARE(dialog->findChild<QPlainTextEdit*>("feederProgramPreview")->toPlainText(),source);
                QVERIFY(main.saveWorkspaceNow(&error));
                }
            if(!inclined) {
            const auto images=qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");
            if(!images.isEmpty()) { QDir().mkpath(images); dialog->findChild<QPushButton*>("feederStep4")->click(); QVERIFY(dialog->grab().save(images+"/20-conveyor-box-complete.png")); }
            QVERIFY2(dialog->resetSimulation(false,&error),qPrintable(error));
            model->fault("boxes"); QVERIFY2(dialog->runProgram(&error),qPrintable(error));
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(),2,20000); QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            QVERIFY(!finished.last().first().toBool()); QCOMPARE(model->snapshot()["grips"].toInt(),0);
            QTRY_COMPARE(model->snapshot()["cakeSpeed"].toDouble(),0.); QTRY_COMPARE(model->snapshot()["boxSpeed"].toDouble(),0.);
            QVERIFY2(dialog->resetSimulation(true,&error),qPrintable(error));
            QVERIFY2(dialog->runProgram(&error),qPrintable(error));
            QTRY_VERIFY_WITH_TIMEOUT(model->snapshot()["held"].toBool() || finished.size() >= 3,15000);
            QVERIFY2(model->snapshot()["held"].toBool(),qPrintable(finished.last()[1].toString()+" / "+QString::fromUtf8(QJsonDocument(model->snapshot()).toJson(QJsonDocument::Compact))));
            cell->stopCustomerCell(); QTRY_COMPARE_WITH_TIMEOUT(finished.size(),3,10000); QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            QVERIFY(model->snapshot()["held"].toBool()); QCOMPARE(model->snapshot()["totalPlaced"].toInt(),0);
            QTRY_COMPARE(model->snapshot()["cakeSpeed"].toDouble(),0.); QTRY_COMPARE(model->snapshot()["boxSpeed"].toDouble(),0.);
            QVERIFY(!dialog->resetSimulation(false,&error)); QVERIFY2(dialog->resetSimulation(true,&error),qPrintable(error));
            model->fault("encoder"); QVERIFY2(dialog->runProgram(&error),qPrintable(error));
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(),4,20000); QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            QVERIFY(!finished.last().first().toBool()); QCOMPARE(model->snapshot()["grips"].toInt(),0);
            QVERIFY2(dialog->resetSimulation(true,&error),qPrintable(error));
            model->fault("camera"); QVERIFY2(dialog->runProgram(&error),qPrintable(error));
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(),5,15000); QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            QVERIFY(!finished.last().first().toBool()); QCOMPARE(model->snapshot()["grips"].toInt(),0);
            QVERIFY2(dialog->resetSimulation(true,&error),qPrintable(error));
            QVERIFY2(dialog->runProgram(&error),qPrintable(error));
            QTRY_VERIFY_WITH_TIMEOUT(model->snapshot()["held"].toBool() || finished.size()>=6,15000);
            QVERIFY2(model->snapshot()["held"].toBool(),qPrintable(finished.last()[1].toString()));
            model->fault("sensor");
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(),6,30000); QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            QVERIFY(!finished.last().first().toBool()); QVERIFY(finished.last()[1].toString().contains("did not clear"));
            QCOMPARE(model->snapshot()["totalPlaced"].toInt(),6); QCOMPARE(model->snapshot()["boxesCompleted"].toInt(),1);
            QVERIFY2(dialog->resetSimulation(true,&error),qPrintable(error));
            QVERIFY2(dialog->runProgram(&error),qPrintable(error));
            QTRY_VERIFY_WITH_TIMEOUT(model->snapshot()["held"].toBool() || finished.size()>=7,15000);
            QVERIFY(model->snapshot()["held"].toBool()); model->fault("remove-box");
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(),7,10000); QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            QVERIFY(!finished.last().first().toBool()); QVERIFY(model->snapshot()["held"].toBool()); QCOMPARE(model->snapshot()["totalPlaced"].toInt(),0);
            QVERIFY2(dialog->resetSimulation(true,&error),qPrintable(error));
            if(!images.isEmpty()) { dialog->resize(800,600); dialog->findChild<QPushButton*>("feederStep1")->click(); QVERIFY(dialog->grab().save(images+"/21-conveyor-devices-compact.png"));
                dialog->findChild<QPushButton*>("feederStep2")->click(); QVERIFY(dialog->grab().save(images+"/22-conveyor-box-pattern.png")); }
            const auto source=worker->GetGcodeScript(); dialog->close(); QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
            cell->ShowFeederTraySetup(); dialog=cell->findChild<FeederTrayDialog*>(); QVERIFY(dialog);
            QVERIFY(dialog->recipe().indexedBoxes); QCOMPARE(dialog->recipe().cycles,3);
            QCOMPARE(dialog->findChild<QPlainTextEdit*>("feederProgramPreview")->toPlainText(),source);
            QVERIFY(main.saveWorkspaceNow(&error));
            }
        }
        vm.removeVarScoped(scope); vm.updateVar("Workspace.Projects",QStringList{}); QVERIFY(vm.saveNow());
    }
    void feederToTrayUsesRealVisionAndBrokerWithoutPhysicalDevices()
    {
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});
        UiTheme::apply(*qobject_cast<QApplication*>(QCoreApplication::instance()),"Dark");
        QString scope;
        {
            MainWindow main;auto* cell=main.createSimulationCell();scope=cell->ProjectName;
            cell->ShowFeederTraySetup();auto* dialog=cell->findChild<FeederTrayDialog*>();QVERIFY(dialog);
            const auto model=cell->DeviceManagerInstance->simulation();QVERIFY(model);
            auto* vision=cell->findChild<MultiCameraVisionWorkspace*>();QVERIFY(vision);
            QTRY_COMPARE(vision->scriptBridge()->cameraStatus("feeder")["Count"].toInt(),6);
            QTRY_VERIFY(vision->scriptBridge()->cameraStatus("feeder")["Ready"].toBool());
            QString error;QVERIFY2(dialog->calibrateSimulation(&error),qPrintable(error));
            QVERIFY(Automation::Calibration::pending(dialog->recipe()).isEmpty());
            QTRY_VERIFY(vision->scriptBridge()->cameraStatus("feeder")["Ready"].toBool());
            QVERIFY2(dialog->createProgram(&error),qPrintable(error));
            auto* operate=main.findChild<CustomerWorkspace*>();QVERIFY(operate);
            QVERIFY2(operate->loadJob("Feeder → Tray",&error),qPrintable(error));
            const int count=cell->GcodeScripts.size();
            QVERIFY2(dialog->createProgram(&error),qPrintable(error));QCOMPARE(cell->GcodeScripts.size(),count);
            auto* panel=dialog;
            auto* tasks=panel->findChild<QListWidget*>("calibrationTasks");QVERIFY(tasks);
            for(int row=0;row<tasks->count();++row)QVERIFY2(tasks->item(row)->text().startsWith("✓"),qPrintable(tasks->item(row)->text()));
            auto* fit=panel->findChild<QTableWidget*>("calibrationFit");QVERIFY(fit);QVERIFY(fit->rowCount()>0);QVERIFY(fit->item(0,0));
            const auto worker=cell->GcodeScripts.last();QSignalSpy finished(worker,&GcodeScript::ExecutionFinished);
            QSignalSpy replies(cell->DeviceManagerInstance,&DeviceManager::DeviceResponded);
            QVERIFY2(dialog->runProgram(&error),qPrintable(error));
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,60000);QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            QVERIFY2(finished.first().first().toBool(),qPrintable(finished.first()[1].toString()));
            QCOMPARE(model->snapshot()["placed"].toInt(),6);QVERIFY(!model->snapshot()["held"].toBool());
            QCOMPARE(model->snapshot()["grips"].toInt(),6);QVERIFY(replies.size()>30);
            for(auto* robot:cell->DeviceManagerInstance->Robots)QVERIFY(!robot->IsOpen());
            QTRY_VERIFY(!cell->recoveryStatus()["required"].toBool());
            QCOMPARE(cell->recoveryStatus()["totals"].toObject()["simulationPlaced"].toInt(),6);
            QVERIFY(!dialog->runProgram(&error));QVERIFY(error.contains("tray"));
            QVERIFY(!cell->startCustomerPrograms({count-1},&error));QVERIFY(error.contains("tray"));
            dialog->showRunStep();
            QVERIFY(!dialog->findChild<QPushButton*>("feederReset")->isHidden());
            QVERIFY(dialog->findChild<QPushButton*>("feederRun")->isHidden());
            auto* returnToOperate = dialog->findChild<QPushButton*>("feederOpenOperate");
            QVERIFY(returnToOperate && returnToOperate->isEnabled());
            returnToOperate->click();
            QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
            auto* resetAction = operate->findChild<QPushButton*>("operateSetupAction");
            QCOMPARE(resetAction->text(), QString("Open simulation…"));
            QVERIFY(!resetAction->isHidden());
            resetAction->click();
            dialog = cell->findChild<FeederTrayDialog*>();
            QVERIFY(dialog && dialog->findChild<QPushButton*>("feederStep4")->isChecked());
            QVERIFY(!dialog->findChild<QPushButton*>("feederReset")->isHidden());
            QCOMPARE(model->snapshot()["placed"].toInt(), 6);
            auto context=cell->automationCalibrationContext();context["simulation"]=false;
            QVERIFY(!Automation::Calibration::checkProgram(worker->GetGcodeScript(),context,&error));
            QVERIFY(error.contains("Simulation"));
            const auto images=qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");
            if(!images.isEmpty()){QDir().mkpath(images);dialog->findChild<QPushButton*>("feederStep4")->click();QVERIFY(dialog->grab().save(images+"/10-feeder-tray-complete.png"));}
            QVERIFY(model->reset(&error));for(auto* s:vision->findChildren<VisionCameraSession*>())s->resetTracks();
            model->fault("grip");QTRY_COMPARE(vision->scriptBridge()->cameraStatus("feeder")["Count"].toInt(),6);
            QVERIFY2(dialog->runProgram(&error),qPrintable(error));QTRY_COMPARE_WITH_TIMEOUT(finished.size(),2,60000);QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            QVERIFY2(finished.last().first().toBool(),qPrintable(finished.last()[1].toString()));
            QCOMPARE(model->snapshot()["placed"].toInt(),6);
            QVERIFY2(dialog->resetSimulation(false,&error),qPrintable(error));
            model->fault("empty");QTRY_COMPARE(vision->scriptBridge()->cameraStatus("feeder")["Count"].toInt(),0);
            QVERIFY2(dialog->runProgram(&error),qPrintable(error));QTRY_COMPARE_WITH_TIMEOUT(finished.size(),3,60000);QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            QVERIFY2(finished.last().first().toBool(),qPrintable(finished.last()[1].toString()));
            QCOMPARE(model->snapshot()["placed"].toInt(),6);QVERIFY(model->snapshot()["feeds"].toInt()>0);QVERIFY(!model->snapshot()["vibrating"].toBool());
            QVERIFY2(dialog->resetSimulation(false,&error),qPrintable(error));
            QTRY_COMPARE(vision->scriptBridge()->cameraStatus("feeder")["Count"].toInt(),6);
            QVERIFY2(dialog->runProgram(&error),qPrintable(error));QTRY_VERIFY(model->snapshot()["held"].toBool());
            QTRY_VERIFY(!dialog->findChild<QPushButton*>("feederAdvanced")->isEnabled());
            const auto activeCount=cell->GcodeScripts.size();QVERIFY(cell->installAutomationPrograms(Automation::compile(dialog->recipe()),&error)<0);QCOMPARE(cell->GcodeScripts.size(),activeCount);
            cell->stopCustomerCell();QTRY_COMPARE_WITH_TIMEOUT(finished.size(),4,10000);QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);QTRY_VERIFY(cell->recoveryStatus()["required"].toBool());
            QVERIFY(model->snapshot()["held"].toBool());QVERIFY(!model->snapshot()["vibrating"].toBool());
            QVERIFY(!dialog->runProgram(&error));QVERIFY(!dialog->resetSimulation(false,&error));
            QVERIFY2(dialog->resetSimulation(true,&error),qPrintable(error));
            QVERIFY(!model->snapshot()["held"].toBool());QVERIFY(!cell->recoveryStatus()["required"].toBool());
            QCOMPARE(model->snapshot()["placed"].toInt(),0);QCOMPARE(model->snapshot()["remaining"].toInt(),6);
            QTRY_COMPARE(vision->scriptBridge()->cameraStatus("feeder")["Count"].toInt(),6);
            model->fault("empty");model->fault("jam");QTRY_COMPARE(vision->scriptBridge()->cameraStatus("feeder")["Count"].toInt(),0);
            QVERIFY2(dialog->runProgram(&error),qPrintable(error));QTRY_COMPARE_WITH_TIMEOUT(finished.size(),5,20000);QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            QVERIFY(!finished.last().first().toBool());QCOMPARE(model->snapshot()["feeds"].toInt(),2);QVERIFY(!model->snapshot()["vibrating"].toBool());QCOMPARE(model->snapshot()["placed"].toInt(),0);
            QVERIFY2(dialog->resetSimulation(true,&error),qPrintable(error));
            model->fault("empty");QTRY_COMPARE(vision->scriptBridge()->cameraStatus("feeder")["Count"].toInt(),0);
            QVERIFY2(dialog->runProgram(&error),qPrintable(error));QTRY_VERIFY(model->snapshot()["vibrating"].toBool());cell->stopCustomerCell();
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(),6,10000);QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);QTRY_VERIFY(!model->snapshot()["vibrating"].toBool());
            QVERIFY2(dialog->resetSimulation(true,&error),qPrintable(error));
            QTRY_COMPARE(vision->scriptBridge()->cameraStatus("feeder")["Count"].toInt(),6);
            model->fault("camera");QTRY_VERIFY(!vision->scriptBridge()->cameraStatus("feeder")["Ready"].toBool());
            QVERIFY2(dialog->runProgram(&error),qPrintable(error));QTRY_COMPARE_WITH_TIMEOUT(finished.size(),7,20000);QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            QVERIFY(!finished.last().first().toBool());QCOMPARE(model->snapshot()["placed"].toInt(),0);
            QVERIFY2(dialog->resetSimulation(true,&error),qPrintable(error));
            QTRY_COMPARE(vision->scriptBridge()->cameraStatus("feeder")["Count"].toInt(),6);
            const auto images2=qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");
            if(!images2.isEmpty()) {
                dialog->resize(800,600);dialog->findChild<QPushButton*>("feederStep4")->click();
                QVERIFY(dialog->grab().save(images2+"/11-feeder-tray-compact.png"));
                UiTheme::apply(*qobject_cast<QApplication*>(QCoreApplication::instance()),"Light");
                QVERIFY(dialog->grab().save(images2+"/12-feeder-tray-light.png"));
                UiTheme::apply(*qobject_cast<QApplication*>(QCoreApplication::instance()),"Dark");
            }
            const auto source=worker->GetGcodeScript();dialog->close();QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
            cell->ShowFeederTraySetup();dialog=cell->findChild<FeederTrayDialog*>();QVERIFY(dialog);
            QCOMPARE(dialog->findChild<QPlainTextEdit*>("feederProgramPreview")->toPlainText(),source);
            QVERIFY(dialog->findChild<QPushButton*>("feederStep4")->isChecked());
            QVERIFY2(dialog->runProgram(&error),qPrintable(error));QTRY_COMPARE_WITH_TIMEOUT(finished.size(),8,60000);QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
            QVERIFY2(finished.last().first().toBool(),qPrintable(finished.last()[1].toString()));
            QCOMPARE(model->snapshot()["placed"].toInt(),6);
        }
        vm.removeVarScoped(scope);vm.updateVar("Workspace.Projects",QStringList{});QVERIFY(vm.saveNow());
    }
    void writeFailureKeepsCellAndApplicationOpen()
    {
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});
        QString scope;
        {
            MainWindow main;auto* cell=main.AddNewProjectAndRobot(0);scope=cell->ProjectName;
            auto* editor=cell->findChild<CodeEditor*>("pteGcodeArea");editor->setPlainText("#Keep = 42");QString error;
            QVERIFY(main.saveWorkspaceNow(&error));
            const auto path=vm.storagePath();QVERIFY(QFile::rename(path,path+".held"));QVERIFY(QDir().mkdir(path));
            {
                const auto repair=qScopeGuard([&]{QDir(path).removeRecursively();QFile::rename(path+".held",path);});
                QVERIFY(!main.saveWorkspaceNow(&error));
                QCOMPARE(main.findChild<QLabel*>("workspaceSaveStatus")->text(),QString("Save failed"));
                QTimer answer;answer.setInterval(10);
                connect(&answer,&QTimer::timeout,&main,[]{for(auto* widget:QApplication::topLevelWidgets())if(auto* box=qobject_cast<QMessageBox*>(widget)){if(!box->isVisible())continue;if(auto* yes=box->button(QMessageBox::Yes))yes->click();else if(auto* ok=box->button(QMessageBox::Ok))ok->click();}});
                answer.start();main.SoftwareProjectManager->CloseProject(0);
                QCOMPARE(main.SoftwareProjectManager->RobotWindows.size(),1);
                QVERIFY(vm.getVar("Workspace.Projects").toStringList().contains(scope));
                QCloseEvent close;main.closeEvent(&close);QVERIFY(!close.isAccepted());answer.stop();
                QCOMPARE(editor->toPlainText(),QString("#Keep = 42"));
            }
            QVERIFY2(main.saveWorkspaceNow(&error),qPrintable(error));
            QCOMPARE(main.findChild<QLabel*>("workspaceSaveStatus")->text(),QString("Saved"));
            QCOMPARE(cell->cellStateName(), QString("Paused"));
            QVERIFY(!cell->startGScript(0, "#UnexpectedResume = 1", &error, true, true));
            QVERIFY2(cell->resetCellFault(true, &error), qPrintable(error));
            QCOMPARE(cell->cellStateName(), QString("Ready"));
            QSignalSpy finished(cell->GcodeScripts.first(), &GcodeScript::ExecutionFinished);
            QVERIFY2(cell->startGScript(0, "#RecoveredAfterSave = 1", &error, true, true), qPrintable(error));
            QTRY_COMPARE(finished.size(), 1);
            QVERIFY(finished.first().first().toBool());
        }
        vm.removeVarScoped(scope);vm.updateVar("Workspace.Projects",QStringList{});QVERIFY(vm.saveNow());
    }
    void interruptedCyclePersistsAndRecoveryRequiresReconciliation()
    {
        UiTheme::apply(*qobject_cast<QApplication*>(QCoreApplication::instance()), "Dark");
        QTextEdit log;teSoftwareLog=&log;
        const QString scope="recovery_integration";
        const auto cleanup=qScopeGuard([&]{teSoftwareLog=nullptr;VariableManager::instance().removeVarScoped(scope);});
        {
            RobotWindow window(nullptr,scope);
            auto* script=window.GcodeScripts.first();QSignalSpy finished(script,&GcodeScript::ExecutionFinished);
            QString error;
            const QString source="M98 Pcheckpoint(\"approaching\", 1, \"part\", robot0, 0, \"sensor\")\n"
                                 "M98 Pcheckpoint(\"gripping\", 1, \"part\", robot0, 0, \"sensor\")\n"
                                 "M98 Passert(0, \"Interruption fixture\")";
            QVERIFY2(window.startGScript(0,source,&error,false,true),qPrintable(error));
            QTRY_COMPARE(finished.size(),1);QVERIFY(!finished.first().first().toBool());
            QVERIFY(window.recoveryStatus()["required"].toBool());
            QVERIFY(!window.resetCellFault(true,&error));
            QVERIFY(!window.startGScript(0,"#UnexpectedRestart = 1",&error,false,true));
            auto* broker=window.findChild<DeviceCommandBroker*>();QSignalSpy hardware(broker,&DeviceCommandBroker::DispatchCommand);
            QCOMPARE(broker->Submit("external","robot0","G01 X1",DeviceCommandBroker::Origin::Plugin),quint64(0));
            QVERIFY(hardware.isEmpty());
        }
        RobotWindow restored(nullptr,scope);
        QVERIFY(restored.recoveryStatus()["required"].toBool());
        ProjectManager projects;projects.RobotWindows.append(&restored);
        const auto clearProjects=qScopeGuard([&]{projects.RobotWindows.clear();});
        CustomerWorkspace pane(&projects);pane.selectCell(scope);pane.show();pane.refresh();
        auto* recovery=pane.findChild<QPushButton*>("operateRecovery");QVERIFY(recovery);QVERIFY(recovery->isVisible());
        QCOMPARE(recovery->text(), QString("Review recovery…"));
        QVERIFY(pane.findChild<QPushButton*>("operateReset")->isHidden());
        QCOMPARE(restored.findChild<QPushButton*>("cellResetButton")->text(), recovery->text());
        QTimer::singleShot(0,&restored,[&]{
            auto* dialog=restored.findChild<QDialog*>("cellRecoveryDialog");QVERIFY(dialog);
            dialog->findChild<QPushButton*>("recoveryManual")->click();
        });
        recovery->click();
        QCOMPARE(restored.cellStateName(),QString("Recovering"));
        QString error;QVERIFY(!restored.resetCellFault(true,&error));
        QTimer::singleShot(4000,&restored,[&]{if(auto* dialog=restored.findChild<QDialog*>("cellRecoveryDialog"))dialog->reject();});
        QTimer::singleShot(0,&restored,[&]{
            auto* dialog=restored.findChild<QDialog*>("cellRecoveryDialog");QVERIFY(dialog);
            auto* confirm=dialog->findChild<QPushButton*>("recoveryConfirm");QVERIFY(confirm);QVERIFY(!confirm->isEnabled());
            QCOMPARE(dialog->findChild<QLabel*>("recoveryNextAction")->text(),
                     QString("Select the verified outcome for each item."));
            dialog->findChild<QLineEdit*>("recoveryOperator")->setText("Test operator");
            dialog->findChild<QLineEdit*>("recoveryNote")->setText("Object removed; tray restored for a new run");
            auto* table=dialog->findChild<QTableWidget*>("recoveryObjects");QCOMPARE(table->rowCount(),1);
            qobject_cast<QComboBox*>(table->cellWidget(0,6))->setCurrentIndex(1);
            for(auto* box:dialog->findChildren<QCheckBox*>())if(box->isVisible())box->setChecked(true);
            QVERIFY(confirm->isEnabled());
            const auto images=qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");
            if(!images.isEmpty()){QDir().mkpath(images);QVERIFY(dialog->grab().save(images+"/07-recovery.png"));}
            confirm->click();
        });
        recovery->click();QTRY_COMPARE(restored.cellStateName(),QString("Ready"));
        QVERIFY(!restored.recoveryStatus()["required"].toBool());pane.refresh();QVERIFY(!recovery->isVisible());
        QTimer::singleShot(0,&restored,[&]{auto* dialog=restored.findChild<QDialog*>("cellProductionDialog");QVERIFY(dialog);QVERIFY(dialog->findChild<QTableWidget*>("productionHistory")->rowCount()>0);const auto images=qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");if(!images.isEmpty())QVERIFY(dialog->grab().save(images+"/08-production.png"));dialog->reject();});
        pane.findChild<QPushButton*>("operateProduction")->click();
    }
    void motionLimitsDialogPersistsWithoutDispatchingHardware()
    {
        QTextEdit log; teSoftwareLog = &log;
        const auto cleanup = qScopeGuard([&] { teSoftwareLog = nullptr; VariableManager::instance().removeVarScoped("motion_limit_test"); });
        QJsonObject expected;
        {
            RobotWindow window(nullptr, "motion_limit_test");
            auto* broker = window.findChild<DeviceCommandBroker*>(); QVERIFY(broker);
            QSignalSpy hardware(broker, &DeviceCommandBroker::DispatchCommand);
            auto* button = window.findChild<QPushButton*>("pbRobotMotionLimits"); QVERIFY(button);
            QTimer::singleShot(0, &window, [&] {
                auto* dialog = window.findChild<QDialog*>("robotMotionLimitsDialog"); QVERIFY(dialog);
                dialog->findChild<QCheckBox*>("motionLimitsEnabled")->setChecked(true);
                for (auto axis : QString("XYZ")) {
                    dialog->findChild<QDoubleSpinBox*>("motionMin" + QString(axis))->setValue(-20);
                    dialog->findChild<QDoubleSpinBox*>("motionMax" + QString(axis))->setValue(20);
                }
                auto* actions = dialog->findChild<QDialogButtonBox*>(); QVERIFY(actions);
                actions->button(QDialogButtonBox::Apply)->click();
                expected = broker->robotMotionLimits("robot0");
                actions->button(QDialogButtonBox::Close)->click();
            });
            button->click();
            QVERIFY(expected.value("enabled").toBool()); QCOMPARE(expected.value("axes").toInt(), 3);
            QCOMPARE(expected.value("min").toArray(), (QJsonArray{-20, -20, -20}));
            QCOMPARE(hardware.count(), 0);
            QVERIFY(!broker->absoluteModeConfirmed("robot0"));
        }
        RobotWindow restored(nullptr, "motion_limit_test");
        auto* broker = restored.findChild<DeviceCommandBroker*>(); QVERIFY(broker);
        QCOMPARE(broker->robotMotionLimits("robot0"), expected);
        QVERIFY(!broker->absoluteModeConfirmed("robot0"));
    }
    void realEditorRuntimeAndCli()
    {
        QStandardPaths::setTestModeEnabled(true);
        QTemporaryDir settings;
        QVERIFY(settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        const auto originalDirectory = QDir::currentPath();
        QVERIFY(QDir::setCurrent(settings.path()));
        // MainWindow normally supplies the shared software log widget.
        QTextEdit log;
        teSoftwareLog = &log;
        const auto restoreGlobals = qScopeGuard([&]() {
            teSoftwareLog = nullptr;
            QDir::setCurrent(originalDirectory);
        });
        ProjectManager projects;
        RobotWindow window(nullptr, "cli_test");
        projects.RobotWindows.append(&window);
        const QString endpoint = "deltax-test-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        GScriptCliBridge bridge(&projects, nullptr, endpoint);
        auto* worker = window.GcodeScripts.first();
        QSignalSpy hardware(worker, &GcodeScript::SendGcodeToDevice);
        const auto readEvent = [](QLocalSocket& client) {
            QElapsedTimer wait;
            wait.start();
            while (!client.canReadLine() && wait.elapsed() < 5000) QTest::qWait(5);
            return QJsonDocument::fromJson(client.readLine()).object();
        };
        const auto request = [&](QLocalSocket& client, QJsonObject message) {
            client.connectToServer(endpoint);
            QVERIFY(client.waitForConnected(1000));
            message.insert("version", 1);
            client.write(CliProtocol::encode(message));
        };
        const auto runRequest = [](const QString& source) {
            return QJsonObject{{"command", "run"}, {"project", "cli_test"},
                               {"thread", 0}, {"source", source}};
        };
        QLocalSocket run;
        request(run, runRequest("#CliTest.Value = 6 * 7\nM98 Pdelay(50)\nM98 Passert(#CliTest.Value == 42, \"calculation failed\")"));
        QCOMPARE(readEvent(run).value("event").toString(), "accepted");
        QJsonObject result;
        do { result = readEvent(run); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY2(result.value("success").toBool(), qPrintable(QJsonDocument(result).toJson()));
        QCOMPARE(hardware.count(), 0);

        // Generated operational recipes cannot bypass calibration via the actual CLI path.
        for(const QString& source : {QString("; Automation recipe old\n#Auto_old.DryRun = 0\nG01 X10\n"),
                                     QString("; @calibration invalid\nG01 X10\n")}) {
            QLocalSocket uncalibrated;
            request(uncalibrated,runRequest(source));
            QCOMPARE(readEvent(uncalibrated).value("event").toString(),"error");
            QCOMPARE(hardware.count(),0);
        }

        // Execute the exact operator examples through the real CLI bridge and
        // editor/worker composition, not a duplicate source string.
        const QString tour = QFINDTESTDATA("../../script-example/gscript-command-tour");
        QVERIFY(!tour.isEmpty());
        for (const QString& name : {QString("00-language.gcode"), QString("01-math.gcode"), QString("17-automation-state-machine.gcode")}) {
            QFile file(tour + '/' + name);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QLocalSocket example;
            request(example, runRequest(QString::fromUtf8(file.readAll())));
            QCOMPARE(readEvent(example).value("event").toString(), "accepted");
            do { result = readEvent(example); } while (!result.isEmpty() && result.value("event") != "finished");
            QVERIFY2(result.value("success").toBool(), qPrintable(QJsonDocument(result).toJson()));
            QCOMPARE(hardware.count(), 0);
        }

        // Formatting alone must not block a second CLI run on the same editor.
        window.changeFontSize(2);
        QLocalSocket longRun;
        request(longRun, runRequest("LABEL SPIN\nJUMP SPIN\n"));
        const auto accepted = readEvent(longRun);
        QCOMPARE(accepted.value("event").toString(), "accepted");
        QLocalSocket duplicate;
        request(duplicate, runRequest("#CliTest.Value = 0"));
        QCOMPARE(readEvent(duplicate).value("event").toString(), "error");
        QLocalSocket stop;
        request(stop, {{"command", "stop"}, {"runId", accepted.value("runId")}});
        QCOMPARE(readEvent(stop).value("event").toString(), "stop-requested");
        do { result = readEvent(longRun); } while (!result.isEmpty() && result.value("event") != "finished");
        QCOMPARE(result.value("event").toString(), "finished");
        QVERIFY(!result.value("success").toBool());
        QTRY_VERIFY(!worker->IsRunning());

        // Losing the controlling connection stops only its own run.
        QLocalSocket lost;
        request(lost, runRequest("M98 Pdelay(10000)"));
        QCOMPARE(readEvent(lost).value("event").toString(), "accepted");
        QTRY_VERIFY(worker->IsRunning());
        lost.abort();
        QTRY_VERIFY(!worker->IsRunning());
        QTest::qWait(20);

        QLocalSocket invalid;
        request(invalid, runRequest("M98 PthisDoesNotExist()"));
        QCOMPARE(readEvent(invalid).value("event").toString(), "error");
        QCOMPARE(hardware.count(), 0);

        const QString clean = window.ui->pteGcodeArea->toPlainText();
        window.ui->pteGcodeArea->insertPlainText("; unsaved edit\n");
        const QString draft = window.ui->pteGcodeArea->toPlainText();
        QLocalSocket dirty;
        request(dirty, runRequest("#CliTest.Value = 0"));
        const auto rejected = readEvent(dirty);
        QCOMPARE(rejected.value("event").toString(), "error");
        QVERIFY(rejected.value("message").toString().contains("unsaved"));
        QCOMPARE(window.ui->pteGcodeArea->toPlainText(), draft);
        QCOMPARE(hardware.count(), 0);

        window.ui->pteGcodeArea->setPlainText(clean);
        QLocalSocket fault;
        request(fault, runRequest("M98 Passert(0, \"intentional test failure\")"));
        QCOMPARE(readEvent(fault).value("event").toString(), "accepted");
        do { result = readEvent(fault); } while (!result.isEmpty() && result.value("event") != "finished");
        QCOMPARE(result.value("event").toString(), "finished");
        QVERIFY(!result.value("success").toBool());
        QLocalSocket faultedCell;
        request(faultedCell, runRequest("#CliTest.Value = 0"));
        const auto blocked = readEvent(faultedCell);
        QCOMPARE(blocked.value("event").toString(), "error");
        QVERIFY(blocked.value("message").toString().contains("cell"));
        QCOMPARE(hardware.count(), 0);

        QLocalSocket unsafeReset;
        request(unsafeReset, {{"command", "reset-fault"}, {"project", "cli_test"}});
        const auto unsafeResetResult = readEvent(unsafeReset);
        QCOMPARE(unsafeResetResult.value("event").toString(), "error");
        QVERIFY(unsafeResetResult.value("message").toString().contains("confirm-safe"));

        QLocalSocket reset;
        request(reset, {{"command", "reset-fault"}, {"project", "cli_test"},
                        {"confirmSafe", true}});
        QCOMPARE(readEvent(reset).value("event").toString(), "fault-reset");
        QTRY_COMPARE(window.cellStateName(), QStringLiteral("Ready"));

        QLocalSocket recovered;
        request(recovered, runRequest("#CliTest.Recovered = 1"));
        QCOMPARE(readEvent(recovered).value("event").toString(), "accepted");
        do { result = readEvent(recovered); }
        while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        // The real Program button creates fresh workers and preserves the current editor.
        auto* setup = window.findChild<QPushButton*>("automationSetupButton"); QVERIFY(setup);
        auto* editor = window.findChild<CodeEditor*>("pteGcodeArea"); QVERIFY(editor);
        const QString unsaved = "; Keep this unsaved program\n#Existing = 12";
        editor->setPlainText(unsaved);
        const int previousCount = window.GcodeScripts.size();
        bool acceptedSetup = false;
        QTimer::singleShot(0, &window, [&] {
            auto* dialog=window.findChild<AutomationSetupDialog*>();
            if (!dialog) return;
            dialog->setRecipe(Automation::defaults(Automation::Kind::MultiRobot));
            auto* create=dialog->findChild<QPushButton*>("automationCreatePrograms");
            if (create && create->isEnabled()) { acceptedSetup=true; create->click(); }
            else dialog->reject();
        });
        setup->click();
        QTRY_VERIFY(acceptedSetup);
        QCOMPARE(window.GcodeScripts.size(),previousCount+2);
        QCOMPARE(worker->GetGcodeScript(),unsaved);
        QVERIFY(editor->toPlainText().contains("use case 17"));
        for(int i=previousCount;i<window.GcodeScripts.size();++i) {
            auto* created=window.GcodeScripts[i];
            QVERIFY(!created->IsRunning());
            QSignalSpy emitted(created,&GcodeScript::SendGcodeToDevice);
            QSignalSpy ended(created,&GcodeScript::ExecutionFinished);
            QMetaObject::invokeMethod(created,"ExecuteGcode",Qt::QueuedConnection,
                                      Q_ARG(QString,created->GetGcodeScript()),Q_ARG(int,GcodeScript::BEGIN));
            QTRY_COMPARE_WITH_TIMEOUT(ended.count(),1,3000);
            QVERIFY(ended.first().first().toBool()); QVERIFY(emitted.isEmpty());
        }
        projects.RobotWindows.clear();
        QVERIFY(QDir::setCurrent(originalDirectory));
    }
    void customerCanStartStopAndDiagnoseAJob()
    {
        auto& variables = VariableManager::instance();
        variables.loadFromQSettings(); variables.updateVar("Workspace.Projects", QStringList{});
        QTemporaryDir output; QVERIFY(output.isValid());
        MainWindow main;
        auto* pane = main.findChild<CustomerWorkspace*>(); QVERIFY(pane);
        QVERIFY(pane->selectedScope().isEmpty());
        UiTheme::apply(*qobject_cast<QApplication*>(QCoreApplication::instance()), "Dark");
        main.resize(1440,900); main.show(); QTest::qWait(50);
        auto capture = [&](const QString& name) {
            const auto directory=qEnvironmentVariable("DELTA_CUSTOMER_SCREENSHOT_DIR");
            if(directory.isEmpty())return true;
            QDir().mkpath(directory);return main.grab().save(directory+'/'+name);
        };
        QVERIFY(capture("01-first-launch.png"));
        pane->findChild<QPushButton*>("operateBegin")->click();
        QCOMPARE(main.SoftwareProjectManager->RobotWindows.size(),1);
        auto* cell=main.SoftwareProjectManager->RobotWindows.first();
        QVERIFY(!cell->findChild<AutomationSetupDialog*>());
        QCOMPARE(cell->ui->twDevices->currentWidget(),cell->ui->tRobot);
        auto* shortcut = cell->findChild<QAction*>("createConveyorPick");
        QVERIFY(shortcut);
        shortcut->trigger();
        auto* setup = cell->findChild<AutomationSetupDialog*>();
        QVERIFY(setup);
        auto conveyor = setup->recipe();
        QVERIFY(conveyor.sharedConveyor && conveyor.orientParts && conveyor.dryRun);
        QCOMPARE(conveyor.workers.size(),1);
        QCOMPARE(conveyor.workers.first().axes,4);
        conveyor.workers[0].pickLeadMs = 725;
        setup->setRecipe(conveyor);
        shortcut->trigger();
        QCOMPARE(setup->recipe().workers.first().pickLeadMs,725);
        setup->reject();
        main.findChild<QToolButton*>("tbHome")->click();
        auto* other = main.AddNewProjectAndRobot(1);
        const auto scope = cell->ProjectName, otherScope = other->ProjectName;
        variables.updateVarScoped(scope,"DisplayName","Packaging line");
        variables.updateVarScoped(otherScope,"DisplayName","Inspection cell");
        auto makeProgram=[](const QString& name,const QString& source,const QString& path){
            return QJsonObject{{"name",name},{"source",source},{"path",path}};
        };
        const auto path=output.filePath("private-marker.gcode");
        auto first=makeProgram("Inspection", "#CustomerA = 42\nM98 Pdelay(10000)",path);
        auto second=makeProgram("Transfer", "M98 PundefinedOperation()",output.filePath("transfer.gcode"));
        cell->restorePrograms({first,second});
        QSignalSpy endA(cell->GcodeScripts[0],&GcodeScript::ExecutionFinished);
        QSignalSpy endB(cell->GcodeScripts[1],&GcodeScript::ExecutionFinished);
        QSignalSpy hardwareA(cell->GcodeScripts[0],&GcodeScript::SendGcodeToDevice);
        QString error;
        QVERIFY(!cell->startCustomerPrograms({0,1},&error));
        QTest::qWait(50);QCOMPARE(endA.count(),0);QVERIFY(!cell->GcodeScripts[0]->IsRunning());
        second["source"]="#CustomerB = 77\nM98 Pdelay(10000)";
        cell->restorePrograms({first,second});pane->selectCell(scope);
        QCOMPARE(main.SoftwareProjectManager->CurrentRobotWindow,cell);
        auto* table=pane->findChild<QTableWidget*>("operatePrograms");QVERIFY(table);
        auto* start=pane->findChild<QPushButton*>("operateStart");QVERIFY(start);
        auto* stop=pane->findChild<QPushButton*>("operateStop");QVERIFY(stop);
        QVERIFY(!start->isEnabled());
        table->item(0,0)->setCheckState(Qt::Checked);table->item(1,0)->setCheckState(Qt::Checked);
        QVERIFY(!start->isEnabled());
        QVERIFY(pane->saveJob("Tray inspection",&error));
        table->item(1,0)->setCheckState(Qt::Unchecked);
        QVERIFY(pane->loadJob("Tray inspection",&error));
        QCOMPARE(table->item(1,0)->checkState(),Qt::Checked);
        cell->ui->cbSelectedRobot->setCurrentIndex(1);
        QVERIFY(!pane->loadJob("Tray inspection",&error));QVERIFY(error.contains("Device selection"));
        cell->ui->cbSelectedRobot->setCurrentIndex(0);QVERIFY(pane->loadJob("Tray inspection",&error));pane->refresh();
        QVERIFY(capture("02-job-ready.png"));
        start->click();QTRY_VERIFY(cell->GcodeScripts[0]->IsRunning());QTRY_VERIFY(cell->GcodeScripts[1]->IsRunning());
        pane->refresh();QVERIFY(!start->isEnabled());
        QCOMPARE(cell->GcodeScripts[0]->GetProgramPath(),path);
        QVERIFY(!other->GcodeScripts[0]->IsRunning());QVERIFY(capture("03-job-running.png"));
        stop->click();QCOMPARE(cell->cellStateName(),QString("Paused"));
        QTRY_COMPARE(endA.count(),1);QTRY_COMPARE(endB.count(),1);QTRY_VERIFY(!cell->GcodeScripts[0]->IsRunning());
        QVERIFY(hardwareA.isEmpty());QVERIFY(!cell->resetCellFault(false,&error));
        QTRY_VERIFY(!cell->customerStatus()["stopSettling"].toBool());
        pane->refresh();
        auto* clear = pane->findChild<QPushButton*>("operateReset");
        QVERIFY(clear && clear->isEnabled() && !clear->isHidden());
        QVERIFY(start->isHidden());
        QCOMPARE(clear->text(), QString("Clear stop…"));
        QTimer::singleShot(0, &main, [] {
            if (auto* box = QApplication::activeModalWidget()) {
                auto* confirm = box->findChild<QPushButton*>("clearCellStopConfirm");
                if (confirm) confirm->click();
                else box->close();
            }
        });
        clear->click();
        QCOMPARE(cell->cellStateName(), QString("Ready"));
        QVERIFY(!start->isHidden());
        QCOMPARE(endA.count(),1); // Acknowledge never restarts a transfer.
        first["source"]="#CustomerA = 42";second["source"]="#CustomerB = 77";
        cell->restorePrograms({first,second});pane->refresh();
        QVERIFY(!pane->loadJob("Tray inspection",&error));
        QVERIFY(error.contains("changed"));
        QVERIFY(pane->saveJob("Tray inspection",&error));start->click();
        QTRY_COMPARE(endA.count(),2);QTRY_COMPARE(endB.count(),2);
        QVERIFY(endA.last().first().toBool());QVERIFY(endB.last().first().toBool());
        QCOMPARE(variables.getVarScoped(scope,"CustomerB").toInt(),77);
        QTRY_COMPARE(cell->customerStatus()["runningPrograms"].toInt(),0);
        QTRY_COMPARE(cell->cellStateName(),QString("Ready"));
        cell->ui->pteGcodeArea->insertPlainText("; unsaved");pane->refresh();start->click();
        QVERIFY(pane->findChild<QLabel*>("operateMessage")->text().contains("save",Qt::CaseInsensitive));
        QCOMPARE(endA.count(),2);cell->restorePrograms({first,second});
        variables.updateVarScoped(scope,"Secret.ApiKey","private-marker-secret");
        variables.updateVarScoped(scope,"robot0.COM.Name","private-marker-host:1234");
        QVERIFY(!pane->exportDiagnostics(output.path(),&error));
        QVERIFY(pane->exportDiagnostics(output.filePath("diagnostics.json"),&error));
        QFile report(output.filePath("diagnostics.json"));QVERIFY(report.open(QIODevice::ReadOnly));
        const auto bytes=report.readAll();QVERIFY(!bytes.contains("private-marker"));QVERIFY(!bytes.contains("#CustomerA"));
        QCOMPARE(QJsonDocument::fromJson(bytes).object()["cells"].toArray().size(),2);
        auto* help=main.findChild<QToolButton*>("tbDocument");QVERIFY(help);help->click();
        auto* browser=main.findChild<QTextBrowser*>("customerHelpBrowser");QVERIFY(browser);
        QVERIFY(browser->toPlainText().contains("Getting started"));QVERIFY(capture("04-help.png"));
        main.findChild<QToolButton*>("tbHome")->click();pane->selectCell(scope);
        pane->findChild<QPushButton*>("operateStopAll")->click();
        QCOMPARE(cell->cellStateName(),QString("Paused"));QCOMPARE(other->cellStateName(),QString("Paused"));
        QVERIFY(capture("05-stopped.png"));
        UiTheme::apply(*qobject_cast<QApplication*>(QCoreApplication::instance()),"Light");QVERIFY(capture("06-light.png"));
        variables.removeVar(scope);variables.removeVar(otherScope);variables.updateVar("Workspace.Projects",QStringList{});
    }

    void projectsKeepIdentityProgramsAndHardwareScope()
    {
        auto& variables = VariableManager::instance();
        variables.loadFromQSettings();
        variables.updateVar("Workspace.Projects", QStringList{});
        QString firstScope, secondScope, thirdScope;
        {
            MainWindow main;
            auto* first = main.AddNewProjectAndRobot(0);
            auto* second = main.AddNewProjectAndRobot(1);
            firstScope = first->ProjectName; secondScope = second->ProjectName;
            QVERIFY(firstScope != secondScope);
            for (auto* robot : second->DeviceManagerInstance->Robots) QCOMPARE(robot->ProjectName, secondScope);
            auto* editor = first->findChild<CodeEditor*>("pteGcodeArea"); QVERIFY(editor);
            editor->setPlainText("#Saved = 42"); first->saveWorkspace();
            variables.updateVarScoped(firstScope, "Sentinel", 42);
            variables.updateVarScoped(secondScope, "Sentinel", 77);
            const auto before = second->automationCalibrationContext();
            variables.updateVarScoped(secondScope, "robot0.HOME_X", 123.0);
            const auto after = second->automationCalibrationContext();
            QVERIFY(before != after);
            QCOMPARE(after["robots"].toObject()["0"].toObject()["HOME_X"].toDouble(), 123.0);
            // No serial open: closing a distant valid ID grows the list without indexing past it.
            second->DeviceManagerInstance->SetDeviceState("robot7", false, "auto");
            QCOMPARE(second->DeviceManagerInstance->Robots.size(), 8);
            QSignalSpy invalid(second->DeviceManagerInstance, &DeviceManager::DeviceNotAvailable);
            second->DeviceManagerInstance->SetDeviceState("robot99999", false, "auto");
            QCOMPARE(invalid.size(), 1);
            second->DeviceManagerInstance->SendGcode("conveyor0", "M311 100");
            QCOMPARE(invalid.size(), 2);
            second->DeviceManagerInstance->SendGcode("robot99999", "G01 X1");
            QCOMPARE(invalid.size(), 3);
            QCOMPARE(second->DeviceManagerInstance->Robots.size(), 8);
            QTimer::singleShot(0, &main, [] {
                for (auto* widget : QApplication::topLevelWidgets())
                    if (auto* box = qobject_cast<QMessageBox*>(widget); box && box->isVisible())
                        if (auto* yes = box->button(QMessageBox::Yes)) yes->click();
            });
            main.SoftwareProjectManager->CloseProject(0);
            QCOMPARE(variables.getVarScoped(firstScope, "Sentinel").toInt(), 42);
            QCOMPARE(main.SoftwareProjectManager->RobotWindows.first()->ProjectName, secondScope);
            auto* third = main.AddNewProjectAndRobot(1); thirdScope = third->ProjectName;
            QVERIFY(thirdScope != firstScope && thirdScope != secondScope);
            main.SoftwareProjectManager->ChangeProjectTab(0);
            QCOMPARE(main.SoftwareProjectManager->CurrentRobotWindow->ProjectName, secondScope);
            auto settings = SettingsManager::instance().getEditorSettings(); settings.font.setPointSize(14);
            SettingsManager::instance().setEditorSettings(settings);
            QCOMPARE(second->findChild<CodeEditor*>("pteGcodeArea")->font().pointSize(), 14);
            auto* diagnostics = second->findChild<QPushButton*>("cellDiagnosticsButton"); QVERIFY(diagnostics);
            diagnostics->click();
            QVERIFY(second->findChild<QDialog*>());
            main.SaveProjectToFile(); variables.saveToQSettings();
            if (!qEnvironmentVariable("DELTA_DEPLOY_SCREENSHOT").isEmpty()) {
                main.resize(1440, 900); main.show(); QTest::qWait(100);
                QVERIFY(main.grab().save(qEnvironmentVariable("DELTA_DEPLOY_SCREENSHOT")));
            }
        }
        const auto open = variables.getVar("Workspace.Projects").toStringList();
        QVERIFY(!open.contains(firstScope)); QVERIFY(open.contains(secondScope)); QVERIFY(open.contains(thirdScope));
        const auto sources = variables.getVarScoped(firstScope, "Programs.Sources").toList();
        QCOMPARE(sources.first().toMap()["source"].toString(), QString("#Saved = 42"));
        {
            MainWindow restored;
            QCOMPARE(restored.SoftwareProjectManager->RobotWindows.size(), 2);
            QCOMPARE(restored.SoftwareProjectManager->RobotWindows.first()->ProjectName, secondScope);
        }
        for (const auto& scope : {firstScope, secondScope, thirdScope}) variables.removeVar(scope);
        variables.updateVar("Workspace.Projects", QStringList{});
    }

};
int main(int argc, char** argv)
{
    if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--camera-capture-helper")
        return runCameraCaptureHelper(argc, argv);
    QApplication app(argc, argv);
    if(argc==2 && QString::fromLocal8Bit(argv[1])=="--web-preview") {
        QStandardPaths::setTestModeEnabled(true);QCoreApplication::setOrganizationName("DeltaXWebQA");QCoreApplication::setApplicationName("phone-"+QUuid::createUuid().toString(QUuid::Id128));app.setProperty("deltaTraining",true);
        auto& vm=VariableManager::instance();vm.updateVar("Workspace.Projects",QStringList{});MainWindow main;auto* cell=main.createSimulationCell(true);
        cell->restorePrograms(QJsonArray{QJsonObject{{"name","Phone QA"},{"source","#PhoneProbe = 1\nM98 Pdelay(5000)"}}});cell->saveWorkspace();vm.saveNow();
        QFile output(qEnvironmentVariable("DELTA_WEB_QA_URL_FILE"));if(!output.open(QIODevice::WriteOnly))return 2;output.write(phoneAccess(cell).toString().toUtf8());output.close();
        main.show();return app.exec();
    }
    CliIntegrationTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_cli_integration.moc"
