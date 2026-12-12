#include <QtTest>
#include <cmath>
#include <future>

#include "TrackingManager.h"
#include "CellCalibration.h"
#include "DetectorMapping.h"
#include "MonotonicSampleClock.h"

class TrackingClaimTest : public QObject
{
    Q_OBJECT

private slots:
    void sceneDirectionChangesOnlyFutureMotion();
    void measuredBeltCombinesDirectionAndEncoderPolarity();
    void cameraMotionUsesCommonTranslationAcrossObjects();
    void cameraMotionRejectsJitterInTwoObjectPasses();
    void encoderProbePredictsReverseTravelOnAnAngledBelt();
    void encoderProbeComparesAgainstLaterSamplesWhenSpeedChanges();
    void encoderProbeRejectsAmbiguousFramesAndWideOrMissingSamples();
    void encoderProbeUsesThePeriodicTrackingPathWithoutExtraDeviceCommands();
    void claimsDownstreamObjectMatchingType();
    void concurrentWorkersCannotClaimSameObject();
    void detectionRefreshPreservesClaimAndPickedState();
    void nearbyDetectionsKeepDistinctUIDs();
    void managerClaimsAcrossTrackingThreadAndPublishesResult();
    void correlatedClaimsReturnSnapshotWithoutPublishingTarget();
    void correlatedEncoderUpdatesKeepRequestIdsAcrossLegacyReplies();
    void correlatedAreaQueryReturnsSnapshotWithoutPublishingTarget();
    void staleTrackingDoesNotIssueNewClaim();
    void staleEncoderDoesNotIssueNewClaim();
    void encoderDisconnectRejectsPendingReadAndKeepsTrackingUnready();
    void newTracksRequireConfirmation();
    void removedObjectSuppressesRedetectionWhileItMoves();
    void rectangleAndPoseCorrectionRespectOwnership();
    void directedPoseSurvivesMappingTrackingAndPickOffset();
    void globalAssignmentIsIndependentOfDetectionOrder();
    void unbalancedFramesPreserveTheMatchingUidAndClaim();
    void invalidAndExcessiveCostPairsRemainUnmatched();
    void clearingTracksPublishesOneConsistentChange();
    void labelJitterPreservesUidAndUsesTypeHysteresis();
    void missedFramesExpireOnlyUnclaimedTracks();
    void staleRecoveryDropsUnclaimedGhosts();
    void expiredLeaseRejectsCompletion();
    void frameCommitUsesMatchingEncoderSamples();
    void encoderKeepsTracksMovingWhileVisionIsStale();
    void exactFrameMetadataCannotCrossPair();
    void wrongVisionRequestIsRejected();
    void realtimePublicationIsThrottledWithoutStaleInternalPose();
    void boundedFrameQueueRejectsOverload();
    void syntheticEncoderStressKeepsPublicationBounded();
    void virtualEncoderFollowsTrackingThread();
};

namespace {
constexpr qint64 probeMs = 1000000;
}

void TrackingClaimTest::encoderProbePredictsReverseTravelOnAnAngledBelt()
{
    EncoderPickProbe probe(1, 100, 100);
    for (int t : {100, 150, 200})
        QVERIFY(probe.addSample(t * probeMs, (200 - t) * 0.1).isEmpty());
    QVERIFY(probe.observe(17, 175 * probeMs, 210 * probeMs, 1, {30, 40}, {0.6, 0.8}).isEmpty());
    QVERIFY(probe.addSample(275 * probeMs, -7.5).isEmpty());
    const auto rows = probe.addSample(325 * probeMs, -12.5);
    QCOMPARE(rows.size(), 1);
    const auto& row = rows.constFirst();
    QCOMPARE(row.frameId, quint64(17));
    QCOMPARE(row.contactNs, 310 * probeMs);
    QCOMPARE(row.speedMmPerSec, -100.0);
    QCOMPARE(row.status, QStringLiteral("COMPARED_WITH_ENCODER"));
    QCOMPARE(row.captureGapNs, 50 * probeMs);
    QCOMPARE(row.contactGapNs, 50 * probeMs);
    QVERIFY(row.predicted && row.encoderAtContact);
    QVERIFY(qAbs(row.predicted->x() - 21.9) < 0.001);
    QVERIFY(qAbs(row.predicted->y() - 29.2) < 0.001);
    QVERIFY(row.xyErrorMm < 0.001);
    QCOMPARE(probe.csvFields(row).count(','), EncoderPickProbe::csvHeader().count(','));
}

void TrackingClaimTest::encoderProbeComparesAgainstLaterSamplesWhenSpeedChanges()
{
    EncoderPickProbe probe(1, 100, 100);
    for (int t : {100, 150, 200})
        probe.addSample(t * probeMs, (t - 100) * 0.1);
    QVERIFY(probe.observe(18, 175 * probeMs, 200 * probeMs, 1, {10, 20}, {1, 0}).isEmpty());
    QVERIFY(probe.addSample(270 * probeMs, 24).isEmpty());
    const auto rows = probe.addSample(330 * probeMs, 40);
    QCOMPARE(rows.size(), 1);
    const auto& row = rows.constFirst();
    QCOMPARE(row.status, QStringLiteral("COMPARED_WITH_ENCODER"));
    QVERIFY(row.predicted && row.encoderAtContact);
    QCOMPARE(*row.predicted, QPointF(22.5, 20));
    QCOMPARE(*row.encoderAtContact, QPointF(34.5, 20));
    QCOMPARE(row.alongErrorMm, 12.0);
    QCOMPARE(row.xyErrorMm, 12.0);
}

void TrackingClaimTest::encoderProbeRejectsAmbiguousFramesAndWideOrMissingSamples()
{
    EncoderPickProbe probe(1, 75, 75);
    for (int t : {100, 150, 200})
        probe.addSample(t * probeMs, t * 0.1);
    QVERIFY(probe.observe(1, 150 * probeMs, 200 * probeMs, 0, {}, {1, 0}).isEmpty());
    QCOMPARE(probe.observe(2, 150 * probeMs, 200 * probeMs, 2, {}, {1, 0}).first().status,
             QStringLiteral("MULTIPLE_PARTS"));
    QCOMPARE(probe.observe(3, 90 * probeMs, 200 * probeMs, 1, {}, {1, 0}).first().status,
             QStringLiteral("NO_CAPTURE_BRACKET"));
    QVERIFY(probe.observe(4, 150 * probeMs, 200 * probeMs, 1, {}, {1, 0}).isEmpty());
    const auto missed = probe.addSample(340 * probeMs, 34);
    QCOMPARE(missed.size(), 1);
    QCOMPARE(missed.first().status, QStringLiteral("NO_CONTACT_BRACKET"));
    QVERIFY(missed.first().predicted);
    QVERIFY(!missed.first().encoderAtContact);
    QVERIFY(!std::isfinite(missed.first().xyErrorMm));
    probe.addSample(390 * probeMs, 39);
    probe.addSample(440 * probeMs, 44);
    QVERIFY(probe.observe(5, 405 * probeMs, 440 * probeMs, 1, {}, {1, 0}).isEmpty());
    QVERIFY(probe.settle(580 * probeMs).isEmpty());
    const auto timedOut = probe.settle(590 * probeMs);
    QCOMPARE(timedOut.size(), 1);
    QCOMPARE(timedOut.first().status, QStringLiteral("CONTACT_SAMPLE_TIMEOUT"));
}

void TrackingClaimTest::encoderProbeUsesThePeriodicTrackingPathWithoutExtraDeviceCommands()
{
    Tracking tracking;
    tracking.SetLegacyDirection({1, 0, 0});
    QSignalSpy commands(&tracking, &Tracking::SendGcodeRequest);
    QSignalSpy rows(&tracking, &Tracking::EncoderPickProbeRow);
    QSignalSpy finished(&tracking, &Tracking::EncoderPickProbeFinished);
    tracking.StartEncoderPickProbe(9, 20, 500);

    const auto base = monotonicSampleTimeNs();
    tracking.OnReceiveEncoderPositionTimed(0, base);
    tracking.SaveCapturePosition(42, 0);
    tracking.OnReceiveEncoderPositionTimed(4, base + 40 * probeMs);
    QTest::qWait(90);
    tracking.UpdateTrackedObjectsForFrame({{-1, 1, {10, 20, 0}, 10, 8, 0}},
                                          42, 0, base + 20 * probeMs);
    tracking.OnReceiveEncoderPositionTimed(8, base + 80 * probeMs);
    QCOMPARE(tracking.LastCommittedFrameId(), quint64(42));
    QVERIFY(rows.isEmpty());
    const auto after = monotonicSampleTimeNs() + 40 * probeMs;
    tracking.OnReceiveEncoderPositionTimed(float(double(after - base) / (10 * probeMs)), after);
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.first().at(0).toULongLong(), quint64(9));
    QCOMPARE(rows.first().at(2).toString(), QStringLiteral("COMPARED_WITH_ENCODER"));
    QVERIFY(rows.first().at(3).toDouble() < 0.001);
    tracking.StopEncoderPickProbe(9);
    QCOMPARE(finished.size(), 1);
    QCOMPARE(finished.first().at(1).toString(), QStringLiteral("STOPPED"));
    // These are the pre-existing capture and detect reads. The probe neither
    // requests extra reads nor emits motion, vacuum or conveyor commands.
    QCOMPARE(commands.size(), 2);
    for (const auto& command : commands) {
        QCOMPARE(command.at(0).toString(), QStringLiteral("encoder0"));
        QCOMPARE(command.at(1).toString(), QStringLiteral("M317"));
    }
    const auto objects = tracking.getTrackedObjectsCopy();
    for (const auto& object : objects) {
        QVERIFY(object.claimOwner.isEmpty());
        QVERIFY(!object.isPicked);
    }
}

void TrackingClaimTest::cameraMotionUsesCommonTranslationAcrossObjects()
{
    CameraMotionEstimator motion;
    const auto objects = [](QVector3D travel) {
        return QVector<ObjectInfo>{
            {-1, 1, travel + QVector3D(10, 15, 0), 10, 14, 90},
            {-1, 1, travel + QVector3D(35, 10, 0), 14, 10, 0},
            {-1, 1, travel + QVector3D(41, 33, 0), 10, 14, 45},
            {-1, 2, QVector3D(8, 44, 0), 8, 8, 0}
        };
    };
    QVERIFY(!motion.update(100000000, objects({})).ready);
    QVERIFY(!motion.update(200000000, objects({-9, 12, 0})).ready);
    auto reordered = objects({-18, 24, 0});
    std::reverse(reordered.begin(), reordered.end());
    const auto moved = motion.update(300000000, reordered);
    QVERIFY(moved.ready);
    QCOMPARE(moved.matches, 3);
    QCOMPARE(moved.travel, QPointF(-9, 12));
    QVERIFY(!moved.speedValid);
    const auto measured = motion.update(400000000, objects({-27, 36, 0}));
    QVERIFY(measured.speedValid);
    QCOMPARE(measured.velocity, QPointF(-90, 120));

    motion.reset();
    QVERIFY(!motion.update(100000000, objects({})).ready);
    QVERIFY(!motion.update(200000000, objects({})).ready);
    QVERIFY(motion.update(300000000, objects({})).ready);
    const auto stopped = motion.update(400000000, objects({}));
    QVERIFY(stopped.ready);
    QVERIFY(stopped.speedValid);
    QCOMPARE(stopped.velocity, QPointF());
    QVERIFY(!motion.update(1800000000, objects({})).ready);
}

void TrackingClaimTest::cameraMotionRejectsJitterInTwoObjectPasses()
{
    CameraMotionEstimator motion;
    const QPointF target(-164., 3.);
    qint64 elapsedMs = 0;
    CameraMotionEstimator::Sample last;
    int measured = 0;
    for (int frame = 0; frame < 50; ++frame) {
        elapsedMs += frame % 6 == 0 ? 66 : frame % 2 ? 28 : 38;
        const QPointF actual = target * (elapsedMs / 1000.);
        const QPointF jitter(frame == 24 ? 5. : frame % 2 ? .7 : -.7,
                             frame % 3 == 0 ? .6 : -.3);
        QVector<ObjectInfo> objects{
            {-1, 1, QVector3D(actual + jitter + QPointF(60, 12)), 20, 20, 15},
            {-1, 1, QVector3D(actual + jitter + QPointF(18, 43)), 20, 20, 42}
        };
        if (frame == 12 || frame == 35)
            objects.clear();
        const auto sample = motion.update(elapsedMs * 1000000, objects);
        if (elapsedMs < 420 || !sample.speedValid)
            continue;
        ++measured;
        QVERIFY(QLineF(sample.velocity, target).length() < 4.);
        last = sample;
    }
    QVERIFY(measured >= 30);
    QVERIFY(last.moving);
    QVERIFY(QLineF(last.passVelocity, target).length() < 2.);
}

void TrackingClaimTest::measuredBeltCombinesDirectionAndEncoderPolarity()
{
    const QVector3D a(20, 30, -280), b(80, 110, -280);
    const auto measured = CellCalibration::measureBelt(a, b, 1500, 1000);
    QCOMPARE(measured.travelMm, 100.0);
    QCOMPARE(measured.mmPerRawUnit, -0.2);
    QVERIFY((measured.travel(-750) - QVector3D(90, 120, 0)).length() < 1e-4);
    QCOMPARE(CellCalibration::measureBelt(a, a, 0, 50).travelMm, 0.0);
    QCOMPARE(CellCalibration::measureBelt(a, b, 50, 50).mmPerRawUnit, 0.0);

    const QString project = QStringLiteral("tracking_belt_test");
    VariableManager::instance().updateBatchScoped(project, {
        {"encoder1.Calibration.IsValid", true},
        {"encoder1.Calibration.Scale", 0.2},
        {"encoder1.Calibration.RawReference", 1500}
    });
    Tracking tracking;
    tracking.ProjectName = project;
    tracking.SetEncoderName(QStringLiteral("encoder1"));
    tracking.SetMeasuredBelt(true, measured.direction, true);
    tracking.StartRealtimeMonitor();
    TrackingManager manager;
    manager.ProjectName = project;
    manager.Trackings.append(&tracking);
    // A non-zero first reading sets the baseline instead of shifting stored positions.
    tracking.AddObjectDirectly(ObjectInfo(-1, 2, a, 10, 10, 35));
    manager.SetEncoderPosition(1, 1250);
    QTRY_COMPARE(tracking.RealtimeSnapshot().value("EncoderSamples").toInt(), 1);
    const auto first = tracking.getTrackedObjectsCopy().first();
    QCOMPARE(first.center, a);
    manager.SetEncoderPosition(0, 999);
    manager.SetEncoderPosition(1, 750);
    QTRY_COMPARE(tracking.RealtimeSnapshot().value("EncoderSamples").toInt(), 2);
    const auto moved = tracking.getTrackedObjectsCopy().first();
    QCOMPARE(moved.center, b);
    QCOMPARE(moved.uid, first.uid);
    QCOMPARE(moved.angle, first.angle);
    QTRY_COMPARE(VariableManager::instance().getVarScoped(project, "#Objects.0.Y").toFloat(), b.y());
    manager.SetEncoderPosition(1, 1000);
    QTRY_COMPARE(tracking.getTrackedObjectsCopy().first().center, QVector3D(50, 70, -280));

    VariableManager::instance().updateVarScoped(project, "encoder1.Calibration.Scale", 0.4);
    manager.ReloadEncoderCalibration(1);
    QTRY_VERIFY(tracking.getTrackedObjectsCopy().isEmpty());
    tracking.SetMeasuredBelt(true, {}, false);
    QCOMPARE(tracking.HealthStatus(), QStringLiteral("BELT_CALIBRATION_REQUIRED"));
    QSignalSpy rejected(&tracking, &Tracking::DetectionFrameRejected);
    tracking.SaveCapturePosition(77, 100);
    QCOMPARE(rejected.size(), 1);
}

void TrackingClaimTest::sceneDirectionChangesOnlyFutureMotion()
{
    Tracking tracking;
    tracking.VelocityVector = QVector3D(1,0,0);
    tracking.OnReceiveEncoderPosition(100);
    tracking.AddObjectDirectly(ObjectInfo(-1,0,QVector3D(20,10,0),10,10,35));
    tracking.SaveCapturePosition(21,8);
    QSignalSpy rejected(&tracking,&Tracking::DetectionFrameRejected);
    tracking.SetSceneDirection({0,1,0});
    QCOMPARE(rejected.size(),1);
    const auto original=tracking.getTrackedObjectsCopy().first();
    QCOMPARE(original.center,QVector3D(20,10,0));
    tracking.OnReceiveEncoderPosition(110);
    const auto moved=tracking.getTrackedObjectsCopy().first();
    QCOMPARE(moved.center,QVector3D(20,20,0));
    QCOMPARE(moved.uid,original.uid);
    QCOMPARE(moved.angle,original.angle);
    tracking.SetSceneDirection({});
    tracking.OnReceiveEncoderPosition(120);
    QCOMPARE(tracking.getTrackedObjectsCopy().first().center,QVector3D(30,20,0));
}

void TrackingClaimTest::encoderDisconnectRejectsPendingReadAndKeepsTrackingUnready()
{
    Tracking tracking;
    tracking.AddObjectDirectly(ObjectInfo(-1, 0, QVector3D(20, 5, 0), 10, 20, 0));
    tracking.OnReceiveEncoderPosition(20);
    QCOMPARE(tracking.HealthStatus(), QString("READY"));
    QSignalSpy completion(&tracking, &Tracking::CorrelatedUpdateTrackingDone);
    tracking.ReadEncoderCorrelated(42);
    tracking.OnEncoderUnavailable();
    QCOMPARE(completion.size(), 1);
    QCOMPARE(completion.first().at(1).toULongLong(), quint64(42));
    QCOMPARE(completion.first().at(2).toString(), QString("TrackingFault:ENCODER_UNAVAILABLE"));
    tracking.AddObjectDirectly(ObjectInfo(-1, 0, QVector3D(30, 5, 0), 10, 20, 0));
    QCOMPARE(tracking.HealthStatus(), QString("ENCODER_NOT_READY"));
    QVERIFY(!tracking.ClaimObject("robot0", 0, 100, 0, 10, -1, 5000).value("Found").toBool());
    tracking.OnReceiveEncoderPosition(21);
    QCOMPARE(tracking.HealthStatus(), QString("READY"));
}

void TrackingClaimTest::claimsDownstreamObjectMatchingType()
{
    Tracking tracking;
    tracking.VelocityVector = QVector3D(1, 0, 0);
    tracking.AddObjectDirectly(ObjectInfo(-1, 1, QVector3D(20, 5, 0), 10, 20, 0));
    tracking.AddObjectDirectly(ObjectInfo(-1, 2, QVector3D(80, 5, 0), 10, 20, 0));
    tracking.AddObjectDirectly(ObjectInfo(-1, 1, QVector3D(60, 5, 0), 10, 20, 0));

    const QVariantMap first = tracking.ClaimObject("robot0", 0, 100, 0, 10, 1, 5000);
    QVERIFY(first.value("Found").toBool());
    QCOMPARE(first.value("UID").toInt(), 2);
    QCOMPARE(first.value("Type").toInt(), 1);

    const QVariantMap second = tracking.ClaimObject("robot1", 0, 100, 0, 10, 1, 5000);
    QVERIFY(second.value("Found").toBool());
    QCOMPARE(second.value("UID").toInt(), 0);

    const QVariantMap retry = tracking.ClaimObject("robot0", 0, 100, 0, 10, 1, 5000);
    QCOMPARE(retry.value("UID").toInt(), 2);

    const QVariantMap secondClaimForSameOwner =
        tracking.ClaimObject("robot0", 0, 30, 0, 10, 1, 5000);
    QVERIFY(!secondClaimForSameOwner.value("Found").toBool());
}

void TrackingClaimTest::concurrentWorkersCannotClaimSameObject()
{
    Tracking tracking;
    tracking.AddObjectDirectly(ObjectInfo(-1, 7, QVector3D(50, 5, 0), 10, 20, 0));

    std::promise<void> startPromise;
    std::shared_future<void> start = startPromise.get_future().share();
    auto claim = [&tracking, start](const QString& owner) {
        start.wait();
        return tracking.ClaimObject(owner, 0, 100, 0, 10, -1, 5000);
    };

    auto robot0 = std::async(std::launch::async, claim, QString("robot0"));
    auto robot1 = std::async(std::launch::async, claim, QString("robot1"));
    startPromise.set_value();

    const QVariantMap result0 = robot0.get();
    const QVariantMap result1 = robot1.get();
    QCOMPARE(result0.value("Found").toBool() + result1.value("Found").toBool(), 1);
}

void TrackingClaimTest::detectionRefreshPreservesClaimAndPickedState()
{
    Tracking tracking;
    tracking.DistanceThreshold = 20;
    tracking.AddObjectDirectly(ObjectInfo(-1, 3, QVector3D(10, 10, 0), 10, 20, 5));

    QVariantMap claimed = tracking.ClaimObject("robot0", 0, 100, 0, 100, -1, 5000);
    QVERIFY(claimed.value("Found").toBool());
    const int uid = claimed.value("UID").toInt();

    QVector<ObjectInfo> refreshed;
    refreshed.append(ObjectInfo(-1, 3, QVector3D(11, 10, 0), 10, 20, 6));
    tracking.UpdateTrackedObjects(refreshed, tracking.ListName);
    tracking.UpdateTrackedObjectOffsets(QVector3D());

    QVector<ObjectInfo> snapshot = tracking.getTrackedObjectsCopy();
    QCOMPARE(snapshot.size(), 1);
    QCOMPARE(snapshot.first().claimOwner, QString("robot0"));
    QVERIFY(!snapshot.first().isPicked);

    QVERIFY(tracking.CompleteObject(uid, "robot0"));
    tracking.UpdateTrackedObjects(refreshed, tracking.ListName);
    tracking.UpdateTrackedObjectOffsets(QVector3D());

    snapshot = tracking.getTrackedObjectsCopy();
    QCOMPARE(snapshot.size(), 1);
    QVERIFY(snapshot.first().isPicked);
    QVERIFY(snapshot.first().claimOwner.isEmpty());
}

void TrackingClaimTest::nearbyDetectionsKeepDistinctUIDs()
{
    Tracking tracking;
    tracking.IoUThreshold = 0;
    tracking.DistanceThreshold = 20;
    tracking.AddObjectDirectly(ObjectInfo(-1, 4, QVector3D(0, 0, 0), 10, 10, 0));
    tracking.AddObjectDirectly(ObjectInfo(-1, 4, QVector3D(8, 0, 0), 10, 10, 0));

    QVector<ObjectInfo> refreshed;
    refreshed.append(ObjectInfo(-1, 4, QVector3D(1, 0, 0), 10, 10, 0));
    refreshed.append(ObjectInfo(-1, 4, QVector3D(9, 0, 0), 10, 10, 0));
    tracking.UpdateTrackedObjects(refreshed, tracking.ListName);
    tracking.UpdateTrackedObjectOffsets(QVector3D());

    const QVector<ObjectInfo> snapshot = tracking.getTrackedObjectsCopy();
    QCOMPARE(snapshot.size(), 2);
    QCOMPARE(snapshot.at(0).center.x(), 1.0f);
    QCOMPARE(snapshot.at(1).center.x(), 9.0f);
}

void TrackingClaimTest::managerClaimsAcrossTrackingThreadAndPublishesResult()
{
    TrackingManager manager;
    manager.ProjectName = "claim_test_project";
    QSignalSpy responseSpy(&manager, &TrackingManager::GotResponse);

    QThread trackingThread;
    Tracking* tracking = new Tracking;
    ObjectInfo detected(-1, 9, QVector3D(25, 25, 0), 10, 10, 0);
    detected.confidence = 0.91;
    detected.label = QStringLiteral("part-a");
    detected.externalId = QStringLiteral("camera-42");
    tracking->AddObjectDirectly(detected);
    tracking->MoveToThread(&trackingThread);
    manager.Trackings.append(tracking);
    trackingThread.start();

    manager.ClaimObject(0, "Target", "robot0", 0, 50, 0, 50, 9, 5000);

    QCOMPARE(responseSpy.size(), 1);
    QCOMPARE(responseSpy.first().at(0).toString(), QString("tracking0:robot0"));
    QCOMPARE(responseSpy.first().at(1).toString(), QString("Claimed"));

    QVERIFY(VariableManager::instance().getVar("claim_test_project.Target.Found").toBool());
    QCOMPARE(VariableManager::instance().getVar("claim_test_project.Target.UID").toInt(), 0);
    QCOMPARE(VariableManager::instance().getVar("claim_test_project.Target.Type").toInt(), 9);
    QCOMPARE(VariableManager::instance().getVar("claim_test_project.Target.Confidence").toDouble(), 0.91);
    QCOMPARE(VariableManager::instance().getVar("claim_test_project.Target.Label").toString(),
             QStringLiteral("part-a"));
    QCOMPARE(VariableManager::instance().getVar("claim_test_project.Target.ExternalId").toString(),
             QStringLiteral("camera-42"));

    QMetaObject::invokeMethod(tracking, "deleteLater", Qt::QueuedConnection);
    trackingThread.quit();
    QVERIFY(trackingThread.wait(2000));
}

void TrackingClaimTest::correlatedClaimsReturnSnapshotWithoutPublishingTarget()
{
    TrackingManager manager;
    manager.ProjectName = "correlated_claim_project";
    Tracking tracking;
    tracking.AddObjectDirectly(ObjectInfo(-1, 9, QVector3D(25, 25, 0), 10, 10, 0));
    manager.Trackings.append(&tracking);
    QSignalSpy replies(&manager, &TrackingManager::TrackingResponse);
    QSignalSpy legacy(&manager, &TrackingManager::GotResponse);
    VariableManager::instance().updateVarScoped(manager.ProjectName, "Target.UID", 999);

    manager.ClaimObjectCorrelated(501, 0, "Target", "robot0", 0, 50, 0, 50, 9, 5000);
    QCOMPARE(replies.size(), 1);
    QCOMPARE(replies.first().at(0).toULongLong(), quint64(501));
    QCOMPARE(replies.first().at(1).toString(), QString("tracking0:robot0"));
    QCOMPARE(replies.first().at(2).toString(), QString("Claimed"));
    const auto result = replies.first().at(3).toMap();
    QVERIFY(result.value("Found").toBool());
    QCOMPARE(result.value("ClaimOwner").toString(), QString("robot0"));
    const int uid = result.value("UID").toInt();
    QCOMPARE(VariableManager::instance().getVarScoped(manager.ProjectName, "Target.UID").toInt(), 999);
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(manager.ProjectName, "Target.Found"));
    QCOMPARE(legacy.size(), 0);

    manager.ReleaseObjectCorrelated(502, 0, uid, "wrong-owner");
    QCOMPARE(replies.last().at(0).toULongLong(), quint64(502));
    QCOMPARE(replies.last().at(2).toString(), QString("ReleaseRejected"));
    manager.ReleaseObjectCorrelated(503, 0, uid, "robot0");
    QCOMPARE(replies.last().at(2).toString(), QString("Released"));
    manager.ClaimObjectCorrelated(504, 0, "Target", "robot0", 0, 50, 0, 50, 9, 5000);
    QCOMPARE(replies.last().at(2).toString(), QString("Claimed"));
    manager.CompleteObjectCorrelated(505, 0, uid, "robot0");
    QCOMPARE(replies.last().at(0).toULongLong(), quint64(505));
    QCOMPARE(replies.last().at(2).toString(), QString("Completed"));
    QCOMPARE(VariableManager::instance().getVarScoped(manager.ProjectName, "Target.UID").toInt(), 999);
    QCOMPARE(legacy.size(), 0);
}

void TrackingClaimTest::correlatedEncoderUpdatesKeepRequestIdsAcrossLegacyReplies()
{
    TrackingManager manager;
    Tracking tracking;
    tracking.EncoderType = "X Encoder";
    tracking.ID = 0;
    manager.Trackings.append(&tracking);
    connect(&tracking, qOverload<int>(&Tracking::UpdateTrackingDone),
            &manager, qOverload<int>(&TrackingManager::OnDoneUpdateTracking));
    QSignalSpy requests(&tracking, &Tracking::SendGcodeRequest);
    QSignalSpy replies(&manager, &TrackingManager::TrackingResponse);
    QSignalSpy legacy(&manager, &TrackingManager::GotResponse);
    tracking.SetClientWaiting(true);
    tracking.ReadEncoder();
    manager.UpdateTrackingCorrelated(601, 0);
    manager.UpdateTrackingCorrelated(602, 0);
    QTRY_COMPARE(requests.size(), 3);
    tracking.OnReceiveEncoderPosition(1);
    QCOMPARE(legacy.size(), 1);
    QCOMPARE(replies.size(), 0);
    tracking.OnReceiveEncoderPosition(2);
    QCOMPARE(replies.size(), 1);
    QCOMPARE(replies.first().at(0).toULongLong(), quint64(601));
    tracking.OnReceiveEncoderPosition(3);
    QCOMPARE(replies.size(), 2);
    QCOMPARE(replies.last().at(0).toULongLong(), quint64(602));
    QCOMPARE(replies.last().at(2).toString(), QString("Done"));
    manager.UpdateTrackingCorrelated(603, 99);
    QCOMPARE(replies.last().at(0).toULongLong(), quint64(603));
    QCOMPARE(replies.last().at(2).toString(), QString("TrackingFault:TRACKING_NOT_FOUND"));
}

void TrackingClaimTest::correlatedAreaQueryReturnsSnapshotWithoutPublishingTarget()
{
    TrackingManager manager;
    manager.ProjectName = "correlated_area_project";
    Tracking tracking;
    tracking.ProjectName = manager.ProjectName;
    tracking.AddObjectDirectly(ObjectInfo(-1, 3, QVector3D(25, 15, 0), 10, 10, 0));
    tracking.AddObjectDirectly(ObjectInfo(-1, 4, QVector3D(75, 50, 0), 10, 10, 0));
    manager.Trackings.append(&tracking);
    QSignalSpy replies(&manager, &TrackingManager::TrackingResponse);
    QSignalSpy legacy(&manager, &TrackingManager::GotResponse);
    VariableManager::instance().updateVarScoped(manager.ProjectName, "Area.Count", 999);
    manager.GetObjectsInAreaCorrelated(701, 0, "Area", 0, 50, true);
    QCOMPARE(replies.size(), 1);
    QCOMPARE(replies.first().at(0).toULongLong(), quint64(701));
    QCOMPARE(replies.first().at(2).toString(), QString("Done"));
    const auto result = replies.first().at(3).toMap();
    QCOMPARE(result.value("Count").toInt(), 1);
    QCOMPARE(result.value("0.Type").toInt(), 3);
    QCOMPARE(result.value("__Objects").value<QVector<ObjectInfo>>().size(), 1);
    QCOMPARE(VariableManager::instance().getVarScoped(manager.ProjectName, "Area.Count").toInt(), 999);
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(manager.ProjectName, "Area.0.UID"));
    QCOMPARE(legacy.size(), 0);

    // Existing C++ clients retain the legacy publish-on-completion API.
    tracking.GetObjectsInArea("LegacyArea", 0, 100, true);
    QCOMPARE(VariableManager::instance().getVarScoped(manager.ProjectName, "LegacyArea.Count").toInt(), 2);
    tracking.GetObjectsInArea("LegacyArea", 0, 50, true);
    QCOMPARE(VariableManager::instance().getVarScoped(manager.ProjectName, "LegacyArea.Count").toInt(), 1);
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(manager.ProjectName, "LegacyArea.1.UID"));
}

void TrackingClaimTest::virtualEncoderFollowsTrackingThread()
{
    QThread trackingThread;
    Tracking* tracking = new Tracking;
    tracking->ID = 8;
    tracking->MoveToThread(&trackingThread);

    QCOMPARE(tracking->thread(), &trackingThread);
    QCOMPARE(tracking->VirEncoder.thread(), &trackingThread);

    int updates = 0;
    QThread* callbackThread = nullptr;
    connect(tracking, &Tracking::VirtualEncoderPositionUpdated, this,
            [&updates, &callbackThread](int id, float) {
        QCOMPARE(id, 8);
        ++updates;
        callbackThread = QThread::currentThread();
    });

    trackingThread.start();
    QVERIFY(QMetaObject::invokeMethod(
        tracking, "SetEncoderSourceType", Qt::QueuedConnection,
        Q_ARG(QString, QStringLiteral("Virtual Encoder"))));
    QVERIFY(QMetaObject::invokeMethod(
        tracking, "SetVirtualEncoderVelocity", Qt::QueuedConnection,
        Q_ARG(float, 100.0f)));
    QVERIFY(QMetaObject::invokeMethod(
        tracking, "StartVirtualEncoder", Qt::QueuedConnection, Q_ARG(int, 10)));

    QTRY_VERIFY_WITH_TIMEOUT(updates >= 2, 1000);
    QCOMPARE(callbackThread, QThread::currentThread());

    QVERIFY(QMetaObject::invokeMethod(
        tracking, [tracking]() { delete tracking; }, Qt::BlockingQueuedConnection));
    trackingThread.quit();
    QVERIFY(trackingThread.wait(2000));
}

void TrackingClaimTest::staleTrackingDoesNotIssueNewClaim()
{
    Tracking tracking;
    tracking.detectionStaleTimeoutMs = 1;
    tracking.AddObjectDirectly(ObjectInfo(-1, 5, QVector3D(10, 10, 0), 10, 10, 0));
    QTest::qWait(5);

    const QVariantMap result = tracking.ClaimObject("robot0", 0, 20, 0, 20, -1, 5000);
    QVERIFY(!result.value("Found").toBool());
}

void TrackingClaimTest::staleEncoderDoesNotIssueNewClaim()
{
    Tracking tracking;
    tracking.detectionStaleTimeoutMs = 1000;
    tracking.encoderStaleTimeoutMs = 1;
    tracking.AddObjectDirectly(ObjectInfo(-1, 5, QVector3D(10, 10, 0), 10, 10, 0));
    QTest::qWait(5);

    const QVariantMap result = tracking.ClaimObject("robot0", 0, 20, 0, 20, -1, 5000);
    QVERIFY(!result.value("Found").toBool());
}

void TrackingClaimTest::newTracksRequireConfirmation()
{
    Tracking tracking;
    tracking.minConfirmationHits = 2;
    tracking.OnReceiveEncoderPosition(0.0f);

    QVector<ObjectInfo> detections;
    detections.append(ObjectInfo(-1, 2, QVector3D(10, 10, 0), 10, 10, 0));
    tracking.UpdateTrackedObjects(detections, tracking.ListName);

    QVariantMap firstClaim = tracking.ClaimObject("robot0", 0, 20, 0, 20, 2, 5000);
    QVERIFY(!firstClaim.value("Found").toBool());
    QCOMPARE(firstClaim.value("Status").toString(), QString("READY"));
    QCOMPARE(tracking.getTrackedObjectsCopy().first().confirmed, false);

    tracking.UpdateTrackedObjects({}, tracking.ListName);
    tracking.UpdateTrackedObjects(detections, tracking.ListName);
    QVERIFY(!tracking.ClaimObject("robot0", 0, 20, 0, 20, 2, 5000).value("Found").toBool());
    tracking.UpdateTrackedObjects(detections, tracking.ListName);
    QVariantMap secondClaim = tracking.ClaimObject("robot0", 0, 20, 0, 20, 2, 5000);
    QVERIFY(secondClaim.value("Found").toBool());
    QCOMPARE(tracking.getTrackedObjectsCopy().first().confirmed, true);
}

void TrackingClaimTest::removedObjectSuppressesRedetectionWhileItMoves()
{
    Tracking tracking;
    tracking.ConfigureAdmission(1, 8);
    tracking.SetAssociationThresholds(0, 2);
    tracking.SetSceneDirection({1, 0, 0});
    tracking.OnReceiveEncoderPosition(0);
    const auto part = [](float x, int type = 2) {
        return ObjectInfo(-1, type, QVector3D(x, 10, 0), 3, 3, 15);
    };
    tracking.UpdateTrackedObjects({part(10), part(30)}, tracking.ListName);
    QCOMPARE(tracking.getTrackedObjectsCopy().size(), 2);
    const auto uid = tracking.ClaimObject("worker", 0, 20, 0, 20).value("UID").toInt();
    QVERIFY(!tracking.RemoveObject(uid, "other"));
    QVERIFY(tracking.RemoveObject(uid, "worker"));
    QCOMPARE(tracking.getTrackedObjectsCopy().size(), 1);
    tracking.OnReceiveEncoderPosition(20);
    tracking.UpdateTrackedObjects({part(34, 3), part(50)}, tracking.ListName);
    QCOMPARE(tracking.getTrackedObjectsCopy().size(), 1);
    QCOMPARE(tracking.ObjectsInRectangleSnapshot(20, 40, 0, 20, -1).value("Count").toInt(), 0);

    // Disabling the admission guard permits a distinct detection this close.
    tracking.ConfigureAdmission(1, 0);
    tracking.UpdateTrackedObjects({part(34, 3), part(50)}, tracking.ListName);
    QCOMPARE(tracking.ObjectsInRectangleSnapshot(20, 40, 0, 20, -1).value("Count").toInt(), 1);
}

void TrackingClaimTest::rectangleAndPoseCorrectionRespectOwnership()
{
    Tracking tracking;
    tracking.OnReceiveEncoderPosition(0);
    tracking.AddObjectDirectly(ObjectInfo(-1, 2, QVector3D(10, 10, 0), 4, 5, 10));
    tracking.AddObjectDirectly(ObjectInfo(-1, 2, QVector3D(10, 40, 0), 4, 5, 10));
    QCOMPARE(tracking.ObjectsInRectangleSnapshot(0, 20, 0, 20, 2).value("Count").toInt(), 1);
    QCOMPARE(tracking.ObjectsInRectangleSnapshot(0, 20, 0, 20, 1).value("Count").toInt(), 0);
    const auto claim = tracking.ClaimObject("worker", 0, 20, 0, 20, 2);
    const int uid = claim.value("UID").toInt();
    QVERIFY(claim.value("Found").toBool());
    QVERIFY(!tracking.SetObjectOffset(uid, "other", {20, 0, 0}, 15));
    QVERIFY(tracking.SetObjectOffset(uid, "worker", {20, 0, -5}, 15));
    tracking.UpdateTrackedObjects({ObjectInfo(-1, 2, QVector3D(11, 10, 0), 4, 5, 10)}, tracking.ListName);
    const auto corrected = tracking.ClaimObject("worker", 20, 40, 0, 20, 2);
    QCOMPARE(corrected.value("UID").toInt(), uid);
    QCOMPARE(corrected.value("X").toFloat(), 31.0f);
    QCOMPARE(corrected.value("Z").toFloat(), -5.0f);
    QCOMPARE(corrected.value("A").toDouble(), 25.0);
    QCOMPARE(tracking.ObjectsInRectangleSnapshot(20, 40, 0, 20, 2).value("Count").toInt(), 0);
    QVERIFY(tracking.CompleteObject(uid, "worker"));
    QVERIFY(tracking.getTrackedObjectsCopy().first().isPicked);
}

void TrackingClaimTest::directedPoseSurvivesMappingTrackingAndPickOffset()
{
    ObjectInfo pixel(-1, 0, {30, 30, 0}, 14, 20, 0);
    pixel.angleDirected = true;
    pixel.imageHeading = QLineF(18, 22, 38, 38);
    const QTransform perspective(1, 0.04, 0.003, 0.1, 1, 0.001, 2, 5, 1);
    const auto head = perspective.map(QPointF(38, -38));
    const auto tail = perspective.map(QPointF(18, -22));
    const auto expected = std::fmod(360 + qRadiansToDegrees(std::atan2(head.y() - tail.y(),
                                                                     head.x() - tail.x())), 360.0);
    auto mapped = pixel;
    QVERIFY(DetectorMapping::map(perspective, true, mapped));
    QVERIFY(qAbs(mapped.angle - expected) < 1.e-8);
    QVERIFY(mapped.angle > 180);
    pixel.imageHeading = QLineF(pixel.imageHeading.p2(), pixel.imageHeading.p1());
    QVERIFY(DetectorMapping::map(perspective, true, pixel));
    QVERIFY(qAbs(mapped.angle - pixel.angle - 180) < 1.e-8);

    Tracking tracking;
    tracking.OnReceiveEncoderPosition(0);
    tracking.AddObjectDirectly(mapped);
    tracking.UpdateTrackedObjects({mapped}, tracking.ListName);
    const auto area = tracking.ObjectsInRectangleSnapshot(-100, 100, -100, 100, 0);
    QCOMPARE(area.value("Count").toInt(), 1);
    QVERIFY(area.value("0.AngleDirected").toBool());
    QVERIFY(qAbs(area.value("0.A").toDouble() - expected) < 1.e-8);
    const auto claim = tracking.ClaimObject("worker", -100, 100, -100, 100, 0);
    QVERIFY(claim.value("Found").toBool());
    QVERIFY(claim.value("AngleDirected").toBool());
    QVERIFY(claim.value("AngleKnown").toBool());
    QVERIFY(qAbs(claim.value("A").toDouble() - expected) < 1.e-8);
    QVERIFY(tracking.SetObjectOffset(claim.value("UID").toInt(), "worker", {}, 180));
    const auto corrected = tracking.ClaimObject("worker", -100, 100, -100, 100, 0);
    QVERIFY(qAbs(corrected.value("A").toDouble() - pixel.angle) < 1.e-8);
    mapped.angleKnown = false;
    tracking.UpdateTrackedObjects({mapped}, tracking.ListName);
    QVERIFY(!tracking.ClaimObject("worker", -100, 100, -100, 100, 0).value("AngleKnown").toBool());
}

void TrackingClaimTest::globalAssignmentIsIndependentOfDetectionOrder()
{
    Tracking tracking;
    tracking.IoUThreshold = 0;
    tracking.DistanceThreshold = 20;
    tracking.AddObjectDirectly(ObjectInfo(-1, 1, QVector3D(0, 0, 0), 10, 10, 0));
    tracking.AddObjectDirectly(ObjectInfo(-1, 1, QVector3D(10, 0, 0), 10, 10, 0));

    QVector<ObjectInfo> detections;
    detections.append(ObjectInfo(-1, 1, QVector3D(6, 0, 0), 10, 10, 0));
    detections.append(ObjectInfo(-1, 1, QVector3D(11, 0, 0), 10, 10, 0));
    tracking.UpdateTrackedObjects(detections, tracking.ListName);

    const QVector<ObjectInfo> snapshot = tracking.getTrackedObjectsCopy();
    QCOMPARE(snapshot.size(), 2);
    QCOMPARE(snapshot.at(0).uid, 0);
    QCOMPARE(snapshot.at(0).center.x(), 6.0f);
    QCOMPARE(snapshot.at(1).uid, 1);
    QCOMPARE(snapshot.at(1).center.x(), 11.0f);
}

void TrackingClaimTest::unbalancedFramesPreserveTheMatchingUidAndClaim()
{
    QVector<ObjectInfo> many;
    for (int i = 0; i < 512; ++i)
        many.append(ObjectInfo(-1, 1, QVector3D(i % 32 * 20, i / 32 * 20, 0), 10, 10, 0));
    const int target = 317;
    const auto point = many.at(target).center;
    for (bool manyTracks : {true, false}) {
        Tracking tracking;
        tracking.minConfirmationHits = 1;
        tracking.IoUThreshold = 0;
        tracking.DistanceThreshold = 5;
        tracking.OnReceiveEncoderPosition(0);
        tracking.UpdateTrackedObjects(manyTracks ? many : QVector<ObjectInfo>{many.at(target)},
                                      tracking.ListName);
        const auto claim = tracking.ClaimObject("worker", point.x() - 2, point.x() + 2,
                                                point.y() - 2, point.y() + 2);
        QVERIFY(claim.value("Found").toBool());
        auto frame = manyTracks ? QVector<ObjectInfo>{many.at(target)} : many;
        frame[manyTracks ? 0 : target].center.setX(point.x() + 1);
        tracking.UpdateTrackedObjects(frame, tracking.ListName);
        const auto snapshot = tracking.getTrackedObjectsCopy();
        QCOMPARE(snapshot.size(), many.size());
        const auto& match = snapshot.at(manyTracks ? target : 0);
        QCOMPARE(match.uid, manyTracks ? target : 0);
        QCOMPARE(match.center.x(), point.x() + 1);
        QCOMPARE(match.claimOwner, QString("worker"));
        QCOMPARE(match.missedFrames, 0);
    }
}

void TrackingClaimTest::invalidAndExcessiveCostPairsRemainUnmatched()
{
    Tracking tracking;
    tracking.DistanceThreshold = 10;
    tracking.IoUThreshold = 0;
    tracking.AddObjectDirectly(ObjectInfo(-1, 1, QVector3D(0, 0, 0), 1, 1, 0));
    tracking.AddObjectDirectly(ObjectInfo(-1, 1, QVector3D(100, 0, 0), 1, 1, 0));
    tracking.UpdateTrackedObjects({ObjectInfo(-1, 1, QVector3D(2, 0, 0), 100, 100, 0),
                                   ObjectInfo(-1, 1, QVector3D(200, 0, 0), 1, 1, 0)},
                                  tracking.ListName);
    const auto snapshot = tracking.getTrackedObjectsCopy();
    QCOMPARE(snapshot.size(), 4);
    QCOMPARE(snapshot.at(0).missedFrames, 1);
    QCOMPARE(snapshot.at(1).missedFrames, 1);
    QCOMPARE(snapshot.at(2).center.x(), 2.0f);
    QCOMPARE(snapshot.at(3).center.x(), 200.0f);
}

void TrackingClaimTest::clearingTracksPublishesOneConsistentChange()
{
    Tracking tracking;
    tracking.ProjectName = "tracking_shrink_test";
    tracking.ListName = "#Objects";
    tracking.minConfirmationHits = 1;
    auto& vars = VariableManager::instance();
    const auto project = tracking.ProjectName;
    QVector<ObjectInfo> frame;
    for (int i = 0; i < 16; ++i)
        frame.append(ObjectInfo(-1, 1, QVector3D(i * 20, 0, 0), 5, 5, 0));
    tracking.UpdateTrackedObjects(frame, tracking.ListName);
    QCOMPARE(vars.getVarScoped(project, "Objects.Count").toInt(), 16);
    vars.updateVarScoped(project, "Objects.1.OperatorNote", "saved");
    vars.updateVarScoped(project, "ObjectsBackup.10.X", 99, VariableManager::Persistence::Runtime);
    vars.updateVarScoped(project + "2", "Objects.10.X", 42, VariableManager::Persistence::Runtime);
    QObject receiver;
    int notifications = 0;
    int countAtRemoval = -1;
    connect(&vars, &VariableManager::varsRemoved, &receiver, [&](const QStringList&) {
        ++notifications;
        countAtRemoval = vars.getVarScoped(project, "Objects.Count").toInt();
    });
    tracking.ClearTrackedObjects();
    QCOMPARE(notifications, 1);
    QCOMPARE(countAtRemoval, 0);
    QVERIFY(!vars.getVarScoped(project, "Objects.0.X").isValid());
    QVERIFY(!vars.getVarScoped(project, "Objects.10.X").isValid());
    QCOMPARE(vars.getVarScoped(project, "Objects.1.OperatorNote").toString(), QString("saved"));
    QCOMPARE(vars.getVarScoped(project, "ObjectsBackup.10.X").toInt(), 99);
    QCOMPARE(vars.getVarScoped(project + "2", "Objects.10.X").toInt(), 42);
    vars.clearRuntimeScoped(project);
    vars.clearRuntimeScoped(project + "2");
    vars.removeVar(project);
}

void TrackingClaimTest::labelJitterPreservesUidAndUsesTypeHysteresis()
{
    Tracking tracking;
    tracking.DistanceThreshold = 10;
    tracking.typeSwitchConfirmationHits = 3;
    tracking.AddObjectDirectly(ObjectInfo(-1, 0, QVector3D(10, 10, 0), 10, 10, 0));

    for (int frame = 0; frame < 2; ++frame) {
        QVector<ObjectInfo> detections;
        detections.append(ObjectInfo(-1, 1, QVector3D(11 + frame, 10, 0), 10, 10, 0));
        tracking.UpdateTrackedObjects(detections, tracking.ListName);
        const QVector<ObjectInfo> snapshot = tracking.getTrackedObjectsCopy();
        QCOMPARE(snapshot.size(), 1);
        QCOMPARE(snapshot.first().uid, 0);
        QCOMPARE(snapshot.first().type, 0);
    }

    QVector<ObjectInfo> thirdDetection;
    thirdDetection.append(ObjectInfo(-1, 1, QVector3D(13, 10, 0), 10, 10, 0));
    tracking.UpdateTrackedObjects(thirdDetection, tracking.ListName);
    const QVector<ObjectInfo> snapshot = tracking.getTrackedObjectsCopy();
    QCOMPARE(snapshot.size(), 1);
    QCOMPARE(snapshot.first().uid, 0);
    QCOMPARE(snapshot.first().type, 1);
}

void TrackingClaimTest::missedFramesExpireOnlyUnclaimedTracks()
{
    Tracking tracking;
    tracking.maxMissedFrames = 2;
    tracking.AddObjectDirectly(ObjectInfo(-1, 0, QVector3D(10, 10, 0), 10, 10, 0));
    const QVariantMap claim = tracking.ClaimObject("robot0", 0, 20, 0, 20, -1, 5000);
    QVERIFY(claim.value("Found").toBool());

    for (int frame = 0; frame < 3; ++frame)
        tracking.UpdateTrackedObjects({}, tracking.ListName);
    QCOMPARE(tracking.getTrackedObjectsCopy().size(), 1);

    QVERIFY(tracking.ReleaseObject(claim.value("UID").toInt(), "robot0"));
    tracking.UpdateTrackedObjects({}, tracking.ListName);
    QCOMPARE(tracking.getTrackedObjectsCopy().size(), 0);
}

void TrackingClaimTest::staleRecoveryDropsUnclaimedGhosts()
{
    Tracking tracking;
    tracking.detectionStaleTimeoutMs = 1;
    tracking.AddObjectDirectly(ObjectInfo(-1, 0, QVector3D(0, 0, 0), 10, 10, 0));
    QTest::qWait(5);

    QVector<ObjectInfo> recoveredDetection;
    recoveredDetection.append(ObjectInfo(-1, 0, QVector3D(100, 0, 0), 10, 10, 0));
    tracking.UpdateTrackedObjects(recoveredDetection, tracking.ListName);

    const QVector<ObjectInfo> snapshot = tracking.getTrackedObjectsCopy();
    QCOMPARE(snapshot.size(), 1);
    QVERIFY(snapshot.first().uid != 0);
    QCOMPARE(snapshot.first().center.x(), 100.0f);
}

void TrackingClaimTest::expiredLeaseRejectsCompletion()
{
    Tracking tracking;
    tracking.AddObjectDirectly(ObjectInfo(-1, 0, QVector3D(10, 10, 0), 10, 10, 0));
    const QVariantMap claim = tracking.ClaimObject("robot0", 0, 20, 0, 20, -1, 1000);
    QVERIFY(claim.value("Found").toBool());
    QTest::qWait(1050);

    QVERIFY(!tracking.CompleteObject(claim.value("UID").toInt(), "robot0"));
    QVERIFY(tracking.getTrackedObjectsCopy().first().claimOwner.isEmpty());
}

void TrackingClaimTest::frameCommitUsesMatchingEncoderSamples()
{
    Tracking tracking;
    tracking.EncoderType = "Virtual Encoder";
    tracking.minConfirmationHits = 1;
    QSignalSpy frameSpy(&tracking, &Tracking::DetectionFrameCommitted);

    tracking.VirEncoder.setPosition(100.0f);
    tracking.SaveCapturePosition();
    tracking.VirEncoder.setPosition(108.0f);

    QVector<ObjectInfo> detections;
    detections.append(ObjectInfo(-1, 0, QVector3D(50, 20, 0), 10, 10, 0));
    tracking.UpdateTrackedObjects(detections, tracking.ListName);

    QCOMPARE(frameSpy.size(), 1);
    QCOMPARE(tracking.LastCommittedFrameId(), quint64(1));
    const QVector<ObjectInfo> snapshot = tracking.getTrackedObjectsCopy();
    QCOMPARE(snapshot.size(), 1);
    QCOMPARE(snapshot.first().center.x(), 50.0f);
    QCOMPARE(snapshot.first().center.y(), 28.0f);
}

void TrackingClaimTest::encoderKeepsTracksMovingWhileVisionIsStale()
{
    Tracking tracking;
    tracking.VelocityVector = QVector3D(1, 0, 0);
    tracking.detectionStaleTimeoutMs = 1;
    tracking.AddObjectDirectly(ObjectInfo(-1, 0, QVector3D(0, 0, 0), 10, 10, 0));
    QTest::qWait(5);

    tracking.OnReceiveEncoderPosition(12.0f);
    QCOMPARE(tracking.getTrackedObjectsCopy().first().center.x(), 12.0f);
    QCOMPARE(tracking.HealthStatus(), QString("VISION_STALE"));
}

void TrackingClaimTest::exactFrameMetadataCannotCrossPair()
{
    Tracking tracking;
    tracking.EncoderType = "Virtual Encoder";
    tracking.minConfirmationHits = 1;
    QSignalSpy committed(&tracking, &Tracking::DetectionFrameCommitted);

    tracking.VirEncoder.setPosition(10.0f);
    tracking.SaveCapturePosition(41, 1001);
    tracking.VirEncoder.setPosition(20.0f);
    tracking.SaveCapturePosition(42, 1002);

    QVector<ObjectInfo> second;
    second.append(ObjectInfo(-1, 2, QVector3D(200, 0, 0), 10, 10, 0));
    tracking.VirEncoder.setPosition(25.0f);
    tracking.UpdateTrackedObjectsForFrame(second, 42, 1002);
    QCOMPARE(committed.size(), 0); // Frame 41 remains the ordered commit barrier.

    QVector<ObjectInfo> first;
    first.append(ObjectInfo(-1, 1, QVector3D(100, 0, 0), 10, 10, 0));
    tracking.VirEncoder.setPosition(30.0f);
    tracking.UpdateTrackedObjectsForFrame(first, 41, 1001);

    QCOMPARE(committed.size(), 2);
    QCOMPARE(committed.at(0).at(1).toULongLong(), quint64(41));
    QCOMPARE(committed.at(0).at(2).toULongLong(), quint64(1001));
    QCOMPARE(committed.at(1).at(1).toULongLong(), quint64(42));
    QCOMPARE(committed.at(1).at(2).toULongLong(), quint64(1002));
}

void TrackingClaimTest::wrongVisionRequestIsRejected()
{
    Tracking tracking;
    tracking.EncoderType = "Virtual Encoder";
    QSignalSpy committed(&tracking, &Tracking::DetectionFrameCommitted);
    QSignalSpy rejected(&tracking, &Tracking::DetectionFrameRejected);

    tracking.SaveCapturePosition(77, 9001);
    tracking.UpdateTrackedObjectsForFrame({}, 77, 9002);

    QCOMPARE(committed.size(), 0);
    QCOMPARE(rejected.size(), 1);
    QCOMPARE(rejected.first().at(1).toULongLong(), quint64(77));
    QCOMPARE(rejected.first().at(2).toULongLong(), quint64(9002));
}

void TrackingClaimTest::realtimePublicationIsThrottledWithoutStaleInternalPose()
{
    const QString scope = QStringLiteral("tracking_realtime_throttle_test");
    VariableManager::instance().removeVarScoped(scope, QString());

    Tracking tracking;
    tracking.ProjectName = scope;
    tracking.ID = 3;
    tracking.VelocityVector = QVector3D(1, 0, 0);
    tracking.ConfigureRealtime(5000, 2000, 2000, 3000, 8, 24);
    tracking.AddObjectDirectly(ObjectInfo(-1, 0, QVector3D(0, 0, 0), 10, 10, 0));

    const qulonglong publishedBefore =
        tracking.RealtimeSnapshot().value(QStringLiteral("Publications")).toULongLong();
    tracking.OnReceiveEncoderPosition(10.0f);

    QCOMPARE(tracking.getTrackedObjectsCopy().first().center.x(), 10.0f);
    QCOMPARE(VariableManager::instance()
                 .getVarScoped(scope, QStringLiteral("Objects.0.X")).toFloat(), 0.0f);
    QCOMPARE(tracking.RealtimeSnapshot().value(QStringLiteral("Publications")).toULongLong(),
             publishedBefore);
    QVERIFY(tracking.RealtimeSnapshot()
                .value(QStringLiteral("PublicationsSuppressed")).toULongLong() >= 1);

    tracking.PublishNow();
    QCOMPARE(VariableManager::instance()
                 .getVarScoped(scope, QStringLiteral("Objects.0.X")).toFloat(), 10.0f);
    QCOMPARE(VariableManager::instance()
                 .getVarScoped(scope, QStringLiteral("Tracking.3.PendingFrames")).toInt(), 0);
    VariableManager::instance().removeVarScoped(scope, QString());
}

void TrackingClaimTest::boundedFrameQueueRejectsOverload()
{
    Tracking tracking;
    tracking.ID = 4;
    tracking.EncoderType = QStringLiteral("X Encoder");
    tracking.ConfigureRealtime(50, 2000, 2000, 3000, 2, 8);
    QSignalSpy rejected(&tracking, &Tracking::DetectionFrameRejected);

    tracking.SaveCapturePosition(1, 101);
    tracking.SaveCapturePosition(2, 102);
    tracking.SaveCapturePosition(3, 103);

    QCOMPARE(rejected.size(), 1);
    QCOMPARE(rejected.first().at(1).toULongLong(), quint64(3));
    QCOMPARE(rejected.first().at(2).toULongLong(), quint64(103));
    const QVariantMap telemetry = tracking.RealtimeSnapshot();
    QCOMPARE(telemetry.value(QStringLiteral("PendingFrames")).toInt(), 2);
    QCOMPARE(telemetry.value(QStringLiteral("FrameQueueOverflows")).toULongLong(),
             qulonglong(1));
    QCOMPARE(telemetry.value(QStringLiteral("LastFault")).toString(),
             QStringLiteral("FRAME_QUEUE_OVERFLOW"));
}

void TrackingClaimTest::syntheticEncoderStressKeepsPublicationBounded()
{
    const QString scope = QStringLiteral("tracking_realtime_stress_test");
    VariableManager::instance().removeVarScoped(scope, QString());

    Tracking tracking;
    tracking.ProjectName = scope;
    tracking.VelocityVector = QVector3D(1, 0, 0);
    tracking.X_min = -10000;
    tracking.X_max = 10000;
    tracking.Y_min = -10000;
    tracking.Y_max = 10000;
    tracking.minConfirmationHits = 1;
    tracking.ConfigureRealtime(5000, 10000, 10000, 3000, 8, 24);

    QVector<ObjectInfo> detections;
    detections.reserve(100);
    for (int i = 0; i < 100; ++i)
        detections.append(ObjectInfo(-1, i % 4, QVector3D(i * 2, i, 0), 10, 10, 0));
    tracking.UpdateTrackedObjects(detections, tracking.ListName);

    QElapsedTimer timer;
    timer.start();
    for (int sample = 0; sample < 1000; ++sample)
        tracking.OnReceiveEncoderPosition(static_cast<float>(sample));

    const QVector<ObjectInfo> objects = tracking.getTrackedObjectsCopy();
    QCOMPARE(objects.size(), 100);
    QCOMPARE(objects.first().center.x(), 999.0f);
    QVERIFY2(timer.elapsed() < 5000,
             qPrintable(QString("Synthetic tracking stress took %1 ms").arg(timer.elapsed())));
    const QVariantMap telemetry = tracking.RealtimeSnapshot();
    QVERIFY(telemetry.value(QStringLiteral("PublicationsSuppressed")).toULongLong() >= 900);
    QVERIFY(telemetry.value(QStringLiteral("Publications")).toULongLong() < 10);
    VariableManager::instance().removeVarScoped(scope, QString());
}

QTEST_MAIN(TrackingClaimTest)
#include "tst_tracking_claim.moc"
