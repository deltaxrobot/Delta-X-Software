#include <QtTest>
#include <QTemporaryDir>
#include <QLocalSocket>
#include <QUuid>
#include <QScopeGuard>
#include <QProcess>
#include <memory>
#include <stdexcept>
#include "RobotWindow.h"
#include "ProjectManager.h"
#include "GScriptCliBridge.h"
#include "CliProtocol.h"
#include "McpStdio.h"
#include "ui_RobotWindow.h"
#include "PluginExtensionRegistry.h"
#include "DeltaXGScriptProvider.h"
#include "VariableManager.h"
#include "DeviceCommandBroker.h"

class FailingCliPrimitive final : public QObject, public DeltaXGScriptProvider
{
public:
    QVariantList gscriptPrimitives() const override
    {
        return {QVariantMap{{"name", "clitestfailure"}, {"signature", "M98 PcliTestFailure()"},
                             {"description", "Integration failure fixture"},
                             {"minArgs", 0}, {"maxArgs", 0}}};
    }
    bool executeGScriptPrimitive(const QString&, const QVariantList&, QVariant*, QString* error) override
    {
        calledOnOwnerThread = QThread::currentThread() == thread();
        if (throwException) throw std::runtime_error("integration provider exception");
        if (error) *error = "integration provider rejection";
        return false;
    }
    bool throwException = false;
    bool calledOnOwnerThread = false;
};

static void closeTestNetworkListeners(RobotWindow& window)
{
    auto* connections = window.ConnectionManager;
    QMetaObject::invokeMethod(connections, [connections] {
        if (connections->Server) connections->Server->close();
        if (connections->WebServer) connections->WebServer->close();
        if (connections->BlocklyServer) connections->BlocklyServer->close();
    }, Qt::BlockingQueuedConnection);
}

class CliIntegrationTest : public QObject
{
    Q_OBJECT
private slots:
    void mcpDiscoversAndExecutesTools()
    {
        QTemporaryDir settings;
        QVERIFY(settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QCoreApplication::setOrganizationName("DeltaXCliTest");
        QCoreApplication::setApplicationName("cli-integration");
        const auto originalDirectory = QDir::currentPath();
        QVERIFY(QDir::setCurrent(settings.path()));
        QTextEdit log;
        teSoftwareLog = &log;
        const auto restoreGlobals = qScopeGuard([&]() {
            teSoftwareLog = nullptr;
            QDir::setCurrent(originalDirectory);
        });
        ProjectManager projects;
        RobotWindow window(nullptr, "mcp_test");
        closeTestNetworkListeners(window);
        projects.RobotWindows.append(&window);
        const auto removeProject = qScopeGuard([&] { projects.RobotWindows.clear(); });
        auto* worker = window.GcodeScripts.first();
        QSignalSpy hardware(worker, &GcodeScript::SendGcodeToDevice);

        const auto mcpEndpoint = "deltax-test-mcp-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QProcess mcp;
        mcp.start(QCoreApplication::applicationFilePath(), {"--test-mcp", mcpEndpoint});
        QVERIFY(mcp.waitForStarted());
        const auto sendMcp = [](QProcess& client, const QString& method, int id, const QJsonObject& params = {}) {
            QJsonObject message{{"jsonrpc", "2.0"}, {"method", method}, {"params", params}};
            if (id >= 0)
                message.insert("id", id);
            client.write(CliProtocol::encode(message));
        };
        const auto receiveMcp = [](QProcess& client, int id, const QString& notification = {}) {
            QElapsedTimer wait;
            wait.start();
            while (wait.elapsed() < 8000) {
                if (client.canReadLine()) {
                    const auto message = QJsonDocument::fromJson(client.readLine()).object();
                    if ((id >= 0 && message.value("id").toInt(-1) == id) ||
                        (id < 0 && message.value("method").toString() == notification))
                        return message;
                } else {
                    QTest::qWait(5);
                }
            }
            return QJsonObject{};
        };
        sendMcp(mcp, "initialize", 1, {{"protocolVersion", "2025-11-25"}});
        QCOMPARE(receiveMcp(mcp, 1).value("result").toObject().value("protocolVersion").toString(),
                 QString("2025-11-25"));
        sendMcp(mcp, "notifications/initialized", -1);
        sendMcp(mcp, "tools/list", 2);
        const auto offline = receiveMcp(mcp, 2).value("result").toObject();
        QVERIFY(offline.value("tools").isArray());
        QVERIFY(offline.value("tools").toArray().isEmpty());

        auto mcpBridge = std::make_unique<GScriptCliBridge>(&projects, nullptr, mcpEndpoint);
        QVERIFY(!receiveMcp(mcp, -1, "notifications/tools/list_changed").isEmpty());
        sendMcp(mcp, "tools/list", 3);
        const auto readTools = receiveMcp(mcp, 3).value("result").toObject().value("tools").toArray();
        const auto names = [](const QJsonArray& items) {
            QStringList out;
            for (const auto& item : items) out.append(item.toObject().value("name").toString());
            return out;
        };
        QVERIFY(names(readTools).contains("get_devices"));
        for (const auto& item : readTools)
            QVERIFY(item.toObject().value("annotations").toObject().value("readOnlyHint").toBool());
        sendMcp(mcp, "tools/call", 4, {{"name", "get_status"}});
        const auto status = receiveMcp(mcp, 4).value("result").toObject().value("structuredContent").toObject();
        QCOMPARE(status.value("projects").toArray().at(0).toObject().value("project").toString(), QString("mcp_test"));
        sendMcp(mcp, "tools/call", 5, {{"name", "validate_gscript"},
            {"arguments", QJsonObject{{"source", "WHILE 1\n#CliTest.Mcp = 42"}}}});
        const auto analysis = receiveMcp(mcp, 5).value("result").toObject().value("structuredContent").toObject();
        QVERIFY(analysis.value("valid").isBool());
        QVERIFY(!analysis.value("valid").toBool());
        QVERIFY(analysis.value("errorCount").toInt() > 0);
        const QJsonObject program{{"project", "mcp_test"}, {"thread", 0}, {"source", "#CliTest.Mcp = 42"}};
        sendMcp(mcp, "tools/call", 6, {{"name", "run_gscript"}, {"arguments", program}});
        QVERIFY(receiveMcp(mcp, 6).value("result").toObject().value("isError").toBool());
        QVERIFY(!VariableManager::instance().containsFullKeyScoped("mcp_test", "CliTest.Mcp"));

        QProcess control;
        control.start(QCoreApplication::applicationFilePath(), {"--test-mcp", mcpEndpoint, "--control"});
        QVERIFY(control.waitForStarted());
        sendMcp(control, "initialize", 1, {{"protocolVersion", "2025-11-25"}});
        QVERIFY(receiveMcp(control, 1).contains("result"));
        sendMcp(control, "notifications/initialized", -1);
        sendMcp(control, "tools/list", 2);
        const auto controlNames = names(receiveMcp(control, 2).value("result").toObject().value("tools").toArray());
        QVERIFY(controlNames.contains("create_project"));
        QVERIFY(controlNames.contains("manage_device"));
        QVERIFY(!names(readTools).contains("manage_device"));
        sendMcp(control,"tools/call",12,{{"name","not_a_tool"}});
        QCOMPARE(receiveMcp(control,12).value("error").toObject().value("code").toInt(),-32602);
        int nextId = 30;
        const auto call = [&](QProcess& client, const QString& name, QJsonObject args) {
            const int id = nextId++;
            sendMcp(client,"tools/call",id,{{"name",name},{"arguments",args}});
            return receiveMcp(client,id).value("result").toObject().value("structuredContent").toObject();
        };
        const QJsonObject project{{"project","mcp_test"}};
        QVERIFY(!call(mcp,"get_reference",{}).value("primitives").toArray().isEmpty());
        QVERIFY(call(mcp,"get_devices",project).value("devices").isArray());
        QVERIFY(call(mcp,"get_vision",project).value("tracking").isBool());
        auto add = project;
        add.insert("device","slider7");
        add.insert("action","add");
        QCOMPARE(call(mcp,"manage_device",add).value("event").toString(),"error");
        QCOMPARE(call(control,"manage_device",add).value("event").toString(),"device-requested");
        const auto devices = call(mcp,"get_devices",project).value("devices").toArray();
        QVERIFY(std::any_of(devices.begin(), devices.end(), [](const QJsonValue& d) {
            return d.toObject().value("id") == "slider7";
        }));
        auto command = project;
        command.insert("device","slider7");
        command.insert("gcode","G28");
        command.insert("commandId","mcp-test-offline");
        QCOMPARE(call(control,"send_device_command",command).value("event").toString(),"error");
        add.insert("action","remove");
        QCOMPARE(call(control,"manage_device",add).value("event").toString(),"device-requested");
        QCOMPARE(call(control,"manage_device",add).value("event").toString(),"error");
        auto input = project;
        input.insert("source","media");
        QCOMPARE(call(control,"set_vision_source",input).value("source").toString(),"media");
        const QString media = settings.filePath("input.png");
        QImage frame(24,24,QImage::Format_RGB32);
        frame.fill(Qt::white);
        QVERIFY(frame.save(media));
        input = project;
        input.insert("path",media);
        QVERIFY(call(control,"open_vision_media",input).value("preview").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(call(mcp,"get_vision_frame",project).value("event").toString(),
                                  QStringLiteral("vision-frame"),5000);
        sendMcp(mcp,"tools/call",20,{{"name","get_vision_frame"},{"arguments",project}});
        const auto frameReply = receiveMcp(mcp,20).value("result").toObject();
        const auto picture = frameReply.value("content").toArray().last().toObject();
        QCOMPARE(picture.value("mimeType").toString(),"image/jpeg");
        QVERIFY(!QImage::fromData(QByteArray::fromBase64(picture.value("data").toString().toLatin1())).isNull());
        QVERIFY(!frameReply.value("structuredContent").toObject().contains("jpeg"));
        input = project;
        input.insert("mode","stopped");
        QCOMPARE(call(control,"set_vision_mode",input).value("preview"),QJsonValue(false));
        input.insert("mode","tracking");
        QCOMPARE(call(control,"set_vision_mode",input).value("event").toString(),"error");
        auto bypass = program;
        bypass.insert("allowUnhomed", true);
        sendMcp(control, "tools/call", 3, {{"name", "run_gscript"}, {"arguments", bypass}});
        QVERIFY(receiveMcp(control, 3).value("result").toObject().value("isError").toBool());
        sendMcp(control, "tools/call", 4, {{"name", "run_gscript"}, {"arguments", program}});
        const auto ran = receiveMcp(control, 4).value("result").toObject().value("structuredContent").toObject();
        QVERIFY(ran.value("success").toBool());
        QCOMPARE(VariableManager::instance().getVarScoped("mcp_test", "CliTest.Mcp").toInt(), 42);
        auto variable = project;
        variable.insert("key","CliTest.Mcp");
        QCOMPARE(call(mcp,"get_variable",variable).value("value").toVariant().toInt(),42);
        auto keys = project;
        keys.insert("prefix","CliTest");
        QVERIFY(call(mcp,"list_variables",keys).value("keys").toArray().contains("CliTest.Mcp"));
        variable.insert("expected",42);
        variable.insert("value",43);
        QCOMPARE(call(control,"set_numeric_variable",variable).value("value").toVariant().toInt(),43);
        QCOMPARE(call(control,"set_numeric_variable",variable).value("event").toString(),"error");
        variable.insert("key","Cell.ActiveWorkerCount");
        variable.insert("expected",0);
        QCOMPARE(call(control,"set_numeric_variable",variable).value("event").toString(),"error");
        QCOMPARE(call(control,"add_worker",project).value("thread").toInt(-1),1);
        auto draft = project;
        draft.insert("thread",1);
        const auto original = call(mcp,"get_program",draft);
        draft.insert("revision",original.value("revision"));
        draft.insert("source","#Mcp.New = 1");
        const auto edited = call(control,"edit_program",draft);
        QVERIFY(edited.value("dirty").toBool());
        QCOMPARE(call(control,"edit_program",draft).value("event").toString(),"error");
        draft.remove("revision");
        QCOMPARE(call(control,"run_gscript",draft).value("event").toString(),"error");
        draft.remove("source");
        draft.insert("revision",edited.value("revision"));
        draft.insert("path",settings.filePath("reviewed.gcode"));
        const auto saved = call(control,"save_program",draft);
        QCOMPARE(saved.value("dirty"),QJsonValue(false));
        QFile reviewed(draft.value("path").toString());
        QVERIFY(reviewed.open(QIODevice::ReadOnly));
        QCOMPARE(reviewed.readAll(),QByteArray("#Mcp.New = 1"));
        reviewed.close();
        draft.insert("revision",saved.value("revision"));
        QCOMPARE(call(control,"save_program",draft).value("event").toString(),"error");
        auto tracking = project;
        tracking.insert("tracking",0);
        QVERIFY(call(mcp,"get_tracking",tracking).value("objects").isArray());
        auto pose = project;
        pose.insert("device","robot0");
        for (const auto* axis : {"x","y","z","roll","pitch","yaw"}) pose.insert(axis,0.0);
        QCOMPARE(call(control,"set_scene_pose",pose).value("event").toString(),"pose-applied");
        pose.insert("pitch",181);
        QCOMPARE(call(control,"set_scene_pose",pose).value("event").toString(),"error");
        auto camera = project;
        camera.insert("action","connect");
        camera.insert("camera","missing");
        QCOMPARE(call(control,"manage_usb_camera",camera).value("event").toString(),"error");
        auto drawing = project;
        drawing.insert("changes",QJsonObject{{"leADrawingPoint","0,0,-250"},{"leBDrawingPoint","10,0,-250"},
            {"leCDrawingPoint","0,10,-250"},{"leSafeZHeight","-240"}});
        QCOMPARE(call(control,"set_drawing_settings",drawing).value("event").toString(),"drawing-settings");
        QFile svg(settings.filePath("sample.svg"));
        QVERIFY(svg.open(QIODevice::WriteOnly));
        svg.write("<svg xmlns='http://www.w3.org/2000/svg' width='10mm' height='10mm' viewBox='0 0 10 10'>"
                  "<line x1='0' y1='0' x2='10' y2='10'/></svg>");
        svg.close();
        drawing.remove("changes");
        drawing.insert("path",svg.fileName());
        QCOMPARE(call(control,"import_drawing",drawing).value("event").toString(),"drawing-imported");
        QVERIFY(call(mcp,"generate_drawing_program",project).value("source").toString().contains("G90"));
        auto slow = program;
        slow.insert("source", "M98 Pdelay(10000)\n#CliTest.McpAfterCancel = 1");
        sendMcp(control, "tools/call", 5, {{"name", "run_gscript"}, {"arguments", slow}});
        QTRY_COMPARE(worker->State(), GcodeScript::ExecutionState::WaitingForTimer);
        sendMcp(control, "tools/call", 6, {{"name", "get_status"}});
        const auto active = receiveMcp(control, 6).value("result").toObject().value("structuredContent").toObject();
        const auto workers = active.value("projects").toArray().at(0).toObject().value("workers").toArray();
        QVERIFY(!workers.at(0).toObject().value("runId").toString().isEmpty());
        sendMcp(control, "notifications/cancelled", -1, {{"requestId", 5}});
        QTRY_VERIFY(!worker->IsRunning());
        QVERIFY(!VariableManager::instance().containsFullKeyScoped("mcp_test", "CliTest.McpAfterCancel"));
        QCOMPARE(hardware.count(), 0);
        mcpBridge.reset();
        QVERIFY(!receiveMcp(mcp, -1, "notifications/tools/list_changed").isEmpty());
        mcp.closeWriteChannel();
        control.closeWriteChannel();
        QTRY_COMPARE(mcp.state(), QProcess::NotRunning);
        QTRY_COMPARE(control.state(), QProcess::NotRunning);
        QCOMPARE(mcp.exitCode(), 0);
        QCOMPARE(control.exitCode(), 0);
    }

    void realEditorRuntimeAndCli()
    {
        QTemporaryDir settings;
        QVERIFY(settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QCoreApplication::setOrganizationName("DeltaXCliTest");
        QCoreApplication::setApplicationName("cli-integration");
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
        closeTestNetworkListeners(window);
        projects.RobotWindows.append(&window);
        const QString endpoint = "deltax-test-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        GScriptCliBridge bridge(&projects, nullptr, endpoint);
        auto* worker = window.GcodeScripts.first();
        QVERIFY(worker->thread() != QThread::currentThread());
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

        // A real worker thread must yield even when there are no device/timer
        // waits, and old queued continuations must not advance the next run.
        QLocalSocket cpuLoop;
        request(cpuLoop, runRequest("WHILE 1\n#CliTest.Loop = 1\nENDWHILE"));
        const auto cpuAccepted = readEvent(cpuLoop);
        QCOMPARE(cpuAccepted.value("event").toString(), "accepted");
        QTRY_VERIFY(worker->IsRunning());
        QLocalSocket cpuStop;
        request(cpuStop, {{"command", "stop"}, {"runId", cpuAccepted.value("runId")}});
        QCOMPARE(readEvent(cpuStop).value("event").toString(), "stop-requested");
        do { result = readEvent(cpuLoop); } while (!result.isEmpty() && result.value("event") != "finished");
        QCOMPARE(result.value("event").toString(), "finished");
        QVERIFY(!result.value("success").toBool());
        QTRY_VERIFY(!worker->IsRunning());
        QLocalSocket afterCpu;
        request(afterCpu, runRequest("M98 Pdelay(150)\n#CliTest.AfterCpu = 1"));
        QCOMPARE(readEvent(afterCpu).value("event").toString(), "accepted");
        QTRY_COMPARE(worker->State(), GcodeScript::ExecutionState::WaitingForTimer);
        QTest::qWait(50);
        QVERIFY(worker->IsRunning());
        QVERIFY(!VariableManager::instance().containsFullKeyScoped("cli_test", "CliTest.AfterCpu"));
        do { result = readEvent(afterCpu); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());

        // Camera timer signals originate on the worker, but start/stop and UI
        // reads must run on the window thread. No camera is opened in this test.
        // Select the software media backend, not the default Offline route.
        QCOMPARE(window.automationOperation("set_vision_source",{{"source","media"}}).value("source").toString(),"media");
        window.ui->leCaptureInterval->setText("10000");
        QSignalSpy resumed(worker, &GcodeScript::ResumeCamera);
        QLocalSocket resumeCamera;
        request(resumeCamera, runRequest("M98 PresumeCamera()\nM98 Pdelay(50)"));
        QCOMPARE(readEvent(resumeCamera).value("event").toString(), "accepted");
        do { result = readEvent(resumeCamera); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        QCOMPARE(resumed.size(), 1);
        QTRY_VERIFY(window.CameraTimer.isActive());
        QLocalSocket pauseCamera;
        request(pauseCamera, runRequest("M98 PpauseCamera()"));
        QCOMPARE(readEvent(pauseCamera).value("event").toString(), "accepted");
        do { result = readEvent(pauseCamera); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        QTRY_VERIFY(!window.CameraTimer.isActive());

        // Two real workers communicate through project-scoped variables. A
        // similarly named variable from another project must remain untouched.
        window.AddScriptThread();
        auto* secondWorker = window.GcodeScripts.at(1);
        QVERIFY(secondWorker->thread() != worker->thread());
        VariableManager::instance().updateVarScoped("cli_test", "CliTest.Shared", 0);
        VariableManager::instance().updateVarScoped("other_project", "CliTest.Shared", 99);
        QLocalSocket reader;
        auto readerRequest = runRequest("M98 PwaitUntil(#CliTest.Shared == 42, 2000, 10, \"shared timeout\")\n#CliTest.Reader = 1");
        readerRequest.insert("thread", 1);
        request(reader, readerRequest);
        QCOMPARE(readEvent(reader).value("event").toString(), "accepted");
        QTRY_COMPARE(secondWorker->State(), GcodeScript::ExecutionState::WaitingForCondition);
        QLocalSocket writer;
        request(writer, runRequest("#CliTest.Shared = 42"));
        QCOMPARE(readEvent(writer).value("event").toString(), "accepted");
        do { result = readEvent(writer); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        do { result = readEvent(reader); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        QCOMPARE(VariableManager::instance().getVarScoped("cli_test", "CliTest.Reader").toInt(), 1);
        QCOMPARE(VariableManager::instance().getVarScoped("other_project", "CliTest.Shared").toInt(), 99);

        // Model delayed camera callbacks without opening a physical camera.
        // A result from the stopped run must not finish the restarted run.
        disconnect(worker, &GcodeScript::CaptureAndDetectRequest,
                   window.CameraInstance, &Camera::CaptureAndDetect);
        QSignalSpy captures(worker, &GcodeScript::CaptureAndDetectRequest);
        QLocalSocket oldVision;
        request(oldVision, runRequest("M98 PcaptureAndDetect(0)"));
        const auto oldVisionAccepted = readEvent(oldVision);
        QCOMPARE(oldVisionAccepted.value("event").toString(), "accepted");
        QTRY_COMPARE(captures.size(), 1);
        const quint64 oldVisionId = captures.first().at(0).toULongLong();
        QLocalSocket stopVision;
        request(stopVision, {{"command", "stop"}, {"runId", oldVisionAccepted.value("runId")}});
        QCOMPARE(readEvent(stopVision).value("event").toString(), "stop-requested");
        do { result = readEvent(oldVision); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(!result.value("success").toBool());
        QLocalSocket freshVision;
        request(freshVision, runRequest("M98 PcaptureAndDetect(0)\n#CliTest.FreshVision = 1"));
        QCOMPARE(readEvent(freshVision).value("event").toString(), "accepted");
        QTRY_COMPARE(captures.size(), 2);
        const quint64 freshVisionId = captures.last().at(0).toULongLong();
        QVERIFY(freshVisionId != oldVisionId);
        QMetaObject::invokeMethod(worker, "GetResponse", Qt::QueuedConnection,
                                  Q_ARG(QString, QStringLiteral("vision0")),
                                  Q_ARG(QString, QString("FrameReady:%1").arg(oldVisionId)));
        QTest::qWait(50);
        QVERIFY(worker->IsRunning());
        QVERIFY(!VariableManager::instance().containsFullKeyScoped("cli_test", "CliTest.FreshVision"));
        QMetaObject::invokeMethod(worker, "GetResponse", Qt::QueuedConnection,
                                  Q_ARG(QString, QStringLiteral("vision0")),
                                  Q_ARG(QString, QString("FrameReady:%1").arg(freshVisionId)));
        do { result = readEvent(freshVision); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        QCOMPARE(VariableManager::instance().getVarScoped("cli_test", "CliTest.FreshVision").toInt(), 1);

        disconnect(worker, &GcodeScript::ClaimObjectCorrelatedRequest,
                   window.TrackingManagerInstance, &TrackingManager::ClaimObjectCorrelated);
        QSignalSpy claims(worker, &GcodeScript::ClaimObjectCorrelatedRequest);
        const QString claimSource = "M98 PclaimObject(0, #CliTest.Target, \"robot0\", -100, 100, -100, 100)";
        VariableManager::instance().updateVarScoped("cli_test", "CliTest.Target.UID", 999);
        QLocalSocket oldClaim;
        request(oldClaim, runRequest(claimSource));
        const auto oldClaimAccepted = readEvent(oldClaim);
        QCOMPARE(oldClaimAccepted.value("event").toString(), "accepted");
        QTRY_COMPARE(claims.size(), 1);
        const quint64 oldClaimId = claims.first().at(0).toULongLong();
        QLocalSocket stopClaim;
        request(stopClaim, {{"command", "stop"}, {"runId", oldClaimAccepted.value("runId")}});
        QCOMPARE(readEvent(stopClaim).value("event").toString(), "stop-requested");
        do { result = readEvent(oldClaim); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(!result.value("success").toBool());
        QLocalSocket freshClaim;
        request(freshClaim, runRequest(claimSource));
        QCOMPARE(readEvent(freshClaim).value("event").toString(), "accepted");
        QTRY_COMPARE(claims.size(), 2);
        const quint64 freshClaimId = claims.last().at(0).toULongLong();
        QVERIFY(freshClaimId != oldClaimId);
        const QVariantMap oldClaimResult{{"Found", true}, {"UID", 111}, {"ClaimOwner", "robot0"}};
        QMetaObject::invokeMethod(worker, "GetTrackingResponse", Qt::QueuedConnection,
                                  Q_ARG(quint64, oldClaimId), Q_ARG(QString, QStringLiteral("tracking0:robot0")),
                                  Q_ARG(QString, QStringLiteral("Claimed")), Q_ARG(QVariantMap, oldClaimResult));
        // Legacy broadcasts must also be ignored during a correlated wait.
        QMetaObject::invokeMethod(worker, "GetResponse", Qt::QueuedConnection,
                                  Q_ARG(QString, QStringLiteral("tracking0:robot0")),
                                  Q_ARG(QString, QStringLiteral("Claimed")));
        QTest::qWait(50);
        QVERIFY(worker->IsRunning());
        QCOMPARE(VariableManager::instance().getVarScoped("cli_test", "CliTest.Target.UID").toInt(), 999);
        const QVariantMap freshClaimResult{{"Found", true}, {"UID", 222}, {"ClaimOwner", "robot0"}};
        QMetaObject::invokeMethod(worker, "GetTrackingResponse", Qt::QueuedConnection,
                                  Q_ARG(quint64, freshClaimId), Q_ARG(QString, QStringLiteral("tracking0:robot0")),
                                  Q_ARG(QString, QStringLiteral("Claimed")), Q_ARG(QVariantMap, freshClaimResult));
        do { result = readEvent(freshClaim); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        QCOMPARE(VariableManager::instance().getVarScoped("cli_test", "CliTest.Target.UID").toInt(), 222);

        disconnect(worker, &GcodeScript::GetObjectsCorrelatedRequest,
                   window.TrackingManagerInstance, &TrackingManager::GetObjectsInAreaCorrelated);
        QSignalSpy areaQueries(worker, &GcodeScript::GetObjectsCorrelatedRequest);
        const QString areaSource = "#CliTest.Area = #GetObjectInArea(0, X_MIN=-100, X_MAX=100)";
        VariableManager::instance().updateVarScoped("cli_test", "CliTest.Area.Count", 999);
        VariableManager::instance().updateVarScoped("cli_test", "CliTest.Area.1.UID", 999);
        QLocalSocket oldArea;
        request(oldArea, runRequest(areaSource));
        const auto oldAreaAccepted = readEvent(oldArea);
        QCOMPARE(oldAreaAccepted.value("event").toString(), "accepted");
        QTRY_COMPARE(areaQueries.size(), 1);
        const quint64 oldAreaId = areaQueries.first().at(0).toULongLong();
        QLocalSocket stopArea;
        request(stopArea, {{"command", "stop"}, {"runId", oldAreaAccepted.value("runId")}});
        QCOMPARE(readEvent(stopArea).value("event").toString(), "stop-requested");
        do { result = readEvent(oldArea); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(!result.value("success").toBool());
        QLocalSocket freshArea;
        request(freshArea, runRequest(areaSource));
        QCOMPARE(readEvent(freshArea).value("event").toString(), "accepted");
        QTRY_COMPARE(areaQueries.size(), 2);
        const quint64 freshAreaId = areaQueries.last().at(0).toULongLong();
        QVERIFY(freshAreaId != oldAreaId);
        const QVariantMap oldAreaResult{{"Count", 1}, {"0.UID", 111},
            {"__Objects", QVariant::fromValue(QVector<ObjectInfo>{ObjectInfo(111, 1, QVector3D(), 1, 1, 0)})}};
        QMetaObject::invokeMethod(worker, "GetTrackingResponse", Qt::QueuedConnection,
                                  Q_ARG(quint64, oldAreaId), Q_ARG(QString, QStringLiteral("tracking0")),
                                  Q_ARG(QString, QStringLiteral("Done")), Q_ARG(QVariantMap, oldAreaResult));
        QTest::qWait(50);
        QVERIFY(worker->IsRunning());
        QCOMPARE(VariableManager::instance().getVarScoped("cli_test", "CliTest.Area.Count").toInt(), 999);
        const QVariantMap freshAreaResult{{"Count", 0}, {"__Objects", QVariant::fromValue(QVector<ObjectInfo>{})}};
        QMetaObject::invokeMethod(worker, "GetTrackingResponse", Qt::QueuedConnection,
                                  Q_ARG(quint64, freshAreaId), Q_ARG(QString, QStringLiteral("tracking0")),
                                  Q_ARG(QString, QStringLiteral("Done")), Q_ARG(QVariantMap, freshAreaResult));
        do { result = readEvent(freshArea); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        QCOMPARE(VariableManager::instance().getVarScoped("cli_test", "CliTest.Area.Count").toInt(), 0);
        QVERIFY(!VariableManager::instance().containsFullKeyScoped("cli_test", "CliTest.Area.1.UID"));
        QVERIFY(!VariableManager::instance().containsFullKeyScoped("cli_test", "CliTest.Area.__Objects"));

        // Execute the exact operator examples through the real CLI bridge and
        // editor/worker composition, not a duplicate source string.
        const QString tour = QFINDTESTDATA("../../script-example/gscript-command-tour");
        QVERIFY(!tour.isEmpty());
        for (const QString& name : {QString("00-language.gcode"), QString("01-math.gcode")}) {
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
        request(longRun, runRequest("M98 Pdelay(10000)"));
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

        FailingCliPrimitive provider;
        QString registrationError;
        QVERIFY2(PluginExtensionRegistry::instance().registerGScriptProvider(
                     "test.cli-failure", &provider, &provider, &registrationError), qPrintable(registrationError));
        const auto unregisterProvider = qScopeGuard([] {
            PluginExtensionRegistry::instance().unregisterPlugin("test.cli-failure");
        });
        for (const bool throwing : {false, true}) {
            provider.throwException = throwing;
            provider.calledOnOwnerThread = false;
            QLocalSocket pluginFailure;
            request(pluginFailure, runRequest("M98 PcliTestFailure()\n#CliTest.AfterFailure = 1"));
            QCOMPARE(readEvent(pluginFailure).value("event").toString(), "accepted");
            do { result = readEvent(pluginFailure); }
            while (!result.isEmpty() && result.value("event") != "finished");
            QCOMPARE(result.value("event").toString(), "finished");
            QVERIFY(!result.value("success").toBool());
            QVERIFY(result.value("message").toString().contains(
                throwing ? "integration provider exception" : "integration provider rejection"));
            QVERIFY(provider.calledOnOwnerThread);
            QVERIFY(!VariableManager::instance().containsFullKeyScoped("cli_test", "CliTest.AfterFailure"));
            QTRY_COMPARE(window.cellStateName(), QStringLiteral("Faulted"));
            QLocalSocket resetPluginFault;
            request(resetPluginFault, {{"command", "reset-fault"}, {"project", "cli_test"}, {"confirmSafe", true}});
            QCOMPARE(readEvent(resetPluginFault).value("event").toString(), "fault-reset");
            QTRY_COMPARE(window.cellStateName(), QStringLiteral("Ready"));
        }
        // A GetInfo refresh for an already open transport is not a reconnect.
        auto* broker = window.findChild<DeviceCommandBroker*>();
        QVERIFY(broker);
        const auto encoderInfo = [](const QString& state) {
            return QString::fromUtf8(QJsonDocument(QJsonObject{
                {"device", "encoder"}, {"id", 0}, {"state", state},
                {"com_name", "test-transport"}}).toJson(QJsonDocument::Compact));
        };
        window.GetDeviceInfo(encoderInfo("open"));
        broker->HandleDeviceUnavailable("encoder0", "test interrupted transport");
        window.GetDeviceInfo(encoderInfo("open"));
        QVERIFY(!broker->acquireManualControl("test/recovery", "encoder0"));
        window.GetDeviceInfo(encoderInfo("close"));
        window.GetDeviceInfo(encoderInfo("open"));
        QVERIFY(broker->acquireManualControl("test/recovery", "encoder0"));
        broker->releaseManualControl("test/recovery", "encoder0");
        // Simulate a transport closing while a request is in flight. Disconnect
        // the physical dispatch adapter: no serial port is used by this case.
        disconnect(broker, &DeviceCommandBroker::DispatchCommand, &window, nullptr);
        QVERIFY(broker->Submit("test/recovery", "encoder0", "M317",
                                DeviceCommandBroker::Origin::Tracking) > 0);
        QVERIFY(broker->hasActiveCommand("encoder0"));
        window.GetDeviceInfo(encoderInfo("close"));
        QCOMPARE(broker->pendingCommandCount("encoder0"), 0);
        broker->HandleDeviceResponse("encoder0", "999");
        window.GetDeviceInfo(encoderInfo("open"));
        QVERIFY(broker->acquireManualControl("test/recovery", "encoder0"));
        broker->releaseManualControl("test/recovery", "encoder0");
        projects.RobotWindows.clear();
        QVERIFY(QDir::setCurrent(originalDirectory));
    }
};
int main(int argc, char** argv)
{
    if (argc >= 3 && QByteArray(argv[1]) == "--test-mcp") {
        QCoreApplication app(argc, argv);
        return runMcpStdio(app, app.arguments().contains("--control"), app.arguments().at(2));
    }
    QApplication app(argc, argv);
    CliIntegrationTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_cli_integration.moc"
