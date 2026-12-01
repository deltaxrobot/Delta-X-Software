#include "GScriptMath.h"
#include "CellController.h"
#include "GScriptExpression.h"
#include <QtTest>
#include <QJsonArray>

#include "WorkerThreadGroup.h"
#include "ScriptActivity.h"
#include "GScriptProgram.h"
#include "GScriptSyntax.h"
#include <QSemaphore>
#include <atomic>
#include "CellSupervisor.h"
#include "DeviceCommandBroker.h"

class ProgramWorker final : public QObject {
    Q_OBJECT
public:
    int stops = 0;
public slots:
    void Stop() { ++stops; }
};

class ControlPlaneTest : public QObject
{
    Q_OBJECT

private slots:
    void controllerOwnsAdmissionStopAndFaultPolicy();
    void expressionsRunWithoutRuntimeAndHaveBounds();
    void stalledWorkerRetainsOwnershipAndCanRetry();
    void programIndexIsIndependentOfRuntime();
    void activityTicketBalancesAbandonedRuns();
    void recoveryAndOfflineCannotBeBypassed();
    void staleResetCannotFinishNewRecovery();
    void workersStopBeforeTheirBlockingDependencies();
    void recoveringCellOnlyAllowsManualCommandsAndStops();
    void nativeDeviceAliasesShareLimitsAndReservation();
    void invalidSavedLimitsRemainBlockedAfterCellReset();
    void safetyOriginCannotDispatchOrdinaryMotion();
    void motionLimitProfileValidation();
    void boundedMotionRequiresConfirmedAbsoluteMode();
    void limitsApplyToEveryOriginAndStream();
    void invalidMoveWordsAreRejected_data();
    void invalidMoveWordsAreRejected();
    void commandsAreSerializedAndResponsesReachOnlyTheirOwner();
    void ordinaryQueuesAreBoundedAndSafetyStillPreempts();
    void pausedCellRejectsEveryAutomationOwner();
    void stopBeforeOwnerBeginsBlocksLateStarts();
    void manualMotionIsBlockedInAutoAndStopPreempts();
    void controlledStopCoversKnownActuators();
    void timeoutCancelsTheDeviceQueue();
    void cellFaultStopsOnceAndRequiresExplicitReset();
    void synchronousProviderResponseCompletesActiveRequest();
    void expiredMovingTargetIsRejectedAtDispatch();
    void unavailableDeviceRejectsImmediatelyWithoutTimeout();
    void robotHomeWaitsForPositionBeforeCompleting();
    void robotHomeErrorCompletesImmediately_data();
    void robotHomeErrorCompletesImmediately();
};

void ControlPlaneTest::controllerOwnsAdmissionStopAndFaultPolicy()
{
    CellController controller;
    ProgramWorker worker, second;
    controller.registerProgram(0, &worker);
    controller.registerProgram(1, &second);
    QString error;
    QVERIFY(controller.reserveStart(0, &error));
    QVERIFY(!controller.reserveStart(0));
    controller.supervisor()->RequestStop("operator stopped during confirmation");
    QVERIFY(!controller.canCommitStart(0, &error));
    QVERIFY(!error.isEmpty());
    controller.supervisor()->SetReady();
    QVERIFY(!controller.canCommitStart(0)); // Reset cannot resurrect an older confirmation.
    controller.programState(0, true, false, false, {});
    QVERIFY(controller.supervisor()->activeOwners().isEmpty());
    controller.releaseStart(0);
    QTRY_COMPARE(worker.stops, 2);
    QTRY_COMPARE(second.stops, 1);
    controller.supervisor()->SetReady();
    QVERIFY(controller.reserveStart(0));
    QVERIFY(controller.canCommitStart(0));
    controller.programState(0, false, true, false, {});
    QVERIFY(controller.startPending(0));
    controller.programState(0, true, false, false, {});
    QCOMPARE(controller.supervisor()->state(), CellSupervisor::State::AutoRunning);
    QVERIFY(!controller.reserveStart(0));
    QVERIFY(controller.reserveStart(1));
    controller.programState(1, true, false, false, {});
    controller.programState(0, false, false, true, "program fault");
    QCOMPARE(controller.supervisor()->state(), CellSupervisor::State::Faulted);
    QCOMPARE(controller.broker()->cellState(), QString("Faulted"));
    QTRY_COMPARE(second.stops, 2);
    controller.programFinished(1);
    QVERIFY(controller.supervisor()->activeOwners().isEmpty());
    QVERIFY(!controller.hasPendingStarts());
    QVERIFY(!controller.reserveStart(0));
    controller.supervisor()->ResetFault();
    QTRY_COMPARE(controller.supervisor()->state(), CellSupervisor::State::Ready);
    auto* transient = new ProgramWorker;
    controller.registerProgram(2, transient);
    QVERIFY(controller.reserveStart(2));
    delete transient;
    QVERIFY(!controller.startPending(2));
    controller.supervisor()->SetOffline();
    QVERIFY(!controller.reserveStart(0));
}
void ControlPlaneTest::expressionsRunWithoutRuntimeAndHaveBounds()
{
    QCOMPARE(*GScriptMath::evaluate("atan2", {"1", "1"}), 45.);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, GScriptMath::evaluate("sqrt", {"-1"}));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, GScriptMath::evaluate("sin", {}));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, GScriptMath::evaluate("pow", {"10", "9999"}));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, GScriptMath::evaluate("sin", {"missing"}));
    QVERIFY(!GScriptMath::evaluate("vendorFunction", {}));
    int resolutions = 0;
    auto resolve = [&](const QString& atom) { ++resolutions; return atom == "#n" ? QString("4") : atom; };
    QCOMPARE(GScriptExpression::evaluate("10 - 2 * #n", resolve), QString("2"));
    QCOMPARE(GScriptExpression::evaluate("20 / 2 / 2", resolve), QString("5"));
    QCOMPARE(GScriptExpression::evaluate("'a b' == 'a b'", resolve), QString("1"));
    resolutions = 0;
    QCOMPARE(GScriptExpression::evaluate("1 OR (1 / 0)", resolve), QString("1"));
    QCOMPARE(resolutions, 1);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, GScriptExpression::evaluate("1 / 0", resolve));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, GScriptExpression::evaluate(QString(65537, '1'), resolve));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, GScriptExpression::evaluate(QString(130, '(') + "1" + QString(130, ')'), resolve));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, GScriptExpression::evaluate(QString("1+").repeated(130) + "1", resolve));
    // At the allowed depth the resolver still receives the original atom.
    QCOMPARE(GScriptExpression::evaluate(QString(128, '(') + "#n" + QString(128, ')'), resolve), QString("4"));
}

namespace {
QJsonObject limitProfile(int axes = 6)
{
    QJsonArray min, max;
    for (int i = 0; i < axes; ++i) { min.append(-10); max.append(10); }
    return {{"enabled", true}, {"axes", axes}, {"min", min}, {"max", max}};
}
void confirmAbsolute(DeviceCommandBroker& broker)
{
    QVERIFY(broker.Submit("worker", "robot0", "G90", DeviceCommandBroker::Origin::GScript));
    broker.HandleDeviceResponse("robot0", "Ok");
    QVERIFY(broker.absoluteModeConfirmed("robot0"));
}
}

void ControlPlaneTest::recoveringCellOnlyAllowsManualCommandsAndStops()
{
    DeviceCommandBroker broker;broker.SetCellState("Recovering");
    for(auto origin:{DeviceCommandBroker::Origin::GScript,DeviceCommandBroker::Origin::Plugin,DeviceCommandBroker::Origin::Tracking,DeviceCommandBroker::Origin::Remote})
        QCOMPARE(broker.Submit("caller","robot0","G01 X1",origin),quint64(0));
    QVERIFY(broker.Submit("operator","robot0","G01 X1",DeviceCommandBroker::Origin::Manual));
    broker.HandleDeviceResponse("robot0","Ok");
    QVERIFY(broker.Submit("operator","robot0","M84",DeviceCommandBroker::Origin::Safety));
    CellSupervisor supervisor;supervisor.ReportFault("interrupted");supervisor.BeginRecovery();
    QCOMPARE(supervisor.state(),CellSupervisor::State::Recovering);QVERIFY(!supervisor.BeginAutomation("worker"));
    supervisor.CompleteRecovery();QCOMPARE(supervisor.state(),CellSupervisor::State::Ready);
}

void ControlPlaneTest::nativeDeviceAliasesShareLimitsAndReservation()
{
    DeviceCommandBroker broker;
    QVERIFY(broker.setRobotMotionLimits("robot0", limitProfile()));
    confirmAbsolute(broker);
    QCOMPARE(broker.Submit("worker", " ROBOT00 ", "G01 X11", DeviceCommandBroker::Origin::GScript), quint64(0));
    QVERIFY(broker.acquireManualControl("mouse", "robot00"));
    QCOMPARE(broker.Submit("worker", "robot0", "G01 X1", DeviceCommandBroker::Origin::GScript), quint64(0));
    broker.releaseManualControl("mouse", "robot0");
    QVERIFY(broker.Submit("worker", "robot00", "G01 X1", DeviceCommandBroker::Origin::GScript));
    QCOMPARE(broker.pendingCommandCount("robot0"), 1);
    broker.HandleDeviceResponse("ROBOT00", "Ok");
    QCOMPARE(broker.pendingCommandCount("robot0"), 0);
}

void ControlPlaneTest::invalidSavedLimitsRemainBlockedAfterCellReset()
{
    DeviceCommandBroker broker;
    broker.blockRobotMotionLimits("robot0", "corrupt profile");
    broker.SetCellState("Faulted"); broker.SetCellState("Ready");
    QCOMPARE(broker.Submit("worker", "robot0", "G01 X0", DeviceCommandBroker::Origin::GScript), quint64(0));
    QCOMPARE(broker.Submit("worker", "robot0", "G90", DeviceCommandBroker::Origin::GScript), quint64(0));
    QVERIFY(broker.Submit("operator", "robot0", "M84", DeviceCommandBroker::Origin::Safety));
    QVERIFY(!broker.robotMotionLimitsError("robot0").isEmpty());
    QVERIFY(broker.setRobotMotionLimits("robot0", limitProfile()));
    QVERIFY(broker.robotMotionLimitsError("robot0").isEmpty());
    confirmAbsolute(broker);
    QVERIFY(broker.Submit("worker", "robot0", "G01 X0", DeviceCommandBroker::Origin::GScript));
}

void ControlPlaneTest::safetyOriginCannotDispatchOrdinaryMotion()
{
    DeviceCommandBroker broker; broker.SetCellState("Faulted");
    QSignalSpy dispatch(&broker, &DeviceCommandBroker::DispatchCommand);
    QCOMPARE(broker.Submit("caller", "robot0", "G01 X0", DeviceCommandBroker::Origin::Safety), quint64(0));
    QCOMPARE(broker.Submit("caller", "robot0", "G90", DeviceCommandBroker::Origin::Safety), quint64(0));
    QCOMPARE(dispatch.size(), 0);
    QVERIFY(!broker.Submit("caller", "robot0", "M05", DeviceCommandBroker::Origin::Safety));
    QVERIFY(broker.Submit("caller", "robot0", "M205 S0", DeviceCommandBroker::Origin::Safety));
    QVERIFY(broker.Submit("caller", "robot0", "M84", DeviceCommandBroker::Origin::Safety));
    QCOMPARE(dispatch.size(), 2);
}

void ControlPlaneTest::motionLimitProfileValidation()
{
    DeviceCommandBroker broker; QString error;
    auto profile = limitProfile();
    QVERIFY(!broker.setRobotMotionLimits("conveyor0", profile, &error));
    profile["min"] = QJsonArray{0, 0, 0};
    QVERIFY(!broker.setRobotMotionLimits("robot0", profile, &error));
    profile = limitProfile(); profile["axes"] = 3.5;
    QVERIFY(!broker.setRobotMotionLimits("robot0", profile, &error));
    profile = limitProfile(); profile["min"] = QJsonArray{11, -10, -10, -10, -10, -10};
    QVERIFY(!broker.setRobotMotionLimits("robot0", profile, &error));
    profile = limitProfile(); QVERIFY(broker.setRobotMotionLimits("robot0", profile, &error));
    QCOMPARE(broker.robotMotionLimits(" ROBOT0 "), profile);
    confirmAbsolute(broker);
    QVERIFY(broker.Submit("worker", "robot0", "G01 X2", DeviceCommandBroker::Origin::GScript));
    QVERIFY(!broker.setRobotMotionLimits("robot0", {}, &error));
    QCOMPARE(broker.robotMotionLimits("robot0"), profile);
    broker.HandleDeviceResponse("robot0", "Ok");
    QVERIFY(broker.acquireManualControl("mouse", "robot0"));
    QVERIFY(!broker.setRobotMotionLimits("robot0", {}, &error));
    broker.releaseManualControl("mouse", "robot0");
    broker.SetCellState("AutoRunning");
    QVERIFY(!broker.setRobotMotionLimits("robot0", {}, &error));
}

void ControlPlaneTest::boundedMotionRequiresConfirmedAbsoluteMode()
{
    DeviceCommandBroker broker;
    QVERIFY(broker.setRobotMotionLimits("robot0", limitProfile()));
    QCOMPARE(broker.Submit("worker", "robot0", "G01 X2", DeviceCommandBroker::Origin::GScript), quint64(0));
    QVERIFY(broker.Submit("worker", "robot0", "G90", DeviceCommandBroker::Origin::GScript));
    QCOMPARE(broker.Submit("worker", "robot0", "G01 X2", DeviceCommandBroker::Origin::GScript), quint64(0));
    broker.HandleDeviceResponse("robot0", "error: unsupported");
    QVERIFY(!broker.absoluteModeConfirmed("robot0"));
    QVERIFY(broker.Submit("worker", "robot0", "G90", DeviceCommandBroker::Origin::GScript, false));
    broker.HandleDeviceResponse("robot0", "Ok"); // Unsolicited acknowledgement cannot confirm a no-wait request.
    QVERIFY(!broker.absoluteModeConfirmed("robot0"));
    confirmAbsolute(broker);
    QVERIFY(broker.Submit("worker", "robot0", "G01 X10 Y-10 Z0 W1 U2 V3", DeviceCommandBroker::Origin::GScript));
    broker.HandleDeviceResponse("robot0", "Ok");
    QVERIFY(broker.Submit("worker", "robot0", "G28", DeviceCommandBroker::Origin::GScript));
    QVERIFY(!broker.absoluteModeConfirmed("robot0"));
    broker.HandleDeviceResponse("robot0", "0,0,0");
    QCOMPARE(broker.Submit("worker", "robot0", "G01 X2", DeviceCommandBroker::Origin::GScript), quint64(0));
    confirmAbsolute(broker);
    QVERIFY(broker.Submit("worker", "robot0", "G01 X1", DeviceCommandBroker::Origin::GScript));
    QVERIFY(broker.Submit("worker", "robot0", "G01 X2", DeviceCommandBroker::Origin::GScript));
    QSignalSpy dispatched(&broker, &DeviceCommandBroker::DispatchCommand);
    broker.invalidateCoordinateMode("robot0");
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(dispatched.size(), 0); // Revalidate already queued commands at dispatch.
    confirmAbsolute(broker);
    broker.HandleDeviceUnavailable("robot0", "unplugged");
    QVERIFY(!broker.absoluteModeConfirmed("robot0"));
}

void ControlPlaneTest::limitsApplyToEveryOriginAndStream()
{
    DeviceCommandBroker broker;
    QVERIFY(broker.setRobotMotionLimits("robot0", limitProfile(3)));
    confirmAbsolute(broker);
    QSignalSpy dispatch(&broker, &DeviceCommandBroker::DispatchCommand);
    for (auto origin : {DeviceCommandBroker::Origin::Manual, DeviceCommandBroker::Origin::GScript,
                        DeviceCommandBroker::Origin::Tracking, DeviceCommandBroker::Origin::Plugin,
                        DeviceCommandBroker::Origin::Remote, DeviceCommandBroker::Origin::Safety}) {
        QCOMPARE(broker.Submit("worker", "robot0", "G01 X10.001", origin), quint64(0));
        QCOMPARE(broker.Submit("worker", "robot0", "G01 W1", origin), quint64(0));
    }
    QCOMPARE(dispatch.size(), 0);
    QVERIFY(broker.acquireManualControl("mouse", "robot0"));
    QCOMPARE(broker.SubmitMotion("mouse", "robot0", "G01 X11 Y0 Z0 F10"), quint64(0));
    QVERIFY(broker.SubmitMotion("mouse", "robot0", "G01 X10 Y0 Z0 F10"));
    broker.HandleDeviceResponse("robot0", "Ok");
    broker.releaseManualControl("mouse", "robot0");
    broker.SetCellState("Faulted");
    QVERIFY(broker.Submit("operator", "robot0", "M112", DeviceCommandBroker::Origin::Safety));
    QVERIFY(!broker.absoluteModeConfirmed("robot0"));
}

void ControlPlaneTest::invalidMoveWordsAreRejected_data()
{
    QTest::addColumn<QString>("command");
    for (const auto& command : {"G91", "G92 X0", "G02 X0 Y0 I5 J0", "G01 Xnan", "G01 Xinf", "G01 X1 X2",
                               "G01 X1e1", "G01 X0 SYNC", "G01", "G01 X0 G91", "G90 G01 X11",
                               "G01 X0\nG01 X11", "G01 V11", "G01 X-10.001", "jogging (1, 0, 0)", "SYNC (1,0,0)", "M206 X0", "M206X0", "M03 G91", "SYNC(1,0,0)"})
        QTest::newRow(command) << QString(command);
}
void ControlPlaneTest::invalidMoveWordsAreRejected()
{
    QFETCH(QString, command); DeviceCommandBroker broker;
    QVERIFY(broker.setRobotMotionLimits("robot0", limitProfile())); confirmAbsolute(broker);
    QSignalSpy dispatch(&broker, &DeviceCommandBroker::DispatchCommand);
    QCOMPARE(broker.Submit("worker", "robot0", command, DeviceCommandBroker::Origin::GScript), quint64(0));
    QCOMPARE(dispatch.size(), 0);
}

void ControlPlaneTest::ordinaryQueuesAreBoundedAndSafetyStillPreempts()
{
    DeviceCommandBroker broker;
    int accepted = 0;
    for (int i = 0; i < 20000; ++i)
        accepted += broker.Submit("worker", "robot0", "G01 X1", DeviceCommandBroker::Origin::GScript) != 0;
    QCOMPARE(accepted, DeviceCommandBroker::MaxPendingPerDevice);
    QCOMPARE(broker.pendingCommandCount(), DeviceCommandBroker::MaxPendingPerDevice);
    QVERIFY(broker.Submit("operator", "robot0", "M410", DeviceCommandBroker::Origin::Safety));
    QCOMPARE(broker.pendingCommandCount(), 0);
    broker.SetCellState("Paused");
    QCOMPARE(broker.Submit("worker", "robot0", "G01 X1", DeviceCommandBroker::Origin::GScript), quint64(0));
    QCOMPARE(broker.Submit("worker", "robot0", "PING", DeviceCommandBroker::Origin::Plugin), quint64(0));
    QVERIFY(broker.Submit("operator", "robot0", "M410", DeviceCommandBroker::Origin::Safety));
    broker.SetCellState("Ready");
    for (int device = 0; device < 32; ++device)
        for (int i = 0; i < 64; ++i)
            broker.Submit("worker", "robot" + QString::number(device), "G01 X1", DeviceCommandBroker::Origin::GScript);
    QCOMPARE(broker.pendingCommandCount(), DeviceCommandBroker::MaxPendingTotal);
}

void ControlPlaneTest::stopBeforeOwnerBeginsBlocksLateStarts()
{
    CellSupervisor cell;
    QSignalSpy stop(&cell, &CellSupervisor::ControlledStopRequested);
    cell.RequestStop("operator stop");
    QCOMPARE(cell.state(), CellSupervisor::State::Paused);
    QCOMPARE(stop.count(), 1);
    QVERIFY(!cell.BeginAutomation("late-worker"));
    cell.ReportFault("device fault");
    cell.RequestStop();
    QCOMPARE(cell.state(), CellSupervisor::State::Faulted);
    QCOMPARE(cell.faultReason(), QString("device fault"));
}

void ControlPlaneTest::pausedCellRejectsEveryAutomationOwner()
{
    CellSupervisor cell;
    QVERIFY(cell.BeginAutomation("workerA")); cell.RequestPause();
    QVERIFY(!cell.automationAllowed());
    QVERIFY(!cell.BeginAutomation("workerA")); QVERIFY(!cell.BeginAutomation("workerB"));
    QCOMPARE(cell.state(), CellSupervisor::State::Paused);
    cell.EndAutomation("workerA");
    QVERIFY(!cell.BeginAutomation("workerB"));
    cell.SetReady(); QVERIFY(cell.BeginAutomation("workerB"));
    cell.SetOffline("shutdown");
    QVERIFY(!cell.BeginAutomation("workerC"));
    cell.EndAutomation("workerB");
    QCOMPARE(cell.state(), CellSupervisor::State::Offline);
}

void ControlPlaneTest::synchronousProviderResponseCompletesActiveRequest()
{
    DeviceCommandBroker broker;
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);
    connect(&broker, &DeviceCommandBroker::CommandDispatched, &broker,
            [&broker](quint64, const QString&, const QString& device,
                      const QString&, DeviceCommandBroker::Origin) {
        broker.HandleDeviceResponse(device, QStringLiteral("plugin-ok"));
    });

    const quint64 requestId = broker.Submit(
        QStringLiteral("plugin/example"), QStringLiteral("example.device0"),
        QStringLiteral("PING"), DeviceCommandBroker::Origin::Plugin, true, 1000);

    QVERIFY(requestId > 0);
    QCOMPARE(responses.size(), 1);
    QCOMPARE(responses.first().at(0).toString(),
             QStringLiteral("plugin/example"));
    QCOMPARE(responses.first().at(2).toString(), QStringLiteral("plugin-ok"));
    QVERIFY(!broker.hasActiveCommand(QStringLiteral("example.device0")));
}

void ControlPlaneTest::expiredMovingTargetIsRejectedAtDispatch()
{
    DeviceCommandBroker broker;
    QElapsedTimer clock;
    clock.start();
    QSignalSpy sent(&broker,&DeviceCommandBroker::DispatchCommand);
    QSignalSpy rejected(&broker,&DeviceCommandBroker::CommandRejected);
    const auto origin = DeviceCommandBroker::Origin::GScript;
    QVERIFY(broker.Submit("job","robot0","Position",origin));
    QVERIFY(broker.Submit("job","robot0","G01 X0 F100",origin,true,1000,clock.msecsSinceReference()+25));
    QTest::qWait(40);
    broker.HandleDeviceResponse("robot0","0,0,-250");
    QCOMPARE(sent.size(),1);
    QCOMPARE(rejected.size(),1);
    QVERIFY(rejected.first()[3].toString().contains("expired"));
}

void ControlPlaneTest::unavailableDeviceRejectsImmediatelyWithoutTimeout()
{
    DeviceCommandBroker broker;
    QSignalSpy rejected(&broker, &DeviceCommandBroker::CommandRejected);
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);
    QSignalSpy timedOut(&broker, &DeviceCommandBroker::CommandTimedOut);

    const quint64 requestId = broker.Submit(
        QStringLiteral("manual/ui"), QStringLiteral("robot0"),
        QStringLiteral("G28"), DeviceCommandBroker::Origin::Manual, true, 20);
    QVERIFY(requestId > 0);
    QVERIFY(broker.hasActiveCommand(QStringLiteral("robot0")));

    broker.HandleDeviceUnavailable(QStringLiteral("robot0"),
                                   QStringLiteral("Robot is not connected"));

    QCOMPARE(rejected.size(), 1);
    QCOMPARE(responses.size(), 1);
    QCOMPARE(timedOut.size(), 0);
    QVERIFY(!broker.hasActiveCommand(QStringLiteral("robot0")));
    QVERIFY(responses.first().at(2).toString().contains(
        QStringLiteral("not connected")));
    QTest::qWait(80);
    QCOMPARE(timedOut.size(), 0);
}

void ControlPlaneTest::robotHomeWaitsForPositionBeforeCompleting()
{
    DeviceCommandBroker broker;
    QSignalSpy dispatched(&broker, &DeviceCommandBroker::CommandDispatched);
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);
    QSignalSpy unsolicited(&broker, &DeviceCommandBroker::UnsolicitedResponse);

    const quint64 homeRequest = broker.Submit(
        QStringLiteral("gscript/thread0"), QStringLiteral("robot0"),
        QStringLiteral("G28"), DeviceCommandBroker::Origin::GScript, true, 1000);
    const quint64 moveRequest = broker.Submit(
        QStringLiteral("gscript/thread0"), QStringLiteral("robot0"),
        QStringLiteral("G01 X10"), DeviceCommandBroker::Origin::GScript, true, 1000);

    QVERIFY(homeRequest > 0);
    QVERIFY(moveRequest > homeRequest);
    QCOMPARE(dispatched.size(), 1);

    broker.HandleDeviceResponse(QStringLiteral("robot0"), QStringLiteral("Ok"));

    QVERIFY(broker.hasActiveCommand(QStringLiteral("robot0")));
    QCOMPARE(responses.size(), 0);
    QCOMPARE(dispatched.size(), 1);

    const QString position = QStringLiteral("0.0,0.0,-291.28,90.0,0.0,0.0");
    broker.HandleDeviceResponse(QStringLiteral("robot0"), position);

    QCOMPARE(responses.size(), 1);
    QCOMPARE(responses.first().at(0).toString(), QStringLiteral("gscript/thread0"));
    QCOMPARE(responses.first().at(2).toString(), position);
    QCOMPARE(responses.first().at(3).toULongLong(), homeRequest);
    QCOMPARE(unsolicited.size(), 0);
    QCOMPARE(dispatched.size(), 2);
    QCOMPARE(dispatched.at(1).at(3).toString(), QStringLiteral("G01 X10"));
}

void ControlPlaneTest::robotHomeErrorCompletesImmediately_data()
{
    QTest::addColumn<QString>("response");
    QTest::newRow("generic-error") << QStringLiteral("Error: homing switch not reached");
    QTest::newRow("firmware-unknown") << QStringLiteral("Unknown:Power lose!");
    QTest::newRow("emergency-stop") << QStringLiteral("Delta:EStop Pressing!");
    QTest::newRow("stop") << QStringLiteral("Delta:Stop");
}

void ControlPlaneTest::robotHomeErrorCompletesImmediately()
{
    QFETCH(QString, response);
    DeviceCommandBroker broker;
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);

    const quint64 requestId = broker.Submit(
        QStringLiteral("gscript/thread0"), QStringLiteral("robot0"),
        QStringLiteral("G28"), DeviceCommandBroker::Origin::GScript, true, 1000);
    QVERIFY(requestId > 0);

    broker.HandleDeviceResponse(QStringLiteral("robot0"), response);

    QCOMPARE(responses.size(), 1);
    QCOMPARE(responses.first().at(2).toString(), response);
    QCOMPARE(responses.first().at(3).toULongLong(), requestId);
    QVERIFY(!broker.hasActiveCommand(QStringLiteral("robot0")));
}

void ControlPlaneTest::commandsAreSerializedAndResponsesReachOnlyTheirOwner()
{
    DeviceCommandBroker broker;
    broker.SetCellState(QStringLiteral("AutoRunning"));
    QSignalSpy dispatched(&broker, &DeviceCommandBroker::CommandDispatched);
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);

    const quint64 first = broker.Submit(
        QStringLiteral("gscript/thread0"), QStringLiteral("robot0"),
        QStringLiteral("G01 X10"), DeviceCommandBroker::Origin::GScript, true, 1000);
    const quint64 second = broker.Submit(
        QStringLiteral("gscript/thread1"), QStringLiteral("robot0"),
        QStringLiteral("G01 X20"), DeviceCommandBroker::Origin::GScript, true, 1000);

    QVERIFY(first > 0);
    QVERIFY(second > first);
    QCOMPARE(dispatched.size(), 1);
    QCOMPARE(dispatched.at(0).at(1).toString(), QStringLiteral("gscript/thread0"));
    QCOMPARE(broker.pendingCommandCount(QStringLiteral("robot0")), 2);

    broker.HandleDeviceResponse(QStringLiteral("robot0"), QStringLiteral("Ok"));
    QCOMPARE(responses.size(), 1);
    QCOMPARE(responses.at(0).at(0).toString(), QStringLiteral("gscript/thread0"));
    QCOMPARE(dispatched.size(), 2);
    QCOMPARE(dispatched.at(1).at(1).toString(), QStringLiteral("gscript/thread1"));

    broker.HandleDeviceResponse(QStringLiteral("robot0"), QStringLiteral("Ok"));
    QCOMPARE(responses.size(), 2);
    QCOMPARE(responses.at(1).at(0).toString(), QStringLiteral("gscript/thread1"));
    QCOMPARE(broker.pendingCommandCount(QStringLiteral("robot0")), 0);
}

void ControlPlaneTest::manualMotionIsBlockedInAutoAndStopPreempts()
{
    DeviceCommandBroker broker;
    broker.SetCellState(QStringLiteral("AutoRunning"));
    QSignalSpy dispatched(&broker, &DeviceCommandBroker::CommandDispatched);
    QSignalSpy rejected(&broker, &DeviceCommandBroker::CommandRejected);
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);

    QCOMPARE(broker.Submit(QStringLiteral("manual/ui"), QStringLiteral("robot0"),
                           QStringLiteral("G01 X100"),
                           DeviceCommandBroker::Origin::Manual, false, 1000),
             quint64(0));
    QCOMPARE(rejected.size(), 1);
    QCOMPARE(dispatched.size(), 0);

    QVERIFY(broker.Submit(QStringLiteral("gscript/thread0"), QStringLiteral("robot0"),
                          QStringLiteral("G01 X10"),
                          DeviceCommandBroker::Origin::GScript, true, 1000) > 0);
    QCOMPARE(dispatched.size(), 1);
    QVERIFY(broker.hasActiveCommand(QStringLiteral("robot0")));

    QVERIFY(broker.Submit(QStringLiteral("manual/ui"), QStringLiteral("robot0"),
                          QStringLiteral("M84"),
                          DeviceCommandBroker::Origin::Manual, false, 1000) > 0);
    QCOMPARE(dispatched.size(), 2);
    QCOMPARE(dispatched.at(1).at(3).toString(), QStringLiteral("M84"));
    QCOMPARE(responses.size(), 1);
    QCOMPARE(responses.at(0).at(0).toString(), QStringLiteral("gscript/thread0"));
    QVERIFY(responses.at(0).at(2).toString().contains(QStringLiteral("preempted")));
    QVERIFY(!broker.hasActiveCommand(QStringLiteral("robot0")));
}

void ControlPlaneTest::controlledStopCoversKnownActuators()
{
    DeviceCommandBroker broker;
    broker.RegisterDevice(QStringLiteral("robot0"));
    broker.RegisterDevice(QStringLiteral("conveyor0"));
    broker.RegisterDevice(QStringLiteral("slider0"));
    broker.RegisterDevice(QStringLiteral("encoder0"));
    broker.RegisterDevice(QStringLiteral("device0"));
    QSignalSpy dispatched(&broker, &DeviceCommandBroker::DispatchCommand);

    broker.setAuxiliaryStopCommands(QStringLiteral("robot0"), {QStringLiteral("M05 D1")});
    broker.setAuxiliaryStopCommands(QStringLiteral("device0"), {QStringLiteral("STOP")});
    broker.RequestControlledStop(QStringLiteral("test fault"));

    QStringList commands;
    for (const QList<QVariant>& row : dispatched)
        commands.append(row.at(0).toString() + QStringLiteral(":") + row.at(1).toString());
    QVERIFY(commands.contains(QStringLiteral("robot0:M205 S0")));
    QVERIFY(commands.contains(QStringLiteral("robot0:M05 D1")));
    QVERIFY(commands.contains(QStringLiteral("device0:STOP")));
    QVERIFY(!commands.contains(QStringLiteral("robot0:M05")));
    QVERIFY(!commands.contains(QStringLiteral("robot0:M84")));
    QVERIFY(commands.contains(QStringLiteral("conveyor0:M311 0")));
    QVERIFY(commands.contains(QStringLiteral("slider0:M323")));
    QVERIFY(std::none_of(commands.cbegin(), commands.cend(), [](const QString& command) {
        return command.startsWith(QStringLiteral("encoder0:"));
    }));
}

void ControlPlaneTest::timeoutCancelsTheDeviceQueue()
{
    DeviceCommandBroker broker;
    broker.SetCellState(QStringLiteral("AutoRunning"));
    QSignalSpy dispatched(&broker, &DeviceCommandBroker::CommandDispatched);
    QSignalSpy timedOut(&broker, &DeviceCommandBroker::CommandTimedOut);
    QSignalSpy rejected(&broker, &DeviceCommandBroker::CommandRejected);

    broker.Submit(QStringLiteral("tracking/0"), QStringLiteral("encoder0"),
                  QStringLiteral("M317"), DeviceCommandBroker::Origin::Tracking,
                  true, 20);
    broker.Submit(QStringLiteral("tracking/1"), QStringLiteral("encoder0"),
                  QStringLiteral("M317"), DeviceCommandBroker::Origin::Tracking,
                  true, 1000);

    QCOMPARE(dispatched.size(), 1);
    QTRY_COMPARE_WITH_TIMEOUT(timedOut.size(), 1, 500);
    QCOMPARE(dispatched.size(), 1);
    QCOMPARE(rejected.size(), 1);
    QCOMPARE(rejected.at(0).at(0).toString(), QStringLiteral("tracking/1"));
    QCOMPARE(broker.pendingCommandCount(QStringLiteral("encoder0")), 0);
}

void ControlPlaneTest::cellFaultStopsOnceAndRequiresExplicitReset()
{
    CellSupervisor supervisor;
    QSignalSpy stops(&supervisor, &CellSupervisor::ControlledStopRequested);

    QVERIFY(supervisor.BeginAutomation(QStringLiteral("gscript/thread0")));
    QVERIFY(supervisor.BeginAutomation(QStringLiteral("gscript/thread1")));
    QCOMPARE(supervisor.state(), CellSupervisor::State::AutoRunning);
    QCOMPARE(supervisor.activeOwners().size(), 2);

    supervisor.EndAutomation(QStringLiteral("gscript/thread0"));
    QCOMPARE(supervisor.state(), CellSupervisor::State::AutoRunning);

    supervisor.ReportFault(QStringLiteral("robot timeout"));
    QCOMPARE(supervisor.state(), CellSupervisor::State::Faulted);
    QCOMPARE(stops.size(), 1);
    QVERIFY(!supervisor.BeginAutomation(QStringLiteral("gscript/thread2")));
    supervisor.ReportFault(QStringLiteral("same fault"));
    QCOMPARE(stops.size(), 1);

    supervisor.ResetFault();
    QCOMPARE(supervisor.state(), CellSupervisor::State::Faulted);
    supervisor.EndAutomation(QStringLiteral("gscript/thread1"));
    supervisor.ResetFault();
    QTRY_COMPARE(supervisor.state(), CellSupervisor::State::Ready);
    QVERIFY(supervisor.automationAllowed());
}

void ControlPlaneTest::recoveryAndOfflineCannotBeBypassed()
{
    CellSupervisor cell;
    cell.SetManualMode();
    QVERIFY(!cell.BeginAutomation("worker"));
    cell.SetReady();
    QVERIFY(cell.BeginAutomation("worker"));
    cell.RequestStop();
    cell.SetManualMode();
    QCOMPARE(cell.state(), CellSupervisor::State::Paused);
    cell.EndAutomation("worker");
    cell.BeginRecovery();
    cell.SetReady();
    cell.SetManualMode();
    cell.RequestStop();
    QCOMPARE(cell.state(), CellSupervisor::State::Recovering);
    QVERIFY(!cell.BeginAutomation("worker"));
    cell.CompleteRecovery();
    QCOMPARE(cell.state(), CellSupervisor::State::Ready);
    cell.SetOffline();
    QSignalSpy stops(&cell, &CellSupervisor::ControlledStopRequested);
    cell.ReportFault("late device reply");
    cell.ResetFault();
    cell.SetReady();
    cell.SetManualMode();
    cell.BeginRecovery();
    cell.CompleteRecovery();
    QCoreApplication::processEvents();
    QCOMPARE(cell.state(), CellSupervisor::State::Offline);
    QCOMPARE(stops.size(), 0);
}

void ControlPlaneTest::staleResetCannotFinishNewRecovery()
{
    CellSupervisor cell;
    cell.ReportFault("first fault");
    cell.ResetFault(); // Schedules completion of this acknowledgement only.
    cell.BeginRecovery(); // Operator starts a separate reconciliation.
    QCoreApplication::processEvents();
    QCOMPARE(cell.state(), CellSupervisor::State::Recovering);
    QVERIFY(!cell.BeginAutomation("worker"));
    cell.CompleteRecovery();
    QCOMPARE(cell.state(), CellSupervisor::State::Ready);
}

void ControlPlaneTest::workersStopBeforeTheirBlockingDependencies()
{
    for (int iteration = 0; iteration < 30; ++iteration) {
        QThread cameraThread, coordinatorThread, trackingThread;
        WorkerThreadGroup group;
        // Intentionally register in the opposite dependency order.
        group.add(&trackingThread, WorkerThreadGroup::Stage::Tracking);
        group.add(&coordinatorThread, WorkerThreadGroup::Stage::Coordinator);
        group.add(&cameraThread, WorkerThreadGroup::Stage::Camera);
        QObject* camera = new QObject;
        QObject* coordinator = new QObject;
        QObject* tracking = new QObject;
        std::atomic<int> destroyed{0}, wrongThread{0};
        for (auto pair : {qMakePair(camera, &cameraThread),
                          qMakePair(coordinator, &coordinatorThread),
                          qMakePair(tracking, &trackingThread)}) {
            pair.first->moveToThread(pair.second);
            connect(pair.second, &QThread::finished, pair.first, &QObject::deleteLater);
            connect(pair.first, &QObject::destroyed, pair.second,
                    [&, thread = pair.second] {
                        if (QThread::currentThread() != thread) ++wrongThread;
                        ++destroyed;
                    }, Qt::DirectConnection);
            pair.second->start();
        }
        QSemaphore entered;
        std::atomic<bool> completed{false};
        QMetaObject::invokeMethod(camera, [&] {
            entered.release();
            QMetaObject::invokeMethod(coordinator, [&] {
                QMetaObject::invokeMethod(tracking, [&] { completed = true; },
                                          Qt::BlockingQueuedConnection);
            }, Qt::BlockingQueuedConnection);
        }, Qt::QueuedConnection);
        QVERIFY(entered.tryAcquire(1, 2000));
        group.stopAll();
        QVERIFY(completed.load());
        QCOMPARE(destroyed.load(), 3);
        QCOMPARE(wrongThread.load(), 0);
        QVERIFY(!cameraThread.isRunning() && !coordinatorThread.isRunning() && !trackingThread.isRunning());
        group.stopAll(); // Closing a prepared cell is idempotent.
    }
}

void ControlPlaneTest::stalledWorkerRetainsOwnershipAndCanRetry()
{
    QThread thread;
    auto* worker = new QObject;
    worker->moveToThread(&thread);
    connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
    thread.start();
    QSemaphore entered, release;
    const auto cleanup = qScopeGuard([&] { release.release(); thread.quit(); thread.wait(); });
    QMetaObject::invokeMethod(worker, [&] { entered.release(); release.acquire(); }, Qt::QueuedConnection);
    QVERIFY(entered.tryAcquire(1, 2000));
    int beats = 0;
    QTimer heartbeat;
    connect(&heartbeat, &QTimer::timeout, this, [&] { ++beats; }); heartbeat.start(5);
    WorkerQuiescence barrier;
    std::atomic<int> calls{0};
    QString error;
    const QList<WorkerQuiescence::Task> tasks{{"stalled camera", worker, [&] { ++calls; }}};
    QElapsedTimer elapsed; elapsed.start();
    QVERIFY(!barrier.wait(tasks, 80, &error));
    QVERIFY(elapsed.elapsed() < 1000);
    QVERIFY(error.contains("stalled camera"));
    QVERIFY(beats > 2);
    QVERIFY(thread.isRunning());
    release.release();
    QVERIFY2(barrier.wait(tasks, 2000, &error), qPrintable(error));
    QCOMPARE(calls.load(), 1);
    QVERIFY(barrier.wait(tasks, 0, &error));
    QCOMPARE(calls.load(), 1);
}

void ControlPlaneTest::programIndexIsIndependentOfRuntime()
{
    const auto index = GScriptProgram::index({"N10 FUNCTION pick(#x, #y)",
        "#Text = 'ENDFUNCTION; LABEL fake'", "N30 ENDFUNCTION ; done", "LABEL retry"});
    QCOMPARE(index.functions.size(), 1);
    QCOMPARE(index.functions["PICK"].parameters, QStringList({"x", "y"}));
    QCOMPARE(index.functions["PICK"].endLine, 2);
    QCOMPARE(index.labels["RETRY"], 3);
    QVERIFY(!index.labels.contains("FAKE"));
    QCOMPARE(GScriptSyntax::splitArgs("f(1,2), 'a,b;c', [1,2]"),
             QStringList({"f(1,2)", "'a,b;c'", "[1,2]"}));
}

void ControlPlaneTest::activityTicketBalancesAbandonedRuns()
{
    const int previous = ScriptActivity::count();
    { ScriptActivity::Ticket ticket; ticket.start(); ticket.start(); QCOMPARE(ScriptActivity::count(), previous + 1); }
    QCOMPARE(ScriptActivity::count(), previous);
}

QTEST_MAIN(ControlPlaneTest)
#include "tst_control_plane.moc"
