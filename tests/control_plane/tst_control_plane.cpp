#include <QtTest>

#include "CellSupervisor.h"
#include "ConveyorProtocol.h"
#include "DeviceCommandBroker.h"
#include "RemoteControlApi.h"

class ControlPlaneTest : public QObject
{
    Q_OBJECT

private slots:
    void vacuumRequiresTwoAcknowledgements();
    void vacuumFailureDoesNotConfirm_data();
    void vacuumFailureDoesNotConfirm();
    void commandsAreSerializedAndResponsesReachOnlyTheirOwner();
    void manualMotionIsBlockedInAutoAndStopPreempts();
    void controlledStopCoversKnownActuators();
    void lockedRobotRejectionNamesTheOriginalCause();
    void timeoutCancelsTheDeviceQueue();
    void queuedDeadlinesAreEnforcedBeforeDispatch();
    void waitingQueueIsBoundedPerTransport();
    void cellFaultStopsOnceAndRequiresExplicitReset();
    void robotRecoveryAllowsOnlyTypedPositionAfterReconnect();
    void idleMotorReleaseKeepsTheTransportUsable();
    void synchronousProviderResponseCompletesActiveRequest();
    void unavailableDeviceRejectsImmediatelyWithoutTimeout();
    void robotHomeWaitsForPositionBeforeCompleting();
    void robotHomeErrorCompletesImmediately_data();
    void robotHomeErrorCompletesImmediately();
    void ambiguousRepliesCannotCompleteNewWork_data();
    void ambiguousRepliesCannotCompleteNewWork();
    void cancellingOnlyQueuedWorkPreservesOtherOwner();
    void timeoutCannotBeReenteredBeforeQuarantine();
    void interruptedRobotQueryRequiresOnlyDeviceReconnect();
    void reconnectRecoversStreamWithoutAcceptingLateAcks();
    void telemetryDoesNotCompleteRobotCommands();
    void linkedEncoderSharesPhysicalQueue();
    void xConveyorPositionStopAllowsModeRecovery();
    void xConveyorOriginResetKeepsTransportReservedAndCanRetry();
    void xConveyorEncoderUsesNativeReplies();
    void xConveyorVelocityStopPreservesTheSession();
    void remoteHoldIsLeasedAndStepUsesSavedPreset();
    void webStepRepliesOnCompletionOrReturnsPending();
    void remoteHoldExpiresAndOldPulsesCannotRestart();
    void remoteHoldBelongsToThePairedSession();
    void remoteCommandIsAcknowledgedAndNotDuplicated();
    void remoteHomeDispatchesOnceAndWaitsForPosition();
    void lockedRobotResyncsWithoutReconnect();
    void resyncWaitsForQuietAfterFree();
    void resyncGivesUpWhenTheRobotIsSilent();
    void resyncStopsWhenTheTransportCloses();
    void overdueMoveWaitsWhileTheRobotIsBusy();
    void overdueMoveOnIdleRobotTimesOut();
    void lateStateReplyCannotCompleteTheNextCommand();
};

void ControlPlaneTest::vacuumRequiresTwoAcknowledgements()
{
    DeviceCommandBroker broker;
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy confirmed(&broker, &DeviceCommandBroker::RobotVacuumConfirmed);
    QSignalSpy replies(&broker, &DeviceCommandBroker::ResponseForOwner);
    for (bool on : {true, false}) {
        const auto id = broker.requestRobotVacuum("robot0", on);
        QVERIFY(id);
        QVERIFY(!broker.requestRobotVacuum("robot0", !on));
        QCOMPARE(writes.count(), 1);
        QCOMPARE(writes.takeFirst().at(1).toString(), QString("M360 E0"));
        broker.HandleDeviceResponse("robot1", "OK");
        broker.HandleDeviceResponse("robot0", "I0 V1");
        QVERIFY(writes.isEmpty());
        broker.HandleDeviceResponse("robot0", " Ok ");
        QCOMPARE(writes.count(), 1);
        QCOMPARE(writes.takeFirst().at(1).toString(), on ? QString("M03") : QString("M05"));
        broker.HandleDeviceResponse("robot0", "Running");
        QVERIFY(replies.isEmpty());
        QVERIFY(confirmed.isEmpty());
        QVERIFY(!broker.requestRobotVacuum("robot0", on));
        broker.HandleDeviceResponse("robot0", "OK");
        QCOMPARE(confirmed.count(), 1);
        QCOMPARE(confirmed.takeFirst(), QVariantList({QString("robot0"), on}));
        QCOMPARE(replies.count(), 1);
        QCOMPARE(replies.takeFirst().at(3).toULongLong(), id);
        QCOMPARE(broker.pendingCommandCount("robot0"), 0);
        QVERIFY(writes.isEmpty());
    }
}

void ControlPlaneTest::vacuumFailureDoesNotConfirm_data()
{
    QTest::addColumn<bool>("afterSelection");
    QTest::addColumn<QString>("failure");
    for (const QString& failure : {QString("error"), QString("disconnect"), QString("timeout")})
        for (bool selected : {false, true})
            QTest::newRow(qPrintable(failure + (selected ? "-actuate" : "-select"))) << selected << failure;
    QTest::newRow("no-longer-ready") << false << QString("auto");
}

void ControlPlaneTest::vacuumFailureDoesNotConfirm()
{
    QFETCH(bool, afterSelection);
    QFETCH(QString, failure);
    DeviceCommandBroker broker;
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy confirmed(&broker, &DeviceCommandBroker::RobotVacuumConfirmed);
    QSignalSpy replies(&broker, &DeviceCommandBroker::ResponseForOwner);
    QVERIFY(broker.requestRobotVacuum("robot0", true));
    if (afterSelection)
        broker.HandleDeviceResponse("robot0", "OK");
    if (failure == "disconnect")
        broker.HandleDeviceUnavailable("robot0", "disconnected");
    else if (failure == "timeout") {
        QTRY_COMPARE_WITH_TIMEOUT(replies.count(), 1, 7000);
        QVERIFY(broker.needsReconnect("robot0"));
    } else if (failure == "auto") {
        broker.SetCellState("AutoRunning");
        broker.HandleDeviceResponse("robot0", "OK");
    } else
        broker.HandleDeviceResponse("robot0", "error: rejected");
    QCOMPARE(replies.count(), 1);
    broker.HandleDeviceResponse("robot0", "OK");
    QCOMPARE(writes.count(), afterSelection ? 2 : 1);
    QVERIFY(confirmed.isEmpty());
    QCOMPARE(broker.pendingCommandCount("robot0"), 0);
}

namespace {
RemoteControlApi::Ports remoteTestPorts(float& step, float& shown)
{
    return {
        [&] { return QJsonArray{QJsonObject{{"id", "robot0"}, {"connected", true}, {"step", step}},
                                QJsonObject{{"id", "conveyor0"}, {"connected", true}}}; },
        [&](const QString&) { return step; },
        [&](const QString&, float value) { step = value; },
        [&](const QString&, float value) { shown = value; },
        [](const QString&) { return true; }
    };
}
}

void ControlPlaneTest::remoteHoldIsLeasedAndStepUsesSavedPreset()
{
    DeviceCommandBroker broker;
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    float step = 10, shown = step;
    RemoteControlApi api(&broker, remoteTestPorts(step, shown));
    const auto prepared = api.handle({{"op", "jog.prepare"}, {"device", "robot0"}, {"direction", "X+"}});
    QVERIFY(prepared.value("ok").toBool());
    const auto lease = prepared.value("result").toObject().value("lease");
    QVERIFY(lease.isString());
    QCOMPARE(shown, 1.0f);
    QCOMPARE(step, 10.0f);
    QCOMPARE(writes.count(), 0); // Prepare is never a move.
    QVERIFY(api.handle({{"op", "jog.pulse"}, {"lease", lease}}).value("ok").toBool());
    QCOMPARE(writes.last().at(1).toString(), QString("G90"));
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(writes.last().at(1).toString(), QString("PositionOffset"));
    broker.HandleDeviceResponse("robot0", "2,0,-250");
    QTRY_COMPARE(writes.count(), 3);
    QCOMPARE(writes.last().at(1).toString(), QString("G01 X3.0000"));
    QCOMPARE(broker.pendingCommandCount("robot0"), 1);
    QTest::qWait(35);
    QCOMPARE(writes.count(), 3); // No queued second move while the first is in flight.
    QVERIFY(api.handle({{"op", "jog.stop"}, {"lease", lease}}).value("ok").toBool());
    QVERIFY(api.ownsJog("robot0")); // Drain the last issued step.
    broker.HandleDeviceResponse("robot0", "Ok");
    QVERIFY(!api.ownsJog("robot0"));
    QVERIFY(!api.handle({{"op", "jog.pulse"}, {"lease", lease}}).value("ok").toBool());
    QTest::qWait(30);
    QCOMPARE(writes.count(), 3);

    const auto result = api.handle({{"op", "jog.step"}, {"device", "robot0"}, {"direction", "Y-"},
                                   {"id", "test_step_00001"}});
    QVERIFY(result.value("ok").toBool());
    QCOMPARE(shown, 10.0f);
    broker.HandleDeviceResponse("robot0", "Ok");
    broker.HandleDeviceResponse("robot0", "3,0,-250");
    QTRY_COMPARE(writes.count(), 6);
    QCOMPARE(writes.last().at(1).toString(), QString("G01 Y-10.0000"));
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(api.handle({{"op", "command.status"}, {"commandId", "test_step_00001"}})
        .value("result").toObject().value("state").toString(), QString("completed"));
}

void ControlPlaneTest::webStepRepliesOnCompletionOrReturnsPending()
{
    DeviceCommandBroker broker;
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    float step = 1, shown = step;
    RemoteControlApi api(&broker, remoteTestPorts(step, shown));
    QSignalSpy replies(&api, &RemoteControlApi::webReply);
    QJsonObject tap{{"op", "jog.step"}, {"id", "phone_step_001"}, {"device", "robot0"},
                    {"direction", "X+"}, {"expectedStep", 1}, {"waitForCompletion", true}};
    const auto send = [&](quint64 ticket) {
        api.handleWebRequest(ticket, tap, QDeadlineTimer(350, Qt::PreciseTimer).deadlineNSecs(), "phone");
    };
    send(1);
    QVERIFY(replies.isEmpty());
    broker.HandleDeviceResponse("robot0", "Ok");
    broker.HandleDeviceResponse("robot0", "3,0,-250");
    QCOMPARE(writes.last().at(1).toString(), QString("G01 X4.0000"));
    send(2); // An early duplicate must not displace the original waiter.
    QCOMPARE(replies.takeFirst().at(1).toJsonObject()["result"].toObject()["state"].toString(), QString("pending"));
    QCOMPARE(writes.count(), 3);
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(replies.count(), 1);
    const auto first = replies.takeFirst();
    QCOMPARE(first.at(0).toULongLong(), 1ULL);
    QCOMPARE(first.at(1).toJsonObject()["result"].toObject()["state"].toString(), QString("completed"));

    tap["id"] = "phone_step_002";
    send(3);
    QTRY_COMPARE_WITH_TIMEOUT(replies.count(), 1, 1200);
    QCOMPARE(replies.takeFirst().at(1).toJsonObject()["result"].toObject()["state"].toString(), QString("pending"));
    broker.HandleDeviceResponse("robot0", "Ok");
    broker.HandleDeviceResponse("robot0", "4,0,-250");
    QCOMPARE(writes.last().at(1).toString(), QString("G01 X5.0000"));
    broker.HandleDeviceResponse("robot0", "Ok");
    QVERIFY(replies.isEmpty()); // Only one HTTP reply per ticket.
    QCOMPARE(api.handle({{"op", "command.status"}, {"commandId", "phone_step_002"}})
             .value("result").toObject()["state"].toString(), QString("completed"));

    tap["id"] = "phone_step_003";
    step = 10; // Desktop changed the preset between taps.
    send(4);
    QCOMPARE(replies.takeFirst().at(1).toJsonObject()["error"].toObject()["code"].toString(), QString("step_changed"));
    QCOMPARE(writes.count(), 6);
}

void ControlPlaneTest::remoteHoldExpiresAndOldPulsesCannotRestart()
{
    DeviceCommandBroker broker;
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    float step = 50, shown = step;
    RemoteControlApi api(&broker, remoteTestPorts(step, shown));
    const auto prepared = api.handle({{"op", "jog.prepare"}, {"device", "robot0"}, {"direction", "Z-"}});
    const auto lease = prepared.value("result").toObject().value("lease");
    QVERIFY(!lease.toString().isEmpty());
    QVERIFY(api.handle({{"op", "jog.pulse"}, {"lease", lease}}).value("ok").toBool());
    broker.HandleDeviceResponse("robot0", "Ok");
    broker.HandleDeviceResponse("robot0", "2,0,-250");
    QTRY_COMPARE(writes.count(), 3);
    QCOMPARE(writes.last().at(1).toString(), QString("G01 Z-251.0000"));
    QTest::qWait(480); // Phone disappeared while the controller was still moving.
    QVERIFY(!api.handle({{"op", "jog.pulse"}, {"lease", lease}}).value("ok").toBool());
    broker.HandleDeviceResponse("robot0", "Ok");
    QTest::qWait(30);
    QCOMPARE(writes.count(), 3);
    QVERIFY(!api.ownsJog("robot0"));

    const auto unused = api.handle({{"op", "jog.prepare"}, {"device", "robot0"}, {"direction", "X-"}})
        .value("result").toObject().value("lease");
    QVERIFY(!unused.toString().isEmpty());
    QVERIFY(api.handle({{"op", "jog.stop"}, {"lease", unused}}).value("ok").toBool());
    QVERIFY(!api.handle({{"op", "jog.pulse"}, {"lease", unused}}).value("ok").toBool());
    QCOMPARE(writes.count(), 3);
}

void ControlPlaneTest::remoteCommandIsAcknowledgedAndNotDuplicated()
{
    DeviceCommandBroker broker;
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    float step = 10, shown = step;
    RemoteControlApi api(&broker, remoteTestPorts(step, shown));
    QJsonObject request{{"op", "device.command"}, {"device", "conveyor0"}, {"command", "M311 0"},
                        {"id", "test_command_001"}};
    QVERIFY(api.handle(request).value("ok").toBool());
    QVERIFY(api.handle(request).value("result").toObject().value("duplicate").toBool());
    auto conflict = request;
    conflict.insert("command","M311 1");
    QCOMPARE(api.handle(conflict).value("error").toObject().value("code").toString(),"id_conflict");
    QCOMPARE(writes.count(), 1);
    broker.HandleDeviceResponse("conveyor0", "Ok");
    const auto job = api.handle({{"op", "command.status"}, {"commandId", "test_command_001"}})
        .value("result").toObject();
    QCOMPARE(job.value("state").toString(), QString("completed"));
    QCOMPARE(job.value("detail").toString(), QString("Ok"));
    request.insert("id", "test_cmd_invalid");
    request.insert("command", "G01 X10\nG01 X20");
    QVERIFY(!api.handle(request).value("ok").toBool());
    broker.SetCellState("AutoRunning");
    QVERIFY(!api.handle({{"op", "jog.prepare"}, {"device", "robot0"}, {"direction", "Z+"}})
        .value("ok").toBool());
    QCOMPARE(writes.count(), 1);
}

void ControlPlaneTest::remoteHomeDispatchesOnceAndWaitsForPosition()
{
    DeviceCommandBroker broker;
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    float step = 10, shown = step;
    RemoteControlApi api(&broker, remoteTestPorts(step, shown));
    const QString id = "test_home_00001";
    const QJsonObject request{{"op", "device.command"}, {"device", "robot0"}, {"command", "G28"}, {"id", id}};
    const auto job = [&] {
        return api.handle({{"op", "command.status"}, {"commandId", id}}).value("result").toObject();
    };
    broker.SetCellState("AutoRunning");
    QCOMPARE(api.handle(request).value("error").toObject().value("code").toString(), QString("not_ready"));
    QCOMPARE(writes.count(), 0);
    broker.SetCellState("Ready");
    QVERIFY(api.handle(request).value("ok").toBool());
    QVERIFY(api.handle(request).value("result").toObject().value("duplicate").toBool());
    QCOMPARE(writes.count(), 1);
    QCOMPARE(writes.first().at(0).toString(), QString("robot0"));
    QCOMPARE(writes.first().at(1).toString(), QString("G28"));
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(job().value("state").toString(), QString("pending"));
    broker.HandleDeviceResponse("robot0", "0,0,-280");
    QCOMPARE(job().value("state").toString(), QString("completed"));
    QCOMPARE(job().value("detail").toString(), QString("0,0,-280"));

    auto failure = request;
    failure.insert("id", "test_home_00002");
    QVERIFY(api.handle(failure).value("ok").toBool());
    broker.HandleDeviceResponse("robot0", "Error: homing switch not reached");
    const auto failed = api.handle({{"op", "command.status"}, {"commandId", "test_home_00002"}})
        .value("result").toObject();
    QCOMPARE(failed.value("state").toString(), QString("failed"));
    QCOMPARE(failed.value("detail").toString(), QString("Error: homing switch not reached"));
}

void ControlPlaneTest::remoteHoldBelongsToThePairedSession()
{
    DeviceCommandBroker broker;
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    float step = 10, shown = step;
    RemoteControlApi api(&broker, remoteTestPorts(step, shown));
    const auto prepared = api.handle({{"op", "jog.prepare"}, {"device", "robot0"}, {"direction", "Y-"}},
                                     "phone-a");
    QVERIFY(prepared.value("ok").toBool());
    const auto lease = prepared.value("result").toObject().value("lease");
    const QJsonObject pulse{{"op", "jog.pulse"}, {"lease", lease}};
    QVERIFY(!api.handle(pulse, "phone-b").value("ok").toBool());
    api.endSession("phone-b");
    QVERIFY(api.ownsJog("robot0"));
    QVERIFY(api.handle(pulse, "phone-a").value("ok").toBool());
    QCOMPARE(writes.count(), 1); // G90 in flight.
    api.endSession("phone-a");
    broker.HandleDeviceResponse("robot0", "Ok");
    QVERIFY(!api.ownsJog("robot0"));
    QCOMPARE(writes.count(), 1); // No position request or motion after revocation.
}

void ControlPlaneTest::telemetryDoesNotCompleteRobotCommands()
{
    using Origin = DeviceCommandBroker::Origin;
    DeviceCommandBroker broker;
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy replies(&broker, &DeviceCommandBroker::ResponseForOwner);
    const auto move = broker.Submit("job", "robot0", "G01 X10", Origin::GScript);
    const auto position = broker.Submit("job", "robot0", "PositionOffset", Origin::GScript);
    const auto input = broker.Submit("job", "robot0", "M07 I1", Origin::GScript);
    QVERIFY(move && position && input);
    broker.HandleDeviceResponse("robot0", "I0 V1");
    broker.HandleDeviceResponse("robot0", "0,0,-300");
    QCOMPARE(replies.size(), 0);
    QCOMPARE(writes.size(), 1);
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(replies.at(0).at(3).toULongLong(), move);
    broker.HandleDeviceResponse("robot0", "Ok");
    broker.HandleDeviceResponse("robot0", "x,0,-300");
    QCOMPARE(writes.size(), 2);
    broker.HandleDeviceResponse("robot0", "10,0,-300");
    QCOMPARE(replies.at(1).at(3).toULongLong(), position);
    broker.HandleDeviceResponse("robot0", "I0 V1");
    QCOMPARE(replies.size(), 2);
    broker.HandleDeviceResponse("robot0", "I1 V0");
    QCOMPARE(replies.at(2).at(3).toULongLong(), input);
}

void ControlPlaneTest::linkedEncoderSharesPhysicalQueue()
{
    using Origin = DeviceCommandBroker::Origin;
    DeviceCommandBroker broker;
    broker.SetDeviceRoute("encoder0", "conveyor1", 2);
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy replies(&broker, &DeviceCommandBroker::ResponseForOwner);
    const auto read = broker.Submit("tracking", "encoder0", "M317", Origin::Tracking);
    QVERIFY(read);
    QVERIFY(broker.Submit("job", "conveyor1", "M311 10", Origin::GScript));
    QCOMPARE(writes.size(), 1);
    QCOMPARE(writes.at(0).at(0).toString(), QString("conveyor1"));
    QCOMPARE(writes.at(0).at(1).toString(), QString("M422 C2"));
    broker.HandleDeviceResponse("conveyor0", "P2:3");
    broker.HandleDeviceResponse("conveyor1", "P1:4");
    QCOMPARE(replies.size(), 0);
    broker.HandleDeviceResponse("conveyor1", "P2:5");
    QCOMPARE(replies.size(), 1);
    QCOMPARE(replies.at(0).at(1).toString(), QString("encoder0"));
    QCOMPARE(replies.at(0).at(3).toULongLong(), read);
    QCOMPARE(writes.size(), 2);
    broker.HandleDeviceResponse("conveyor1", "P1:6");
    QCOMPARE(replies.size(), 1);
    broker.HandleDeviceResponse("conveyor1", "Ok");
    QCOMPARE(replies.size(), 2);
    QVERIFY(broker.Submit("tracking", "encoder0", "M422 C1", Origin::Tracking));
    broker.HandleDeviceUnavailable("conveyor1", "connection lost");
    QCOMPARE(replies.at(2).at(1).toString(), QString("encoder0"));
    QVERIFY(replies.at(2).at(2).toString().contains("connection lost"));
    QVERIFY(!broker.Submit("tracking", "encoder0", "M317", Origin::Tracking));
}

void ControlPlaneTest::ambiguousRepliesCannotCompleteNewWork_data()
{
    QTest::addColumn<QString>("interruption");
    QTest::newRow("owner-stop") << QStringLiteral("cancel");
    QTest::newRow("timeout") << QStringLiteral("timeout");
    QTest::newRow("disconnect") << QStringLiteral("disconnect");
    QTest::newRow("safety-preemption") << QStringLiteral("safety");
    QTest::newRow("cell-stop") << QStringLiteral("cell");
}

void ControlPlaneTest::ambiguousRepliesCannotCompleteNewWork()
{
    QFETCH(QString, interruption);
    DeviceCommandBroker broker;
    QSignalSpy dispatched(&broker, &DeviceCommandBroker::CommandDispatched);
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);
    QSignalSpy timedOut(&broker, &DeviceCommandBroker::CommandTimedOut);
    QSignalSpy unsolicited(&broker, &DeviceCommandBroker::UnsolicitedResponse);
    QVERIFY(broker.Submit("gscript/old", "robot0", "G01 X10",
                          DeviceCommandBroker::Origin::GScript, true, 20) > 0);
    QVERIFY(broker.Submit("gscript/queued", "robot0", "G01 X20",
                          DeviceCommandBroker::Origin::GScript, true, 1000) > 0);
    if (interruption == "cancel") broker.CancelOwner("gscript/old");
    else if (interruption == "timeout") QTRY_COMPARE_WITH_TIMEOUT(timedOut.size(), 1, 500);
    else if (interruption == "disconnect") broker.HandleDeviceUnavailable("robot0", "disconnected");
    else if (interruption == "safety")
        broker.Submit("manual/ui", "robot0", "M84", DeviceCommandBroker::Origin::Manual, false);
    else broker.RequestControlledStop("test cell stop");

    // The transport does not echo request IDs: neither an old motion reply nor
    // a stop acknowledgement may be mistaken for a request from another run.
    const int dispatchedBefore = dispatched.size();
    const int responsesBefore = responses.size();
    QCOMPARE(broker.Submit("gscript/new", "robot0", "G01 X30",
                           DeviceCommandBroker::Origin::GScript, true, 1000), quint64(0));
    broker.SetCellState("Faulted");
    broker.SetCellState("Ready");
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(dispatched.size(), dispatchedBefore);
    QCOMPARE(responses.size(), responsesBefore);
    QCOMPARE(unsolicited.size(), 1);
    QCOMPARE(broker.pendingCommandCount("robot0"), 0);

    // A verified fresh transport session is the recovery boundary, not merely
    // returning the cell to Ready or receiving one uncorrelated acknowledgement.
    QVERIFY(broker.ResetDeviceCommunication("robot0"));
    const quint64 fresh = broker.Submit("gscript/new", "robot0", "G01 X30",
                                        DeviceCommandBroker::Origin::GScript, true, 1000);
    QVERIFY(fresh > 0);
    QVERIFY(!broker.ResetDeviceCommunication("robot0"));
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(responses.last().at(0).toString(), QStringLiteral("gscript/new"));
    QCOMPARE(responses.last().at(3).toULongLong(), fresh);
}

void ControlPlaneTest::cancellingOnlyQueuedWorkPreservesOtherOwner()
{
    DeviceCommandBroker broker;
    QSignalSpy dispatched(&broker, &DeviceCommandBroker::CommandDispatched);
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);
    QVERIFY(broker.Submit("active", "encoder0", "M317", DeviceCommandBroker::Origin::Tracking) > 0);
    QVERIFY(broker.Submit("cancelled", "encoder0", "M317", DeviceCommandBroker::Origin::Tracking) > 0);
    QVERIFY(broker.Submit("retained", "encoder0", "M317", DeviceCommandBroker::Origin::Tracking) > 0);
    broker.CancelOwner("cancelled");
    QCOMPARE(dispatched.size(), 1);
    broker.HandleDeviceResponse("encoder0", "1.25");
    QCOMPARE(responses.first().at(0).toString(), QStringLiteral("active"));
    QCOMPARE(dispatched.size(), 2);
    QCOMPARE(dispatched.last().at(1).toString(), QStringLiteral("retained"));
    broker.HandleDeviceResponse("encoder0", "2.50");
    QCOMPARE(responses.last().at(0).toString(), QStringLiteral("retained"));
}

void ControlPlaneTest::timeoutCannotBeReenteredBeforeQuarantine()
{
    DeviceCommandBroker broker;
    QSignalSpy timedOut(&broker, &DeviceCommandBroker::CommandTimedOut);
    quint64 submittedFromTimeout = 999;
    connect(&broker, &DeviceCommandBroker::CommandTimedOut, &broker,
            [&](quint64, const QString&, const QString&, const QString&) {
        submittedFromTimeout = broker.Submit("retry", "encoder0", "M317",
                                             DeviceCommandBroker::Origin::Tracking);
    });
    QVERIFY(broker.Submit("old", "encoder0", "M317", DeviceCommandBroker::Origin::Tracking, true, 20) > 0);
    QTRY_COMPARE_WITH_TIMEOUT(timedOut.size(), 1, 500);
    QCOMPARE(submittedFromTimeout, quint64(0));
}

void ControlPlaneTest::interruptedRobotQueryRequiresOnlyDeviceReconnect()
{
    for (const bool cancel : {false, true}) {
        DeviceCommandBroker broker;
        QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
        QSignalSpy replies(&broker, &DeviceCommandBroker::ResponseForOwner);
        QVERIFY(broker.Submit("script/probe", "robot0", "ROBOTMODEL",
                              DeviceCommandBroker::Origin::GScript, true, 20));
        if (cancel)
            broker.CancelOwner("script/probe");
        QTRY_VERIFY(broker.needsQueryReconnect("robot0"));
        QCOMPARE(broker.queryReconnectDevices(), QStringList{"robot0"});
        QCOMPARE(writes.size(), 1);
        QCOMPARE(broker.cellState(), QStringLiteral("Ready"));
        QVERIFY(!broker.Submit("script/move", "robot0", "G01 Y5", DeviceCommandBroker::Origin::GScript));

        const auto count = replies.size();
        broker.HandleDeviceResponse("robot0", "MODEL:DELTA_X_3");
        QCOMPARE(replies.size(), count);
        broker.HandleDeviceUnavailable("robot0", "Disconnected");
        QVERIFY(broker.needsQueryReconnect("robot0"));
        QVERIFY(broker.ResetDeviceCommunication("robot0"));
        QVERIFY(!broker.needsQueryReconnect("robot0"));

        QVERIFY(broker.Submit("script/move", "robot0", "G01 Y5", DeviceCommandBroker::Origin::GScript));
        broker.HandleDeviceResponse("robot0", "MODEL:DELTA_X_3");
        QCOMPARE(replies.size(), count);
        broker.HandleDeviceResponse("robot0", "Ok");
        QCOMPARE(replies.size(), count + 1);
    }
}

void ControlPlaneTest::reconnectRecoversStreamWithoutAcceptingLateAcks()
{
    DeviceCommandBroker broker;
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);
    QSignalSpy unsolicited(&broker, &DeviceCommandBroker::UnsolicitedResponse);
    QVERIFY(broker.acquireManualControl("mouse/old", "robot0"));
    QVERIFY(broker.SubmitMotion("mouse/old", "robot0", "G01 X1") > 0);
    broker.CancelOwner("mouse/old");
    broker.releaseManualControl("mouse/old", "robot0");
    QCOMPARE(responses.size(), 1);
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(responses.size(), 1);
    QCOMPARE(unsolicited.size(), 1);
    QVERIFY(!broker.acquireManualControl("mouse/new", "robot0"));
    QVERIFY(broker.ResetDeviceCommunication("robot0"));
    QVERIFY(broker.acquireManualControl("mouse/new", "robot0"));
    const auto fresh = broker.SubmitMotion("mouse/new", "robot0", "G01 X2");
    QVERIFY(fresh > 0);
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(responses.size(), 2);
    QCOMPARE(responses.last().at(0).toString(), QStringLiteral("mouse/new"));
    QCOMPARE(responses.last().at(3).toULongLong(), fresh);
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
    QSignalSpy dispatched(&broker, &DeviceCommandBroker::DispatchCommand);

    broker.RequestControlledStop(QStringLiteral("test fault"));

    QStringList commands;
    for (const QList<QVariant>& row : dispatched)
        commands.append(row.at(0).toString() + QStringLiteral(":") + row.at(1).toString());
    QVERIFY(commands.contains(QStringLiteral("robot0:M05")));
    QVERIFY(commands.contains(QStringLiteral("robot0:M84")));
    QVERIFY(commands.contains(QStringLiteral("conveyor0:M311 0")));
    QVERIFY(commands.contains(QStringLiteral("slider0:M323")));
    QVERIFY(std::none_of(commands.cbegin(), commands.cend(), [](const QString& command) {
        return command.startsWith(QStringLiteral("encoder0:"));
    }));
}

void ControlPlaneTest::lockedRobotRejectionNamesTheOriginalCause()
{
    DeviceCommandBroker broker;
    broker.RegisterDevice(QStringLiteral("robot0"));
    QSignalSpy rejected(&broker, &DeviceCommandBroker::CommandRejected);
    auto submitMove = [&broker, &rejected]() {
        const quint64 id = broker.Submit(QStringLiteral("gscript/thread0"), QStringLiteral("robot0"),
                                         QStringLiteral("G01 Y-100 F800"),
                                         DeviceCommandBroker::Origin::GScript, true, 1000);
        return id == 0 && !rejected.isEmpty() ? rejected.takeLast().at(3).toString() : QString();
    };

    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    // The robot is checked first; a robot halted by its firmware stays locked.
    auto failCheck = [&broker, &writes]() {
        QTRY_VERIFY(!writes.isEmpty() && writes.last().at(1).toString() == QStringLiteral("DeltaState"));
        writes.clear();
        broker.HandleDeviceResponse(QStringLiteral("robot0"), QStringLiteral("Stop"));
        QVERIFY(!broker.isResyncing(QStringLiteral("robot0")));
    };

    broker.RequestControlledStop(QStringLiteral("Operator pressed Stop"));
    QString reason = submitMove();
    QVERIFY2(reason == QStringLiteral("robot0 is checking its connection after an interruption. Try again in a moment."),
             qPrintable(reason));
    failCheck();
    reason = submitMove();
    QVERIFY2(reason.startsWith(QStringLiteral("robot0 is locked since ")), qPrintable(reason));
    QVERIFY2(reason.contains(QStringLiteral("(Operator pressed Stop; the robot reported Stop). ")), qPrintable(reason));
    QVERIFY2(reason.endsWith(QStringLiteral("Use the recovery button in Device or Program to reconnect robot0.")),
             qPrintable(reason));

    // The fault raised by that rejection stops the cell again; the cause stays the first one.
    broker.RequestControlledStop(QStringLiteral("Line 6: Device robot0 rejected 'G01 Y-100 F800'"));
    failCheck();
    reason = submitMove();
    QVERIFY2(reason.contains(QStringLiteral("(Operator pressed Stop;")), qPrintable(reason));
    QVERIFY2(!reason.contains(QStringLiteral("Line 6")), qPrintable(reason));

    // Recovery clears the lock; the next one records its own cause.
    QVERIFY(broker.ResetDeviceCommunication(QStringLiteral("robot0")));
    broker.RequestControlledStop(QStringLiteral("Cell paused"));
    failCheck();
    reason = submitMove();
    QVERIFY2(reason.contains(QStringLiteral("(Cell paused;")), qPrintable(reason));
    QVERIFY2(!reason.contains(QStringLiteral("Operator pressed Stop")), qPrintable(reason));
}

void ControlPlaneTest::queuedDeadlinesAreEnforcedBeforeDispatch()
{
    DeviceCommandBroker broker;
    using Origin = DeviceCommandBroker::Origin;
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy rejected(&broker, &DeviceCommandBroker::CommandRejected);
    QSignalSpy replies(&broker, &DeviceCommandBroker::ResponseForOwner);
    QVERIFY(broker.Submit("active", "robot0", "G01 X1", Origin::GScript));
    QVERIFY(broker.Submit("stale", "robot0", "G01 X2", Origin::GScript, true, 10));
    QVERIFY(broker.Submit("fresh", "robot0", "G01 X3", Origin::GScript));
    // Complete the active command before the timeout timer gets a turn.
    QTest::qSleep(25);
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(rejected.size(), 1);
    QCOMPARE(rejected.first().first().toString(), QString("stale"));
    QCOMPARE(writes.size(), 2);
    QCOMPARE(writes.last().at(1).toString(), QString("G01 X3"));
    QCOMPARE(replies.size(), 1);
    QVERIFY(!broker.needsReconnect("robot0"));

    QVERIFY(broker.Submit("valid", "robot0", "G01 X4", Origin::GScript));
    QVERIFY(broker.Submit("short", "robot0", "G01 X5", Origin::GScript, true, 10));
    QTRY_COMPARE_WITH_TIMEOUT(rejected.size(), 2, 500);
    QCOMPARE(rejected.last().first().toString(), QString("short"));
    QCOMPARE(broker.pendingCommandCount("robot0"), 2);
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(writes.last().at(1).toString(), QString("G01 X4"));
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(broker.pendingCommandCount(), 0);
}

void ControlPlaneTest::waitingQueueIsBoundedPerTransport()
{
    DeviceCommandBroker broker;
    using Origin = DeviceCommandBroker::Origin;
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy rejected(&broker, &DeviceCommandBroker::CommandRejected);
    for (int i = 0; i <= 64; ++i)
        QVERIFY(broker.Submit("feed", "robot0", "G01 X1", Origin::Plugin));
    QCOMPARE(broker.Submit("excess", "robot0", "G01 X2", Origin::Plugin), quint64(0));
    QCOMPARE(rejected.size(), 1);
    QCOMPARE(rejected.first().first().toString(), QString("excess"));
    QCOMPARE(broker.pendingCommandCount("robot0"), 65);
    QVERIFY(broker.Submit("other", "robot1", "Position", Origin::GScript));
    QVERIFY(broker.Submit("stop", "robot0", "M112", Origin::Safety));
    QCOMPARE(writes.size(), 3);
    QCOMPARE(writes.last().at(1).toString(), QString("M112"));
    QCOMPARE(broker.pendingCommandCount("robot0"), 0);
    QCOMPARE(broker.pendingCommandCount("robot1"), 1);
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

void ControlPlaneTest::robotRecoveryAllowsOnlyTypedPositionAfterReconnect()
{
    using Origin = DeviceCommandBroker::Origin;
    DeviceCommandBroker broker;
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);
    broker.RegisterDevice("robot0");
    broker.SetCellState("Faulted");
    broker.RequestControlledStop("test fault");
    QVERIFY(broker.needsReconnect("robot0"));
    QCOMPARE(broker.Submit("recovery/robot", "robot0", "Position", Origin::Recovery), quint64(0));
    QVERIFY(broker.ResetDeviceCommunication("robot0"));
    QVERIFY(!broker.needsReconnect("robot0"));
    QCOMPARE(broker.Submit("recovery/robot", "robot0", "G28", Origin::Recovery), quint64(0));
    QCOMPARE(broker.Submit("manual/ui", "robot0", "Position", Origin::Manual), quint64(0));
    QVERIFY(broker.Submit("recovery/robot", "robot0", "Position", Origin::Recovery));
    broker.HandleDeviceResponse("robot0", "Ok");
    QVERIFY(responses.isEmpty());
    broker.HandleDeviceResponse("robot0", "0,-20,-300");
    QCOMPARE(responses.size(), 1);
    QCOMPARE(responses.first().at(2).toString(), QString("0,-20,-300"));
    QCOMPARE(broker.Submit("manual/ui", "robot0", "G01 X10", Origin::Manual), quint64(0));
    broker.SetCellState("Ready");
    QVERIFY(broker.Submit("manual/ui", "robot0", "G01 X10", Origin::Manual));
}

void ControlPlaneTest::idleMotorReleaseKeepsTheTransportUsable()
{
    DeviceCommandBroker broker;
    using Origin = DeviceCommandBroker::Origin;
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);
    QVERIFY(broker.Submit("manual/ui", "robot0", "M84", Origin::Manual));
    QVERIFY(broker.hasActiveCommand("robot0"));
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(responses.size(), 1);
    QVERIFY(!broker.needsReconnect("robot0"));
    QVERIFY(broker.Submit("manual/ui", "robot0", "M85", Origin::Manual));
    broker.HandleDeviceResponse("robot0", "Ok");
    broker.HandleDeviceResponse("robot0", "0,0,-300");
    QCOMPARE(responses.size(), 2);
}

void ControlPlaneTest::xConveyorPositionStopAllowsModeRecovery()
{
    using Origin = DeviceCommandBroker::Origin;
    DeviceCommandBroker broker;
    broker.setConveyorProfile("conveyor0", ConveyorProtocol::XConveyor);
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy replies(&broker, &DeviceCommandBroker::ResponseForOwner);

    QVERIFY(broker.Submit("ui", "conveyor0", "M315", Origin::Manual));
    broker.HandleDeviceResponse("conveyor0", "Ok");
    broker.HandleDeviceResponse("conveyor0", "P0:9.12");
    QCOMPARE(replies.count(), 0);
    broker.HandleDeviceResponse("conveyor0", "M:1 S:31.83 R:0");
    QCOMPARE(broker.conveyorMode("conveyor0"), 1);
    const auto move = broker.Submit("ui", "conveyor0", "M312 200", Origin::Manual);
    QVERIFY(move);
    QVERIFY(broker.conveyorPositionMoveActive("conveyor0"));
    broker.HandleDeviceResponse("conveyor0", "I0 V1");
    QCOMPARE(replies.count(), 1);

    const auto stop = broker.Submit("ui", "conveyor0", "M315 P", Origin::Manual);
    QVERIFY(stop);
    QCOMPARE(writes.last().at(1).toString(), QString("M315 P"));
    QCOMPARE(replies.last().at(3).toULongLong(), move);
    broker.HandleDeviceResponse("conveyor0", "Ok"); // Completion can race the stop.
    QCOMPARE(writes.last().at(1).toString(), QString("M315"));
    broker.HandleDeviceResponse("conveyor0", "Ok");
    QCOMPARE(replies.count(), 2);
    broker.HandleDeviceResponse("conveyor0", "M:1 S:31.83 R:0");
    QCOMPARE(replies.last().at(3).toULongLong(), stop);
    QCOMPARE(replies.last().at(2).toString(), QString("Ok"));
    QVERIFY(broker.conveyorPositionNeedsModeChange("conveyor0"));
    QVERIFY(!broker.Submit("ui", "conveyor0", "M312 10", Origin::Manual));
    QVERIFY(broker.ResetDeviceCommunication("conveyor0"));
    QVERIFY(broker.conveyorPositionNeedsModeChange("conveyor0"));
    QVERIFY(!broker.Submit("ui", "conveyor0", "M312 10", Origin::Manual));

    QVERIFY(broker.Submit("ui", "conveyor0", "M310 1", Origin::Manual));
    broker.HandleDeviceResponse("conveyor0", "Ok");
    QVERIFY(broker.conveyorPositionNeedsModeChange("conveyor0"));
    for (const auto& command : {"M310 2", "M310 1"}) {
        QVERIFY(broker.Submit("ui", "conveyor0", command, Origin::Manual));
        broker.HandleDeviceResponse("conveyor0", "Ok");
    }
    QVERIFY(!broker.conveyorPositionNeedsModeChange("conveyor0"));
    QVERIFY(broker.Submit("ui", "conveyor0", "M312 10", Origin::Manual));
    broker.HandleDeviceResponse("conveyor0", "Ok");
    QCOMPARE(broker.pendingCommandCount("conveyor0"), 0);
}

void ControlPlaneTest::xConveyorOriginResetKeepsTransportReservedAndCanRetry()
{
    using Origin = DeviceCommandBroker::Origin;
    DeviceCommandBroker broker;
    broker.setConveyorProfile("conveyor0", ConveyorProtocol::XConveyor);
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy replies(&broker, &DeviceCommandBroker::ResponseForOwner);
    QVERIFY(!broker.resetConveyorPositionOrigin("ui", "conveyor0"));
    QVERIFY(broker.Submit("ui", "conveyor0", "M312 100", Origin::Manual));
    QVERIFY(broker.Submit("ui", "conveyor0", "M315 P", Origin::Manual));
    broker.HandleDeviceResponse("conveyor0", "Ok");
    broker.HandleDeviceResponse("conveyor0", "M:1 S:31.83 R:0");

    const auto first = broker.resetConveyorPositionOrigin("ui", "conveyor0");
    QVERIFY(first);
    QCOMPARE(writes.last().at(1).toString(), QString("M310 2"));
    QVERIFY(!broker.Submit("terminal", "conveyor0", "M311 80", Origin::Manual));
    broker.HandleDeviceResponse("conveyor0", "Ok");
    QCOMPARE(writes.last().at(1).toString(), QString("M310 1"));
    QVERIFY(!broker.Submit("terminal", "conveyor0", "M311 80", Origin::Manual));
    broker.HandleDeviceResponse("conveyor0", "Unknown:Gcode!");
    QCOMPARE(replies.last().at(3).toULongLong(), first);
    QCOMPARE(broker.conveyorMode("conveyor0"), 2);
    QVERIFY(broker.conveyorPositionNeedsModeChange("conveyor0"));

    const auto retry = broker.resetConveyorPositionOrigin("ui", "conveyor0");
    QVERIFY(retry);
    broker.HandleDeviceResponse("conveyor0", "Ok");
    broker.HandleDeviceResponse("conveyor0", "Ok");
    QCOMPARE(replies.last().at(3).toULongLong(), retry);
    QCOMPARE(replies.last().at(2).toString(), QString("Ok"));
    QCOMPARE(broker.conveyorMode("conveyor0"), 1);
    QVERIFY(!broker.conveyorPositionNeedsModeChange("conveyor0"));
}

void ControlPlaneTest::xConveyorEncoderUsesNativeReplies()
{
    using Origin = DeviceCommandBroker::Origin;
    DeviceCommandBroker broker;
    broker.setConveyorProfile("conveyor1", ConveyorProtocol::XConveyor);
    broker.SetDeviceRoute("encoder2", "conveyor1", 0);
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy replies(&broker, &DeviceCommandBroker::ResponseForOwner);

    QVERIFY(broker.Submit("tracking", "encoder2", "M422 C3", Origin::Tracking));
    QCOMPARE(writes.last().at(0).toString(), QString("conveyor1"));
    QCOMPARE(writes.last().at(1).toString(), QString("M317"));
    broker.HandleDeviceResponse("conveyor1", "P1:22.00");
    QCOMPARE(replies.count(), 0);
    broker.HandleDeviceResponse("conveyor1", "P0:14.25");
    QCOMPARE(replies.last().at(1).toString(), QString("encoder2"));
    QCOMPARE(replies.last().at(2).toString(), QString("P0:14.25"));

    QVERIFY(broker.Submit("ui", "encoder2", "M317 T500", Origin::Manual));
    QCOMPARE(writes.last().at(1).toString(), QString("M317 T500"));
    broker.HandleDeviceResponse("conveyor1", "P0:15.46");
    QCOMPARE(replies.count(), 1);
    broker.HandleDeviceResponse("conveyor1", "Ok");
    QVERIFY(broker.Submit("ui", "encoder2", "M317 R", Origin::Manual));
    QCOMPARE(writes.last().at(1).toString(), QString("M317 R"));
    broker.HandleDeviceResponse("conveyor1", "Ok");
    QCOMPARE(replies.count(), 3);

    // Firmware 2.1.1 adds encoder mode 3, the A/B buttons (M316 3), so the
    // configuration answer can name it.
    QVERIFY(broker.Submit("ui", "encoder2", "M318", Origin::Manual));
    QCOMPARE(writes.last().at(1).toString(), QString("M318"));
    broker.HandleDeviceResponse("conveyor1", "M:4 C:2 S:10.24 R:1 T:500");
    QCOMPARE(replies.count(), 3);
    broker.HandleDeviceResponse("conveyor1", "M:3 C:2 S:10.24 R:1 T:500");
    QCOMPARE(replies.count(), 4);
    QCOMPARE(replies.last().at(2).toString(), QString("M:3 C:2 S:10.24 R:1 T:500"));
}

void ControlPlaneTest::xConveyorVelocityStopPreservesTheSession()
{
    using Origin = DeviceCommandBroker::Origin;
    DeviceCommandBroker broker;
    broker.setConveyorProfile("conveyor0", ConveyorProtocol::XConveyor);
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QVERIFY(broker.Submit("ui", "conveyor0", "M310 2", Origin::Manual));
    broker.HandleDeviceResponse("conveyor0", "Ok");
    QVERIFY(!broker.Submit("ui", "conveyor0", "M312 45", Origin::Manual));

    QVERIFY(broker.Submit("ui", "conveyor0", "M311 -50", Origin::Manual));
    QVERIFY(broker.Submit("ui", "conveyor0", "M311 0", Origin::Manual));
    QCOMPARE(writes.count(), 2);
    broker.HandleDeviceResponse("conveyor0", "Ok");
    QCOMPARE(writes.last().at(1).toString(), QString("M311 0"));
    broker.HandleDeviceResponse("conveyor0", "Ok");
    QVERIFY(broker.Submit("ui", "conveyor0", "M311 50", Origin::Manual));
}

QTEST_MAIN(ControlPlaneTest)
namespace {
bool lastWriteIs(const QSignalSpy& writes, const QString& command)
{
    return !writes.isEmpty() && writes.last().at(1).toString() == command;
}
}

void ControlPlaneTest::lockedRobotResyncsWithoutReconnect()
{
    using Origin = DeviceCommandBroker::Origin;
    DeviceCommandBroker broker;
    broker.RegisterDevice("robot0");
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);
    QSignalSpy resynced(&broker, &DeviceCommandBroker::CommunicationResynced);

    // A stop leaves a move in flight: its late Ok must not reach new work.
    QVERIFY(broker.Submit("manual/ui", "robot0", "G01 X10", Origin::Manual));
    QVERIFY(broker.Submit("manual/ui", "robot0", "M410", Origin::Manual));
    QVERIFY(broker.needsReconnect("robot0"));
    QVERIFY(broker.isResyncing("robot0"));
    QCOMPARE(broker.Submit("manual/ui", "robot0", "G01 X20", Origin::Manual), quint64(0));

    QTRY_VERIFY(lastWriteIs(writes, "DeltaState"));
    broker.HandleDeviceResponse("robot0", "Running");
    writes.clear();
    QTRY_VERIFY(lastWriteIs(writes, "DeltaState"));
    broker.HandleDeviceResponse("robot0", "Ok"); // the stopped move's late reply
    broker.HandleDeviceResponse("robot0", "Free");
    QTRY_VERIFY(!broker.needsReconnect("robot0"));
    QVERIFY(!broker.isResyncing("robot0"));
    QCOMPARE(resynced.size(), 1);

    responses.clear();
    QVERIFY(broker.Submit("manual/ui", "robot0", "G01 X20", Origin::Manual));
    QVERIFY(responses.isEmpty());
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(responses.size(), 1);
    QCOMPARE(responses.first().at(2).toString(), QString("Ok"));
}

void ControlPlaneTest::resyncWaitsForQuietAfterFree()
{
    DeviceCommandBroker broker;
    broker.RegisterDevice("robot0");
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    broker.RequestControlledStop("Operator pressed Stop");
    writes.clear();
    QTRY_VERIFY(lastWriteIs(writes, "DeltaState"));
    broker.HandleDeviceResponse("robot0", "Free");
    // A reply after Free means more may follow: ask again.
    broker.HandleDeviceResponse("robot0", "Ok");
    writes.clear();
    QTRY_VERIFY(lastWriteIs(writes, "DeltaState"));
    QVERIFY(broker.needsReconnect("robot0"));
    broker.HandleDeviceResponse("robot0", "Free");
    QTRY_VERIFY(!broker.needsReconnect("robot0"));
}

void ControlPlaneTest::resyncGivesUpWhenTheRobotIsSilent()
{
    DeviceCommandBroker broker;
    broker.RegisterDevice("robot0");
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy reconnect(&broker, &DeviceCommandBroker::ReconnectRequiredChanged);
    broker.RequestControlledStop("Operator pressed Stop");
    reconnect.clear();
    QTRY_VERIFY_WITH_TIMEOUT(!broker.isResyncing("robot0"), 10000);
    QVERIFY(broker.needsReconnect("robot0"));
    QVERIFY(!reconnect.isEmpty());
    int asked = 0;
    for (const auto& write : writes)
        asked += write.at(1).toString() == "DeltaState";
    QCOMPARE(asked, 3);

    QSignalSpy rejected(&broker, &DeviceCommandBroker::CommandRejected);
    QCOMPARE(broker.Submit("manual/ui", "robot0", "G01 X1", DeviceCommandBroker::Origin::Manual), quint64(0));
    QVERIFY(rejected.last().at(3).toString().contains("did not answer DeltaState"));
    // Reconnecting still clears it.
    QVERIFY(broker.ResetDeviceCommunication("robot0"));
    QVERIFY(!broker.needsReconnect("robot0"));
}

void ControlPlaneTest::resyncStopsWhenTheTransportCloses()
{
    DeviceCommandBroker broker;
    broker.RegisterDevice("robot0");
    broker.RequestControlledStop("Operator pressed Stop");
    QVERIFY(broker.isResyncing("robot0"));
    broker.HandleDeviceUnavailable("robot0", "Device is not connected");
    QVERIFY(!broker.isResyncing("robot0"));
    QVERIFY(broker.needsReconnect("robot0"));
    // Other devices are not checked: their protocols have no state query.
    broker.RegisterDevice("conveyor0");
    broker.RequestControlledStop("Operator pressed Stop");
    QVERIFY(!broker.isResyncing("conveyor0"));
    QVERIFY(broker.needsReconnect("conveyor0"));
}

void ControlPlaneTest::overdueMoveWaitsWhileTheRobotIsBusy()
{
    using Origin = DeviceCommandBroker::Origin;
    DeviceCommandBroker broker;
    broker.setRobotStateQuery("robot0", true);
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);
    QSignalSpy timedOut(&broker, &DeviceCommandBroker::CommandTimedOut);
    QVERIFY(broker.Submit("manual/ui", "robot0", "G01 X100 F10", Origin::Manual, true, 100));
    QTRY_VERIFY(lastWriteIs(writes, "DeltaState"));
    broker.HandleDeviceResponse("robot0", "Running");
    QVERIFY(broker.hasActiveCommand("robot0"));
    writes.clear();
    QTRY_VERIFY(lastWriteIs(writes, "DeltaState")); // asked again after the grace
    broker.HandleDeviceResponse("robot0", "AlmostDone");
    QVERIFY(responses.isEmpty());
    broker.HandleDeviceResponse("robot0", "Ok");
    QCOMPARE(responses.size(), 1);
    QCOMPARE(responses.first().at(2).toString(), QString("Ok"));
    QVERIFY(timedOut.isEmpty());
    QVERIFY(!broker.needsReconnect("robot0"));

    // Robots without the state query keep the plain timeout.
    DeviceCommandBroker plain;
    QSignalSpy plainTimeout(&plain, &DeviceCommandBroker::CommandTimedOut);
    QVERIFY(plain.Submit("manual/ui", "robot0", "G01 X100 F10", Origin::Manual, true, 100));
    QTRY_COMPARE(plainTimeout.size(), 1);
}

void ControlPlaneTest::overdueMoveOnIdleRobotTimesOut()
{
    using Origin = DeviceCommandBroker::Origin;
    DeviceCommandBroker broker;
    broker.setRobotStateQuery("robot0", true);
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy timedOut(&broker, &DeviceCommandBroker::CommandTimedOut);
    QVERIFY(broker.Submit("manual/ui", "robot0", "G01 X100", Origin::Manual, true, 100));
    QTRY_VERIFY(lastWriteIs(writes, "DeltaState"));
    broker.HandleDeviceResponse("robot0", "Free"); // idle without an Ok: the reply was lost
    QTRY_COMPARE(timedOut.size(), 1);
    QVERIFY(broker.needsReconnect("robot0"));
    QVERIFY(broker.isResyncing("robot0"));

    // No answer at all also times out, one second later.
    DeviceCommandBroker silent;
    silent.setRobotStateQuery("robot0", true);
    QSignalSpy silentTimeout(&silent, &DeviceCommandBroker::CommandTimedOut);
    QVERIFY(silent.Submit("manual/ui", "robot0", "G01 X100", Origin::Manual, true, 100));
    QTRY_COMPARE(silentTimeout.size(), 1);
}

void ControlPlaneTest::lateStateReplyCannotCompleteTheNextCommand()
{
    using Origin = DeviceCommandBroker::Origin;
    DeviceCommandBroker broker;
    broker.setRobotStateQuery("robot0", true);
    QSignalSpy writes(&broker, &DeviceCommandBroker::DispatchCommand);
    QSignalSpy responses(&broker, &DeviceCommandBroker::ResponseForOwner);
    QVERIFY(broker.Submit("manual/ui", "robot0", "G01 X100", Origin::Manual, true, 100));
    QTRY_VERIFY(lastWriteIs(writes, "DeltaState"));
    broker.HandleDeviceResponse("robot0", "Ok"); // the move ends before the state reply
    QCOMPARE(responses.size(), 1);
    // A custom query accepts any reply; the late state answer is not it.
    QVERIFY(broker.Submit("manual/ui", "robot0", "TempState", Origin::Manual));
    broker.HandleDeviceResponse("robot0", "Done");
    QCOMPARE(responses.size(), 1);
    broker.HandleDeviceResponse("robot0", "T:25");
    QCOMPARE(responses.size(), 2);
    QCOMPARE(responses.last().at(2).toString(), QString("T:25"));
}

#include "tst_control_plane.moc"
