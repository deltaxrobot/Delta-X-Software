#include <QtTest>
#include <QSignalSpy>
#include <QTimer>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QDir>
#include <QFile>
#include <algorithm>
#include <future>
#include <vector>

#include "GcodeScript.h"
#include "GScriptFunctions.h"
#include "GScriptAnalyzer.h"
#include "GScriptSyntax.h"
#include "PluginExtensionRegistry.h"
#include "SoftwareManager.h"
#include "TrackingManager.h"
#include "VariableManager.h"
#include "DeltaXGScriptProvider.h"

class RuntimePrimitiveProvider final : public QObject,
                                       public DeltaXGScriptProvider
{
public:
    QVariantList gscriptPrimitives() const override
    {
        return {QVariantMap{
            {QStringLiteral("name"), QStringLiteral("testruntime")},
            {QStringLiteral("signature"),
             QStringLiteral("M98 PtestRuntime(result, left, right)")},
            {QStringLiteral("description"), QStringLiteral("Runtime test")},
            {QStringLiteral("minArgs"), 3},
            {QStringLiteral("maxArgs"), 3},
            {QStringLiteral("resultArgument"), 0},
        }};
    }

    bool executeGScriptPrimitive(const QString& name,
                                 const QVariantList& arguments,
                                 QVariant* result, QString* error) override
    {
        if (name != QStringLiteral("testruntime") || arguments.size() != 2) {
            if (error)
                *error = QStringLiteral("invalid test call");
            return false;
        }
        if (result)
            *result = arguments.at(0).toDouble() * arguments.at(1).toDouble();
        return true;
    }
};

class GScriptRuntimeTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();
    void explicitDeviceAndPsendRouteDeterministically();
    void selectDeviceRoutesGenericCommands();
    void claimResolvesOwnerValueAndResultIdentifier();
    void localWhileAndSwitchStayInsideFunction();
    void concurrentUseOfOnePhysicalDeviceFaultsSecondThread();
    void assertionStopsProgramAfterMotionReply();
    void deviceErrorFaultsImmediately_data();
    void deviceErrorFaultsImmediately();
    void robotInfoTimeoutStopsOnlyTheScript();
    void robotInfoTimeoutAfterDeviceActionStillFaults();
    void stopBetweenMovesKeepsMotorsEnabled();
    void stopAfterCurrentCommandFinishesTheMove();
    void unknownM98FaultsWithoutSendingToDevice();
    void waitUntilObservesRuntimeVariable();
    void waitUntilFaultsOnTimeout();
    void finalAsyncInstructionWaitsForCompletion_data();
    void finalAsyncInstructionWaitsForCompletion();
    void windowsLineEndingsResolveSubprograms();
    void commandTour_data();
    void commandTour();
    void commandTourCoverage();
    void detectionListCanBeEditedAndRejectsStaleReply();
    void pickRoiBatch_data();
    void pickRoiBatch();
    void tabletopWorkshopModes_data();
    void tabletopWorkshopModes();
    void movingPickExample_data();
    void movingPickExample();
    void trackingListPickExample_data();
    void trackingListPickExample();
    void robotWorkshopExamples_data();
    void robotWorkshopExamples();
    void deltaX2FixedProgramRespectsLowerLimit_data();
    void deltaX2FixedProgramRespectsLowerLimit();
    void globalScriptCounterIsAtomic();
    void pluginPrimitiveIsAnalyzedExecutedAndStored();
    void executesDirectCallsAndKeepsLegacyCalls();
    void inlineCommentsRespectQuotedSemicolons();
    void macroAliasesDoNotModifyArgumentIdentifiers();
    void inlineStatementsAdvanceExactlyOnce_data();
    void inlineStatementsAdvanceExactlyOnce();
    void quotedPayloadsRemainLiteral();
    void bracketedWaitUntilReevaluatesCondition_data();
    void bracketedWaitUntilReevaluatesCondition();
    void localLoopAllowsQueuedStopAndCleanRestart();
    void stoppedSubprogramDoesNotLeakReturnAddress();
    void earlyFunctionReturnRestoresCallerBlocks();
    void mixedLoopTransfersUnwindCrossedBlocks_data();
    void mixedLoopTransfersUnwindCrossedBlocks();
    void liveSpeedChangesWaitForTheNextOuterIteration_data();
    void liveSpeedChangesWaitForTheNextOuterIteration();
    void liveOperandsCoverCoordinatesAndFeed();
    void liveCoordinatesTuneInTheNextIterationAndAreKept();
    void liveValuesOnlyChangeLinesInsideTheRepeatedCycle();
    void aRejectedTunedValueIsNotKept();
    void liveValuesInsideACalledFunctionApplyAtTheCallersCycle();
    void aPollingLoopBetweenCallsDoesNotSwitchTheirCoordinates();
    void tunedCoordinatesSwitchOnlyBetweenPasses_data();
    void tunedCoordinatesSwitchOnlyBetweenPasses();
    void aNamedCycleLatchesSpeedAfterItsNestedLoop();
    void invalidExpressionsAndParametersFaultBeforeDevice_data();
    void invalidExpressionsAndParametersFaultBeforeDevice();
    void strictMathAndExpressionForRemainCompatible();
    void expressionFunctionsReachMathAndCloudMapping();
    void savedFrameTransformMapsInGScript();
    void documentedTrayPreviewSendsNoDeviceCommands();
    void runtimeFaultIncludesCallContext();
    void parenthesizedZeroArgumentPrimitives();
    void correlatedTrackingRejectsStoppedRunResults();
    void synchronousProvidersCompleteWithoutReentryFault();
    void correlatedAreaQueryRejectsStoppedRunSnapshot();
    void legacyReturnRestoresCallerBlocks_data();
    void legacyReturnRestoresCallerBlocks();
    void numberedLabelsAndFunctionsAreFound();
    void legacyCallsKeepLoopControlInsideInvocation_data();
    void legacyCallsKeepLoopControlInsideInvocation();
    void nestedLegacyReturnsAndDepthLimit();

private:
    const QString scope = QStringLiteral("gscript_runtime_test");
};

void GScriptRuntimeTest::init()
{
    PluginExtensionRegistry::instance().clearForTests();
    VariableManager::instance().removeVarScoped(scope, QString());
}

void GScriptRuntimeTest::cleanup()
{
    PluginExtensionRegistry::instance().clearForTests();
    VariableManager::instance().removeVarScoped(scope, QString());
}

void GScriptRuntimeTest::robotWorkshopExamples_data()
{
    QTest::addColumn<QString>("file");
    QTest::addColumn<QString>("prefix");
    QTest::addColumn<bool>("runRobot");
    QTest::addColumn<bool>("configuredTool");
    QTest::addColumn<int>("angle");
    QTest::addColumn<int>("direction");
    QTest::newRow("grid-preview") << "02-area-to-grid.gcode" << "Grid" << false << false << 0 << 1;
    QTest::newRow("grid-transfer") << "02-area-to-grid.gcode" << "Grid" << true << true << 0 << 1;
    QTest::newRow("grid-no-tool") << "02-area-to-grid.gcode" << "Grid" << true << false << 0 << 1;
    QTest::newRow("vector-preview") << "03-vector-out-and-back.gcode" << "VectorRun" << false << false << 0 << 1;
    QTest::newRow("vector-quarter-turn") << "03-vector-out-and-back.gcode" << "VectorRun" << false << false << 90 << 1;
    QTest::newRow("vector-reversed") << "03-vector-out-and-back.gcode" << "VectorRun" << true << false << 90 << -1;
}

void GScriptRuntimeTest::robotWorkshopExamples()
{
    QFETCH(QString, file);
    QFETCH(QString, prefix);
    QFETCH(bool, runRobot);
    QFETCH(bool, configuredTool);
    QFETCH(int, angle);
    QFETCH(int, direction);
    QFile fixture(QFINDTESTDATA("../../script-example/robot-workshop") + '/' + file);
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    QString source = QString::fromUtf8(fixture.readAll());
    const auto set = [&](const QString& key, const QString& value) {
        const QRegularExpression assignment("(?m)^#" + prefix + "\\." + key + " = [^\\r\\n]*");
        QVERIFY(assignment.match(source).hasMatch());
        source.replace(assignment, "#" + prefix + "." + key + " = " + value);
    };
    if (runRobot)
        set("RunRobot", "1");
    if (configuredTool) {
        set("VacuumOn", "\"M03\"");
        set("VacuumOff", "\"M05\"");
        source.replace("delay(300)", "delay(1)"); // Only the mock acknowledgement is timed.
    }
    if (prefix == "VectorRun" && (angle != 0 || direction != 1)) {
        set("AngleDeg", QString::number(angle));
        set("Direction", QString::number(direction));
    }
    const auto analysis = GScriptAnalyzer::analyze(source);
    QStringList diagnostics;
    for (const auto& diagnostic : analysis.diagnostics)
        diagnostics << QString("%1: %2").arg(diagnostic.line).arg(diagnostic.message);
    QVERIFY2(!analysis.hasErrors(), qPrintable(diagnostics.join('\n')));

    auto& vars = VariableManager::instance();
    if (runRobot)
        vars.updateVarScoped(scope, "robot0.HOME_Z", -280, VariableManager::Persistence::Runtime);

    // No real device is created. This fixture captures and acknowledges every command.
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "robot_workshop";
    QStringList commands;
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QSignalSpy logs(&script, &GcodeScript::LogMessage);
    connect(&script, &GcodeScript::SendGcodeToDevice, &script,
            [&](const QString& device, const QString& command) {
        QCOMPARE(device, QString("robot0"));
        commands.append(command);
        QTimer::singleShot(1, &script, [&, device] { script.GetResponse(device, "Ok"); });
    });
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 4000);
    if (runRobot && prefix != "VectorRun" && !configuredTool) {
        QVERIFY(!finished.first()[0].toBool());
        QVERIFY(commands.isEmpty());
        return;
    }
    QVERIFY2(finished.first()[0].toBool(), qPrintable(finished.first()[1].toString()));
    if (!runRobot)
        QVERIFY(commands.isEmpty());

    const auto value = [&](const QString& key) { return vars.getVarScoped(scope, prefix + '.' + key); };
    if (prefix == "Grid") {
        QCOMPARE(value("PlaceX").toDouble(), 75.);
        QCOMPARE(value("PlaceY").toDouble(), 0.);
        QCOMPARE(logs.size(), 6 * 5);
        for (int i = 0; i < 6; ++i) {
            const double pickX = logs.at(i * 5 + 1).first().toString().toDouble();
            const double pickY = logs.at(i * 5 + 2).first().toString().toDouble();
            QVERIFY(pickX > -90. && pickX < -35.);
            QVERIFY(pickY > -35. && pickY < 35.);
            QCOMPARE(logs.at(i * 5 + 3).first().toString().toDouble(), 25. + (i % 3) * 25.);
            QCOMPARE(logs.at(i * 5 + 4).first().toString().toDouble(), -25. + (i / 3) * 25.);
        }
        if (runRobot) {
            QCOMPARE(commands.count("M03"), 6);
            QCOMPARE(commands.count("M05"), 6);
        }
    } else {
        QVERIFY(qAbs(value("BX").toDouble() - (angle == 0 ? 50. : 0.)) < 0.001);
        QVERIFY(qAbs(value("BY").toDouble() - (angle == 90 ? 50. * direction : 0.)) < 0.001);
        if (runRobot) {
            QCOMPARE(commands.size(), 5);
            QVERIFY(commands.at(3).contains(QRegularExpression("Y-50(\\.0+)? ")));
            QVERIFY(commands.last().contains(QRegularExpression("X0(\\.0+)? Y0")));
        }
    }
}

void GScriptRuntimeTest::deltaX2FixedProgramRespectsLowerLimit_data()
{
    QTest::addColumn<int>("homeZ");
    QTest::addColumn<int>("workOffset");
    QTest::addColumn<int>("model");
    QTest::addColumn<int>("taughtZ");
    QTest::addColumn<bool>("vacuum");
    QTest::addColumn<bool>("preview");
    QTest::addColumn<bool>("success");
    QTest::addColumn<int>("contactZ");
    QTest::addColumn<int>("commandCount");
    QTest::addColumn<int>("cycles");
    QTest::newRow("clamps-before-floor") << -280 << 0 << 1 << 0 << false << false << true << -335 << 10 << 1;
    QTest::newRow("retains-home-minus-80") << -245 << 0 << 1 << 0 << false << false << true << -325 << 10 << 1;
    QTest::newRow("stays-below-travel-plane") << -220 << 0 << 1 << 0 << false << false << true << -315 << 10 << 1;
    QTest::newRow("taught-vacuum-transfer") << -245 << 0 << 1 << -330 << true << false << true << -330 << 12 << 1;
    QTest::newRow("three-cycles-home-once") << -280 << 0 << 1 << 0 << false << false << true << -335 << 22 << 3;
    QTest::newRow("continuous-until-safe-stop") << -280 << 0 << 1 << 0 << false << false << true << -335 << 16 << 0;
    QTest::newRow("rejects-work-offsets") << -245 << 3 << 1 << 0 << false << false << false << 0 << 2 << 1;
    QTest::newRow("rejects-home-below-travel") << -310 << 0 << 1 << 0 << false << false << false << 0 << 2 << 1;
    QTest::newRow("rejects-unsafe-taught-height") << -245 << 0 << 1 << -346 << true << false << false << 0 << 0 << 1;
    QTest::newRow("rejects-other-model") << -245 << 0 << 2 << 0 << false << false << false << 0 << 0 << 1;
    QTest::newRow("preview-no-device") << 0 << 0 << 0 << 0 << false << true << true << 0 << 0 << 1;
}

void GScriptRuntimeTest::deltaX2FixedProgramRespectsLowerLimit()
{
    QFETCH(int, homeZ);
    QFETCH(int, workOffset);
    QFETCH(int, model);
    QFETCH(int, taughtZ);
    QFETCH(bool, vacuum);
    QFETCH(bool, preview);
    QFETCH(bool, success);
    QFETCH(int, contactZ);
    QFETCH(int, commandCount);
    QFETCH(int, cycles);
    QFile fixture(QFINDTESTDATA("../../script-example/robot-workshop/01-fixed-pick-place.gcode"));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    QString source = QString::fromUtf8(fixture.readAll());
    if (cycles > 0)
        source.replace("#Fixed.Cycles = 0", QString("#Fixed.Cycles = %1").arg(cycles));
    if (preview)
        source.replace("#Fixed.RunRobot = 1", "#Fixed.RunRobot = 0");
    if (vacuum) {
        source.replace("#Fixed.TaughtZ = 0", QString("#Fixed.TaughtZ = %1").arg(taughtZ));
        source.replace("VacuumOn = \"\"", "VacuumOn = \"M03\"");
        source.replace("VacuumOff = \"\"", "VacuumOff = \"M05\"");
        source.replace("delay(300)", "delay(1)");
    }
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());

    auto& vars = VariableManager::instance();
    if (!preview)
        vars.updateBatchScoped(scope, {{"robot0.Model", model}, {"robot0.HOME_Z", -200}},
                               VariableManager::Persistence::Runtime);
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "delta_x2_fixed";
    QStringList commands;
    int visitsToPlace = 0;
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    connect(&script, &GcodeScript::SendGcodeToDevice, &script,
            [&](const QString& device, const QString& command) {
        QCOMPARE(device, QString("robot0"));
        commands.append(command);
        if (command.startsWith("G01 X45 ") && ++visitsToPlace == 2 && cycles == 0)
            vars.updateVarScoped(scope, "Fixed.StopAfterCycle", 1);
        QTimer::singleShot(1, &script, [&, device, command] {
            QString response = "Ok";
            if (command == "G28") {
                response = QString("0.00,0.00,%1.00").arg(homeZ);
            } else if (command == "PositionOffset") {
                response = QString("0.00,0.00,%1.00").arg(homeZ + workOffset);
            }
            script.GetResponse(device, response);
        });
    });
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 2000);
    QVERIFY2(finished.first()[0].toBool() == success, qPrintable(finished.first()[1].toString()));
    QCOMPARE(commands.size(), commandCount);
    if (commandCount > 0)
        QCOMPARE(commands.mid(0, 2), QStringList({"G28", "PositionOffset"}));
    if (contactZ == 0)
        return;
    const int completedCycles = cycles == 0 ? 2 : cycles;
    QCOMPARE(vars.getVarScoped(scope, "Fixed.ContactZ").toInt(), contactZ);
    QCOMPARE(commands.count("G28"), 1);
    QCOMPARE(commands.count("M03"), vacuum ? completedCycles : 0);
    QCOMPARE(commands.count("M05"), vacuum ? completedCycles : 0);
    QCOMPARE(commands.count("M84"), 0);
    QCOMPARE(commands.count("G01 X45 Y-20 F200"), completedCycles);
    QCOMPARE(commands.last(), QStringLiteral("G01 Z-300 F100"));
    const QRegularExpression zTarget("\\bZ(-?\\d+(?:\\.\\d+)?)\\b");
    int contacts = 0;
    for (const auto& command : commands) {
        const auto match = zTarget.match(command);
        if (!match.hasMatch())
            continue;
        const double z = match.captured(1).toDouble();
        QVERIFY(z >= -335.0);
        QVERIFY(command.endsWith(" F100"));
        contacts += z == contactZ;
    }
    QCOMPARE(contacts, completedCycles * 2);
}

void GScriptRuntimeTest::trackingListPickExample_data()
{
    QTest::addColumn<bool>("runRobot");
    QTest::newRow("simulation") << false;
    QTest::newRow("timed-pick") << true;
}

void GScriptRuntimeTest::trackingListPickExample()
{
    QFETCH(bool, runRobot);
    QFile fixture(QFINDTESTDATA("../../script-example/vision-moving-pick/track-list-pick-test.gcode"));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    QString source = QString::fromUtf8(fixture.readAll());
    if (runRobot) {
        const QHash<QString, QString> settings = {
            {"RunRobot", "1"},
            {"ClearZ", "-260"}, {"PickZ", "-300"}, {"DropZ", "-290"}, {"DropX", "60"},
            {"Feed", "100"}, {"ToolDelayMs", "1"},
            {"VacuumOn", "\"M03\""}, {"VacuumOff", "\"M05\""}
        };
        for (auto it = settings.cbegin(); it != settings.cend(); ++it) {
            const QRegularExpression line("(?m)^#ListPick\\." + it.key() + " = [^\\r\\n]*");
            QVERIFY2(line.match(source).hasMatch(), qPrintable(it.key()));
            source.replace(line, "#ListPick." + it.key() + " = " + it.value());
        }
    }
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());

    Tracking tracking;
    tracking.ProjectName = scope;
    tracking.SetListName("PickTestParts");
    tracking.SetEncoderSourceType("Virtual Encoder");
    tracking.SetVirtualEncoderVelocity(0);
    tracking.VelocityVector = QVector3D(1, 0, 0);
    tracking.ConfigureRealtime(0, 120000, 2000, 3000, 8, 24);
    TrackingManager manager;
    manager.ProjectName = scope;
    manager.Trackings.append(&tracking);
    for (const float x : {10.0f, 30.0f, 20.0f, 210.0f})
        manager.AddObjectToTracking("PickTestParts", ObjectInfo(-1, 0, QVector3D(x, 5, 0), 20, 40, 0));
    QTRY_COMPARE(tracking.getTrackedObjectsCopy().size(), 4);

    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "tracking_list_pick_example";
    connect(&script, &GcodeScript::UpdateTrackingCorrelatedRequest, &manager, &TrackingManager::UpdateTrackingCorrelated);
    connect(&script, &GcodeScript::ClaimObjectCorrelatedRequest, &manager, &TrackingManager::ClaimObjectCorrelated);
    connect(&script, &GcodeScript::CompleteObjectCorrelatedRequest, &manager, &TrackingManager::CompleteObjectCorrelated);
    connect(&manager, &TrackingManager::TrackingResponse, &script, &GcodeScript::GetTrackingResponse);
    QSignalSpy capture(&script, &GcodeScript::CaptureAndDetectRequest);
    QSignalSpy pauseCamera(&script, &GcodeScript::PauseCamera);
    QList<int> order;
    connect(&manager, &TrackingManager::TrackingResponse, &script,
            [&](quint64, const QString&, const QString&, const QVariantMap& result) {
        if (result.value("Found").toBool())
            order.append(result.value("UID").toInt());
    });
    QStringList commands;
    connect(&script, &GcodeScript::SendGcodeToDevice, &script, [&](const QString& device, const QString& command) {
        QCOMPARE(device, "robot0");
        commands.append(command);
        QTimer::singleShot(1, &script, [&, device] { script.GetResponse(device, "Ok"); });
    });

    const auto& vars = VariableManager::instance();
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(order, (QList<int>{1, 2, 0}));
    QCOMPARE(vars.getVarScoped(scope, "ListPick.Completed").toInt(), 3);
    QCOMPARE(capture.size(), 0);
    QCOMPARE(pauseCamera.size(), 0);
    const auto snapshot = tracking.getTrackedObjectsCopy();
    QVERIFY(snapshot.at(0).isPicked && snapshot.at(1).isPicked && snapshot.at(2).isPicked);
    QVERIFY(!snapshot.at(3).isPicked);
    QCOMPARE(commands.size(), runRobot ? 27 : 0);
    QCOMPARE(commands.count("M03"), runRobot ? 3 : 0);
    QCOMPARE(commands.count("M05"), runRobot ? 3 : 0);

    commands.clear();
    order.clear();
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QVERIFY(order.isEmpty());
    QVERIFY(commands.isEmpty());
    QCOMPARE(vars.getVarScoped(scope, "ListPick.Completed").toInt(), 0);
}

void GScriptRuntimeTest::movingPickExample_data()
{
    QTest::addColumn<int>("mode");
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<bool>("compact");
    QTest::newRow("unconfigured-plan") << 0 << "default" << false;
    QTest::newRow("plan") << 0 << "tracked" << false;
    QTest::newRow("raised-approach") << 1 << "tracked" << false;
    QTest::newRow("timed-intercept") << 2 << "tracked" << false;
    QTest::newRow("part-lost") << 2 << "lost" << false;
    QTest::newRow("excess-slip") << 2 << "slip" << false;
    QTest::newRow("compact-default") << 0 << "default" << true;
    QTest::newRow("compact-plan") << 0 << "tracked" << true;
    QTest::newRow("compact-raised-approach") << 1 << "tracked" << true;
    QTest::newRow("compact-timed-intercept") << 2 << "tracked" << true;
    QTest::newRow("compact-part-lost") << 2 << "lost" << true;
    QTest::newRow("compact-uid-changed") << 2 << "changed-uid" << true;
    QTest::newRow("compact-excess-slip") << 2 << "slip" << true;
}

void GScriptRuntimeTest::movingPickExample()
{
    QFETCH(int, mode);
    QFETCH(QString, scenario);
    QFETCH(bool, compact);
    QFile file(compact ? QFINDTESTDATA("../../script-example/vision-moving-pick/delta-x2-compact-pick.gcode")
                       : QFINDTESTDATA("../../script-example/vision-moving-pick/delta-x2-moving-pick.gcode"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QString source = QString::fromUtf8(file.readAll());
    QString setup;
    if (compact) {
        QFile setupFile(QFINDTESTDATA("../../script-example/vision-moving-pick/delta-x2-compact-setup.gcode"));
        QVERIFY(setupFile.open(QIODevice::ReadOnly));
        setup = QString::fromUtf8(setupFile.readAll());
    }
    const QHash<QString, QString> fixtureSettings = {
        {"Mode", QString::number(mode)}, {"GeometryVerified", "1"}, {"TimedGripVerified", "1"},
        {"Vx", "50"}, {"HoverLeadMs", "150"}, {"ContactLeadMs", "100"},
        {"XMin", "-50"}, {"XMax", "50"}, {"YMin", "-50"}, {"YMax", "50"},
        {"ZMin", "-310"}, {"SafeZ", "-260"}, {"ZC", "-300"}, {"ZA", "0.1"},
        {"DropX", "80"}, {"DropY", "-30"}, {"DropZ", "-290"},
        {"TravelF", "150"}, {"PickF", "100"}, {"SampleGapMs", "1"},
        {"VacuumOn", "\"M03\""}, {"VacuumOff", "\"M05\""},
        {"GripMs", "1"}, {"ReleaseMs", "1"}, {"ContactToClearMs", "80"},
        {"MaxSlipMm", scenario == "slip" ? "1" : "5"}
    };
    if (scenario != "default") {
        const QHash<QString, QString> compactKeys = {
            {"GeometryVerified", "HoverVerified"}, {"TimedGripVerified", "GripVerified"},
            {"ZMin", "MinZ"}, {"SafeZ", "ClearZ"}
        };
        for (auto it = fixtureSettings.cbegin(); it != fixtureSettings.cend(); ++it) {
            if (compact && it.key() == "SampleGapMs")
                continue;
            const QString key = compact ? compactKeys.value(it.key(), it.key()) : it.key();
            const QString prefix = compact ? "CP" : "MP";
            QString& destination = compact && key != "Mode" ? setup : source;
            const QRegularExpression line("(?m)^#" + prefix + "\\." + key + " = [^\\r\\n]*");
            QVERIFY2(line.match(destination).hasMatch(), qPrintable(key));
            destination.replace(line, "#" + prefix + "." + key + " = " + it.value());
        }
    }
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());

    auto& vars = VariableManager::instance();
    vars.updateVarScoped(scope, "Tracking.0.LastCommittedFrameId", 0, VariableManager::Persistence::Runtime);
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "moving_pick_example";
    QStringList commands;
    int captures = 0;
    const int finalFrame = compact ? 2 : 3;
    connect(&script, &GcodeScript::SendGcodeToDevice, &script,
            [&](const QString& device, const QString& command) {
        QCOMPARE(device, "robot0");
        commands.append(command);
        QTimer::singleShot(1, &script, [&, device] { script.GetResponse(device, "Ok"); });
    });
    connect(&script, &GcodeScript::CaptureAndDetectRequest, &script, [&](quint64 request, int tracking) {
        QCOMPARE(tracking, 0);
        const int frame = ++captures;
        script.GetResponse("vision0", QString("FrameReady:%1:%2").arg(request).arg(frame));
        // The runtime can receive FrameReady before the tracking monitor publishes variables.
        QTimer::singleShot(1, &script, [&, frame] {
            vars.updateBatchScoped(scope,
                {{"Tracking.0.LastCommittedFrameId", frame}, {"Tracking.0.State", "READY"},
                 {"Tracking.0.LastCommitLatencyMs", 20}, {"Tracking.0.VisionAgeMs", 0},
                 {"MovingParts.Count", scenario == "lost" && frame == finalFrame ? 0 : 1},
                 {"MovingParts.0.State", "CONFIRMED"},
                 {"MovingParts.0.Confirmed", true}, {"MovingParts.0.MissedFrames", 0},
                 {"MovingParts.0.UID", scenario == "changed-uid" && frame == finalFrame ? 43 : 42},
                 {"MovingParts.0.X", 10 + 2 * frame}, {"MovingParts.0.Y", 5}},
                VariableManager::Persistence::Runtime);
        });
    });
    if (compact) {
        QVERIFY(!GScriptAnalyzer::analyze(setup).hasErrors());
        script.ExecuteGcode(setup, GcodeScript::BEGIN);
        QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
        QCOMPARE(captures, 0);
        QVERIFY(commands.isEmpty());
    }
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    if (scenario == "slip") {
        QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Failed);
        QCOMPARE(captures, 0);
        QVERIFY(commands.isEmpty());
        return;
    }
    if (scenario == "lost" || scenario == "changed-uid") {
        QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Failed);
        QCOMPARE(captures, finalFrame);
        QCOMPARE(commands.filter(QRegularExpression("^G01\\b")).size(), 1);
        QVERIFY(!commands.contains("M03"));
        return;
    }
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QVERIFY2(captures == (mode == 2 ? finalFrame : finalFrame - 1), qPrintable(QString("captures=%1 sample=%2 confirmed=%3 state=%4 fresh=%5")
        .arg(captures).arg(vars.getVarScoped(scope, "MP.SampleStatus").toString(),
                           vars.getVarScoped(scope, "MovingParts.0.Confirmed").toString(),
                           vars.getVarScoped(scope, "Tracking.0.State").toString(),
                           vars.getVarScoped(scope, "MP.Fresh").toString())));
    const QString result = vars.getVarScoped(scope, compact ? "CP.Result" : "MP.Result").toString();
    if (mode == 0) {
        QVERIFY(commands.isEmpty());
        if (compact) {
            QCOMPARE(result, "PREVIEW_ONLY");
            // The fixture position is already compensated by tracking; do not add frame age again.
            QCOMPARE(vars.getVarScoped(scope, "CP.X").toDouble(), scenario == "default" ? 12.0 : 17.0);
        } else {
            QCOMPARE(result, "PLAN_ONLY");
            QCOMPARE(vars.getVarScoped(scope, "MP.NextX").toDouble(), scenario == "default" ? 14.0 : 20.0);
            QCOMPARE(vars.getVarScoped(scope, "MP.PredictionValid").toInt(), scenario == "default" ? 0 : 1);
        }
    } else if (mode == 1) {
        QCOMPARE(result, "HOVER_COMPLETE");
        QCOMPARE(commands.size(), 2);
        QVERIFY(commands.last().contains(compact ? "X19.5" : "X22.5"));
    } else {
        QCOMPARE(result, "TIMED_CYCLE_UNVERIFIED");
        QCOMPARE(commands.size(), 9);
        QVERIFY(commands.at(2).contains(compact ? "X19 " : "X22 "));
        QVERIFY(commands.at(2).contains(compact ? "Z-298.1" : "Z-297.8"));
        QCOMPARE(commands.at(3), "M03");
        QCOMPARE(commands.at(7), "M05");
    }
}

void GScriptRuntimeTest::legacyReturnRestoresCallerBlocks_data()
{
    QTest::addColumn<QString>("body");
    QTest::newRow("if") << QStringLiteral("IF 1\nM99\nENDIF\n");
    QTest::newRow("for") << QStringLiteral("FOR #j = 1 TO 3\nM99\nENDFOR\n");
    QTest::newRow("while") << QStringLiteral("WHILE 1\nM99\nENDWHILE\n");
    QTest::newRow("switch") << QStringLiteral("SWITCH 1\nCASE 1\nM99\nENDSWITCH\n");
    QTest::newRow("mixed") << QStringLiteral(
        "IF 1\nFOR #j = 1 TO 3\nWHILE 1\nSWITCH #j\nCASE 1\nM99\n"
        "ENDSWITCH\nENDWHILE\nENDFOR\nENDIF\n");
}

void GScriptRuntimeTest::legacyReturnRestoresCallerBlocks()
{
    QFETCH(QString, body);
    const QString source = QStringLiteral(
        "#Calls = 0\nFOR #i = 1 TO 2\nIF 1\nWHILE #Calls < #i\n"
        "SWITCH #i\nCASE 1\nM98 P2000\nDEFAULT\nM98 P2000\nENDSWITCH\n"
        "#Calls = #Calls + 1\nENDWHILE\nENDIF\nENDFOR\nGOTO 100\n"
        "O2000\n%1M99\nN100 #Done = 1\n").arg(body);
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "legacy_frame_return";
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Calls").toInt(), 2);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Done").toInt(), 1);

    // Preserve the original inline-definition idiom: main flow skips the whole
    // definition rather than resuming after its first nested early return.
    const QString inlineDefinition = QStringLiteral(
        "#Calls = 0\nFOR #i = 1 TO 2\nM98 P2000\nO2000\n%1M99\n"
        "#Calls = #Calls + 1\nENDFOR\n#Done = 1\n").arg(body);
    QVERIFY(!GScriptAnalyzer::analyze(inlineDefinition).hasErrors());
    script.ExecuteGcode(inlineDefinition, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Calls").toInt(), 2);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Done").toInt(), 1);
}

void GScriptRuntimeTest::numberedLabelsAndFunctionsAreFound()
{
    // A line number in front of LABEL or FUNCTION must not hide the name.
    const QString source = QStringLiteral(
        "#Skipped = 0\n#Marked = 0\nJUMP Ahead\n#Skipped = 1\nN40 LABEL Ahead\n"
        "Mark(7)\n#Done = 1\nN70 FUNCTION Mark(#value)\n#Marked = #value\nN90 ENDFUNCTION\n");
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "numbered_definitions";
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_VERIFY(script.State() == GcodeScript::ExecutionState::Completed ||
                script.State() == GcodeScript::ExecutionState::Faulted);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "GScript.numbered_definitions.LastError").toString(),
             QString());
    QCOMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Skipped").toInt(), 0);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Marked").toInt(), 7);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Done").toInt(), 1);
}

void GScriptRuntimeTest::legacyCallsKeepLoopControlInsideInvocation_data()
{
    QTest::addColumn<QString>("control");
    QTest::newRow("break") << QStringLiteral("BREAK");
    QTest::newRow("continue") << QStringLiteral("CONTINUE");
}

void GScriptRuntimeTest::legacyCallsKeepLoopControlInsideInvocation()
{
    QFETCH(QString, control);
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "legacy_loop_boundary";
    // A legacy definition textually nested inside a loop must not be able to
    // control that loop after entry through M98.
    const QString source = QStringLiteral(
        "FOR #i = 1 TO 2\nM98 P2000\nO2000\n%1\nM99\nENDFOR\n").arg(control);
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    const QString error = VariableManager::instance().getVarScoped(
        scope, "GScript.legacy_loop_boundary.LastError").toString();
    QVERIFY2(error.contains("requires a loop"), qPrintable(error));
}

void GScriptRuntimeTest::nestedLegacyReturnsAndDepthLimit()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "legacy_nested";
    const QString source = QStringLiteral(
        "#Calls = 0\nFOR #i = 1 TO 2\nM98 P2000\n#Calls = #Calls + 1\nENDFOR\nGOTO 100\n"
        "O2000\nFOR #j = 1 TO 2\nM98 P3000\nM99\nENDFOR\nM99\n"
        "O3000\nWHILE 1\nIF 1\nM99\nENDIF\nENDWHILE\nM99\nN100 #Done = 1\n");
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Calls").toInt(), 2);
    script.ExecuteGcode(QStringLiteral("M98 P2000\nO2000\nM98 P2000\nM99\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    QVERIFY(VariableManager::instance().getVarScoped(scope, "GScript.legacy_nested.LastError")
                .toString().contains("limit of 20"));
    // A function entered by a legacy subprogram cannot return that subprogram.
    const QString crossBoundary = QStringLiteral(
        "FUNCTION WrongReturn()\nM99\nENDFUNCTION\nM98 P2000\nGOTO 100\n"
        "O2000\n#Result = #WrongReturn()\nM99\nN100 #ShouldNotRun = 1\n");
    QVERIFY(!GScriptAnalyzer::analyze(crossBoundary).hasErrors());
    script.ExecuteGcode(crossBoundary, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    QVERIFY(VariableManager::instance().getVarScoped(scope, "GScript.legacy_nested.LastError")
                .toString().contains("function call boundary"));
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(scope, "ShouldNotRun"));

    const QString crossedLegacyCall = QStringLiteral(
        "FUNCTION WrongReturn()\nM98 P2000\nO2000\nRETURN 1\nM99\n"
        "ENDFUNCTION\n#Result = #WrongReturn()\n#ShouldNotRun = 1\n");
    QVERIFY(!GScriptAnalyzer::analyze(crossedLegacyCall).hasErrors());
    script.ExecuteGcode(crossedLegacyCall, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    QVERIFY(VariableManager::instance().getVarScoped(scope, "GScript.legacy_nested.LastError")
                .toString().contains("subprogram call boundary"));
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(scope, "ShouldNotRun"));
}

void GScriptRuntimeTest::mixedLoopTransfersUnwindCrossedBlocks_data()
{
    QTest::addColumn<QString>("outerOpen");
    QTest::addColumn<QString>("outerClose");
    QTest::addColumn<QString>("innerOpen");
    QTest::addColumn<QString>("innerClose");
    QTest::newRow("for-while") << QStringLiteral("FOR #i = 1 TO 3") << QStringLiteral("ENDFOR")
        << QStringLiteral("WHILE #j < 3\n#j = #j + 1") << QStringLiteral("ENDWHILE");
    QTest::newRow("while-for") << QStringLiteral("WHILE #Outer < 3") << QStringLiteral("ENDWHILE")
        << QStringLiteral("FOR #j = 1 TO 3") << QStringLiteral("ENDFOR");
}

void GScriptRuntimeTest::mixedLoopTransfersUnwindCrossedBlocks()
{
    QFETCH(QString, outerOpen);
    QFETCH(QString, outerClose);
    QFETCH(QString, innerOpen);
    QFETCH(QString, innerClose);
    const QString worker = QStringLiteral(
        "FUNCTION Work()\nLOCAL #j = 0\n%1\n#Visits = #Visits + 1\n"
        "SWITCH #j\nCASE 1\nIF 1\nCONTINUE\nENDIF\nDEFAULT\nIF 1\nBREAK\nENDIF\n"
        "ENDSWITCH\n%2\nRETURN 1\nENDFUNCTION\n").arg(innerOpen, innerClose);
    const QString source = worker + QStringLiteral(
        "#Visits = 0\n#Outer = 0\n%1\nIF 1\n#Result = #Work()\n"
        "#Outer = #Outer + 1\nENDIF\n%2\n#Done = 1\n").arg(outerOpen, outerClose);
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "mixed_transfer";
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Visits").toInt(), 6);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Outer").toInt(), 3);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Done").toInt(), 1);

    // The same crossed blocks must unwind when both loop kinds are in one frame.
    const QString nested = QStringLiteral(
        "#Visits = 0\n#Outer = 0\n%1\n#j = 0\n%2\n#Visits = #Visits + 1\n"
        "SWITCH #j\nCASE 1\nIF 1\nCONTINUE\nENDIF\nDEFAULT\nIF 1\nBREAK\nENDIF\n"
        "ENDSWITCH\n%3\n#Outer = #Outer + 1\n%4\n").arg(outerOpen, innerOpen, innerClose, outerClose);
    script.ExecuteGcode(nested, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Visits").toInt(), 6);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Outer").toInt(), 3);
}

void GScriptRuntimeTest::invalidExpressionsAndParametersFaultBeforeDevice_data()
{
    QTest::addColumn<QString>("statement");
    const auto row = [](const char* name, const char* source) {
        QTest::newRow(name) << QString::fromLatin1(source);
    };
    row("division-zero", "#X = 1 / 0");
    row("modulo-zero", "#X = 3 % 0");
    row("missing-operand", "#X = 1 +");
    row("malformed-literal", "#X = 1.2.3");
    row("overflow-literal", "#X = 1e999");
    row("overflow-product", "#X = 1e300 * 1e300");
    row("undefined-numeric", "#X = #Missing + 1");
    row("undefined-gcode-coordinate", "robot0 G01 X[#Missing]");
    row("undefined-inline-gcode-coordinate", "IF 1 THEN robot0 G01 X[#Missing]");
    row("invalid-root", "#X = #sqrt(-1)");
    row("invalid-log", "#X = #log(0)");
    row("builtin-arity", "#X = #atan2(1)");
    row("cloud-arity", "#X = #cloudPointAddCalibration(1)");
    row("function-unknown", "#X = #notAMathFunction(1)");
    row("invalid-timeout", "M98 Psend(device0, \"M42 P1\", #Reply, \"bad\")");
    row("overflow-timeout", "M98 Psend(device0, \"M42 P1\", #Reply, 1e40)");
    row("negative-delay", "M98 Pdelay(-1)");
    row("fractional-delay", "M98 Pdelay(0.5)");
    row("invalid-wait-condition", "M98 PwaitUntil(#Missing, 100, 5)");
    row("invalid-claim-zone", "M98 PclaimObject(0, #Target, \"r0\", 100, 0, 0, 100)");
    row("invalid-tracking-id", "M98 PcaptureAndDetect(-1)");
    row("zero-for-step", "FOR #i = 1 TO 2 STEP 0\nENDFOR");
    row("invalid-for-step", "FOR #i = 1 TO 2 STEP \"bad\"\nENDFOR");
    row("macro-arity", "M98 PaddObject()");
    row("empty-macro-argument", "M98 Psend(device0, \"M42 P1\", #Reply,)");
    row("missing-area-arguments", "#Area = #GetObjectInArea(0)");
    row("mismatched-area-axis", "#Area = #GetObjectInArea(0, X_MIN=0, Y_MAX=100)");
    row("invalid-area-number", "#Area = #GetObjectInArea(0, X_MIN=\"bad\", X_MAX=100)");
}

void GScriptRuntimeTest::invalidExpressionsAndParametersFaultBeforeDevice()
{
    QFETCH(QString, statement);
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "invalid_expression";
    QSignalSpy device(&script, &GcodeScript::SendGcodeToDevice);
    QSignalSpy capture(&script, &GcodeScript::CaptureAndDetectRequest);
    QSignalSpy claim(&script, &GcodeScript::ClaimObjectRequest);
    QSignalSpy area(&script, &GcodeScript::GetObjectsRequest);
    script.ExecuteGcode(statement + "\nrobot0 G01 X100\n#ShouldNotRun = 1\n", GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    QCOMPARE(device.count(), 0);
    QCOMPARE(capture.count(), 0);
    QCOMPARE(claim.count(), 0);
    QCOMPARE(area.count(), 0);
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(scope, "ShouldNotRun"));
    QVERIFY(!VariableManager::instance().getVarScoped(
        scope, "GScript.invalid_expression.LastError").toString().isEmpty());
}

void GScriptRuntimeTest::strictMathAndExpressionForRemainCompatible()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "strict_math";
    const QString source = QStringLiteral(
        "#Sum = 0\nFOR #i = 1 + 1 TO 2 * 3 STEP 1 + 1\n#Sum = #Sum + #i\nENDFOR\n"
        "M98 Passert(#Sum == 12)\nM98 Passert(2 ^ 3 ^ 2 == 512)\nM98 Passert(2 ^ -2 == 0.25)\n"
        "M98 Passert(1 OR 1 / 0)\nM98 Passert((0 AND 1 / 0) == 0)\n"
        "#Tag = \"THEN quoted text\"\nIF #Tag == \"THEN quoted text\"\n#Matched = 1\nENDIF\n"
        "#Literal = #UnknownName\n#Quoted = \"1 / 0\"\n");
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Literal").toString(), "UnknownName");
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Quoted").toString(), "1 / 0");
}

void GScriptRuntimeTest::expressionFunctionsReachMathAndCloudMapping()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "expression_functions";
    const QString source = QStringLiteral(
        "#Sine = #sin(30)\n#Power = #pow(2, 10)\n#Larger = #max(3, -4)\n"
        "#First = #cloudPointAddCalibration(1, 2, 0, 101, 202, -300)\n"
        "#Second = #cloudPointAddCalibration(5, 6, 0, 105, 206, -300, 0.5, \"corner\")\n"
        "#Count = #cloudPointGetCount()\n#RealY = #cloudPointGetRealY(1)\n"
        "#Missing = #cloudPointGetPointError(9)\n");
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    auto& variables = VariableManager::instance();
    QCOMPARE(variables.getVarScoped(scope, "Sine").toDouble(), 0.5);
    QCOMPARE(variables.getVarScoped(scope, "Power").toDouble(), 1024.0);
    QCOMPARE(variables.getVarScoped(scope, "Larger").toDouble(), 3.0);
    QCOMPARE(variables.getVarScoped(scope, "First").toDouble(), 0.0);
    QCOMPARE(variables.getVarScoped(scope, "Second").toDouble(), 1.0);
    QCOMPARE(variables.getVarScoped(scope, "Count").toDouble(), 2.0);
    QCOMPARE(variables.getVarScoped(scope, "RealY").toDouble(), 206.0);
    QCOMPARE(variables.getVarScoped(scope, "Missing").toDouble(), 999.0);
}

void GScriptRuntimeTest::documentedTrayPreviewSendsNoDeviceCommands()
{
    QFile file(QFINDTESTDATA("../../script-example/robot-workshop/05-tray-to-robot-preview.gcode"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "help_preview";
    auto& vars = VariableManager::instance();
    vars.updateBatchScoped(scope, {{"Geometry.Points.PickPositions.Count", 1},
        {"Geometry.Points.PickPositions.0.X", 5}, {"Geometry.Points.PickPositions.0.Y", 6},
        {"Geometry.Transforms.TrayToRobot", QVariant::fromValue(QTransform(0,1,0,-1,0,0,100,200,1))}});
    QSignalSpy sent(&script, &GcodeScript::SendGcodeToDevice);
    script.ExecuteGcode(QString::fromUtf8(file.readAll()), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(vars.getVarScoped(scope, "Learn.RobotXY").toPointF(), QPointF(94,205));
    QCOMPARE(sent.count(), 0);
}

void GScriptRuntimeTest::savedFrameTransformMapsInGScript()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "frame_map";
    auto& vars = VariableManager::instance();
    vars.updateVarScoped(scope, "Geometry.Transforms.TrayToRobot",
        QVariant::fromValue(QTransform(0,1,0,-1,0,0,100,200,1)));
    script.ExecuteGcode("#Input.Tray = (4,3)\n"
                        "#A = #Geometry.Transforms.TrayToRobot.Map(#Input.Tray)\n"
                        "#B = #Geometry.Transforms.TrayToRobot.Map(2 + 2,3)\n", GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(vars.getVarScoped(scope, "A").toPointF(), QPointF(97,204));
    QCOMPARE(vars.getVarScoped(scope, "B").toPointF(), QPointF(97,204));
    vars.updateVarScoped(scope, "Geometry.Transforms.Planar",
        QVariant::fromValue(QTransform(1,0,0.1,0,1,0,0,0,1)));
    script.ExecuteGcode("#AtInfinity = #Geometry.Transforms.Planar.Map(-10,5)\n", GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    QVERIFY(!vars.getVarScoped(scope, "AtInfinity").isValid());
}

void GScriptRuntimeTest::runtimeFaultIncludesCallContext()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "fault_context";
    QSignalSpy diagnostics(&script, &GcodeScript::DiagnosticsReady);
    const QString source = QStringLiteral(
        "FUNCTION Fail()\nRETURN 1 / 0\nENDFUNCTION\n"
        "M98 P2000\nO2000\n#R = #Fail()\nM99\n");
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    const QString error = VariableManager::instance().getVarScoped(
        scope, "GScript.fault_context.LastError").toString();
    QVERIFY2(error.contains("Line 2:"), qPrintable(error));
    QVERIFY2(error.contains("FAIL") && error.contains("P2000"), qPrintable(error));
    QCOMPARE(VariableManager::instance().getVarScoped(
        scope, "GScript.fault_context.Failure.Source").toString(), "RETURN 1 / 0");
    QVERIFY(!diagnostics.isEmpty());
    script.ExecuteGcode(QStringLiteral("#Clean = 1\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(
        scope, "GScript.fault_context.Failure.Line").toInt(), 0);
    QVERIFY(VariableManager::instance().getVarScoped(
        scope, "GScript.fault_context.Failure.CallStack").toStringList().isEmpty());
}

void GScriptRuntimeTest::correlatedTrackingRejectsStoppedRunResults()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "tracking_correlation";
    QList<quint64> requests;
    QSignalSpy hardware(&script, &GcodeScript::SendGcodeToDevice);
    connect(&script, &GcodeScript::ClaimObjectCorrelatedRequest, &script,
            [&requests](quint64 id, int, const QString&, const QString&,
                        float, float, float, float, int, int) { requests.append(id); });
    const QString source = QStringLiteral(
        "M98 PclaimObject(0, #Target, \"robot0\", 0, 100, 0, 100)\n#Done = 1\n");
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QCOMPARE(requests.size(), 1);
    script.Stop();
    QCOMPARE(hardware.count(), 0);
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QCOMPARE(requests.size(), 2);
    QVERIFY(requests[0] != requests[1]);
    const QVariantMap oldResult{{"Found", true}, {"UID", 100}};
    script.GetTrackingResponse(requests[0], "tracking0:robot0", "Claimed", oldResult);
    script.GetResponse("tracking0:robot0", "Claimed");
    QCOMPARE(script.State(), GcodeScript::ExecutionState::WaitingForDevice);
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(scope, "Target.UID"));
    script.GetTrackingResponse(requests[1], "tracking0:robot0", "Claimed",
                               QVariantMap{{"Found", true}, {"UID", 200}});
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Target.UID").toInt(), 200);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Done").toInt(), 1);
    script.GetTrackingResponse(requests[0], "tracking0:robot0", "Claimed", oldResult);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Target.UID").toInt(), 200);
}

void GScriptRuntimeTest::synchronousProvidersCompleteWithoutReentryFault()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "synchronous_providers";
    connect(&script, &GcodeScript::SendGcodeToDevice, &script,
            [&script](const QString& device, const QString&) { script.GetResponse(device, "ok"); });
    connect(&script, &GcodeScript::CaptureAndDetectRequest, &script,
            [&script](quint64 id, int tracking) {
        script.GetResponse(QString("vision%1").arg(tracking), QString("FrameReady:%1").arg(id));
    });
    connect(&script, &GcodeScript::UpdateTrackingCorrelatedRequest, &script,
            [&script](quint64 id, int tracking) {
        script.GetTrackingResponse(id, QString("tracking%1").arg(tracking), "ok", {});
    });
    connect(&script, &GcodeScript::ClaimObjectCorrelatedRequest, &script,
            [&script](quint64 id, int tracking, const QString&, const QString& owner,
                      float, float, float, float, int, int) {
        script.GetTrackingResponse(id, QString("tracking%1:%2").arg(tracking).arg(owner), "Claimed",
                                   QVariantMap{{"Found", true}, {"UID", 12}});
    });
    connect(&script, &GcodeScript::ReleaseObjectCorrelatedRequest, &script,
            [&script](quint64 id, int tracking, int, const QString& owner) {
        script.GetTrackingResponse(id, QString("tracking%1:%2").arg(tracking).arg(owner), "Released", {});
    });
    connect(&script, &GcodeScript::CompleteObjectCorrelatedRequest, &script,
            [&script](quint64 id, int tracking, int, const QString& owner) {
        script.GetTrackingResponse(id, QString("tracking%1:%2").arg(tracking).arg(owner), "Completed", {});
    });
    const QString source = QStringLiteral(
        "M98 Psend(device0, \"M42 P1\")\nM98 PcaptureAndDetect(0)\nM98 PupdateTracking(0)\n"
        "M98 PclaimObject(0, #Target, \"robot0\", 0, 100, 0, 100)\n"
        "M98 PreleaseObject(0, 12, \"robot0\")\nM98 PcompleteObject(0, 12, \"robot0\")\n"
        "M98 Pdelay(30)\n#Done = 1\n");
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QCOMPARE(script.State(), GcodeScript::ExecutionState::WaitingForTimer);
    script.GetResponse("tracking0:robot0", "Completed"); // duplicate must not skip the timer
    script.GetResponse("device0", "I0 V1"); // unrelated reply must not mutate variables
    QCOMPARE(script.State(), GcodeScript::ExecutionState::WaitingForTimer);
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(scope, "I0"));
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(scope, "Done"));
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Done").toInt(), 1);
}

void GScriptRuntimeTest::parenthesizedZeroArgumentPrimitives()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "zero_arity";
    QSignalSpy pause(&script, &GcodeScript::PauseCamera);
    QSignalSpy capture(&script, &GcodeScript::CaptureCamera);
    QSignalSpy resume(&script, &GcodeScript::ResumeCamera);
    QSignalSpy remove(&script, &GcodeScript::DeleteObject);
    script.ExecuteGcode(QStringLiteral(
        "M98 PpauseCamera()\nM98 PcaptureCamera()\nM98 PresumeCamera()\n"
        "M98 PdeleteFirstObject()\nM98 PsyncConveyor()\nM98 PstopSyncConveyor()\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(pause.count(), 1);
    QCOMPARE(capture.count(), 1);
    QCOMPARE(resume.count(), 1);
    QCOMPARE(remove.count(), 1);
}

void GScriptRuntimeTest::correlatedAreaQueryRejectsStoppedRunSnapshot()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "area_correlation";
    QList<quint64> requests;
    connect(&script, &GcodeScript::GetObjectsCorrelatedRequest, &script,
            [&requests](quint64 id, int, const QString&, float, float, bool) {
        requests.append(id);
    });
    const QString source = QStringLiteral("#Area = #GetObjectInArea(0, X_MIN=0, X_MAX=100)\n");
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QCOMPARE(requests.size(), 1);
    script.Stop();
    VariableManager::instance().updateVarScoped(scope, "Area.Count", 999);
    VariableManager::instance().updateVarScoped(scope, "Area.4.UID", 444);
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QCOMPARE(requests.size(), 2);
    const QVariantMap stale{{"Count", 1}, {"0.UID", 100}};
    script.GetTrackingResponse(requests[0], "tracking0", "Ok", stale);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Area.Count").toInt(), 999);
    QCOMPARE(script.State(), GcodeScript::ExecutionState::WaitingForDevice);
    const QVector<ObjectInfo> objects{ObjectInfo(200, 0, QVector3D(10, 20, 0), 1, 1, 0)};
    const QVariantMap current{{"Count", 1}, {"0.UID", 200}, {"__Objects", QVariant::fromValue(objects)}};
    script.GetTrackingResponse(requests[1], "tracking0", "Ok", current);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Area.Count").toInt(), 1);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Area.0.UID").toInt(), 200);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Area.0.X").toFloat(), 10.0f);
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(scope, "Area.4.UID"));
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(scope, "Area.__Objects"));
}

void GScriptRuntimeTest::inlineStatementsAdvanceExactlyOnce_data()
{
    QTest::addColumn<QString>("source");
    QTest::newRow("assignment") << QStringLiteral(
        "#X = 0\nIF 1 THEN #X = 1\n#Next = 2\n");
    QTest::newRow("false-if") << QStringLiteral(
        "#X = 1\nIF 0 THEN #X = 0\n#Next = 2\n");
    QTest::newRow("elif") << QStringLiteral(
        "IF 0\n#X = 0\nELIF 1 THEN #X = 1\n#Next = 2\nENDIF\n");
    QTest::newRow("else") << QStringLiteral(
        "IF 0\n#X = 0\nELSE #X = 1\n#Next = 2\nENDIF\n");
    QTest::newRow("delay") << QStringLiteral(
        "#X = 1\nIF 1 THEN M98 Pdelay(5)\n#Next = 2\n");
    QTest::newRow("device") << QStringLiteral(
        "#X = 1\nIF 1 THEN device0 M42 P1\n#Next = 2\n");
    QTest::newRow("function-return") << QStringLiteral(
        "FUNCTION Value()\nRETURN 1\nENDFUNCTION\n"
        "IF 1 THEN #X = #Value()\n#Next = 2\n");
    QTest::newRow("legacy-return") << QStringLiteral(
        "IF 1 THEN M98 P2000\n#Next = 2\nO2000\n#X = 1\nM99\n");
    QTest::newRow("lowercase-legacy-return") << QStringLiteral(
        "if 1 then m98 p2000\n#Next = 2\no2000\n#X = 1\nm99\n");
    QTest::newRow("unprefixed-legacy-return") << QStringLiteral(
        "IF 1 THEN M98 2000\n#Next = 2\nO2000\n#X = 1\nM99\n");
    QTest::newRow("macro-like-subprogram-name") << QStringLiteral(
        "IF 1 THEN M98 PsendTask\n#Next = 2\nOsendTask\n#X = 1\nM99\n");
}

void GScriptRuntimeTest::inlineStatementsAdvanceExactlyOnce()
{
    QFETCH(QString, source);
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("inline_statement");
    connect(&script, &GcodeScript::SendGcodeToDevice, &script,
            [&script](const QString& device, const QString&) {
        QTimer::singleShot(0, &script, [&script, device]() {
            script.GetResponse(device, QStringLiteral("ok"));
        });
    });
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, QStringLiteral("X")).toInt(), 1);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, QStringLiteral("Next")).toInt(), 2);
}

void GScriptRuntimeTest::quotedPayloadsRemainLiteral()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("literal_payloads");
    QSignalSpy logs(&script, &GcodeScript::LogMessage);
    QString sent;
    connect(&script, &GcodeScript::SendGcodeToDevice, &script,
            [&script, &sent](const QString& device, const QString& command) {
        sent = command;
        QTimer::singleShot(0, &script, [&script, device]() {
            script.GetResponse(device, QStringLiteral("ok"));
        });
    });
    const QString source = QStringLiteral(
        "#Message = \"https://host/a+b  c[42]\"\n"
        "#Compact=\"unchanged / +  value[\"\n"
        "#Unmatched = 'literal[; text'\n"
        "M98 PlogMessage(\"[1+2]\")\n"
        "M98 Psend(device0, \"M42 P1; a/b+c  [42]\", #Reply, 1000)\n"
        "#Coordinate = [1 + 2]\n");
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, QStringLiteral("Message")).toString(),
             QStringLiteral("https://host/a+b  c[42]"));
    QCOMPARE(VariableManager::instance().getVarScoped(scope, QStringLiteral("Unmatched")).toString(),
             QStringLiteral("literal[; text"));
    QCOMPARE(sent, QStringLiteral("M42 P1; a/b+c  [42]"));
    QCOMPARE(VariableManager::instance().getVarScoped(scope, QStringLiteral("Compact")).toString(),
             QStringLiteral("unchanged / +  value["));
    QCOMPARE(VariableManager::instance().getVarScoped(scope, QStringLiteral("Coordinate")).toInt(), 3);
    QVERIFY(std::any_of(logs.cbegin(), logs.cend(), [](const QList<QVariant>& event) {
        return event.first().toString() == QStringLiteral("[1+2]");
    }));
}

void GScriptRuntimeTest::bracketedWaitUntilReevaluatesCondition_data()
{
    QTest::addColumn<QString>("call");
    QTest::newRow("canonical") << QStringLiteral("M98 PwaitUntil");
    QTest::newRow("lowercase") << QStringLiteral("m98 pwaituntil");
    QTest::newRow("underscore-alias") << QStringLiteral("M98 Pwait_until");
    QTest::newRow("without-prefix") << QStringLiteral("M98 waitUntil");
}

void GScriptRuntimeTest::bracketedWaitUntilReevaluatesCondition()
{
    QFETCH(QString, call);
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("bracketed_wait");
    VariableManager::instance().updateVarScoped(scope, QStringLiteral("Ready"), 0);
    QTimer::singleShot(20, &script, [this]() {
        VariableManager::instance().updateVarScoped(scope, QStringLiteral("Ready"), 1);
    });
    const QString source = call + QStringLiteral("([#Ready == 1], 500, 5)\n#Done = 1\n");
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QCOMPARE(script.State(), GcodeScript::ExecutionState::WaitingForCondition);
    QCOMPARE(VariableManager::instance().getVarScoped(
                 scope, QStringLiteral("GScript.bracketed_wait.ActiveCondition")).toString(),
             QStringLiteral("[#Ready == 1]"));
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, QStringLiteral("Done")).toInt(), 1);
}

void GScriptRuntimeTest::localLoopAllowsQueuedStopAndCleanRestart()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("local_loop");
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    // Leave an old batch continuation queued, then restart in a timer wait.
    script.ExecuteGcode(QStringLiteral("LABEL LOOP\nJUMP LOOP\n"), GcodeScript::BEGIN);
    QVERIFY(script.IsRunning());
    script.Stop();
    script.ExecuteGcode(QStringLiteral("M98 Pdelay(30)\n#Restarted = 1\n"), GcodeScript::BEGIN);
    QTest::qWait(5);
    QCOMPARE(script.State(), GcodeScript::ExecutionState::WaitingForTimer);
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(scope, QStringLiteral("Restarted")));
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(finished.count(), 2);

    bool stopped = false;
    QTimer::singleShot(15, &script, [&script, &stopped]() {
        script.Stop();
        stopped = true;
    });
    script.ExecuteGcode(QStringLiteral("#Counter = 0\nWHILE 1\n#Counter = #Counter + 1\nENDWHILE\n"),
                        GcodeScript::BEGIN);
    QTRY_VERIFY_WITH_TIMEOUT(stopped, 500);
    QCOMPARE(script.State(), GcodeScript::ExecutionState::Idle);
    QVERIFY(VariableManager::instance().getVarScoped(scope, QStringLiteral("Counter")).toInt() > 0);
    QCOMPARE(finished.count(), 3);
}

void GScriptRuntimeTest::stoppedSubprogramDoesNotLeakReturnAddress()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("legacy_restart");
    script.ExecuteGcode(QStringLiteral(
        "M98 P2000\nO2000\nM98 Pdelay(1000)\nM99\n"), GcodeScript::BEGIN);
    QCOMPARE(script.State(), GcodeScript::ExecutionState::WaitingForTimer);
    script.Stop();
    script.ExecuteGcode(QStringLiteral("M99\n#ShouldNotRun = 1\n"), GcodeScript::BEGIN);
    QCOMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    QVERIFY(VariableManager::instance().getVarScoped(
                scope, QStringLiteral("GScript.legacy_restart.LastError"))
                .toString().contains(QStringLiteral("no active subprogram")));
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(scope, QStringLiteral("ShouldNotRun")));
}

void GScriptRuntimeTest::earlyFunctionReturnRestoresCallerBlocks()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("function_unwind");
    const QString source = QStringLiteral(
        "FUNCTION First()\nFOR #j = 1 TO 3\nWHILE 1\nIF 1\n"
        "SWITCH #j\nCASE 1\nRETURN #j\nENDSWITCH\nENDIF\nENDWHILE\n"
        "ENDFOR\nENDFUNCTION\n"
        "#Calls = 0\nFOR #i = 1 TO 2\nIF 1\nWHILE #Calls < #i\n"
        "SWITCH #i\nCASE 1\n#R = #First()\nDEFAULT\n#R = #First()\nENDSWITCH\n"
        "#Calls = #Calls + 1\nENDWHILE\nENDIF\nENDFOR\n");
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, QStringLiteral("Calls")).toInt(), 2);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, QStringLiteral("R")).toInt(), 1);
}

void GScriptRuntimeTest::inlineCommentsRespectQuotedSemicolons()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("quoted_semicolon");
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QSignalSpy logs(&script, &GcodeScript::LogMessage);

    const QString source = QStringLiteral(
        "M98 Passert(1, \"safe; message\") ; actual inline comment\n"
        "M98 PlogMessage(\"PASS; runtime\")\n");
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    script.ExecuteGcode(source, GcodeScript::BEGIN);

    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 1000);
    QVERIFY(finished.first().first().toBool());
    QCOMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QVERIFY(std::any_of(logs.cbegin(), logs.cend(), [](const QList<QVariant>& event) {
        return event.first().toString() == QStringLiteral("PASS; runtime");
    }));
}

void GScriptRuntimeTest::macroAliasesDoNotModifyArgumentIdentifiers()
{
    VariableManager::instance().updateVarScoped(
        scope, QStringLiteral("robot0.HOME_Z"), -291.28,
        VariableManager::Persistence::Runtime);
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("macro_identifier");
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);

    const QString source = QStringLiteral(
        "M98 Passert(#robot0.HOME_Z < -260, \"HOME_Z was modified\")\n");
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    script.ExecuteGcode(source, GcodeScript::BEGIN);

    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 1000);
    QVERIFY2(finished.first().first().toBool(),
             qPrintable(finished.first().at(1).toString()));
    QCOMPARE(script.State(), GcodeScript::ExecutionState::Completed);
}

void GScriptRuntimeTest::pluginPrimitiveIsAnalyzedExecutedAndStored()
{
    RuntimePrimitiveProvider provider;
    QString error;
    QVERIFY(PluginExtensionRegistry::instance().registerGScriptProvider(
        QStringLiteral("test.runtime"), &provider, &provider, &error));

    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("plugin_primitive");
    const QString source = QStringLiteral(
        "M98 PtestRuntime(#Product, 6, 7)\n"
        "testRuntime(#DirectProduct, 6, 8)\n");
    const QList<GScriptDiagnostic> validDiagnostics = script.Validate(source);
    QVERIFY(std::none_of(validDiagnostics.cbegin(), validDiagnostics.cend(),
                         [](const GScriptDiagnostic& diagnostic) {
        return diagnostic.severity == GScriptDiagnostic::Error;
    }));

    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QCOMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance()
                 .getVarScoped(scope, QStringLiteral("Product"))
                 .toDouble(),
             42.0);
    QCOMPARE(VariableManager::instance()
                 .getVarScoped(scope, QStringLiteral("DirectProduct"))
                 .toDouble(),
             48.0);

    const QList<GScriptDiagnostic> invalid = script.Validate(
        QStringLiteral("M98 PtestRuntime(#Product, 6)\n"));
    QVERIFY(std::any_of(invalid.cbegin(), invalid.cend(),
                        [](const GScriptDiagnostic& diagnostic) {
        return diagnostic.code == QStringLiteral("GS1920");
    }));
}

void GScriptRuntimeTest::executesDirectCallsAndKeepsLegacyCalls()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "direct_calls";
    QSignalSpy completed(&script, &GcodeScript::ExecutionFinished);
    const QString source = QStringLiteral(
        "#Total = 0\n"
        "IF [0] THEN\n  IF [1] THEN assert(0)\nENDIF\n"
        "N10 IF [1] THEN OpenValve(2)\n"
        "IF [0] THEN assert(0)\n"
        "PickPart()\n"
        "delay(1)\nM98 Pdelay(1)\n"
        "logMessage(\"A; B, C) (D robot0\")\n"
        "assert(#Total == 5, \"Named routines did not run\")\n"
        "FUNCTION OpenValve(value)\n  #Total = #Total + #value\nENDFUNCTION\n"
        "OPickPart\n  #Total = #Total + 3\nM99\n");
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 1000);
    QVERIFY2(completed.first().first().toBool(),
             qPrintable(completed.first().at(1).toString()));
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Total").toDouble(), 5.0);
}

void GScriptRuntimeTest::globalScriptCounterIsAtomic()
{
    SoftwareManager* manager = SoftwareManager::GetInstance();
    const int initialCount = manager->RunningScriptCount();
    std::vector<std::future<void>> workers;
    for (int worker = 0; worker < 8; ++worker) {
        workers.push_back(std::async(std::launch::async, [manager]() {
            for (int iteration = 0; iteration < 2000; ++iteration)
                manager->ScriptStarted();
            for (int iteration = 0; iteration < 2000; ++iteration)
                manager->ScriptFinished();
        }));
    }
    for (auto& worker : workers)
        worker.get();
    QCOMPARE(manager->RunningScriptCount(), initialCount);
}

void GScriptRuntimeTest::explicitDeviceAndPsendRouteDeterministically()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("route");
    QStringList devices;
    QStringList commands;
    connect(&script, &GcodeScript::SendGcodeToDevice, &script,
            [&](const QString& device, const QString& command) {
        devices.append(device);
        commands.append(command);
        QTimer::singleShot(0, &script, [&script, device]() {
            script.GetResponse(device, QStringLiteral("P123.5"));
        });
    });

    script.ExecuteGcode(
        QStringLiteral("encoder1 M317\n"
                       "M98 Psend(device2, \"M42 P1\", #IoReply, 1000)\n"),
        GcodeScript::BEGIN);

    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(devices, QStringList({QStringLiteral("encoder1"), QStringLiteral("device2")}));
    QCOMPARE(commands, QStringList({QStringLiteral("M317"), QStringLiteral("M42 P1")}));
    QCOMPARE(VariableManager::instance().getVarScoped(scope, QStringLiteral("IoReply")).toString(),
             QStringLiteral("P123.5"));
}

void GScriptRuntimeTest::selectDeviceRoutesGenericCommands()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("select");
    QString routedDevice;
    connect(&script, &GcodeScript::SendGcodeToDevice, &script,
            [&](const QString& device, const QString&) {
        routedDevice = device;
        QTimer::singleShot(0, &script, [&script, device]() {
            script.GetResponse(device, QStringLiteral("ok"));
        });
    });

    script.ExecuteGcode(QStringLiteral("SELECT device3\nM42 P1\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(routedDevice, QStringLiteral("device3"));
}

void GScriptRuntimeTest::claimResolvesOwnerValueAndResultIdentifier()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("claim");
    QString capturedResult;
    QString capturedOwner;
    connect(&script, &GcodeScript::ClaimObjectRequest, &script,
            [&](int trackingId, const QString& resultName, const QString& owner,
                float, float, float, float, int, int) {
        QCOMPARE(trackingId, 0);
        capturedResult = resultName;
        capturedOwner = owner;
        QTimer::singleShot(0, &script, [&script, owner]() {
            script.GetResponse(QStringLiteral("tracking0:") + owner, QStringLiteral("None"));
        });
    });

    script.ExecuteGcode(
        QStringLiteral("#Owner = \"robot7\"\n"
                       "M98 PclaimObject(0, #Target, #Owner, 0, 100, 0, 100, -1, 5000)\n"),
        GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(capturedResult, QStringLiteral("Target"));
    QCOMPARE(capturedOwner, QStringLiteral("robot7"));
}

void GScriptRuntimeTest::localWhileAndSwitchStayInsideFunction()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("language");
    const QString source = QStringLiteral(
        "FUNCTION Sum(limit)\n"
        "  LOCAL #i = 0\n"
        "  LOCAL #sum = 0\n"
        "  WHILE #i < #limit\n"
        "    #sum = #sum + #i\n"
        "    #i = #i + 1\n"
        "  ENDWHILE\n"
        "  SWITCH #sum\n"
        "    CASE 3\n"
        "      RETURN #sum\n"
        "    DEFAULT\n"
        "      RETURN -1\n"
        "  ENDSWITCH\n"
        "ENDFUNCTION\n"
        "#Result = #Sum(3)\n");

    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, QStringLiteral("Result")).toDouble(), 3.0);
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(scope, QStringLiteral("i")));
    QVERIFY(!VariableManager::instance().containsFullKeyScoped(scope, QStringLiteral("sum")));
}

void GScriptRuntimeTest::concurrentUseOfOnePhysicalDeviceFaultsSecondThread()
{
    GcodeScript first;
    GcodeScript second;
    first.ProjectName = scope;
    second.ProjectName = scope;
    first.ID = QStringLiteral("owner");
    second.ID = QStringLiteral("contender");

    first.ExecuteGcode(QStringLiteral("robot0 G01 X1\n"), GcodeScript::BEGIN);
    QCOMPARE(first.State(), GcodeScript::ExecutionState::WaitingForDevice);

    second.ExecuteGcode(QStringLiteral("robot0 G01 X2\n"), GcodeScript::BEGIN);
    QCOMPARE(second.State(), GcodeScript::ExecutionState::Faulted);
    QVERIFY(VariableManager::instance()
                .getVarScoped(scope, QStringLiteral("GScript.contender.LastError"))
                .toString().contains(QStringLiteral("busy"), Qt::CaseInsensitive));

    first.Stop();
    QCOMPARE(first.State(), GcodeScript::ExecutionState::Idle);
}

void GScriptRuntimeTest::assertionStopsProgramAfterMotionReply()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "assert-after-move";
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QSignalSpy commands(&script, &GcodeScript::SendGcodeToDevice);
    QSignalSpy diagnostics(&script, &GcodeScript::DiagnosticsReady);
    script.ExecuteGcode("robot0 G01 X10 F100\nassert(0, \"Part missing\")\nrobot0 G01 X20\n", GcodeScript::BEGIN);
    QTRY_COMPARE(commands.count(), 1);
    script.GetResponse("robot0", "Ok");
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(script.State(), GcodeScript::ExecutionState::Failed);
    QVERIFY(!finished.first().at(0).toBool());
    QVERIFY(finished.first().at(1).toString().contains("Line 2: Part missing"));
    QCOMPARE(commands.count(), 1);
    QVERIFY(!diagnostics.isEmpty());
}

void GScriptRuntimeTest::deviceErrorFaultsImmediately_data()
{
    QTest::addColumn<QString>("response");
    QTest::addColumn<QString>("expected");
    QTest::newRow("generic-error") << QStringLiteral("error: limit reached")
                                    << QStringLiteral("limit reached");
    QTest::newRow("firmware-unknown") << QStringLiteral("Unknown:DesiredPoint is outside the moving area!")
                                      << QStringLiteral("DesiredPoint");
    QTest::newRow("emergency-stop") << QStringLiteral("Delta:EStop Pressing!")
                                    << QStringLiteral("EStop");
    QTest::newRow("stop") << QStringLiteral("Delta:Stop")
                           << QStringLiteral("Delta:Stop");
}

void GScriptRuntimeTest::deviceErrorFaultsImmediately()
{
    QFETCH(QString, response);
    QFETCH(QString, expected);
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("error");
    connect(&script, &GcodeScript::SendGcodeToDevice, &script,
            [&](const QString& device, const QString&) {
        QTimer::singleShot(0, &script, [&script, device, response]() {
            script.GetResponse(device, response);
        });
    });

    script.ExecuteGcode(QStringLiteral("robot4 G01 X999\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    QVERIFY(VariableManager::instance()
                .getVarScoped(scope, QStringLiteral("GScript.error.LastError"))
                .toString().contains(expected));
}

void GScriptRuntimeTest::robotInfoTimeoutStopsOnlyTheScript()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("robot_info");
    QSignalSpy commands(&script, &GcodeScript::SendGcodeToDevice);
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);

    script.ExecuteGcode(QStringLiteral("M98 Psend(robot0, \"ROBOTMODEL\", #Reply, 40)\nrobot0 G01 Y10\n"),
                        GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Failed);
    QCOMPARE(commands.size(), 1);
    QCOMPARE(commands.first().at(1).toString(), QStringLiteral("ROBOTMODEL"));
    QCOMPARE(finished.size(), 1);
    QVERIFY(!finished.first().at(0).toBool());
    QVERIFY(finished.first().at(1).toString().contains("timed out"));

    script.ExecuteGcode(QStringLiteral("#After = 1\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "After").toInt(), 1);
}

void GScriptRuntimeTest::robotInfoTimeoutAfterDeviceActionStillFaults()
{
    GcodeScript script;
    script.ProjectName = scope;
    QSignalSpy commands(&script, &GcodeScript::SendGcodeToDevice);

    script.ExecuteGcode(QStringLiteral("conveyor0 M311 100\nM98 Psend(robot0, \"ROBOTMODEL\", #Reply, 40)\n"),
                        GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::WaitingForDevice);
    script.GetResponse(QStringLiteral("conveyor0"), QStringLiteral("Ok"));
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    QCOMPARE(commands.size(), 2);
}

void GScriptRuntimeTest::stopBetweenMovesKeepsMotorsEnabled()
{
    GcodeScript script;
    script.ProjectName = scope;
    QSignalSpy commands(&script, &GcodeScript::SendGcodeToDevice);

    script.ExecuteGcode(QStringLiteral("robot0 G01 Y10\nM98 Pdelay(1000)\nrobot0 G01 Y0\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::WaitingForDevice);
    script.GetResponse(QStringLiteral("robot0"), QStringLiteral("Ok"));
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::WaitingForTimer);
    script.Stop();
    QCOMPARE(script.State(), GcodeScript::ExecutionState::Idle);
    QCOMPARE(commands.size(), 1);

    script.ExecuteGcode(QStringLiteral("robot0 G01 Y0\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::WaitingForDevice);
    script.Stop();
    QCOMPARE(commands.size(), 3);
    QCOMPARE(commands.last().at(1).toString(), QStringLiteral("M84"));

    script.ExecuteGcode(QStringLiteral("conveyor0 M311 100\nM98 Pdelay(1000)\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::WaitingForDevice);
    script.GetResponse(QStringLiteral("conveyor0"), QStringLiteral("Ok"));
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::WaitingForTimer);
    script.Stop();
    QCOMPARE(commands.last().at(1).toString(), QStringLiteral("M311 0"));
}

void GScriptRuntimeTest::stopAfterCurrentCommandFinishesTheMove()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("soft_stop");
    QSignalSpy commands(&script, &GcodeScript::SendGcodeToDevice);
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);

    // First press during a move: no stop command, the move is allowed to
    // finish, and the next line never runs.
    script.ExecuteGcode(QStringLiteral("robot0 G01 Y10\nrobot0 G01 Y0\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::WaitingForDevice);
    script.StopAfterCurrentCommand();
    QVERIFY(script.IsRunning());
    QCOMPARE(script.State(), GcodeScript::ExecutionState::WaitingForDevice);
    QCOMPARE(commands.size(), 1);
    script.GetResponse(QStringLiteral("robot0"), QStringLiteral("Ok"));
    QCOMPARE(script.State(), GcodeScript::ExecutionState::Idle);
    QVERIFY(!script.IsRunning());
    QCOMPARE(commands.size(), 1);
    QCOMPARE(finished.count(), 1);

    // Second press stops at once, as Stop() does.
    script.ExecuteGcode(QStringLiteral("robot0 G01 Y10\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::WaitingForDevice);
    script.StopAfterCurrentCommand();
    script.StopAfterCurrentCommand();
    QCOMPARE(script.State(), GcodeScript::ExecutionState::Idle);
    QCOMPARE(commands.last().at(1).toString(), QStringLiteral("M84"));

    // A new run does not inherit the pending stop.
    const int sent = commands.size();
    script.ExecuteGcode(QStringLiteral("robot0 G01 Y10\nrobot0 G01 Y0\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::WaitingForDevice);
    script.GetResponse(QStringLiteral("robot0"), QStringLiteral("Ok"));
    QTRY_COMPARE(commands.size(), sent + 2);
    QVERIFY(script.IsRunning());
    script.GetResponse(QStringLiteral("robot0"), QStringLiteral("Ok"));
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);

    // Between commands (a delay after a robot command): end now, and never
    // release the robot motors.
    script.ExecuteGcode(QStringLiteral("robot0 M03\nM98 Pdelay(1000)\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::WaitingForDevice);
    script.GetResponse(QStringLiteral("robot0"), QStringLiteral("Ok"));
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::WaitingForTimer);
    const int beforeStop = commands.size();
    script.StopAfterCurrentCommand();
    QCOMPARE(script.State(), GcodeScript::ExecutionState::Idle);
    QCOMPARE(commands.size(), beforeStop);

    // A running conveyor is still stopped.
    script.ExecuteGcode(QStringLiteral("conveyor0 M311 100\nM98 Pdelay(1000)\n"), GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::WaitingForDevice);
    script.GetResponse(QStringLiteral("conveyor0"), QStringLiteral("Ok"));
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::WaitingForTimer);
    script.StopAfterCurrentCommand();
    QCOMPARE(commands.last().at(1).toString(), QStringLiteral("M311 0"));
}

void GScriptRuntimeTest::unknownM98FaultsWithoutSendingToDevice()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("unknown_macro");
    QSignalSpy deviceSpy(&script, &GcodeScript::SendGcodeToDevice);

    script.ExecuteGcode(QStringLiteral("M98 PcalimObject(0)\n"), GcodeScript::BEGIN);

    QCOMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    QCOMPARE(deviceSpy.count(), 0);
    QVERIFY(VariableManager::instance()
                .getVarScoped(scope, QStringLiteral("GScript.unknown_macro.LastError"))
                .toString().contains(QStringLiteral("Undefined M98")));
}

void GScriptRuntimeTest::waitUntilObservesRuntimeVariable()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("wait_success");
    VariableManager::instance().updateVarScoped(scope, QStringLiteral("Vacuum.OK"), 0,
                                                VariableManager::Persistence::Runtime);
    QTimer::singleShot(20, &script, [this]() {
        VariableManager::instance().updateVarScoped(
            scope, QStringLiteral("Vacuum.OK"), 1,
            VariableManager::Persistence::Runtime);
    });

    script.ExecuteGcode(
        QStringLiteral("M98 PwaitUntil(#Vacuum.OK == 1, 500, 5, \"Vacuum not reached\")\n"
                       "#PickConfirmed = 1\n"),
        GcodeScript::BEGIN);

    QCOMPARE(script.State(), GcodeScript::ExecutionState::WaitingForCondition);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance()
                 .getVarScoped(scope, QStringLiteral("PickConfirmed")).toInt(), 1);
}

void GScriptRuntimeTest::finalAsyncInstructionWaitsForCompletion_data()
{
    QTest::addColumn<QString>("source");
    QTest::addColumn<int>("waitingState");
    QTest::newRow("delay") << QStringLiteral("M98 Pdelay(100)")
        << int(GcodeScript::ExecutionState::WaitingForTimer);
    QTest::newRow("device") << QStringLiteral("device4 M42 P1")
        << int(GcodeScript::ExecutionState::WaitingForDevice);
    QTest::newRow("send") << QStringLiteral("M98 Psend(device4, \"M42 P1\", #Reply, 1000)")
        << int(GcodeScript::ExecutionState::WaitingForDevice);
    QTest::newRow("condition") << QStringLiteral("M98 PwaitUntil(#Ready == 1, 1000, 5)")
        << int(GcodeScript::ExecutionState::WaitingForCondition);
}

void GScriptRuntimeTest::windowsLineEndingsResolveSubprograms()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("crlf_subprogram");
    const QString source = QStringLiteral(
        "#Counter = 0\r\n"
        "M98 P2000\r\n"
        "GOTO 100\r\n"
        "O2000\r\n"
        "#Counter = #Counter + 1\r\n"
        "M99\r\n"
        "N100 M98 Passert(#Counter == 1, \"CRLF subprogram failed\")\r\n");

    script.ExecuteGcode(source, GcodeScript::BEGIN);

    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(VariableManager::instance()
                 .getVarScoped(scope, QStringLiteral("Counter")).toInt(), 1);
}

void GScriptRuntimeTest::finalAsyncInstructionWaitsForCompletion()
{
    QFETCH(QString, source);
    QFETCH(int, waitingState);
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("last_async");
    VariableManager::instance().updateVarScoped(scope, QStringLiteral("Ready"), 0,
                                                VariableManager::Persistence::Runtime);
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QCOMPARE(int(script.State()), waitingState);
    QVERIFY(script.IsRunning());
    QCOMPARE(finished.count(), 0);
    QTest::qWait(20);
    QCOMPARE(finished.count(), 0);
    if (waitingState == int(GcodeScript::ExecutionState::WaitingForDevice))
        script.GetResponse(QStringLiteral("device4"), QStringLiteral("ok"));
    else if (waitingState == int(GcodeScript::ExecutionState::WaitingForCondition))
        VariableManager::instance().updateVarScoped(scope, QStringLiteral("Ready"), 1,
                                                    VariableManager::Persistence::Runtime);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Completed);
    QCOMPARE(finished.count(), 1);
}

void GScriptRuntimeTest::waitUntilFaultsOnTimeout()
{
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = QStringLiteral("wait_timeout");
    VariableManager::instance().updateVarScoped(scope, QStringLiteral("Vacuum.OK"), 0,
                                                VariableManager::Persistence::Runtime);

    script.ExecuteGcode(
        QStringLiteral("M98 PwaitUntil(#Vacuum.OK == 1, 30, 5, \"Vacuum timeout\")\n"),
        GcodeScript::BEGIN);

    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    QVERIFY(VariableManager::instance()
                .getVarScoped(scope, QStringLiteral("GScript.wait_timeout.LastError"))
                .toString().contains(QStringLiteral("Vacuum timeout")));
}

void GScriptRuntimeTest::commandTourCoverage()
{
    const QString root = QFINDTESTDATA("../../script-example/gscript-command-tour");
    QVERIFY(!root.isEmpty());
    QString examples;
    for (const auto& name : QDir(root).entryList({"*.gcode"}, QDir::Files)) {
        QFile file(root + '/' + name);
        QVERIFY(file.open(QIODevice::ReadOnly));
        for (const auto& line : QString::fromUtf8(file.readAll()).split('\n'))
            examples += line.section(';', 0, 0) + '\n';
    }
    for (const auto& keyword : GScriptAnalyzer::knownKeywords()) {
        const QRegularExpression pattern("\\b" + keyword + "\\b");
        QVERIFY2(pattern.match(examples).hasMatch(), qPrintable("Missing keyword example: " + keyword));
    }
    // Keep the tour inventory tied to registered built-ins, not a second list.
    int functionCount = 0;
    for (const auto& name : GScriptFunctions::names()) {
        ++functionCount;
        const QRegularExpression pattern("#" + name + "\\s*\\(", QRegularExpression::CaseInsensitiveOption);
        QVERIFY2(pattern.match(examples).hasMatch(), qPrintable("Missing function example: " + name));
    }
    QVERIFY(functionCount > 0);
    int primitiveCount = 0;
    for (const auto& primitive : GScriptSyntax::builtInPrimitives()) {
        const auto name = primitive.name;
        ++primitiveCount;
        const QRegularExpression pattern("\\bM98\\s+P" + name + "\\b", QRegularExpression::CaseInsensitiveOption);
        QVERIFY2(pattern.match(examples).hasMatch(), qPrintable("Missing primitive example: " + name));
    }
    QVERIFY(primitiveCount > 0);
}

void GScriptRuntimeTest::detectionListCanBeEditedAndRejectsStaleReply()
{
    auto& vars = VariableManager::instance();
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "detector_list";
    QSignalSpy captures(&script, &GcodeScript::DetectRequest);
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    script.ExecuteGcode(
        "detect(\"detect0\", \"Parts\")\n#VisionLists.Parts.0.X = 32\n"
        "#I = 0\nreadDetection(\"Parts\", #I, \"Part\")\n"
        "assert(#VisionItems.Part.X == 32)\ndetect(\"detect0\", \"Parts\")\n"
        "readDetection(\"Parts\", #I, \"Part\")\nassert(#VisionItems.Part.Found == 0)\n", GcodeScript::BEGIN);
    QTRY_COMPARE(captures.size(), 1);
    const auto old = captures.first()[0].toULongLong();
    script.GetDetectionList(old, 1, {{"Count",1}, {"0.X",20}, {"0.Y",10}});
    QTRY_COMPARE(captures.size(), 2);
    QCOMPARE(vars.getVarScoped(scope, "VisionLists.Parts.Status").toString(), QString("Pending"));
    QCOMPARE(vars.getVarScoped(scope, "VisionItems.Part.X").toDouble(), 32.);
    QVERIFY(!vars.getPersistentVarScoped(scope, "VisionItems.Part.X").isValid());
    script.GetDetectionList(old, 66, {{"Count",99}});
    QCOMPARE(finished.size(), 0);
    script.GetDetectionList(captures.last()[0].toULongLong(), 2, {{"Count",0}});
    QTRY_COMPARE(finished.size(), 1);
    QVERIFY2(finished.first()[0].toBool(), qPrintable(finished.first()[1].toString()));
    QVERIFY(!vars.containsFullKeyScoped(scope, "VisionLists.Parts.0.X"));
    QVERIFY(!vars.containsFullKeyScoped(scope, "VisionItems.Part.X"));
    QVERIFY(!vars.getPersistentVarScoped(scope, "VisionLists.Parts.Count").isValid());
    script.ExecuteGcode("detect(\"detect0\", \"Parts\")\n", GcodeScript::BEGIN);
    QTRY_COMPARE(captures.size(), 3);
    script.GetDetectionList(captures.last()[0].toULongLong(), 0, {{"Error", "No mapping"}});
    QTRY_COMPARE(finished.size(), 2);
    QVERIFY(!finished.last()[0].toBool());
    QCOMPARE(vars.getVarScoped(scope, "VisionLists.Parts.Status").toString(), QString("Error"));
    QCOMPARE(vars.getVarScoped(scope, "VisionLists.Parts.Count").toInt(), 0);
}

void GScriptRuntimeTest::pickRoiBatch_data()
{
    QTest::addColumn<int>("parts");
    QTest::addColumn<bool>("missFirst");
    QTest::newRow("empty") << 0 << false;
    QTest::newRow("one") << 1 << false;
    QTest::newRow("seven") << 7 << false;
    QTest::newRow("single-miss") << 1 << true;
    QTest::newRow("miss-then-continue") << 3 << true;
}

void GScriptRuntimeTest::pickRoiBatch()
{
    QFETCH(int, parts);
    QFETCH(bool, missFirst);
    QFile file(QFINDTESTDATA("../../output/tabletop-four-color-sort.gcode"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    auto source = QString::fromUtf8(file.readAll());
    source.replace("#Table.Mode = 0", "#Table.Mode = 1");
    source.replace("#Table.Taught = 0", "#Table.Taught = 1");
    source.replace("delay(400)", "delay(1)").replace("delay(300)", "delay(1)");
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "roi_batch";
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QSignalSpy logs(&script, &GcodeScript::LogMessage);
    int attempts = 0, frames = 0;
    connect(&script, &GcodeScript::SendGcodeToDevice, &script, [&](QString device, QString command) {
        if (command == "M03") ++attempts;
        QTimer::singleShot(0, &script, [&, device, command] {
            script.GetResponse(device, command == "PositionOffset" ? "0,0,-238" : "Ok");
        });
    });
    connect(&script, &GcodeScript::DetectRequest, &script, [&](quint64 request, QString, bool) {
        ++frames;
        QVariantMap rows{{"PickRoi", 1}, {"TestMedia", 0}, {"Ambiguous", 0}, {"Revision", 4},
                         {"MinX", -26}, {"MaxX", 76}, {"MinY", -35}, {"MaxY", 77}};
        int count = 0;
        // Reverse ordering on alternating frames. A later arrival must not join this batch.
        for (int k = 0; k < parts + (frames > 1); ++k) {
            int i = (frames % 2 == 0) ? parts - k : k;
            if (i < attempts && !(missFirst && i == 0)) continue;
            const auto key = QString::number(count++) + '.';
            rows[key + "Type"] = (i % 2) + 1;
            rows[key + "X"] = (i % 4) * 17;
            rows[key + "Y"] = (i / 4) * 23;
            rows[key + "Ignored"] = 0;
        }
        rows["Count"] = count;
        QTimer::singleShot(0, &script, [&, request, rows] { script.GetDetectionList(request, frames, rows); });
    });
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 15000);
    QVERIFY2(finished.first()[0].toBool(), qPrintable(finished.first()[1].toString()));
    QCOMPARE(attempts, parts);
    auto& vars = VariableManager::instance();
    QCOMPARE(vars.getVarScoped(scope, "Table.Missed").toInt(), int(missFirst));
    QCOMPARE(vars.getVarScoped(scope, "Table.LeftSource").toInt(), parts - int(missFirst));
    QCOMPARE(vars.getVarScoped(scope, "Table.Skipped").toInt(), 0);
    bool sawMiss = false;
    for (const auto& entry : logs) sawMiss |= entry.first().toString().contains("Pick missed");
    QCOMPARE(sawMiss, missFirst);
}

void GScriptRuntimeTest::tabletopWorkshopModes_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("camera-only") << 0;
    QTest::newRow("dry-run") << 1;
    QTest::newRow("four-color-motion") << 2;
}

void GScriptRuntimeTest::tabletopWorkshopModes()
{
    QFETCH(int, mode);
    QFile sample(QFINDTESTDATA("../../script-example/robot-workshop/04-table-color-sort.gcode"));
    QVERIFY(sample.open(QIODevice::ReadOnly));
    QString source = QString::fromUtf8(sample.readAll());
    const auto configure = [&](const QString& key, const QString& value) {
        QRegularExpression line("(?m)^#Sort\\." + key + " = [^\\r\\n]*");
        QVERIFY(line.match(source).hasMatch());
        source.replace(line, "#Sort." + key + " = " + value);
    };
    if (mode) {
        configure("Mode", QString::number(mode)); configure("Taught", "1");
        configure("ParkX", "70"); configure("ParkY", "-60");
        configure("SafeZ", "-220"); configure("PickZ", "-275"); configure("DropZ", "-265");
        configure("MinX", "-90"); configure("MaxX", "100"); configure("MinY", "-80"); configure("MaxY", "80");
        configure("XYFeed", "100"); configure("ZFeed", "50");
        configure("GreenX", "51"); configure("RedX", "52"); configure("YellowX", "53"); configure("WhiteX", "54");
        configure("VacuumOn", "\"M03\""); configure("VacuumOff", "\"M05\"");
        configure("GripMs", "1"); configure("ReleaseMs", "1");
    }
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "table_sort";
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QStringList commands;
    int frames = 0;
    connect(&script, &GcodeScript::SendGcodeToDevice, &script, [&](const QString& device, const QString& command) {
        QCOMPARE(device, QString("robot0"));
        commands << command;
        QTimer::singleShot(0, &script, [&, device, command] {
            script.GetResponse(device, command == "PositionOffset" ? "70,-60,-220" : "Ok");
        });
    });
    connect(&script, &GcodeScript::DetectRequest, &script, [&](quint64 request, const QString& profile, bool allowMedia) {
        QCOMPARE(profile, QString("detect0"));
        QCOMPARE(allowMedia, mode == 0);
        ++frames;
        if (frames == 2) QVERIFY(commands.contains("PositionOffset"));
        QVariantMap list{{"Count", 4}, {"Ambiguous", 0}, {"TestMedia", mode == 0}};
        for (int i = 0; i < 4; ++i) {
            const auto prefix = QString::number(i) + '.';
            list.insert(prefix + "Type", i + 1);
            list.insert(prefix + "X", i + 1);
            list.insert(prefix + "Y", 10);
            list.insert(prefix + "Ignored", 0);
        }
        QTimer::singleShot(0, &script, [&, request, list] { script.GetDetectionList(request, frames, list); });
    });
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 4500);
    QVERIFY2(finished.first()[0].toBool(), qPrintable(finished.first()[1].toString()));
    QCOMPARE(frames, mode ? 2 : 1);
    if (!mode) QVERIFY(commands.isEmpty());
    if (mode) {
        for (int i = 1; i <= 4; ++i) {
            QVERIFY(commands.join('\n').contains(QString("X%1").arg(50 + i)));
        }
    }
    QCOMPARE(commands.count("M03"), mode == 2 ? 4 : 0);
    QCOMPARE(commands.count("M05"), mode == 2 ? 4 : 0);
    QCOMPARE(commands.join('\n').contains("Z-275"), mode == 2);
}

void GScriptRuntimeTest::commandTour_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<QString>("completionVariable");
    QTest::newRow("language") << "00-language.gcode" << "LanguagePassed";
    QTest::newRow("math") << "01-math.gcode" << "MathPassed";
    QTest::newRow("cloud") << "02-cloud-mapping.gcode" << "CloudPassed";
    QTest::newRow("points") << "03-points-and-map.gcode" << "PointsPassed";
    QTest::newRow("routing") << "10-device-routing.gcode" << "RoutingPassed";
    QTest::newRow("vision") << "11-vision-tracking.gcode" << "VisionPassed";
    QTest::newRow("objects") << "12-object-primitives.gcode" << "ObjectsPassed";
    QTest::newRow("plugin") << "13-plugin.gcode" << "PluginPassed";
    QTest::newRow("legacy-area") << "14-legacy-area-query.gcode" << "AreaPassed";
    QTest::newRow("robot-queries-mock") << "20-robot-readonly.gcode" << "RobotQueriesPassed";
    QTest::newRow("expected-assert-failure") << "90-expected-assert-failure.gcode" << "";
    QTest::newRow("expected-wait-timeout") << "91-expected-wait-timeout.gcode" << "";
}

void GScriptRuntimeTest::commandTour()
{
    QFETCH(QString, fileName);
    QFETCH(QString, completionVariable);
    const QString root = QFINDTESTDATA("../../script-example/gscript-command-tour");
    QVERIFY(!root.isEmpty());
    QFile sourceFile(root + '/' + fileName);
    QVERIFY(sourceFile.open(QIODevice::ReadOnly));
    const QString source = QString::fromUtf8(sourceFile.readAll());
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QString previousDirectory = QDir::currentPath();
    QVERIFY(QDir::setCurrent(temporary.path()));
    const auto restoreDirectory = qScopeGuard([&]() { QDir::setCurrent(previousDirectory); });
    RuntimePrimitiveProvider provider;
    QString registrationError;
    QVERIFY(PluginExtensionRegistry::instance().registerGScriptProvider(
        "test.runtime", &provider, &provider, &registrationError));
    GcodeScript script;
    script.ProjectName = scope;
    script.ID = "tour";
    auto& variables = VariableManager::instance();
    variables.updateVarScoped(scope, "Examples.Isolated", 1, VariableManager::Persistence::Runtime);
    QSignalSpy logs(&script, &GcodeScript::LogMessage);
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QStringList dispatched;
    // No DeviceManager, serial port or socket is constructed in this fixture.
    connect(&script, &GcodeScript::SendGcodeToDevice, &script,
            [&](const QString& device, const QString& command) {
        dispatched.append(device + ':' + command);
        QTimer::singleShot(1, &script, [&script, device, command]() {
            QString reply = "Ok";
            if (command == "G28" || command == "Position") reply = "0,0,-300";
            if (command == "ROBOTMODEL") reply = "MODEL:Simulated";
            if (command == "FirmwareVersion") reply = "FirmwareVersion:simulated";
            script.GetResponse(device, reply);
        });
    });
    int captures = 0, updates = 0, claims = 0, releases = 0, completions = 0;
    int rectangleQueries = 0, edits = 0, removals = 0;
    int areaQueries = 0;
    connect(&script, &GcodeScript::DetectRequest, &script, [&](quint64 id, const QString&, bool) {
        QTimer::singleShot(0, &script, [&, id] {
            script.GetDetectionList(id, 1, {{"Count", 1}, {"0.X", 15}, {"0.Y", 5}, {"0.Type", 7}});
        });
    });
    connect(&script, &GcodeScript::GetObjectsRequest, &script,
            [&](int tracking, const QString& result, float minimum, float maximum, bool xDirection) {
        QCOMPARE(tracking, 0); QCOMPARE(result, "#Examples.Area");
        QCOMPARE(minimum, -100.0f); QCOMPARE(maximum, 100.0f);
        QCOMPARE(xDirection, areaQueries == 0);
        ++areaQueries;
        QTimer::singleShot(1, &script, [&script]() { script.GetResponse("tracking0", "Ok"); });
    });
    connect(&script, &GcodeScript::CaptureAndDetectRequest, &script,
            [&](quint64 id, int tracking) {
        QCOMPARE(tracking, 0);
        ++captures;
        QTimer::singleShot(1, &script, [&script, id, tracking]() {
            script.GetResponse(QString("vision%1").arg(tracking), QString("FrameReady:%1").arg(id));
        });
    });
    connect(&script, &GcodeScript::UpdateTrackingRequest, &script, [&](int tracking) {
        QCOMPARE(tracking, 0);
        ++updates;
        QTimer::singleShot(1, &script, [&script, tracking]() {
            script.GetResponse(QString("tracking%1").arg(tracking), "Ok");
        });
    });
    connect(&script, &GcodeScript::ClaimObjectRequest, &script,
            [&](int tracking, const QString& result, const QString& owner,
                float minX, float maxX, float minY, float maxY, int type, int lease) {
        QCOMPARE(tracking, 0); QCOMPARE(owner, "robot0");
        QCOMPARE(minX, -100.0f); QCOMPARE(maxX, 100.0f);
        QCOMPARE(minY, -100.0f); QCOMPARE(maxY, 100.0f);
        QCOMPARE(type, -1); QCOMPARE(lease, 5000);
        ++claims;
        variables.updateVarScoped(scope, result + ".Found", 1, VariableManager::Persistence::Runtime);
        variables.updateVarScoped(scope, result + ".UID", 42, VariableManager::Persistence::Runtime);
        QTimer::singleShot(1, &script, [&script, owner]() {
            script.GetResponse("tracking0:" + owner, "Claimed");
        });
    });
    connect(&script, &GcodeScript::ReleaseObjectRequest, &script,
            [&](int tracking, int uid, const QString& owner) {
        QCOMPARE(tracking, 0); QCOMPARE(uid, 42); QCOMPARE(owner, "robot0");
        ++releases;
        QTimer::singleShot(1, &script, [&script, owner]() { script.GetResponse("tracking0:" + owner, "Released"); });
    });
    connect(&script, &GcodeScript::CompleteObjectRequest, &script,
            [&](int tracking, int uid, const QString& owner) {
        QCOMPARE(tracking, 0); QCOMPARE(uid, 42); QCOMPARE(owner, "robot0");
        ++completions;
        QTimer::singleShot(1, &script, [&script, owner]() { script.GetResponse("tracking0:" + owner, "Completed"); });
    });
    connect(&script, &GcodeScript::ObjectsInRectangleRequest, &script,
            [&](quint64 id, int tracking, double minX, double maxX, double minY, double maxY, int type) {
        QCOMPARE(tracking, 0);
        QCOMPARE(minX, -100.0); QCOMPARE(maxX, 100.0);
        QCOMPARE(minY, -100.0); QCOMPARE(maxY, 100.0);
        QCOMPARE(type, -1);
        ++rectangleQueries;
        QTimer::singleShot(1, &script, [&script, id] {
            script.GetTrackingResponse(id, "tracking0", "Done", {{"Count", 1}, {"Status", "READY"}});
        });
    });
    connect(&script, &GcodeScript::SetObjectOffsetRequest, &script,
            [&](quint64 id, int tracking, int uid, const QString& owner, QVector3D offset, double angle) {
        QCOMPARE(tracking, 0); QCOMPARE(uid, 42); QCOMPARE(owner, "robot0");
        QCOMPARE(offset, QVector3D(2, -1, 0)); QCOMPARE(angle, 5.0);
        ++edits;
        QTimer::singleShot(1, &script, [&script, id] {
            script.GetTrackingResponse(id, "tracking0", "Updated", {});
        });
    });
    connect(&script, &GcodeScript::RemoveObjectRequest, &script,
            [&](quint64 id, int tracking, int uid, const QString& owner) {
        QCOMPARE(tracking, 0); QCOMPARE(uid, 42); QCOMPARE(owner, "robot0");
        ++removals;
        QTimer::singleShot(1, &script, [&script, id] {
            script.GetTrackingResponse(id, "tracking0", "Removed", {});
        });
    });
    QSignalSpy added(&script, &GcodeScript::AddObject);
    QSignalSpy cleared(&script, qOverload<QString>(&GcodeScript::DeleteAllObjects));
    QSignalSpy deleted(&script, &GcodeScript::DeleteObject);
    QSignalSpy pause(&script, &GcodeScript::PauseCamera);
    QSignalSpy capture(&script, &GcodeScript::CaptureCamera);
    QSignalSpy resume(&script, &GcodeScript::ResumeCamera);
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    if (completionVariable.isEmpty()) {
        const auto expected = fileName == "90-expected-assert-failure.gcode"
            ? GcodeScript::ExecutionState::Failed : GcodeScript::ExecutionState::Faulted;
        QCOMPARE(script.State(), expected);
        QVERIFY(!finished.first().first().toBool());
        QVERIFY(finished.first().at(1).toString().contains("EXPECTED"));
        QVERIFY(!variables.containsFullKeyScoped(scope, "Examples.Unreachable"));
    } else {
        QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()));
        QCOMPARE(script.State(), GcodeScript::ExecutionState::Completed);
        QCOMPARE(variables.getVarScoped(scope, "Examples." + completionVariable).toInt(), 1);
    }
    if (fileName == "10-device-routing.gcode") {
        QCOMPARE(dispatched.size(), 13);
        QVERIFY(dispatched.contains("robot0:G01 X15 F200"));
        QVERIFY(dispatched.contains("robot1:G01 X20"));
        QVERIFY(dispatched.contains("conveyor0:M311 S10"));
        QVERIFY(dispatched.contains("encoder0:M317"));
        QVERIFY(dispatched.contains("slider0:M320"));
        QVERIFY(dispatched.contains("device0:M42 P0"));
        QVERIFY(dispatched.contains("robot0:SYNC (10,0,0)"));
        QVERIFY(dispatched.contains("robot0:G04 P200 SYNC"));
    } else if (fileName == "20-robot-readonly.gcode") {
        QCOMPARE(dispatched, QStringList({"robot0:Position", "robot0:ROBOTMODEL"}));
        const QStringList messages = [&logs]() {
            QStringList values;
            for (const auto& event : logs)
                values.append(event.first().toString());
            return values;
        }();
        QVERIFY(messages.contains("0"));
        QVERIFY(messages.contains("-300"));
        QVERIFY(messages.contains("MODEL:Simulated"));
    } else {
        // Fault cleanup may emit a stop request; no other physical commands allowed.
        for (const QString& command : dispatched)
            QVERIFY2(command.endsWith(":M84"), qPrintable(command));
    }
    if (fileName == "00-language.gcode") {
        QVERIFY(std::any_of(logs.cbegin(), logs.cend(), [](const QList<QVariant>& event) {
            return event.first().toString() == QStringLiteral("PASS language");
        }));
    }
    if (fileName == "11-vision-tracking.gcode") {
        QCOMPARE(captures, 1); QCOMPARE(updates, 1); QCOMPARE(claims, 3);
        QCOMPARE(releases, 1); QCOMPARE(completions, 1);
        QCOMPARE(rectangleQueries, 1); QCOMPARE(edits, 1); QCOMPARE(removals, 1);
        QCOMPARE(pause.count(), 1); QCOMPARE(capture.count(), 1); QCOMPARE(resume.count(), 1);
    }
    if (fileName == "12-object-primitives.gcode") {
        QCOMPARE(added.count(), 1); QCOMPARE(cleared.count(), 1);
        QCOMPARE(added.first().at(0).toString(), "Examples.Parts");
        QCOMPARE(cleared.first().at(0).toString(), "Examples.Parts");
        QCOMPARE(deleted.count(), 2);
        QCOMPARE(deleted.at(0).at(0).toInt(), 0);
        QCOMPARE(deleted.at(1).at(0).toInt(), 3);
    }
    if (fileName == "14-legacy-area-query.gcode")
        QCOMPARE(areaQueries, 2);
}

void GScriptRuntimeTest::liveSpeedChangesWaitForTheNextOuterIteration_data()
{
    QTest::addColumn<bool>("whileCycle");
    QTest::newRow("for") << false;
    QTest::newRow("while") << true;
}

void GScriptRuntimeTest::liveSpeedChangesWaitForTheNextOuterIteration()
{
    QFETCH(bool, whileCycle);
    GcodeScript worker;
    worker.ProjectName = scope;
    const QString source = QStringLiteral("#Tuning.Shared = 50\n") +
        (whileCycle ? QStringLiteral("WHILE #Main < 2\n") : QStringLiteral("FOR #Main = 1 TO 2\n")) +
        QStringLiteral("    robot0 G01 X10 F[40]\n"
        "    FOR #Inner = 1 TO 2\n"
        "        robot0 G01 X0 F[#Tuning.Shared]\n"
        "    ENDFOR\n"
        "    robot0 G01 X5 F[#Tuning.Shared]\n") +
        (whileCycle ? QStringLiteral("    #Main = #Main + 1\nENDWHILE") : QStringLiteral("ENDFOR"));
    const auto lines = source.split('\n');
    QSignalSpy sent(&worker, &GcodeScript::SendGcodeToDevice);
    VariableManager::instance().updateVarScoped(scope, "Main", 0);
    worker.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(sent.size(), 1);
    QVERIFY(sent.at(0).at(1).toString().endsWith("F40"));
    const auto feed = worker.liveSpeed(2, lines.at(2));
    const auto other = worker.liveSpeed(4, lines.at(4));
    QVERIFY(feed && other);
    QCOMPARE(feed->active, 40.0);
    QCOMPARE(other->active, 50.0);
    QVERIFY(!worker.queueLiveSpeed(2, lines.at(2), feed->run, -4));
    QVERIFY(!worker.queueLiveSpeed(2, "robot0 G01 X10 F[41]", feed->run, 70));
    QVERIFY(worker.queueLiveSpeed(2, lines.at(2), feed->run, 60));
    QVERIFY(worker.queueLiveSpeed(2, lines.at(2), feed->run, 62.1));
    QVERIFY(worker.queueLiveSpeed(4, lines.at(4), other->run, 65));
    QCOMPARE(worker.liveSpeed(2, lines.at(2))->pending.value_or(0), 62.1);
    QCOMPARE(worker.liveSpeed(6, lines.at(6))->pending.value_or(0), 65.0);
    QCOMPARE(worker.GetGcodeScript(), source);
    for (int move = 1; move < 4; ++move) {
        worker.GetResponse("robot0", "Ok");
        QTRY_COMPARE(sent.size(), move + 1);
        QVERIFY(sent.last().at(1).toString().endsWith("F50"));
    }
    worker.GetResponse("robot0", "Ok");
    QTRY_COMPARE(sent.size(), 5);
    QVERIFY(sent.last().at(1).toString().endsWith("F62.1"));
    QVERIFY(!worker.liveSpeed(2, lines.at(2))->pending);
    for (int move = 5; move < 8; ++move) {
        worker.GetResponse("robot0", "Ok");
        QTRY_COMPARE(sent.size(), move + 1);
        QVERIFY(sent.last().at(1).toString().endsWith("F65"));
    }
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Tuning.Shared").toDouble(), 50.0);
    worker.GetResponse("robot0", "Ok");
    QTRY_VERIFY(!worker.IsRunning());
    VariableManager::instance().updateVarScoped(scope, "Main", 0);
    worker.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(sent.size(), 9);
    QVERIFY(sent.last().at(1).toString().endsWith("F40"));
    QVERIFY(!worker.queueLiveSpeed(2, lines.at(2), feed->run, 77));
    worker.Stop();
}

void GScriptRuntimeTest::liveOperandsCoverCoordinatesAndFeed()
{
    const auto move = GScriptSyntax::liveOperands("\tG01 Y100 F80");
    QCOMPARE(move.size(), 2);
    QCOMPARE(move.at(0).axis, QChar('Y'));
    QCOMPARE(move.at(0).text, QString("100"));
    QCOMPARE(move.at(0).start, 6);
    QVERIFY(move.at(0).signedSpeed);
    QCOMPARE(move.at(1).axis, QChar('F'));
    QCOMPARE(move.at(1).text, QString("80"));
    QVERIFY(!move.at(1).signedSpeed);

    // Expressions and coordinate variables stay out (a program recomputes and
    // checks those); a bracketed number and a speed variable are tunable.
    const auto mixed = GScriptSyntax::liveOperands("robot0 G01 X[#A + 5] Y[20] Z#Pick.Z F[#Tuning.Speed] ; Y5");
    QCOMPARE(mixed.size(), 2);
    QCOMPARE(mixed.at(0).axis, QChar('Y'));
    QCOMPARE(mixed.at(0).text, QString("20"));
    QCOMPARE(mixed.at(1).axis, QChar('F'));
    QCOMPARE(mixed.at(1).text, QString("#Tuning.Speed"));
    QVERIFY(GScriptSyntax::liveOperands("M03 S100").isEmpty());
    QVERIFY(GScriptSyntax::liveOperands("G28").isEmpty());

    // The speed helper still finds the feed among the coordinates.
    const auto speed = GScriptSyntax::liveSpeedOperand("G01 X10 Y5 F1500");
    QVERIFY(speed);
    QCOMPARE(speed->text, QString("1500"));
}

void GScriptRuntimeTest::liveCoordinatesTuneInTheNextIterationAndAreKept()
{
    GcodeScript worker;
    worker.ProjectName = scope;
    const QString source =
        "FOR #Pass = 1 TO 2\n"
        "    robot0 G01 Y-100 F800\n"
        "\trobot0 G01 Y100 F80\n"
        "ENDFOR";
    const auto lines = source.split('\n');
    QSignalSpy sent(&worker, &GcodeScript::SendGcodeToDevice);
    QSignalSpy kept(&worker, &GcodeScript::LiveValuesKept);
    worker.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(sent.size(), 1);
    QCOMPARE(sent.last().at(1).toString(), QString("G01 Y-100 F800"));

    const auto operands = GScriptSyntax::liveOperands(lines.at(1));
    QCOMPARE(operands.size(), 2);
    const int y = operands.at(0).start;
    const int feed = operands.at(1).start;
    const auto current = worker.liveValue(1, lines.at(1), y);
    QVERIFY(current);
    QCOMPARE(current->active, -100.0);
    QVERIFY(current->signedSpeed);
    QVERIFY(worker.queueLiveValue(1, lines.at(1), y, current->run, -80));
    QVERIFY(worker.queueLiveValue(1, lines.at(1), feed, current->run, 600));
    QVERIFY(!worker.queueLiveValue(1, lines.at(1), feed, current->run, -5));     // a feed stays positive
    QVERIFY(!worker.queueLiveValue(1, lines.at(1), y + 1, current->run, 1));      // not an operand
    QVERIFY(!worker.queueLiveValue(1, "robot0 G01 Y-99 F800", y, current->run, 1)); // stale source
    QCOMPARE(worker.liveValue(1, lines.at(1), y)->pending.value_or(0), -80.0);

    // The running iteration keeps its values; the next one takes both at once.
    worker.GetResponse("robot0", "Ok");
    QTRY_COMPARE(sent.size(), 2);
    QCOMPARE(sent.last().at(1).toString(), QString("G01 Y100 F80"));
    worker.GetResponse("robot0", "Ok");
    QTRY_COMPARE(sent.size(), 3);
    QCOMPARE(sent.last().at(1).toString(), QString("G01 Y-80 F600"));
    QCOMPARE(worker.liveValue(1, lines.at(1), y)->active, -80.0);
    QVERIFY(!worker.liveValue(1, lines.at(1), y)->pending);
    QCOMPARE(worker.GetGcodeScript(), source);

    worker.GetResponse("robot0", "Ok");
    QTRY_COMPARE(sent.size(), 4);
    QCOMPARE(sent.last().at(1).toString(), QString("G01 Y100 F80"));
    worker.GetResponse("robot0", "Ok");
    QTRY_VERIFY(!worker.IsRunning());

    // Values that took effect are reported once, for writing back into the source.
    QTRY_COMPARE(kept.size(), 1);
    QVariantList edits = kept.first().at(0).toList();
    QCOMPARE(edits.size(), 2);
    std::sort(edits.begin(), edits.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap().value("start").toInt() > b.toMap().value("start").toInt();
    });
    QString line = lines.at(1);
    for (const QVariant& edit : std::as_const(edits)) {
        const QVariantMap value = edit.toMap();
        QCOMPARE(value.value("line").toInt(), 1);
        QCOMPARE(value.value("source").toString(), lines.at(1));
        line.replace(value.value("start").toInt(), value.value("length").toInt(), value.value("text").toString());
    }
    QCOMPARE(line, QString("    robot0 G01 Y-80 F600"));
}

void GScriptRuntimeTest::liveValuesOnlyChangeLinesInsideTheRepeatedCycle()
{
    GcodeScript worker;
    worker.ProjectName = scope;
    const QString source =
        "robot0 G01 X100 F1000\n"
        "FOR #Wait = 1 TO 2\n"
        "    robot0 G01 Z-300 F500\n"
        "ENDFOR\n"
        "robot0 G01 X110 F1000";
    const auto lines = source.split('\n');
    QSignalSpy sent(&worker, &GcodeScript::SendGcodeToDevice);
    worker.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(sent.size(), 1);
    const int z = GScriptSyntax::liveOperands(lines.at(2)).at(0).start;
    const int x = GScriptSyntax::liveOperands(lines.at(4)).at(0).start;
    const auto run = worker.liveValue(2, lines.at(2), z);
    QVERIFY(run);
    QVERIFY(worker.queueLiveValue(2, lines.at(2), z, run->run, -310));
    QVERIFY(worker.queueLiveValue(4, lines.at(4), x, run->run, 120));

    // Entering the loop starts its first cycle: the Z move, which has not run
    // yet in this run, takes the tuned value in both passes.
    worker.GetResponse("robot0", "Ok");
    QTRY_COMPARE(sent.size(), 2);
    QCOMPARE(sent.last().at(1).toString(), QString("G01 Z-310 F500"));
    worker.GetResponse("robot0", "Ok");
    QTRY_COMPARE(sent.size(), 3);
    QCOMPARE(sent.last().at(1).toString(), QString("G01 Z-310 F500"));
    // The move after the loop is not part of the repeated cycle: it keeps its
    // written value and the tuned one stays queued.
    worker.GetResponse("robot0", "Ok");
    QTRY_COMPARE(sent.size(), 4);
    QCOMPARE(sent.last().at(1).toString(), QString("G01 X110 F1000"));
    QCOMPARE(worker.liveValue(4, lines.at(4), x)->pending.value_or(0), 120.0);
    worker.Stop();
}

void GScriptRuntimeTest::liveValuesInsideACalledFunctionApplyAtTheCallersCycle()
{
    GcodeScript worker;
    worker.ProjectName = scope;
    const QString source =
        "LABEL Main\n"
        "Pick()\n"
        "JUMP Main\n"
        "FUNCTION Pick()\n"
        "    Lower()\n"
        "ENDFUNCTION\n"
        "FUNCTION Lower()\n"
        "    robot0 G01 Z-300 F[500]\n"
        "ENDFUNCTION";
    const auto lines = source.split('\n');
    QSignalSpy sent(&worker, &GcodeScript::SendGcodeToDevice);
    worker.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(sent.size(), 1);
    QCOMPARE(sent.last().at(1).toString(), QString("G01 Z-300 F500"));
    const auto operands = GScriptSyntax::liveOperands(lines.at(7));
    const int z = operands.at(0).start;
    const int feed = operands.at(1).start;
    const auto run = worker.liveValue(7, lines.at(7), feed);
    QVERIFY(run);
    QVERIFY(worker.queueLiveValue(7, lines.at(7), z, run->run, -310));
    QVERIFY(worker.queueLiveValue(7, lines.at(7), feed, run->run, 650));
    // Main calls Pick(), which calls Lower(): its move belongs to the Main pass.
    worker.GetResponse("robot0", "Ok");
    QTRY_COMPARE(sent.size(), 2);
    QCOMPARE(sent.last().at(1).toString(), QString("G01 Z-310 F650"));
    QVERIFY(!worker.liveValue(7, lines.at(7), z)->pending);
    worker.Stop();
}

void GScriptRuntimeTest::aPollingLoopBetweenCallsDoesNotSwitchTheirCoordinates()
{
    GcodeScript worker;
    worker.ProjectName = scope;
    const QString source =
        "Approach()\n"
        "#Poll = 0\n"
        "WHILE #Poll < 2\n"
        "    #Poll = #Poll + 1\n"
        "    IF #Poll > 5 THEN Descend()\n"
        "    Probe()\n"
        "ENDWHILE\n"
        "Descend()\n"
        "FUNCTION Approach()\n"
        "    robot0 G01 X100 F1000\n"
        "ENDFUNCTION\n"
        "FUNCTION Probe()\n"
        "    robot0 G01 Z-300 F500\n"
        "ENDFUNCTION\n"
        "FUNCTION Descend()\n"
        "    robot0 G01 X100 Z-320 F1000\n"
        "ENDFUNCTION";
    const auto lines = source.split('\n');
    QSignalSpy sent(&worker, &GcodeScript::SendGcodeToDevice);
    worker.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(sent.size(), 1);
    QCOMPARE(sent.last().at(1).toString(), QString("G01 X100 F1000"));
    worker.GetResponse("robot0", "Ok");
    QTRY_COMPARE(sent.size(), 2);
    QCOMPARE(sent.last().at(1).toString(), QString("G01 Z-300 F500"));

    // The approach already ran; both X values and the probe depth are tuned
    // while the robot polls.
    const int approach = GScriptSyntax::liveOperands(lines.at(9)).at(0).start;
    const int probe = GScriptSyntax::liveOperands(lines.at(12)).at(0).start;
    const int descend = GScriptSyntax::liveOperands(lines.at(15)).at(0).start;
    const auto run = worker.liveValue(9, lines.at(9), approach);
    QVERIFY(run);
    QVERIFY(worker.queueLiveValue(9, lines.at(9), approach, run->run, 120));
    QVERIFY(worker.queueLiveValue(12, lines.at(12), probe, run->run, -310));
    QVERIFY(worker.queueLiveValue(15, lines.at(15), descend, run->run, 120));

    // The polling loop calls Probe(), so the next poll takes its new depth.
    // Approach() runs only before it, and Descend() also runs after it (the
    // call inside the loop is conditional), so the descent still lines up
    // with the approach that already ran.
    worker.GetResponse("robot0", "Ok");
    QTRY_COMPARE(sent.size(), 3);
    QCOMPARE(sent.last().at(1).toString(), QString("G01 Z-310 F500"));
    worker.GetResponse("robot0", "Ok");
    QTRY_COMPARE(sent.size(), 4);
    QCOMPARE(sent.last().at(1).toString(), QString("G01 X100 Z-320 F1000"));
    QCOMPARE(worker.liveValue(15, lines.at(15), descend)->pending.value_or(0), 120.0);
    QCOMPARE(worker.liveValue(9, lines.at(9), approach)->pending.value_or(0), 120.0);
    worker.Stop();
}

void GScriptRuntimeTest::tunedCoordinatesSwitchOnlyBetweenPasses_data()
{
    // Each tune is {line, operand index, value}, queued right after the
    // `tuneAfter`-th move was sent. `expected` lists every move sent, in order.
    QTest::addColumn<QString>("source");
    QTest::addColumn<int>("tuneAfter");
    QTest::addColumn<QVariantList>("tunes");
    QTest::addColumn<QStringList>("expected");
    const auto tune = [](int line, int operand, double value) {
        return QVariant(QVariantList{line, operand, value});
    };
    const QStringList approachAndDescent{
        "G01 X100 Z-250 F1000", "G01 X100 Z-300 F500", "G01 X110 Z-250 F1000", "G01 X110 Z-300 F500"};

    // Calls resolve the way the runtime runs them.
    QTest::newRow("o-subprogram called by name")
        << QStringLiteral("LABEL Main\nrobot0 G01 X100 Z-250 F1000\nPick()\nJUMP Main\n"
                          "O_Pick\nrobot0 G01 X100 Z-300 F500\nM99")
        << 1 << QVariantList{tune(1, 0, 110), tune(5, 0, 110)} << approachAndDescent;
    QTest::newRow("o-subprogram through M98")
        << QStringLiteral("LABEL Main\nrobot0 G01 X100 Z-250 F1000\nM98 PPick_Down\nJUMP Main\n"
                          "OPickDown\nrobot0 G01 X100 Z-300 F500\nM99")
        << 1 << QVariantList{tune(1, 0, 110), tune(5, 0, 110)} << approachAndDescent;
    QTest::newRow("function named with #")
        << QStringLiteral("LABEL Main\nrobot0 G01 X100 Z-250 F1000\nPick()\nJUMP Main\n"
                          "FUNCTION #Pick()\nrobot0 G01 X100 Z-300 F500\nENDFUNCTION")
        << 1 << QVariantList{tune(1, 0, 110), tune(5, 0, 110)} << approachAndDescent;
    QTest::newRow("function before an o-subprogram of the same name")
        << QStringLiteral("LABEL Main\nrobot0 G01 X100 Z-250 F1000\nPick()\nJUMP Main\n"
                          "FUNCTION Pick()\nrobot0 G01 X100 Z-300 F500\nENDFUNCTION\n"
                          "OPick\nrobot0 G01 X0 Z-200 F500\nM99")
        << 1 << QVariantList{tune(1, 0, 110), tune(5, 0, 110)} << approachAndDescent;

    // Label blocks entered and left by JUMPs: only the back-edge that ends
    // the pass switches coordinates, and it switches all the blocks it runs.
    QTest::newRow("helper block after the main loop")
        << QStringLiteral("LABEL Main\nrobot0 G01 X100 F1000\nJUMP WaitPart\nLABEL AfterWait\n"
                          "robot0 G01 X200 F1000\nJUMP Main\nLABEL WaitPart\nrobot0 G01 Z-300 F500\n"
                          "JUMP AfterWait")
        << 1 << QVariantList{tune(1, 0, 110), tune(4, 0, 210), tune(7, 0, -310)}
        << QStringList{"G01 X100 F1000", "G01 Z-300 F500", "G01 X200 F1000",
                       "G01 X110 F1000", "G01 Z-310 F500", "G01 X210 F1000"};
    QTest::newRow("helper block before the main loop")
        << QStringLiteral("JUMP Main\nLABEL WaitPart\nrobot0 G01 Z-300 F500\nJUMP AfterWait\n"
                          "LABEL Main\nrobot0 G01 X100 F1000\nJUMP WaitPart\nLABEL AfterWait\n"
                          "robot0 G01 X200 F1000\nJUMP Main")
        << 1 << QVariantList{tune(5, 0, 110), tune(8, 0, 210), tune(2, 0, -310)}
        << QStringList{"G01 X100 F1000", "G01 Z-300 F500", "G01 X200 F1000",
                       "G01 X110 F1000", "G01 Z-310 F500", "G01 X210 F1000"};
    QTest::newRow("chain of three blocks")
        << QStringLiteral("LABEL Main\nrobot0 G01 X100 F1000\nJUMP Pick\nLABEL Back\n"
                          "robot0 G01 X200 F1000\nJUMP Main\nLABEL Pick\nrobot0 G01 Z-300 F500\n"
                          "JUMP Grip\nLABEL AfterGrip\nrobot0 G01 Z-100 F500\nJUMP Back\n"
                          "LABEL Grip\nrobot0 G01 Z-310 F200\nJUMP AfterGrip")
        << 1 << QVariantList{tune(1, 0, 110), tune(4, 0, 210), tune(7, 0, -305), tune(10, 0, -110)}
        << QStringList{"G01 X100 F1000", "G01 Z-300 F500", "G01 Z-310 F200", "G01 Z-100 F500",
                       "G01 X200 F1000", "G01 X110 F1000", "G01 Z-305 F500", "G01 Z-310 F200",
                       "G01 Z-110 F500", "G01 X210 F1000"};
    QTest::newRow("conditional restart above the main loop")
        << QStringLiteral("#Fault = 0\nLABEL Restart\nrobot0 G01 Z0 F1000\nLABEL Main\n"
                          "robot0 G01 X100 F1000\nIF #Fault == 1 THEN JUMP Restart\n"
                          "robot0 G01 X200 F1000\nJUMP Main")
        << 2 << QVariantList{tune(4, 0, 110), tune(6, 0, 210)}
        << QStringList{"G01 Z0 F1000", "G01 X100 F1000", "G01 X200 F1000",
                       "G01 X110 F1000", "G01 X210 F1000"};
    QTest::newRow("init statement inside the jump blocks")
        << QStringLiteral("JUMP Init\nLABEL WaitPart\nrobot0 G01 Z-300 F500\nJUMP AfterWait\n"
                          "LABEL Init\n#Count = 0\nLABEL Main\nrobot0 G01 X100 F1000\nJUMP WaitPart\n"
                          "LABEL AfterWait\nrobot0 G01 X200 F1000\nJUMP Main")
        << 1 << QVariantList{tune(7, 0, 110), tune(10, 0, 210), tune(2, 0, -310)}
        << QStringList{"G01 X100 F1000", "G01 Z-300 F500", "G01 X200 F1000",
                       "G01 X110 F1000", "G01 Z-310 F500", "G01 X210 F1000"};
    // Entered at Main, the loop only jumps back to Pick: that back-edge falls
    // between the hover and the descent, so coordinates keep their values.
    QTest::newRow("loop whose only back-edge is mid-pass")
        << QStringLiteral("JUMP Main\nLABEL Pick\nrobot0 G01 X100 Z-300 F500\n"
                          "robot0 G01 X100 Z-250 F1000\nrobot0 G01 X300 Z-250 F1000\nJUMP Main\n"
                          "LABEL Main\nrobot0 G01 X100 Z-250 F1000\nJUMP Pick")
        << 1 << QVariantList{tune(7, 0, 110), tune(2, 0, 110), tune(3, 0, 110)}
        << QStringList{"G01 X100 Z-250 F1000", "G01 X100 Z-300 F500", "G01 X100 Z-250 F1000",
                       "G01 X300 Z-250 F1000", "G01 X100 Z-250 F1000", "G01 X100 Z-300 F500"};

    // The main loop lives in a body that runs once.
    const QStringList loopInBody{
        "G01 X100 Z-250 F1000", "G01 X100 Z-300 F500", "G01 X110 Z-250 F1000", "G01 X110 Z-300 F500"};
    QTest::newRow("loop inside a function")
        << QStringLiteral("Main()\nFUNCTION Main()\nWHILE 1\nrobot0 G01 X100 Z-250 F1000\n"
                          "robot0 G01 X100 Z-300 F500\nENDWHILE\nENDFUNCTION")
        << 1 << QVariantList{tune(3, 0, 110), tune(4, 0, 110)} << loopInBody;
    QTest::newRow("loop inside an o-subprogram")
        << QStringLiteral("M98 PMain\nOMain\nFOR #i = 1 TO 99\nrobot0 G01 X100 Z-250 F1000\n"
                          "robot0 G01 X100 Z-300 F500\nENDFOR\nM99")
        << 1 << QVariantList{tune(3, 0, 110), tune(4, 0, 110)} << loopInBody;
    QTest::newRow("loop inside a function calls another")
        << QStringLiteral("Main()\nFUNCTION Main()\nWHILE 1\nrobot0 G01 X100 Z-250 F1000\nPick()\n"
                          "ENDWHILE\nENDFUNCTION\nFUNCTION Pick()\nrobot0 G01 X100 Z-300 F500\nENDFUNCTION")
        << 1 << QVariantList{tune(3, 0, 110), tune(8, 0, 110)} << loopInBody;
    // The second pass detours through Recover: it already runs the new Z,
    // like the rest of that pass.
    QTest::newRow("two jumps back to the same label")
        << QStringLiteral("#Pass = 0\nLABEL Main\n#Pass = #Pass + 1\nrobot0 G01 X100 F1000\n"
                          "IF #Pass == 2 THEN JUMP Recover\nrobot0 G01 X200 F1000\nJUMP Main\n"
                          "LABEL Recover\nrobot0 G01 Z0 F1000\nJUMP Main")
        << 1 << QVariantList{tune(3, 0, 110), tune(5, 0, 210), tune(8, 0, -5)}
        << QStringList{"G01 X100 F1000", "G01 X200 F1000", "G01 X110 F1000", "G01 Z-5 F1000",
                       "G01 X110 F1000", "G01 X210 F1000"};
}

void GScriptRuntimeTest::tunedCoordinatesSwitchOnlyBetweenPasses()
{
    QFETCH(QString, source);
    QFETCH(int, tuneAfter);
    QFETCH(QVariantList, tunes);
    QFETCH(QStringList, expected);
    GcodeScript worker;
    worker.ProjectName = scope;
    const auto lines = source.split('\n');
    QSignalSpy sent(&worker, &GcodeScript::SendGcodeToDevice);
    worker.ExecuteGcode(source, GcodeScript::BEGIN);
    for (int move = 0; move < expected.size(); ++move) {
        if (move > 0)
            worker.GetResponse("robot0", "Ok");
        QTRY_COMPARE(sent.size(), move + 1);
        QCOMPARE(sent.last().at(1).toString(), expected.at(move));
        if (move + 1 != tuneAfter)
            continue;
        for (const QVariant& item : std::as_const(tunes)) {
            const QVariantList value = item.toList();
            const int line = value.at(0).toInt();
            const int start = GScriptSyntax::liveOperands(lines.at(line)).at(value.at(1).toInt()).start;
            const auto current = worker.liveValue(line, lines.at(line), start);
            QVERIFY2(current, qPrintable(QStringLiteral("line %1 is not tunable").arg(line)));
            QVERIFY(worker.queueLiveValue(line, lines.at(line), start, current->run, value.at(2).toDouble()));
        }
    }
    worker.Stop();
}

void GScriptRuntimeTest::aRejectedTunedValueIsNotKept()
{
    GcodeScript worker;
    worker.ProjectName = scope;
    const QString source =
        "FOR #Pass = 1 TO 2\n"
        "    robot0 G01 Y-100 F800\n"
        "    robot0 G01 Y100 F80\n"
        "ENDFOR";
    const auto lines = source.split('\n');
    QSignalSpy sent(&worker, &GcodeScript::SendGcodeToDevice);
    QSignalSpy kept(&worker, &GcodeScript::LiveValuesKept);
    worker.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(sent.size(), 1);
    const int y = GScriptSyntax::liveOperands(lines.at(1)).at(0).start;
    const int feed = GScriptSyntax::liveOperands(lines.at(2)).at(1).start;
    const auto run = worker.liveValue(1, lines.at(1), y);
    QVERIFY(run);
    QVERIFY(worker.queueLiveValue(1, lines.at(1), y, run->run, -480));
    QVERIFY(worker.queueLiveValue(2, lines.at(2), feed, run->run, 90));
    worker.GetResponse("robot0", "Ok");
    QTRY_COMPARE(sent.size(), 2);
    worker.GetResponse("robot0", "Ok");
    QTRY_COMPARE(sent.size(), 3);
    QCOMPARE(sent.at(2).at(1).toString(), QString("G01 Y-480 F800"));
    worker.GetResponse("robot0", "Unknown:DesiredPoint is outside the moving area!");
    QTRY_VERIFY(!worker.IsRunning());
    QTRY_COMPARE(kept.size(), 1);
    const QVariantList edits = kept.first().at(0).toList();
    QCOMPARE(edits.size(), 1);  // the rejected Y-480 is dropped; the feed tuned on another line stays
    QCOMPARE(edits.first().toMap().value("line").toInt(), 2);
    QCOMPARE(edits.first().toMap().value("text").toString(), QString("90"));
}

void GScriptRuntimeTest::aNamedCycleLatchesSpeedAfterItsNestedLoop()
{
    GcodeScript worker;
    worker.ProjectName = scope;
    const QString source =
        "LABEL Cycle\n"
        "FOR #Pick = 1 TO 2\n"
        "    conveyor0 M311 20\n"
        "ENDFOR\n"
        "JUMP Cycle";
    const QString line = "    conveyor0 M311 20";
    QSignalSpy sent(&worker, &GcodeScript::SendGcodeToDevice);
    worker.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(sent.size(), 1);
    const auto speed = worker.liveSpeed(2, line);
    QVERIFY(speed && speed->signedSpeed);
    QVERIFY(worker.queueLiveSpeed(2, line, speed->run, -12.5));
    worker.GetResponse("conveyor0", "Ok");
    QTRY_COMPARE(sent.size(), 2);
    QCOMPARE(sent.last().at(1).toString(), QString("M311 20"));
    worker.GetResponse("conveyor0", "Ok");
    QTRY_COMPARE(sent.size(), 3);
    QCOMPARE(sent.last().at(1).toString(), QString("M311 -12.5"));
    worker.Stop();
}

QTEST_MAIN(GScriptRuntimeTest)
#include "tst_gscript_runtime.moc"
