#include <QtTest>

#include "ActivityLog.h"
#include "CellSupervisor.h"
#include "DeviceCommandBroker.h"
#include "PluginHostBridge.h"
#include "TrackingManager.h"
#include "VariableManager.h"

#include <QSettings>
#include <QTemporaryDir>

extern QList<ActivityEntry> recordedActivity;

namespace
{
const QString Project = QStringLiteral("pluginBridgeProject");
}

class PluginHostBridgeTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void readsThePluginSettings();
    void variablesStayInTheProject();
    void deviceCommandsGoThroughTheBroker();
    void detectionFramesAreChecked();
    void detectionsNeedAnExistingTracking();
    void trackedObjectsCanBeClaimedAndCompleted();
    void healthAndTelemetryBecomeRuntimeVariables();
    void controlledStopFaultsTheCell();
    void pluginLogsReachTheActivityLog();
    void gscriptCallsReachTheWindow();
};

void PluginHostBridgeTest::initTestCase()
{
    qRegisterMetaType<VisionDetections>("VisionDetections");
}

void PluginHostBridgeTest::readsThePluginSettings()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QSettings settings(directory.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat);
    settings.setValue(QStringLiteral("PluginSystem/DisabledPluginIds"),
                      QStringList{QStringLiteral("old.plugin")});
    settings.setValue(QStringLiteral("PluginSystem/EnabledPluginIds"),
                      QStringList{QStringLiteral("vision"), QStringLiteral("feeder")});
    settings.setValue(QStringLiteral("PluginSystem/GrantedPermissions/Vision"),
                      QStringList{QStringLiteral(" Camera.Capture "),
                                  QStringLiteral("device.command")});
    settings.setValue(QStringLiteral("PluginSystem/AdditionalDirectories"),
                      QStringList{QStringLiteral("/opt/cell/plugins")});

    PluginSystemSettings read =
        PluginSystemSettings::read(settings, QStringLiteral("/app/bin"), QStringLiteral("/user/plugins"));
    QCOMPARE(read.disabledIds, QSet<QString>{QStringLiteral("old.plugin")});
    QCOMPARE(read.enabledIds, (QSet<QString>{QStringLiteral("vision"), QStringLiteral("feeder")}));
    QCOMPARE(read.grantedPermissions.keys(), QList<QString>{QStringLiteral("vision")});
    QCOMPARE(read.grantedPermissions.value(QStringLiteral("vision")),
             (QSet<QString>{QStringLiteral("camera.capture"), QStringLiteral("device.command")}));

    QCOMPARE(PluginSystemSettings::builtInDirectory(QStringLiteral("/app/bin")),
             QStringLiteral("/app/bin/plugin"));
    QStringList expected{QStringLiteral("/app/bin/plugin")};
#ifdef Q_OS_MACOS
    expected.append(QStringLiteral("/app/bin/../PlugIns/deltax"));
#endif
    expected.append(QStringLiteral("/opt/cell/plugins"));
    QCOMPARE(read.searchDirectories, expected);

    // The user plugin folder is searched only when it is turned on, before
    // the additional folders.
    settings.setValue(QStringLiteral("PluginSystem/EnableUserPluginDirectory"), true);
    read = PluginSystemSettings::read(settings, QStringLiteral("/app/bin"), QStringLiteral("/user/plugins"));
    expected.insert(expected.size() - 1, QStringLiteral("/user/plugins"));
    QCOMPARE(read.searchDirectories, expected);
}

void PluginHostBridgeTest::variablesStayInTheProject()
{
    PluginHostBridge::Dependencies dependencies;
    dependencies.project = Project;
    const PluginHostServices services = PluginHostBridge::services(dependencies);
    QCOMPARE(services.projectScope, Project);

    QString error;
    QVERIFY(!services.writeVariable(QStringLiteral(" # "), 1, false, &error));
    QCOMPARE(error, QStringLiteral("variable key is invalid"));

    QVERIFY(services.writeVariable(QStringLiteral("Feeder.Count"), 12, false, &error));
    QCOMPARE(VariableManager::instance().getVarScoped(Project, QStringLiteral("Feeder.Count")).toInt(), 12);
    QCOMPARE(services.readVariable(QStringLiteral("Feeder.Count"), QVariant()).toInt(), 12);
    QVERIFY(!VariableManager::instance()
                 .getVarScoped(QStringLiteral("otherProject"), QStringLiteral("Feeder.Count"))
                 .isValid());

    error.clear();
    QVERIFY(!services.removeVariable(QString(), &error));
    QCOMPARE(error, QStringLiteral("variable key is invalid"));
    QVERIFY(services.removeVariable(QStringLiteral("Feeder.Count"), &error));
    QCOMPARE(services.readVariable(QStringLiteral("Feeder.Count"), QStringLiteral("gone")).toString(),
             QStringLiteral("gone"));
}

void PluginHostBridgeTest::deviceCommandsGoThroughTheBroker()
{
    DeviceCommandBroker broker;
    PluginHostBridge::Dependencies dependencies;
    dependencies.broker = &broker;
    const PluginHostServices services = PluginHostBridge::services(dependencies);

    QSignalSpy dispatched(&broker, &DeviceCommandBroker::CommandDispatched);
    QSignalSpy replies(&broker, &DeviceCommandBroker::ResponseForOwner);

    services.registerDevice(QStringLiteral("conveyor0"));
    QCoreApplication::processEvents();

    QString error;
    const quint64 requestId = services.submitDeviceCommand(
        QStringLiteral("plugin.feeder"), QStringLiteral("conveyor0"), QStringLiteral("M311 1"),
        true, 1000, &error);
    QVERIFY(requestId != 0);
    QVERIFY(error.isEmpty());
    QCOMPARE(dispatched.size(), 1);
    QCOMPARE(dispatched.first().at(4).value<DeviceCommandBroker::Origin>(),
             DeviceCommandBroker::Origin::Plugin);

    QVERIFY(!services.completeDeviceCommand(QStringLiteral(" "), QStringLiteral("Ok"), &error));
    QCOMPARE(error, QStringLiteral("device id is required"));
    QVERIFY(services.completeDeviceCommand(QStringLiteral("conveyor0"), QStringLiteral("Ok"), &error));
    QTRY_COMPARE(replies.size(), 1);
    QCOMPARE(replies.first().at(0).toString(), QStringLiteral("plugin.feeder"));
    QCOMPARE(replies.first().at(3).toULongLong(), requestId);

    // Without a broker nothing can be sent.
    const PluginHostServices withoutBroker = PluginHostBridge::services({});
    error.clear();
    QCOMPARE(withoutBroker.submitDeviceCommand(QStringLiteral("plugin.feeder"),
                                               QStringLiteral("conveyor0"), QStringLiteral("M311 1"),
                                               true, 1000, &error),
             quint64(0));
    QCOMPARE(error, QStringLiteral("device command was rejected by the control plane"));
}

void PluginHostBridgeTest::detectionFramesAreChecked()
{
    QString error;
    VisionDetections detections;
    QVERIFY(!PluginHostBridge::toDetections({{QStringLiteral("objects"), QVariantList()}},
                                            &detections, &error));
    QCOMPARE(error, QStringLiteral("frameId is required and coordinateSpace must be 'conveyor'"));

    error.clear();
    QVERIFY(!PluginHostBridge::toDetections(
        {{QStringLiteral("frameId"), 5}, {QStringLiteral("coordinateSpace"), QStringLiteral("image")}},
        &detections, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    const QVariantMap noY{{QStringLiteral("x"), 10}, {QStringLiteral("y"), QStringLiteral("left")}};
    QVERIFY(!PluginHostBridge::toDetections(
        {{QStringLiteral("frameId"), 5}, {QStringLiteral("objects"), QVariantList{noY}}},
        &detections, &error));
    QCOMPARE(error, QStringLiteral("every detection requires numeric x and y"));

    const QVariantMap box{{QStringLiteral("uid"), 4},           {QStringLiteral("type"), 2},
                          {QStringLiteral("x"), 12.5},          {QStringLiteral("y"), QStringLiteral("-3")},
                          {QStringLiteral("width"), 30},        {QStringLiteral("height"), 20},
                          {QStringLiteral("angle"), 15},        {QStringLiteral("confidence"), 1.7},
                          {QStringLiteral("label"), QStringLiteral("box")},
                          {QStringLiteral("externalId"), QStringLiteral("cam-9")}};
    const QVariantMap bare{{QStringLiteral("x"), 1}, {QStringLiteral("y"), 2}};
    QVERIFY(PluginHostBridge::toDetections({{QStringLiteral("frameId"), 7},
                                            {QStringLiteral("requestId"), 3},
                                            {QStringLiteral("trackingId"), 1},
                                            {QStringLiteral("coordinateSpace"), QStringLiteral(" Conveyor ")},
                                            {QStringLiteral("objects"), QVariantList{box, bare}}},
                                           &detections, &error));
    QCOMPARE(detections.frameId, quint64(7));
    QCOMPARE(detections.requestId, quint64(3));
    QCOMPARE(detections.trackingId, 1);
    QCOMPARE(detections.coordinateSpace, QStringLiteral("conveyor"));
    QCOMPARE(detections.objects.size(), 2);
    const ObjectInfo& first = detections.objects.at(0);
    QCOMPARE(first.uid, 4);
    QCOMPARE(first.type, 2);
    QCOMPARE(first.center, QVector3D(12.5f, -3.0f, 0.0f));
    QCOMPARE(first.width, 30.0);
    QCOMPARE(first.height, 20.0);
    QCOMPARE(first.angle, 15.0);
    QCOMPARE(first.confidence, 1.0);
    QCOMPARE(first.label, QStringLiteral("box"));
    QCOMPARE(first.externalId, QStringLiteral("cam-9"));
    QCOMPARE(detections.objects.at(1).confidence, 1.0);
}

void PluginHostBridgeTest::detectionsNeedAnExistingTracking()
{
    TrackingManager manager;
    Tracking tracking;
    manager.Trackings.append(&tracking);
    PluginHostBridge::Dependencies dependencies;
    dependencies.tracking = &manager;
    const PluginHostServices services = PluginHostBridge::services(dependencies);

    QString error;
    const QVariantMap frame{{QStringLiteral("frameId"), 9}, {QStringLiteral("trackingId"), 1}};
    QVERIFY(!services.submitDetections(frame, &error));
    QCOMPARE(error, QStringLiteral("trackingId is out of range"));

    error.clear();
    QVERIFY(!services.submitDetections({{QStringLiteral("trackingId"), 0}}, &error));
    QCOMPARE(error, QStringLiteral("frameId is required and coordinateSpace must be 'conveyor'"));

    error.clear();
    QVERIFY(services.submitDetections({{QStringLiteral("frameId"), 9}}, &error));
    QVERIFY(error.isEmpty());

    const PluginHostServices withoutTracking = PluginHostBridge::services({});
    QVERIFY(!withoutTracking.submitDetections({{QStringLiteral("frameId"), 9}}, &error));
    QCOMPARE(error, QStringLiteral("trackingId is out of range"));
}

void PluginHostBridgeTest::trackedObjectsCanBeClaimedAndCompleted()
{
    TrackingManager manager;
    Tracking tracking;
    tracking.VelocityVector = QVector3D(1, 0, 0);
    tracking.AddObjectDirectly(ObjectInfo(-1, 1, QVector3D(20, 5, 0), 10, 20, 0));
    tracking.AddObjectDirectly(ObjectInfo(-1, 2, QVector3D(60, 5, 0), 10, 20, 0));
    manager.Trackings.append(&tracking);
    PluginHostBridge::Dependencies dependencies;
    dependencies.tracking = &manager;
    const PluginHostServices services = PluginHostBridge::services(dependencies);

    QString error;
    const QVariantList snapshot = services.trackingSnapshot(0, &error);
    QCOMPARE(snapshot.size(), 2);
    const QVariantMap second = snapshot.at(1).toMap();
    QCOMPARE(second.value(QStringLiteral("type")).toInt(), 2);
    QCOMPARE(second.value(QStringLiteral("x")).toFloat(), 60.0f);
    QCOMPARE(second.value(QStringLiteral("width")).toDouble(), 10.0);
    QVERIFY(second.contains(QStringLiteral("claimOwner")));
    QVERIFY(services.trackingSnapshot(3, &error).isEmpty());
    QCOMPARE(error, QStringLiteral("trackingId is out of range"));

    error.clear();
    QVERIFY(services.claimObject(0, {{QStringLiteral("owner"), QStringLiteral("  ")}}, &error).isEmpty());
    QCOMPARE(error, QStringLiteral("claim owner is required"));

    const QVariantMap claim = services.claimObject(
        0, {{QStringLiteral("owner"), QStringLiteral("plugin.picker")}, {QStringLiteral("type"), 2}}, &error);
    QVERIFY(claim.value(QStringLiteral("Found")).toBool());
    QCOMPARE(claim.value(QStringLiteral("Type")).toInt(), 2);
    const int uid = claim.value(QStringLiteral("UID")).toInt();
    QCOMPARE(services.trackingSnapshot(0, &error).at(1).toMap().value(QStringLiteral("claimOwner")).toString(),
             QStringLiteral("plugin.picker"));

    QVERIFY(!services.releaseObject(0, uid, QStringLiteral("someone.else"), &error));
    QVERIFY(services.releaseObject(0, uid, QStringLiteral("plugin.picker"), &error));
    QVERIFY(services.claimObject(0, {{QStringLiteral("owner"), QStringLiteral("plugin.picker")},
                                     {QStringLiteral("type"), 2}},
                                 &error)
                .value(QStringLiteral("Found"))
                .toBool());
    QVERIFY(services.completeObject(0, uid, QStringLiteral("plugin.picker"), &error));
    QVERIFY(!services.completeObject(0, uid, QStringLiteral("plugin.picker"), &error));
    // A picked object cannot be claimed again.
    QVERIFY(!services.claimObject(0, {{QStringLiteral("owner"), QStringLiteral("plugin.picker")},
                                      {QStringLiteral("type"), 2}},
                                  &error)
                 .value(QStringLiteral("Found"))
                 .toBool());

    error.clear();
    QVERIFY(!services.completeObject(5, uid, QStringLiteral("plugin.picker"), &error));
    QCOMPARE(error, QStringLiteral("trackingId is out of range"));
}

void PluginHostBridgeTest::healthAndTelemetryBecomeRuntimeVariables()
{
    PluginHostBridge::Dependencies dependencies;
    dependencies.project = Project;
    const PluginHostServices services = PluginHostBridge::services(dependencies);
    VariableManager& variables = VariableManager::instance();

    QVERIFY(services.reportHealth(QStringLiteral("feeder"), QStringLiteral("degraded"),
                                  QStringLiteral("Hopper low"), {{QStringLiteral("level"), 12}},
                                  nullptr));
    QCOMPARE(variables.getVarScoped(Project, QStringLiteral("PluginSystem.feeder.Health.State")).toString(),
             QStringLiteral("degraded"));
    QCOMPARE(variables.getVarScoped(Project, QStringLiteral("PluginSystem.feeder.Health.Message")).toString(),
             QStringLiteral("Hopper low"));
    QVERIFY(variables.getVarScoped(Project, QStringLiteral("PluginSystem.feeder.Health.UpdatedAt"))
                .toString()
                .endsWith(QLatin1Char('Z')));

    QString error;
    QVERIFY(!services.publishTelemetry(QStringLiteral("feeder"), QStringLiteral(" . "), 1, {}, &error));
    QCOMPARE(error, QStringLiteral("telemetry metric is invalid"));
    QVERIFY(services.publishTelemetry(QStringLiteral("feeder"), QStringLiteral("Parts Per Minute"), 42,
                                      {{QStringLiteral("unit"), QStringLiteral("ppm")}}, &error));
    QCOMPARE(variables.getVarScoped(Project, QStringLiteral("PluginSystem.feeder.Telemetry.PartsPerMinute.Value"))
                 .toInt(),
             42);
    QCOMPARE(variables
                 .getVarScoped(Project, QStringLiteral("PluginSystem.feeder.Telemetry.PartsPerMinute.Attributes"))
                 .toMap()
                 .value(QStringLiteral("unit"))
                 .toString(),
             QStringLiteral("ppm"));
}

void PluginHostBridgeTest::controlledStopFaultsTheCell()
{
    QString error;
    QVERIFY(!PluginHostBridge::services({}).requestControlledStop(QStringLiteral("jam"), &error));
    QCOMPARE(error, QStringLiteral("cell supervisor is unavailable"));

    CellSupervisor supervisor;
    supervisor.SetReady();
    PluginHostBridge::Dependencies dependencies;
    dependencies.supervisor = &supervisor;
    QVERIFY(PluginHostBridge::services(dependencies).requestControlledStop(QStringLiteral("Feeder jam"), &error));
    QTRY_COMPARE(supervisor.state(), CellSupervisor::State::Faulted);
    QCOMPARE(supervisor.faultReason(), QStringLiteral("Feeder jam"));
}

void PluginHostBridgeTest::pluginLogsReachTheActivityLog()
{
    PluginHostBridge::Dependencies dependencies;
    dependencies.project = Project;
    const PluginHostServices services = PluginHostBridge::services(dependencies);
    recordedActivity.clear();

    services.log(QStringLiteral("feeder"), QStringLiteral(" warning "), QStringLiteral("Hopper low"));
    services.log(QStringLiteral("feeder"), QStringLiteral("Error"), QStringLiteral("Motor stalled"));
    QCOMPARE(recordedActivity.size(), 2);
    QCOMPARE(recordedActivity.at(0).message, QStringLiteral("Plugin [feeder] WARNING: Hopper low"));
    QCOMPARE(recordedActivity.at(0).project, Project);
    QVERIFY(!recordedActivity.at(0).error);
    QCOMPARE(recordedActivity.at(1).message, QStringLiteral("Plugin [feeder] ERROR: Motor stalled"));
    QVERIFY(recordedActivity.at(1).error);
}

void PluginHostBridgeTest::gscriptCallsReachTheWindow()
{
    QStringList calls;
    PluginHostBridge::Dependencies dependencies;
    dependencies.gscriptWorkers = [&calls](QString*) {
        calls << QStringLiteral("workers");
        return QVariantList{1};
    };
    dependencies.validateGScript = [&calls](const QString& source, QString*) {
        calls << QStringLiteral("validate ") + source;
        return QVariantList();
    };
    dependencies.loadGScript = [&calls](int worker, const QString& source, QString*) {
        calls << QStringLiteral("load %1 %2").arg(worker).arg(source);
        return true;
    };
    dependencies.runGScript = [&calls](int worker, const QString& source, QString*) {
        calls << QStringLiteral("run %1 %2").arg(worker).arg(source);
        return true;
    };
    dependencies.stopGScript = [&calls](int worker, QString*) {
        calls << QStringLiteral("stop %1").arg(worker);
        return true;
    };
    const PluginHostServices services = PluginHostBridge::services(dependencies);
    QCOMPARE(services.gscriptWorkers(nullptr).size(), 1);
    services.validateGScript(QStringLiteral("G28"), nullptr);
    QVERIFY(services.loadGScript(1, QStringLiteral("G28"), nullptr));
    QVERIFY(services.runGScript(2, QStringLiteral("M03"), nullptr));
    QVERIFY(services.stopGScript(2, nullptr));
    QCOMPARE(calls, (QStringList{QStringLiteral("workers"), QStringLiteral("validate G28"),
                                 QStringLiteral("load 1 G28"), QStringLiteral("run 2 M03"),
                                 QStringLiteral("stop 2")}));
}

QTEST_MAIN(PluginHostBridgeTest)
#include "tst_plugin_host_bridge.moc"
