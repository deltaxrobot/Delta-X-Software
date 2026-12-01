#include <QtTest>
#include "CellRecovery.h"
#include <QTemporaryDir>
#include <QUuid>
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
#include "AutomationRecipe.h"
#include "AutomationWorkflow.h"
#include "../automation_setup/CalibrationFixtures.h"
#include "VisionScriptBridge.h"
#include "GScriptEditorSupport.h"
#include <QElapsedTimer>
#include "GScriptAnalyzer.h"
#include "PluginExtensionRegistry.h"
#include "SoftwareManager.h"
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
    void composedWorkflowRunsSignalTimeoutAndProcedure();
    void composedWorkflowKeepsTrayIndicesAndStopsAtCapacity();
    void composedWorkflowPreviewHasNoExternalEffects();
    void composedPositioningPathSendsMotionWithoutToolOutputs();
    void composedWorkersSerializeSharedResource();
    void unifiedObjectCommandsRouteAndRejectForeignHandles();
    void unifiedLegacyObjectsUseRunOwnerAndCancelOnFinish();
    void unfinishedCheckpointFaultsOtherwiseCompletedProgram();
    void resourceWaitCancellationAndTimeout();
    void resourcesSerializeTwoRunningScripts();
    void checkpointFailureBlocksDeviceDispatch();
    void cycleEventsAreStructuredAndRejectInvalidEvidence();
    void calibratedJointPivotChangesCommands();
    void rotatedTrayUsesMeasuredBasis();
    void automationRecipes_data();
    void automationRecipes();
    void automationGripFailureIsBounded();
    void automationWithVisionBridge_data();
    void automationWithVisionBridge();
    void directPrimitiveCallsShareLegacyDispatch();
    void atomicHandoffAcrossWorkers_data();
    void atomicHandoffAcrossWorkers();
    void complexControlFlow_data();
    void complexControlFlow();
    void computationLoopCanStopAndRestart();
    void quotedProtocolPayloadIsUnchanged();
    void recoverableWaitRetriesAndLocalResult();
    void bracketedWaitRemainsLive();
    void invalidDurations_data();
    void invalidDurations();
    void detectorPickPlacePrograms_data();
    void detectorPickPlacePrograms();
    void detectorReadClaimAndComplete();
    void detectorConcurrentWorkersAndTour();
    void generatedUpstreamPickUsesCalibratedSpeed();
    void sharedConveyorGeneratedWorkersUseRealBridge();
    void encoderPocketsGeneratedWorkersUseRealBridge_data();
    void encoderPocketsGeneratedWorkersUseRealBridge();
    void detectorWaitStopAndTimeout();
    void detectorInvalidArguments_data();
    void detectorInvalidArguments();
    void init();
    void cleanup();
    void explicitDeviceAndPsendRouteDeterministically();
    void selectDeviceRoutesGenericCommands();
    void claimResolvesOwnerValueAndResultIdentifier();
    void localWhileAndSwitchStayInsideFunction();
    void concurrentUseOfOnePhysicalDeviceFaultsSecondThread();
    void deviceErrorFaultsImmediately_data();
    void deviceErrorFaultsImmediately();
    void unknownM98FaultsWithoutSendingToDevice();
    void waitUntilObservesRuntimeVariable();
    void waitUntilFaultsOnTimeout();
    void finalAsyncInstructionWaitsForCompletion_data();
    void finalAsyncInstructionWaitsForCompletion();
    void windowsLineEndingsResolveSubprograms();
    void commandTour_data();
    void commandTour();
    void visualBeltSpeedTune_data();
    void visualBeltSpeedTune();
    void liveBeltControls_data();
    void liveBeltControls();
    void commandTourCoverage();
    void globalScriptCounterIsAtomic();
    void pluginPrimitiveIsAnalyzedExecutedAndStored();
    void inlineCommentsRespectQuotedSemicolons();
    void macroAliasesDoNotModifyArgumentIdentifiers();

private:
    const QString scope = QStringLiteral("gscript_runtime_test");
};


namespace {
Automation::Recipe liveRecipe(Automation::Kind kind)
{
    auto r = Automation::defaults(kind);
    r.dryRun = false; r.commissioned = true; r.disjointWorkspaces = true;
    r.camera = "source"; r.targetCamera = "slots"; r.verifyCamera = "verify";
    r.angleVariable = "Adapter.Angle"; r.angleUidVariable = "Adapter.UID";
    r.barcodeVariable = "Adapter.Code"; r.barcodeUidVariable = "Adapter.UID";
    r.machineReady = "Machine.Ready"; r.machineDone = "Machine.Done";
    r.settleMs = 0; r.timeoutMs = 50;
    for (int i = 0; i < r.tools.size(); ++i) {
        r.tools[i].on = QString("M3 D%1").arg(i);
        r.tools[i].off = QString("M6 D%1").arg(i);
        r.tools[i].feedback = QString("Grip%1").arg(i);
    }
    for (auto& w : r.workers) {
        w.camera = QString("source%1").arg(w.robot);
        w.axes = 6; w.destination.u = 10; w.destination.v = 20;
        w.feedback = QString("WorkerGrip%1").arg(w.robot);
    }
    if (kind == Automation::Kind::Fixed) { r.axes=6; r.source.w=5; r.source.u=10; r.source.v=15; }
    QString calibrationError;
    if(!CalibrationFixtures::commission(r,&calibrationError))qFatal("Calibration fixture: %s",qPrintable(calibrationError));
    return r;
}
}
namespace {
void attachRecovery(GcodeScript& script) {
    static QTemporaryDir directory;
    script.setRecoveryStore(std::make_shared<CellRecovery>("runtime-test",directory.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces))));
}
}

void GScriptRuntimeTest::composedWorkflowRunsSignalTimeoutAndProcedure()
{
    namespace W=Automation::Workflow;
    auto d=W::blank();d.dryRun=false;
    auto done=W::step("assign");done["args"]=QJsonObject{{"variable","Flow.Done"},{"expression","#Flow.Done + 1"}};d.procedures["finishBatch"]={done};
    auto init=W::step("assign");init["args"]=QJsonObject{{"variable","Flow.Done"},{"expression","0"}};
    auto call=W::step("call");call["args"]=QJsonObject{{"procedure","finishBatch"}};
    auto wait=W::step("wait");auto args=wait["args"].toObject();args["expression"]="0";args["timeoutMs"]=20;wait["args"]=args;wait["otherwise"]=QJsonArray{call};
    auto loop=W::step("repeat");args=loop["args"].toObject();args["count"]="3";loop["args"]=args;loop["steps"]=QJsonArray{wait};d.workers[0].steps={init,loop};
    const auto b=W::compile(d);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));
    GcodeScript script;script.ProjectName=scope;attachRecovery(script);QSignalSpy ended(&script,&GcodeScript::ExecutionFinished),hardware(&script,&GcodeScript::SendGcodeToDevice);
    script.ExecuteGcode(b.programs[0].source,GcodeScript::BEGIN);QTRY_COMPARE(ended.count(),1);QVERIFY2(ended.first().first().toBool(),qPrintable(ended.first()[1].toString()));
    QCOMPARE(VariableManager::instance().getVarScoped(scope,"Flow.Done").toInt(),3);QCOMPARE(VariableManager::instance().getVarScoped(scope,"Batch.Ready").toInt(),0);QVERIFY(hardware.isEmpty());
}
void GScriptRuntimeTest::composedWorkflowKeepsTrayIndicesAndStopsAtCapacity()
{
    namespace W=Automation::Workflow;
    auto r=liveRecipe(Automation::Kind::Tray);r.axes=3;r.sourceGrid.columns=2;r.sourceGrid.rows=r.sourceGrid.layers=1;r.cycles=1;
    QString error;QVERIFY2(CalibrationFixtures::commission(r,&error),qPrintable(error));
    auto d=W::fromRecipe(r);d.dryRun=false;const auto op=d.workers[0].steps[0];auto repeat=W::step("repeat");auto a=repeat["args"].toObject();a["count"]="3";repeat["args"]=a;repeat["steps"]=QJsonArray{op};d.workers[0].steps={repeat};
    const auto b=W::compile(d);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));QVERIFY2(Automation::Calibration::checkProgram(b.programs[0].source,r.calibrationContext,&error),qPrintable(error));
    GcodeScript script;script.ProjectName=scope;attachRecovery(script);QSignalSpy ended(&script,&GcodeScript::ExecutionFinished);int grips=0;QStringList move;
    connect(&script,&GcodeScript::SendGcodeToDevice,&script,[&](QString device,QString command){move<<command;
        if(command=="M3 D0"){++grips;VariableManager::instance().updateVarScoped(scope,"Grip0",1);}
        if(command=="M6 D0")VariableManager::instance().updateVarScoped(scope,"Grip0",0);
        QTimer::singleShot(0,&script,[&,device]{script.GetResponse(device,"Ok");});
    });
    script.ExecuteGcode(b.programs[0].source,GcodeScript::BEGIN);QTRY_COMPARE(ended.count(),1);QVERIFY(!ended.first().first().toBool());QVERIFY2(ended.first()[1].toString().contains("Pattern exhausted"),qPrintable(ended.first()[1].toString()));QCOMPARE(grips,2);
    const auto ns="Flow_"+d.id+"_"+d.workers[0].id+"_operation1";QCOMPARE(VariableManager::instance().getVarScoped(scope,ns+".SourceIndex").toInt(),2);
}
void GScriptRuntimeTest::composedPositioningPathSendsMotionWithoutToolOutputs()
{
    namespace W=Automation::Workflow;auto r=liveRecipe(Automation::Kind::Path);r.pathToolEnabled=false;r.cycles=1;
    QString error;QVERIFY2(CalibrationFixtures::commission(r,&error),qPrintable(error));auto d=W::fromRecipe(r);d.dryRun=false;const auto b=W::compile(d);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));
    GcodeScript script;script.ProjectName=scope;attachRecovery(script);QSignalSpy ended(&script,&GcodeScript::ExecutionFinished);QStringList sent;
    connect(&script,&GcodeScript::SendGcodeToDevice,&script,[&](QString device,QString command){sent<<command;QTimer::singleShot(0,&script,[&,device]{script.GetResponse(device,"Ok");});});
    script.ExecuteGcode(b.programs[0].source,GcodeScript::BEGIN);QTRY_COMPARE(ended.count(),1);QVERIFY2(ended.first().first().toBool(),qPrintable(ended.first()[1].toString()));QVERIFY(!sent.isEmpty());
    for(const auto& command:sent)QVERIFY2(!QRegularExpression("^M0?[356](?: |$)").match(command).hasMatch(),qPrintable(command));
}
void GScriptRuntimeTest::composedWorkflowPreviewHasNoExternalEffects()
{
    namespace W=Automation::Workflow;
    auto r=Automation::defaults(Automation::Kind::Fixed);auto d=W::fromRecipe(r);
    auto detect=W::step("detect");auto condition=W::step("condition");condition["args"]=QJsonObject{{"expression","#Inspection.Ready == 1 AND #Inspection.Pass == 1"}};
    auto lock=W::step("resource");lock["steps"]=QJsonArray{W::step("output"),d.workers[0].steps[0]};condition["steps"]=QJsonArray{lock};d.workers[0].steps={detect,condition};
    const auto b=W::compile(d);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));
    GcodeScript script;script.ProjectName=scope;QSignalSpy ended(&script,&GcodeScript::ExecutionFinished),hardware(&script,&GcodeScript::SendGcodeToDevice),detector(&script,&GcodeScript::DetectorRequest);
    script.ExecuteGcode(b.programs[0].source,GcodeScript::BEGIN);QTRY_COMPARE(ended.count(),1);QVERIFY2(ended.first().first().toBool(),qPrintable(ended.first()[1].toString()));QVERIFY(hardware.isEmpty());QVERIFY(detector.isEmpty());
}
void GScriptRuntimeTest::composedWorkersSerializeSharedResource()
{
    namespace W=Automation::Workflow;
    auto d=W::blank();d.dryRun=false;
    auto count=W::step("assign");count["args"]=QJsonObject{{"variable","Shared.Count"},{"expression","#Shared.Count + 1"}};
    auto delay=W::step("delay");auto a=delay["args"].toObject();a["ms"]=20;delay["args"]=a;
    auto lock=W::step("resource");lock["steps"]=QJsonArray{count,delay};d.workers[0].steps={lock};
    W::Worker other;other.id="other";other.robot=1;auto otherLock=W::step("resource");auto otherCount=W::step("assign");otherCount["args"]=count["args"];otherLock["steps"]=QJsonArray{otherCount};other.steps={otherLock};d.workers.append(other);
    const auto b=W::compile(d);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));
    QTemporaryDir dir;auto store=std::make_shared<CellRecovery>("shared-flow",dir.path());GcodeScript first,second;first.ProjectName=second.ProjectName=scope;first.ID="flow-a";second.ID="flow-b";first.setRecoveryStore(store);second.setRecoveryStore(store);
    QSignalSpy doneA(&first,&GcodeScript::ExecutionFinished),doneB(&second,&GcodeScript::ExecutionFinished);VariableManager::instance().updateVarScoped(scope,"Shared.Count",0);
    first.ExecuteGcode(b.programs[0].source,GcodeScript::BEGIN);second.ExecuteGcode(b.programs[1].source,GcodeScript::BEGIN);
    QTRY_COMPARE(doneA.count(),1);QTRY_COMPARE(doneB.count(),1);QVERIFY(doneA.first().first().toBool());QVERIFY(doneB.first().first().toBool());QCOMPARE(VariableManager::instance().getVarScoped(scope,"Shared.Count").toInt(),2);QVERIFY(!store->required());
}

void GScriptRuntimeTest::resourceWaitCancellationAndTimeout()
{
    for (bool cancel : {false, true}) {
        QTemporaryDir dir; auto store = std::make_shared<CellRecovery>("wait", dir.path());
        QString error;
        QVERIFY(store->begin("holder", "other", QString(64, 'a'), &error));
        QCOMPARE(store->lockResource("holder", "station", &error), 1);
        GcodeScript script; script.ProjectName = scope; script.setRecoveryStore(store);
        QSignalSpy ended(&script, &GcodeScript::ExecutionFinished);
        QSignalSpy hardware(&script, &GcodeScript::SendGcodeToDevice);
        script.ExecuteGcode("M98 PresourceLock(\"station\", 30)\nSELECT robot0\nG01 X1", GcodeScript::BEGIN);
        if (cancel) script.Stop();
        QTRY_COMPARE(ended.size(), 1); QVERIFY(!ended.first().first().toBool());
        QVERIFY(store->unlockResource("holder", "station", &error));
        QVERIFY(store->finish("holder", true, "", &error));
        QTest::qWait(50); QVERIFY(hardware.isEmpty());
        ended.clear();
        script.ExecuteGcode("M98 PresourceLock(\"station\", 100)\nM98 PresourceUnlock(\"station\")", GcodeScript::BEGIN);
        QTRY_COMPARE(ended.size(), 1); QVERIFY(ended.first().first().toBool());
        QVERIFY(!store->required()); QVERIFY(hardware.isEmpty());
    }
}

void GScriptRuntimeTest::unfinishedCheckpointFaultsOtherwiseCompletedProgram()
{
    GcodeScript script; script.ProjectName = scope; attachRecovery(script);
    QSignalSpy ended(&script, &GcodeScript::ExecutionFinished);
    QSignalSpy hardware(&script, &GcodeScript::SendGcodeToDevice);
    script.ExecuteGcode("M98 Pcheckpoint(\"approaching\", 1, \"part\", robot0, 0, \"sensor\")", GcodeScript::BEGIN);
    QTRY_COMPARE(ended.size(), 1);
    QVERIFY(!ended.first().first().toBool());
    QCOMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    QVERIFY(hardware.isEmpty());
}

void GScriptRuntimeTest::resourcesSerializeTwoRunningScripts()
{
    QTemporaryDir dir;auto store=std::make_shared<CellRecovery>("parallel",dir.path());
    GcodeScript first, second;first.ProjectName=second.ProjectName=scope;first.ID="resource0";second.ID="resource1";
    first.setRecoveryStore(store);second.setRecoveryStore(store);
    QSignalSpy a(&first,&GcodeScript::ExecutionFinished),b(&second,&GcodeScript::ExecutionFinished);
    QStringList order;
    auto receive=[&](GcodeScript& script) { connect(&script,&GcodeScript::SendGcodeToDevice,&script,[&,target=&script](QString device,QString command){order<<command;QTimer::singleShot(20,target,[target,device]{target->GetResponse(device,"Ok");});}); };
    receive(first);receive(second);
    first.ExecuteGcode("M98 PresourceLock(\"station\", 1000)\nSELECT robot0\nG01 X1\nM98 Pdelay(40)\nM98 PresourceUnlock(\"station\")",GcodeScript::BEGIN);
    second.ExecuteGcode("M98 PresourceLock(\"station\", 1000)\nSELECT robot1\nG01 X2\nM98 PresourceUnlock(\"station\")",GcodeScript::BEGIN);
    QTRY_COMPARE(a.size(),1);QTRY_COMPARE(b.size(),1);
    QVERIFY(a.first().first().toBool());QVERIFY(b.first().first().toBool());
    QCOMPARE(order,QStringList({"G01 X1","G01 X2"}));QVERIFY(!store->required());
}

void GScriptRuntimeTest::checkpointFailureBlocksDeviceDispatch()
{
    QTemporaryDir dir;
    auto store = std::make_shared<CellRecovery>("checkpoint-failure", dir.path());
    QVERIFY(QDir().mkdir(store->path()));
    GcodeScript script; script.ProjectName = scope; script.setRecoveryStore(store);
    QSignalSpy hardware(&script, &GcodeScript::SendGcodeToDevice);
    QSignalSpy ended(&script, &GcodeScript::ExecutionFinished);
    script.ExecuteGcode("SELECT robot0\nG01 X1", GcodeScript::BEGIN);
    QTRY_COMPARE(ended.size(), 1);
    QVERIFY(!ended.first().first().toBool());
    QVERIFY(hardware.isEmpty());
    QVERIFY(store->required());
    ended.clear();
    script.ExecuteGcode("#Restart = 1", GcodeScript::BEGIN);
    QTRY_COMPARE(ended.size(), 1);
    QVERIFY(!ended.first().first().toBool());
    QVERIFY(hardware.isEmpty());
}

void GScriptRuntimeTest::cycleEventsAreStructuredAndRejectInvalidEvidence()
{
    GcodeScript script;script.ProjectName=scope;
    QSignalSpy events(&script,&GcodeScript::CycleEvent);
    QSignalSpy hardware(&script,&GcodeScript::SendGcodeToDevice);
    QSignalSpy done(&script,&GcodeScript::ExecutionFinished);
    const QString source="#Text = \"12,34\"\n#Copy = #Text\nM98 Passert(#Copy == \"12,34\", \"String type lost\")\n"
                         "#Point = (12,34)\nM98 Passert(#Point.X == 12, \"Point type lost\")\n"
                         "#U = \"part-17\"\nM98 PcycleEvent(\"gripped\", 2, #U, robot5, \"sensor\")\n"
                         "M98 PcycleEvent(\"placed\", 2, #U, robot5, \"timed\")\n";
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    script.ExecuteGcode(source,GcodeScript::BEGIN);QTRY_COMPARE(done.size(),1);
    QVERIFY(done.last()[0].toBool());QCOMPARE(events.size(),2);QVERIFY(hardware.isEmpty());
    auto grip=events.first()[0].toJsonObject(), place=events.last()[0].toJsonObject();
    QCOMPARE(grip["uid"].toString(),QString("part-17"));QCOMPARE(grip["robot"].toString(),QString("robot5"));
    QCOMPARE(grip["evidence"].toString(),QString("sensor"));QCOMPARE(place["evidence"].toString(),QString("timed"));
    QCOMPARE(grip["owner"],place["owner"]);QCOMPARE(grip["sourceSha256"].toString().size(),64);
    const auto owner=grip["owner"];
    events.clear();done.clear();script.ExecuteGcode(source,GcodeScript::BEGIN);QTRY_COMPARE(done.size(),1);
    QVERIFY(events.first()[0].toJsonObject()["owner"]!=owner);
    for (const auto& bad:QStringList{
            "M98 PcycleEvent(\"gripped\", 1, \"a\", robot32, \"sensor\")",
            "M98 PcycleEvent(\"gripped\", -1, \"a\", robot0, \"sensor\")",
            "M98 PcycleEvent(\"gripped\", 1, \"a\", robot0, \"assumed\")",
            "M98 PcycleEvent(\"finished\", 1, \"a\", robot0, \"sensor\")"}) {
        events.clear();done.clear();script.ExecuteGcode(bad,GcodeScript::BEGIN);
        QTRY_COMPARE(done.size(),1);QVERIFY(!done.first()[0].toBool());QVERIFY(events.isEmpty());
    }
}
void GScriptRuntimeTest::calibratedJointPivotChangesCommands()
{
    using namespace Automation;
    auto r=liveRecipe(Kind::Fixed);r.axes=4;r.source.w=90;r.source.u=r.source.v=0;r.tools[0].dx=20;r.tools[0].dz=-10;
    auto task=[&](QString key){for(auto t:Calibration::tasks(r))if(t.key==key)return t;return Calibration::Task{};};
    auto joint=task("joint/0/W");auto data=CalibrationFixtures::record(joint);
    for(auto key:{"fit","check"}){auto rows=data[key].toArray();for(int i=0;i<rows.size();++i){auto a=rows[i].toArray();a[1]=a[1].toDouble()+10;rows[i]=a;}data[key]=rows;}
    QString error;QVERIFY2(Calibration::apply(r,joint,data,nullptr,&error),qPrintable(error));
    auto tool=task("tool/0/0");data=CalibrationFixtures::record(tool);
    for(auto key:{"fit","check"}){auto rows=data[key].toArray();for(int i=0;i<rows.size();++i){auto a=rows[i].toArray();const double angle=a[3].toDouble()*std::acos(-1)/180;a[6]=10+10*std::cos(angle);a[7]=10*std::sin(angle);a[8]=-210;rows[i]=a;}data[key]=rows;}
    QVERIFY2(Calibration::apply(r,tool,data,nullptr,&error),qPrintable(error));
    QVERIFY2(CalibrationFixtures::commission(r,&error),qPrintable(error));
    auto build=compile(r);QVERIFY2(build.valid(),qPrintable(build.errors.join('\n')));
    auto& vars=VariableManager::instance();vars.updateVarScoped(scope,"Grip0",0,VariableManager::Persistence::Runtime);
    GcodeScript script; attachRecovery(script);script.ProjectName=scope;QSignalSpy ended(&script,&GcodeScript::ExecutionFinished);QStringList commands;
    connect(&script,&GcodeScript::SendGcodeToDevice,&script,[&](QString device,QString command){commands<<command;if(command==r.tools[0].on)vars.updateVarScoped(scope,"Grip0",1,VariableManager::Persistence::Runtime);if(command==r.tools[0].off)vars.updateVarScoped(scope,"Grip0",0,VariableManager::Persistence::Runtime);QTimer::singleShot(0,&script,[&script,device]{script.GetResponse(device,"Ok");});});
    script.ExecuteGcode(build.programs[0].source,GcodeScript::BEGIN);QTRY_COMPARE_WITH_TIMEOUT(ended.size(),1,5000);QVERIFY2(ended.first().first().toBool(),qPrintable(ended.first()[1].toString()));
    bool picked=false;for(auto command:commands)if(command.startsWith("G01 X")&&command.contains("Z-240")){QVERIFY2(command.contains("X-10")&&command.contains("Y-10"),qPrintable(command));picked=true;break;}QVERIFY(picked);
}
void GScriptRuntimeTest::rotatedTrayUsesMeasuredBasis()
{
    using namespace Automation;auto r=liveRecipe(Kind::Tray);r.cycles=2;r.sourceGrid={1,2,1,20,20,10};
    Calibration::Task task;for(auto t:Calibration::tasks(r))if(t.key=="frame/source")task=t;
    auto data=CalibrationFixtures::record(task);
    for(auto key:{"fit","check"}){auto rows=data[key].toArray();for(int i=0;i<rows.size();++i){auto a=rows[i].toArray();a[3]=50-a[1].toDouble();a[4]=60+a[0].toDouble();a[5]=-250;rows[i]=a;}data[key]=rows;}
    QString error;QVERIFY2(Calibration::apply(r,task,data,nullptr,&error),qPrintable(error));QVERIFY2(CalibrationFixtures::commission(r,&error),qPrintable(error));
    auto build=compile(r);QVERIFY2(build.valid(),qPrintable(build.errors.join('\n')));GcodeScript script; attachRecovery(script);script.ProjectName=scope;QSignalSpy ended(&script,&GcodeScript::ExecutionFinished);QStringList commands;auto&vars=VariableManager::instance();vars.updateVarScoped(scope,"Grip0",0,VariableManager::Persistence::Runtime);
    connect(&script,&GcodeScript::SendGcodeToDevice,&script,[&](QString device,QString command){commands<<command;if(command==r.tools[0].on||command==r.tools[0].off)vars.updateVarScoped(scope,"Grip0",command==r.tools[0].on?1:0,VariableManager::Persistence::Runtime);QTimer::singleShot(0,&script,[&script,device]{script.GetResponse(device,"Ok");});});
    script.ExecuteGcode(build.programs[0].source,GcodeScript::BEGIN);QTRY_COMPARE_WITH_TIMEOUT(ended.size(),1,5000);QVERIFY2(ended.first().first().toBool(),qPrintable(ended.first()[1].toString()));QVERIFY2(commands.join('\n').contains("X50 Y80 Z-250"),qPrintable(commands.join('\n')));
}

void GScriptRuntimeTest::automationRecipes_data()
{
    QTest::addColumn<int>("kind"); QTest::addColumn<bool>("dry");
    for (const auto& c : Automation::catalog())
        for (bool dry : {true, false})
            QTest::newRow(qPrintable(c.name + (dry ? " dry" : " mock hardware"))) << int(c.kind) << dry;
}
void GScriptRuntimeTest::automationRecipes()
{
    QFETCH(int, kind); QFETCH(bool, dry);
    auto recipe = liveRecipe(Automation::Kind(kind)); recipe.dryRun = dry;
    const auto build = Automation::compile(recipe);
    QVERIFY2(build.valid(), qPrintable(build.errors.join('\n')));
    auto& vars = VariableManager::instance();
    const auto update = [&](const QString& name, const QVariant& value) {
        vars.updateVarScoped(scope, name, value, VariableManager::Persistence::Runtime);
    };
    for (const auto& program : build.programs) {
        update("Adapter.Angle", 25); update("Adapter.UID", "42"); update("Adapter.Code", "B");
        update("Machine.Ready", 1); update("Machine.Done", 0);
        for (const auto& tool : recipe.tools) update(tool.feedback, 0);
        const QString workerFeedback = QString("WorkerGrip%1").arg(program.robot); update(workerFeedback, 0);
        GcodeScript script; attachRecovery(script); script.ProjectName = scope; script.ID = QString("recipe%1").arg(program.robot);
        QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
        QStringList commands, devices, actions;
        connect(&script, &GcodeScript::SendGcodeToDevice, &script, [&](QString device, QString command) {
            commands << command; devices << device;
            if (command == recipe.machineCommand) update("Machine.Done", 1);
            for (const auto& tool : recipe.tools) {
                if (command == tool.on) { update(tool.feedback, 1); update(workerFeedback, 1); }
                if (command == tool.off) { update(tool.feedback, 0); update(workerFeedback, 0); }
            }
            QTimer::singleShot(0, &script, [&script, device] { script.GetResponse(device, "Ok"); });
        });
        connect(&script, &GcodeScript::DetectorRequest, &script,
                [&](quint64 id, QString owner, QString action, QString camera, QVariantMap args) {
            actions << action;
            auto result = VisionScriptBridge::emptyResult();
            result["Ready"] = 1; result["Found"] = 1; result["Pass"] = 1;
            result["Count"] = 1; result["Verdict"] = "OK"; result["UID"] = "42";
            result["Token"] = "lease-" + camera; result["Confidence"] = 1.;
            result["X"] = camera == "slots" ? 90. : 12.; result["Y"] = 20.;
            result["VelocityX"] = 0.; result["VelocityY"] = 5.;
            result["Type"] = qMax(0, args.value("classId", -1).toInt());
            QTimer::singleShot(0, &script, [&script, id, owner, result] { script.DetectorReply(id, owner, result, {}); });
        });
        script.ExecuteGcode(program.source, GcodeScript::BEGIN);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()+"\n"+program.source));
        QString id = recipe.id; id.remove('-'); const auto prefix = QString("Auto_%1_R%2.").arg(id).arg(program.robot);
        QCOMPARE(vars.getVarScoped(scope, prefix + "State").toInt(), 5);
        const int expected = kind == 11 ? 6 : (kind == 12 || kind == 14 || kind == 15 || kind == 16) ? 2 : recipe.cycles;
        QCOMPARE(vars.getVarScoped(scope, prefix + "Completed").toInt(), expected);
        if (dry) { QVERIFY(commands.isEmpty()); QVERIFY(actions.isEmpty()); }
        else {
            QVERIFY(!commands.isEmpty());
            for (const auto& device : devices) QVERIFY(device == QString("robot%1").arg(program.robot) || (kind==14 && device==recipe.machineDevice));
            if (kind == 1 || kind == 17) QVERIFY(commands.join('\n').contains(" U"));
            if (kind == 1 || kind == 17) QVERIFY(commands.join('\n').contains(" V"));
            if (kind == 16) QVERIFY(commands.indexOf(recipe.tools[1].on) < commands.indexOf(recipe.tools[0].off));
            if (kind == 19) QCOMPARE(vars.getVarScoped(scope, prefix+"DX").toDouble(), recipe.jobs[1].destination.x);
            if (kind == 14) QVERIFY(commands.indexOf(recipe.machineCommand) > commands.indexOf(recipe.tools[0].off));
            const auto use = Automation::catalog()[kind-1];
            if (use.vision || use.movingOutput) QVERIFY(actions.contains("visioncomplete"));
        }
    }
}
void GScriptRuntimeTest::automationGripFailureIsBounded()
{
    auto r = liveRecipe(Automation::Kind::Fixed); r.attempts=2; r.timeoutMs=20;
    QVERIFY(CalibrationFixtures::commission(r));
    auto build = Automation::compile(r); QVERIFY(build.valid());
    VariableManager::instance().updateVarScoped(scope, "Grip0", 0, VariableManager::Persistence::Runtime);
    GcodeScript script; attachRecovery(script); script.ProjectName=scope;
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished); QStringList commands;
    QSignalSpy cycles(&script, &GcodeScript::CycleEvent);
    connect(&script, &GcodeScript::SendGcodeToDevice, &script, [&](QString device, QString command) {
        commands << command;
        QTimer::singleShot(0, &script, [&script,device]{ script.GetResponse(device,"Ok"); });
    });
    script.ExecuteGcode(build.programs.first().source, GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(),1,3000);
    QVERIFY(!finished.first().first().toBool());
    QCOMPARE(commands.count(r.tools[0].on),2); QCOMPARE(commands.count(r.tools[0].off),2);
    QVERIFY(cycles.isEmpty());
    QVERIFY2(finished.first().at(1).toString().contains("Grip confirmation failed"),qPrintable(finished.first().at(1).toString()));
}

void GScriptRuntimeTest::directPrimitiveCallsShareLegacyDispatch()
{
    GcodeScript script;
    script.ProjectName = scope;
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QSignalSpy cameraPaused(&script, &GcodeScript::PauseCamera);
    QSignalSpy messages(&script, &GcodeScript::LogMessage);
    QSignalSpy cleared(&script, qOverload<>(&GcodeScript::DeleteAllObjects));
    QStringList sent;
    const QString payload = "N70 a--b; THEN / camera";
    connect(&script, &GcodeScript::SendGcodeToDevice, this,
            [&](const QString& device, const QString& command) {
        QCOMPARE(device, QString("encoder0"));
        sent.append(command);
        QTimer::singleShot(0, &script, [&script, device] { script.GetResponse(device, "123"); });
    });

    const QString source =
        "N10 #Count = 1\n"
        "N20\tIF #Count==1 THEN atomic_add(#Count, #sqrt(4))\n"
        "N30 M98 PatomicAdd(#Count, 2)\n"
        "N40 delay()\n"
        "N50 M98 Pdelay(1)\n"
        "N60 FUNCTION delay()\n"
        "N61 #Count = #Count + 5\n"
        "N62 ENDFUNCTION\n"
        "N70\tIF 1 THEN logMessage(\"" + payload + "\")\n"
        "N80 pauseCamera()\n"
        "N90 clearObjects()\n"
        "N100 send(encoder0, \"M317\", #Reply, 1000)\n"
        "N110 assert(#Count == 10 AND #Reply == 123)\n";
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(finished.size(), 1);
    QVERIFY2(finished.first()[0].toBool(), qPrintable(finished.first()[1].toString()));
    QCOMPARE(cameraPaused.size(), 1);
    QCOMPARE(cleared.size(), 1);
    QCOMPARE(sent, QStringList{"M317"});
    QVERIFY(std::any_of(messages.cbegin(), messages.cend(), [&](const auto& m) {
        return m[0].toString() == payload;
    }));
}

void GScriptRuntimeTest::atomicHandoffAcrossWorkers_data()
{
    QTest::addColumn<bool>("useAdd");
    QTest::newRow("compare-exchange") << false;
    QTest::newRow("atomic-add") << true;
}

void GScriptRuntimeTest::atomicHandoffAcrossWorkers()
{
    QFETCH(bool, useAdd);
    auto& vars = VariableManager::instance();
    vars.updateVarScoped(scope, "Cell.Count", 0, VariableManager::Persistence::Runtime);
    vars.updateVarScoped(scope + "_other", "Cell.Count", 999, VariableManager::Persistence::Runtime);
    QThread threads[2];
    int finished = 0, successes = 0, hardware = 0;
    const QString program = useAdd
        ? "FUNCTION work()\nLOCAL #i = 0\nFOR #i = 1 TO 50\n"
          "M98 PatomicAdd(#Cell.Count, 1)\nENDFOR\nENDFUNCTION\nwork()"
        : "FUNCTION work()\nLOCAL #i = 0\nLOCAL #old = 0\nLOCAL #changed = 0\n"
        "FOR #i = 1 TO 50\n#changed = 0\nWHILE #changed == 0\n#old = #Cell.Count\n"
        "M98 PcompareExchange(#Cell.Count, #old, #old + 1, #changed)\nENDWHILE\nENDFOR\nENDFUNCTION\nwork()";
    for (int n = 0; n < 2; ++n) {
        auto* worker = new GcodeScript;
        worker->ProjectName = scope; worker->ID = QString("cas%1").arg(n);
        worker->moveToThread(&threads[n]);
        connect(&threads[n], &QThread::finished, worker, &QObject::deleteLater);
        connect(worker, &GcodeScript::ExecutionFinished, this, [&](bool ok, const QString&) { ++finished; successes += ok; });
        connect(worker, &GcodeScript::SendGcodeToDevice, this, [&](QString, QString) { ++hardware; });
        threads[n].start();
        QMetaObject::invokeMethod(worker, "ExecuteGcode", Qt::QueuedConnection,
                                 Q_ARG(QString, program), Q_ARG(int, GcodeScript::BEGIN));
    }
    const auto cleanupThreads = qScopeGuard([&] { for (auto& thread : threads) { thread.quit(); thread.wait(); } });
    QTRY_COMPARE_WITH_TIMEOUT(finished, 2, 5000);
    QCOMPARE(successes, 2);
    QCOMPARE(hardware, 0);
    QCOMPARE(vars.getVarScoped(scope, "Cell.Count").toInt(), 100);
    QCOMPARE(vars.getVarScoped(scope + "_other", "Cell.Count").toInt(), 999);
    QVERIFY(!vars.compareExchangeScoped(scope, "Absent", 0, 1));
    vars.removeVarScoped(scope + "_other");
}

void GScriptRuntimeTest::complexControlFlow_data()
{
    QTest::addColumn<QString>("program");
    QTest::newRow("inline-if-does-not-skip-next-instruction") << QString(
        "#n = 0\nIF 1 THEN #n = #n + 1\n#n = #n + 10\nM98 Passert(#n == 11)\n");
    QTest::newRow("inline-elif-and-else") << QString(
        "#n = 0\nIF 0\n#n = 99\nELIF 1 THEN #n = 1\n#n = #n + 10\nENDIF\n"
        "IF 0\n#n = 99\nELSE #n = #n + 100\n#n = #n + 1000\nENDIF\nM98 Passert(#n == 1111)\n");
    QTest::newRow("spaced-function-arguments") << QString(
        "FUNCTION sum(#a, #b)\nRETURN #a + #b\nENDFUNCTION\n"
        "#n = sum(2 + 3, 4 * 2)\nM98 Passert(#n == 13)\n");
    QTest::newRow("early-return-restores-caller-loop-and-if") << QString(
        "FUNCTION find(#n)\nLOCAL #j = 0\nWHILE #j < 5\nIF #j == #n\nRETURN #j\nENDIF\n#j = #j + 1\nENDWHILE\nRETURN -1\nENDFUNCTION\n"
        "#total = 0\nFOR #i = 1 TO 3\nIF 1\n#x = find(#i)\n#total = #total + #x\nELSE\n#total = -100\nENDIF\nENDFOR\nM98 Passert(#total == 6)\n");
    QTest::newRow("recursive-functions") << QString(
        "FUNCTION factorial(#n)\nIF #n <= 1\nRETURN 1\nENDIF\nLOCAL #next = #n - 1\nLOCAL #product = 0\n#product = factorial(#next)\nRETURN #n * #product\nENDFUNCTION\n"
        "#answer = factorial(6)\nM98 Passert(#answer == 720)\n");
    QTest::newRow("break-continue-unwind-branches") << QString(
        "#n = 0\nIF 1\nFOR #i = 1 TO 4\nIF #i == 2\nCONTINUE\nENDIF\nSWITCH #i\nCASE 3\nBREAK\nDEFAULT\n#n = #n + 1\nENDSWITCH\nENDFOR\nELSE\n#n = -1\nENDIF\nM98 Passert(#n == 1)\n");
    QTest::newRow("case-insensitive-macro-and-numbered-jump") << QString(
        "n10 #n = 0\nn20 #n = #n + 1\nn30 if #n < 2 then GOTO 20\nn40 m98 pdelay(0)\nn50 m98 passert(#n == 2)\n");
    QTest::newRow("skip-block-containing-inline-if") << QString(
        "#n = 0\nIF 0\nIF 1 THEN #n = 99\nELSE\n#n = 1\nENDIF\nM98 Passert(#n == 1)\n");
    QTest::newRow("then-inside-string-is-data") << QString(
        "#text = \"THEN station\"\nIF #text == \"THEN station\"\n#n = 7\nENDIF\nM98 Passert(#n == 7)\n");
    QTest::newRow("jump-unwinds-blocks") << QString(
        "#n = 0\nIF 1\nFOR #i = 1 TO 3\nIF 1\nJUMP OUT\nENDIF\nENDFOR\nLABEL OUT\n#n = 10\nELSE\n#n = -1\nENDIF\nM98 Passert(#n == 10)\n");
    QTest::newRow("short-circuit-guards-calculations") << QString(
        "M98 Passert(1 OR (1 / 0))\nM98 Passert((0 AND #missing) == 0)\n");
    QTest::newRow("for-expression-bounds") << QString(
        "#n = 0\nFOR #i = 1 + 1 TO 2 * 3 STEP 1 + 1\n#n = #n + #i\nENDFOR\nM98 Passert(#n == 12)\n");
    QTest::newRow("numbered-function-with-tabs") << QString(
        "N10 FUNCTION\tadd(#a, #b)\nN20 RETURN #a + #b\nN30 ENDFUNCTION\nN40 #n = add(2, 3)\nN50 M98 Passert(#n == 5)\n");
}

void GScriptRuntimeTest::complexControlFlow()
{
    QFETCH(QString, program);
    GcodeScript script; script.ProjectName = scope;
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QSignalSpy hardware(&script, &GcodeScript::SendGcodeToDevice);
    script.ExecuteGcode(program, GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
    QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()));
    QVERIFY(hardware.isEmpty());
}

void GScriptRuntimeTest::computationLoopCanStopAndRestart()
{
    GcodeScript script; script.ProjectName = scope;
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QElapsedTimer timer; timer.start();
    QTimer::singleShot(20, &script, &GcodeScript::Stop);
    script.ExecuteGcode("LABEL AGAIN\nJUMP AGAIN\n", GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 1000);
    QVERIFY(timer.elapsed() < 1000);
    QVERIFY(!finished.first().first().toBool());
    // An already queued continuation from a stopped run must not complete
    // the replacement program before its outstanding timer.
    script.ExecuteGcode("LABEL AGAIN\nJUMP AGAIN\n", GcodeScript::BEGIN);
    script.Stop();
    finished.clear();
    script.ExecuteGcode("M98 Pdelay(100)\n#done = 1\n", GcodeScript::BEGIN);
    QTest::qWait(30);
    QVERIFY(finished.isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 1000);
    QVERIFY(finished.first().first().toBool());
}

void GScriptRuntimeTest::quotedProtocolPayloadIsUnchanged()
{
    GcodeScript script; script.ProjectName = scope;
    const QString payload = "SET job-a/b+c=2  [literal]; x<y";
    QStringList sent;
    connect(&script, &GcodeScript::SendGcodeToDevice, &script,
            [&](const QString& device, const QString& command) {
        sent << command;
        QTimer::singleShot(0, &script, [&, device] { script.GetResponse(device, "ok"); });
    });
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    script.ExecuteGcode("M98 Psend (\"device0\", \"" + payload + "\", #reply, 100)\n", GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 1000);
    QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()));
    QCOMPARE(sent, QStringList{payload});
}

void GScriptRuntimeTest::recoverableWaitRetriesAndLocalResult()
{
    GcodeScript script; script.ProjectName = scope;
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    script.ExecuteGcode(QStringLiteral(
        "FUNCTION awaitPart()\nLOCAL #ready = 9\nLOCAL #attempt = 0\n"
        "FOR #attempt = 1 TO 3\n"
        "M98 PwaitUntil(#attempt == 3, 15, 5, \"part timeout\", #ready)\n"
        "IF #ready == 1\nRETURN #attempt\nENDIF\nENDFOR\nRETURN -1\nENDFUNCTION\n"
        "#attempts = awaitPart()\nM98 Passert(#attempts == 3)\n"), GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 2000);
    QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()));
    QVERIFY(!VariableManager::instance().getVarScoped(scope, "ready").isValid());
}

void GScriptRuntimeTest::bracketedWaitRemainsLive()
{
    GcodeScript script; script.ProjectName = scope;
    VariableManager::instance().updateVarScoped(scope, "sensor", 0, VariableManager::Persistence::Runtime);
    QTimer::singleShot(30, &script, [&] {
        VariableManager::instance().updateVarScoped(scope, "sensor", 1, VariableManager::Persistence::Runtime);
    });
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    script.ExecuteGcode("M98 PwaitUntil([#sensor] == 1, 500, 5)\n", GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 1000);
    QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()));
}

void GScriptRuntimeTest::invalidDurations_data()
{
    QTest::addColumn<QString>("program");
    QTest::newRow("missing-if-variable") << QString("IF #Typo\nG01 X1\nENDIF");
    QTest::newRow("missing-while-variable") << QString("WHILE #Typo\nG01 X1\nENDWHILE");
    QTest::newRow("missing-unary-coordinate") << QString("G01 X[-#Typo]");
    QTest::newRow("divide-zero-coordinate") << QString("G01 X[1 / 0]");
    QTest::newRow("missing-coordinate-variable") << QString("G01 X[#Typo]");
    QTest::newRow("nan-coordinate") << QString("G01 X[#sqrt(-1)]");
    QTest::newRow("missing-arithmetic-variable") << QString("#x = #Typo + 1\nG01 X1");
    QTest::newRow("wait-expression-error") << QString("M98 PwaitUntil(1 / 0, 50)");
    QTest::newRow("cas-overwrites-result") << QString("M98 PcompareExchange(#state, 0, 1, #state)");
    QTest::newRow("negative-delay") << QString("M98 Pdelay(-1)");
    QTest::newRow("overflow-delay") << QString("M98 Pdelay(1e100)");
    QTest::newRow("bad-wait-timeout") << QString("M98 PwaitUntil(1, -1)");
    QTest::newRow("bad-wait-result") << QString("M98 PwaitUntil(1, 100, 5, \"x\", 123)");
    QTest::newRow("bad-send-timeout") << QString("M98 Psend(\"robot0\", \"G01 X1\", #r, 1e100)");
    QTest::newRow("zero-for-step") << QString("FOR #i = 1 TO 3 STEP 0\nM98 Passert(0)\nENDFOR");
    QTest::newRow("bounded-recursion") << QString("FUNCTION recurse()\nrecurse()\nENDFUNCTION\nrecurse()");
}

void GScriptRuntimeTest::invalidDurations()
{
    QFETCH(QString, program);
    GcodeScript script; script.ProjectName = scope;
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QSignalSpy hardware(&script, &GcodeScript::SendGcodeToDevice);
    script.ExecuteGcode(program, GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 1000);
    QVERIFY(!finished.first().first().toBool());
    QVERIFY(hardware.isEmpty());
}


namespace {
void connectDetector(GcodeScript& script, VisionScriptBridge& bridge)
{
    QObject::connect(&script, &GcodeScript::DetectorRequest, &bridge,
                     &VisionScriptBridge::request, Qt::QueuedConnection);
    QObject::connect(&script, &GcodeScript::PocketAbort, &bridge, &VisionScriptBridge::abortPocketOwner, Qt::QueuedConnection);
    QObject::connect(&script, &GcodeScript::DetectorCancel, &bridge,
                     &VisionScriptBridge::cancelOwner, Qt::QueuedConnection);
    QObject::connect(&bridge, &VisionScriptBridge::replied, &script,
                     &GcodeScript::DetectorReply, Qt::QueuedConnection);
}
MultiVision::Result detectorFrame(quint64 frame = 1)
{
    QElapsedTimer clock; clock.start();
    MultiVision::Result r;
    r.cameraId = "camera-a"; r.revision = 1; r.frameId = frame;
    r.capturedMs = clock.msecsSinceReference();
    r.image = QImage(10, 10, QImage::Format_RGB888);
    r.verdict = "OK"; r.coordinateTarget = "robot0";
    MultiVision::Object o;
    o.uid = 42; o.confirmed = true; o.worldValid = true;
    o.worldCenter = {12, 34}; o.box = {0, 0, 10, 10}; o.algorithm = "Blob";
    r.detections = {o}; r.tracks = {o};
    return r;
}
}


void GScriptRuntimeTest::generatedUpstreamPickUsesCalibratedSpeed()
{
    using namespace Automation;
    auto recipe = defaults(Kind::MultiRobot);
    recipe.camera = "camera0"; recipe.sharedConveyor = true;
    recipe.axes = 4; recipe.source.w = 45; recipe.safeZ = -238; recipe.travelFeed=170; recipe.processFeed=100; recipe.settleMs = 0;
    recipe.workers.resize(1);
    auto& worker = recipe.workers[0];
    worker.axes = 4; worker.zone = {-35,65,-30,30}; worker.feedback = "Test.Grip";
    const double cosine=std::sqrt(1-.1*.1);
    worker.conveyorFrame = {{"rotation",QJsonArray{cosine,0,-.1,0,1,0,.1,0,cosine}},{"origin",QJsonArray{0,0,-280}}};
    recipe.calibrationContext["trackings"] = QJsonObject{{"0",QJsonObject{{"type","Virtual Encoder"}}}};
    QString error;
    QVERIFY2(CalibrationFixtures::commission(recipe,&error),qPrintable(error));
    recipe.dryRun = false;
    const auto built = compile(recipe);
    QVERIFY2(built.valid(),qPrintable(built.errors.join(", ")));
    VisionScriptBridge bridge;
    MultiVision::Config camera; camera.id = recipe.camera; camera.blobs = true;
    camera.geometry = recipe.calibrationContext["cameras"].toObject()[camera.id].toObject()["geometry"].toObject();
    bridge.configure(camera,1); bridge.registerEncoder(0); bridge.setEncoderEstimated(0,true);
    FirmwareMotion::State state{FirmwareMotion::Model::X2,{{0,0,-238},0},FirmwareMotion::defaults(FirmwareMotion::Model::X2),true};
    bridge.setPickProviders([&](const QString&){return state;},{});
    GcodeScript script; script.ProjectName = scope; script.ID = "upstream";
    attachRecovery(script); connectDetector(script,bridge);
    auto feedback = [&](int value){VariableManager::instance().updateVarScoped(scope,recipe.workers.first().feedback,value,VariableManager::Persistence::Runtime);};
    feedback(0);
    QElapsedTimer clock;clock.start();const auto base = clock.msecsSinceReference();
    bridge.encoderSample(0,-3.5,base-100); bridge.encoderSample(0,0,base);
    int seq=0;
    QTimer feed;
    connect(&feed,&QTimer::timeout,this,[&]{
        const auto t=clock.elapsed();
        bridge.encoderSample(0,t*.035,base+t);
        auto f=detectorFrame(++seq);f.cameraId=camera.id;f.coordinateTarget="conveyor0";f.capturedMs=base+t;
        auto part=f.tracks.first();part.box={2,2,3,3};part.worldCenter={t*.035,0};f.tracks=f.detections={part};
        bridge.update(f);
    });
    feed.start(15);
    auto reply = [&](QString device,QString command){
        if (command.startsWith("M03")) feedback(1);
        if (command.startsWith("M05")) feedback(0);
        QTimer::singleShot(0,&script,[&,device]{script.GetResponse(device,"Ok");});
    };
    connect(&script,&GcodeScript::SendGcodeToDevice,this,reply);
    int planned=0;
    connect(&script,&GcodeScript::SendPlannedMove,this,[&](QString device,QString command,qint64){
        ++planned;
        for (const auto& word:command.split(' ')) {
            const int i=QString("XYZ").indexOf(word.front());
            if (i>=0) state.pose.xyz[i]=word.mid(1).toFloat();
            if (word.startsWith('W')) state.pose.w=word.mid(1).toDouble();
        }
        if (planned==2) { QCOMPARE(state.pose.w,45.); QVERIFY(std::abs(state.pose.xyz.z()-(-280+.1/cosine*state.pose.xyz.x()))<.01); }
        reply(device,command);
    });
    QSignalSpy finished(&script,&GcodeScript::ExecutionFinished);
    script.ExecuteGcode(built.programs.first().source,GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(),1,5000);
    QVERIFY2(finished.first()[0].toBool(),qPrintable(finished.first()[1].toString()));
    QCOMPARE(planned,2);
}

void GScriptRuntimeTest::sharedConveyorGeneratedWorkersUseRealBridge()
{
    using namespace Automation;
    auto r=defaults(Kind::MultiRobot);r.camera="shared";r.sharedConveyor=true;r.disjointWorkspaces=true;
    r.timeoutMs=500;r.attempts=10;r.settleMs=0;r.cycles=1;r.safeZ=-150;
    for(int i=0;i<2;++i) {
        auto& w=r.workers[i];w.robot=i;w.axes=3;w.feedback=QString("Sim.Grip%1").arg(i);
        w.zone={-50,50,0,70};w.destination={80,0,-250,0};
        w.conveyorFrame={{"rotation",QJsonArray{1,0,0,0,.8,-.6,0,.6,.8}},{"origin",QJsonArray{0,-80*i,-300}}};
    }
    QString error;QVERIFY2(CalibrationFixtures::commission(r,&error),qPrintable(error));
    r.dryRun=false;const auto built=compile(r);QVERIFY2(built.valid(),qPrintable(built.errors.join(';')));
    VisionScriptBridge bridge;MultiVision::Config c;c.id=r.camera;c.blobs=true;
    c.geometry=r.calibrationContext["cameras"].toObject()[r.camera].toObject()["geometry"].toObject();
    bridge.configure(c,1);bridge.registerEncoder(0);
    quint64 revision=1;bool started=false;
    connect(&bridge,&VisionScriptBridge::controlRequested,this,[&](QString id,bool start){
        QCOMPARE(id,c.id);
        if(start && !started) {started=true;bridge.configure(c,++revision);bridge.state(c.id,"Opening");}
    });
    QElapsedTimer clock;clock.start();const auto base=clock.msecsSinceReference();
    bridge.encoderSample(0,-2,base-100);bridge.encoderSample(0,0,base);
    int frames=0;QTimer feed;
    connect(&feed,&QTimer::timeout,this,[&] {
        const auto elapsed=clock.elapsed(),time=base+elapsed;bridge.encoderSample(0,elapsed*.02,time);
        auto result=detectorFrame(++frames);result.cameraId=c.id;result.revision=revision;result.coordinateTarget="conveyor0";result.capturedMs=time;
        result.tracks.clear();result.detections.clear();
        // One early camera observation; both pick windows lie downstream. Fresh
        // empty frames keep the camera live while the conveyor queue does its work.
        if(elapsed<100) for(int i=0;i<2;++i) {
            MultiVision::Object o;o.uid=i+1;o.confirmed=o.worldValid=true;o.algorithm="Blob";o.confidence=1;
            o.worldCenter={0,10+100*i+elapsed*.02};result.tracks.append(o);result.detections.append(o);
        }
        bridge.update(result);
    });feed.start(10);
    GcodeScript first,second;GcodeScript* workers[]{&first,&second};
    QSignalSpy cycles(&bridge,&VisionScriptBridge::cycleEvent);
    int finished=0,success=0,grips=0,placed=0;QStringList failures;QVector<Pose> positions(2);
    auto& vm=VariableManager::instance();
    for(int i=0;i<2;++i) {
        auto* script=workers[i];script->ProjectName=scope;script->ID=QString("shared-%1").arg(i);
        attachRecovery(*script);connectDetector(*script,bridge);
        connect(script,&GcodeScript::ExecutionFinished,this,[&](bool ok,QString reason){++finished;success+=ok;if(!ok)failures<<reason;});
        connect(script,&GcodeScript::SendGcodeToDevice,this,[&,i,script](QString device,QString command){
            QCOMPARE(device,QString("robot%1").arg(i));
            if(command.startsWith("G01")) {
                auto matches=QRegularExpression("([XYZ])([-+0-9.eE]+)").globalMatch(command);
                while(matches.hasNext()) {auto m=matches.next();double x=m.captured(2).toDouble();if(m.captured(1)=="X")positions[i].x=x;if(m.captured(1)=="Y")positions[i].y=x;if(m.captured(1)=="Z")positions[i].z=x;}
            }
            if(command=="M03") {
                const auto p=positions[i];const double localY=(p.y+80*i)/.8;
                QVERIFY2(std::abs(p.z-(-300+.6*localY))<.001,qPrintable(command));
                QVERIFY(std::abs(localY-(10+100*i+clock.elapsed()*.02))<5);
                vm.updateVarScoped(scope,r.workers[i].feedback,1,VariableManager::Persistence::Runtime);++grips;
            }
            if(command=="M05") {
                QCOMPARE(positions[i].x,80.);QCOMPARE(positions[i].z,-250.);
                vm.updateVarScoped(scope,r.workers[i].feedback,0,VariableManager::Persistence::Runtime);++placed;
            }
            QTimer::singleShot(0,script,[script,device]{script->GetResponse(device,"Ok");});
        });
    }
    first.ExecuteGcode(built.programs[0].source,GcodeScript::BEGIN);
    // The second robot starts after the objects have left the camera image.
    QTimer::singleShot(250,&second,[&]{second.ExecuteGcode(built.programs[1].source,GcodeScript::BEGIN);});
    QTRY_COMPARE_WITH_TIMEOUT(finished,2,5000);
    QVERIFY2(success==2,qPrintable(failures.join(';')));QCOMPARE(grips,2);QCOMPARE(placed,2);
    QSet<QString> uids;int completed=0;
    for(const auto& event:cycles) {const auto e=event.first().toJsonObject();if(e["phase"].toString()=="completed"){++completed;uids.insert(e["uid"].toString());}}
    QCOMPARE(completed,2);QCOMPARE(uids.size(),2);
}

void GScriptRuntimeTest::encoderPocketsGeneratedWorkersUseRealBridge_data() {
    QTest::addColumn<bool>("loseEncoder");QTest::addColumn<int>("partsPerRobot");QTest::addColumn<bool>("composed");
    QTest::newRow("two-robots-one-camera-two-encoders-moving-boxes")<<false<<1<<false;
    QTest::newRow("six-distinct-spoons-six-distinct-boxes")<<false<<3<<false;
    QTest::newRow("output-encoder-loss-prevents-release")<<true<<1<<false;
    QTest::newRow("composed-two-robots-six-spoons-six-boxes")<<false<<3<<true;
}
void GScriptRuntimeTest::encoderPocketsGeneratedWorkersUseRealBridge()
{
    QFETCH(bool, loseEncoder);QFETCH(int,partsPerRobot);QFETCH(bool,composed);
    using namespace Automation;
    auto r=defaults(Kind::MultiRobot);r.camera="shared";r.sharedConveyor=true;r.disjointWorkspaces=true;r.movingPockets=true;r.orientParts=true;r.outputBelt.tracking=1;r.pocketPitch=50;
    r.timeoutMs=500;r.attempts=10;r.settleMs=0;r.cycles=partsPerRobot;r.safeZ=-150;
    for(int i=0;i<2;++i) {
        auto& w=r.workers[i];w.robot=i;w.axes=4;w.feedback=QString("Sim.Grip%1").arg(i);
        w.zone={-50,50,0,70};w.destination={80,0,-250,i?45.:-30.};w.placeZone={70,90,0,60};w.placeLeadMs=150;
        w.outputFrame={{"rotation",QJsonArray{1,0,0,0,1,0,0,0,1}},{"origin",QJsonArray{80,-40.*i,-250}}};
        w.conveyorFrame={{"rotation",QJsonArray{1,0,0,0,.8,-.6,0,.6,.8}},{"origin",QJsonArray{0,-80*i,-300}}};
    }
    QString error;QVERIFY2(CalibrationFixtures::commission(r,&error),qPrintable(error));
    r.dryRun=false;auto flow=Workflow::fromRecipe(r);flow.dryRun=false;const auto built=composed?Workflow::compile(flow):compile(r);QVERIFY2(built.valid(),qPrintable(built.errors.join(';')));
    VisionScriptBridge bridge;MultiVision::Config c;c.id=r.camera;c.blobs=true;
    c.geometry=r.calibrationContext["cameras"].toObject()[r.camera].toObject()["geometry"].toObject();
    bridge.configure(c,1);bridge.registerEncoder(0);bridge.registerEncoder(1);
    quint64 revision=1;bool started=false;
    connect(&bridge,&VisionScriptBridge::controlRequested,this,[&](QString id,bool start){
        QCOMPARE(id,c.id);
        if(start && !started) {started=true;bridge.configure(c,++revision);bridge.state(c.id,"Opening");}
    });
    QElapsedTimer clock;clock.start();const auto base=clock.msecsSinceReference();
    bridge.encoderSample(0,-2,base-100);bridge.encoderSample(0,0,base);
    int frames=0;bool beltsRunning=false, encoderLost=false;double outputPosition=0; qint64 motionStart=0;QTimer feed;feed.setTimerType(Qt::PreciseTimer);
    connect(&feed,&QTimer::timeout,this,[&] {
        const auto elapsed=clock.elapsed(),time=base+elapsed;bridge.encoderSample(0,elapsed*.005,time);
        if(beltsRunning)outputPosition=(elapsed-motionStart)*.08;if(!encoderLost)bridge.encoderSample(1,outputPosition,time);
        auto result=detectorFrame(++frames);result.cameraId=c.id;result.revision=revision;result.coordinateTarget="conveyor0";result.capturedMs=time;
        result.tracks.clear();result.detections.clear();
        // One early camera observation; both pick windows lie downstream. Fresh
        // empty frames keep the camera live while the conveyor queue does its work.
        if(beltsRunning && elapsed-motionStart<300) for(int i=0;i<2;++i) for(int part=0;part<partsPerRobot;++part) {
            MultiVision::Object o;o.uid=1+i*partsPerRobot+part;o.confirmed=o.worldValid=true;o.algorithm="Blob";o.confidence=1;
            o.worldCenter={0,10+100*i+20*part+elapsed*.005};o.worldAngle=i?180.:0.;o.worldAngleValid=true;o.angleAxial=false;result.tracks.append(o);result.detections.append(o);
        }
        bridge.update(result);
    });feed.start(10);
    bridge.encoderSample(1,0,base-100);bridge.encoderSample(1,0,base);
    GcodeScript phase;phase.ProjectName=scope;phase.ID="box-phase";attachRecovery(phase);connectDetector(phase,bridge);
    phase.ExecuteGcode(built.programs[0].source,GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(phase.State(),GcodeScript::ExecutionState::Completed,2000);
    beltsRunning=true;motionStart=clock.elapsed();
    GcodeScript first,second;GcodeScript* workers[]{&first,&second};
    QSignalSpy cycles(&bridge,&VisionScriptBridge::cycleEvent);
    int finished=0,success=0,grips=0,placed=0;QStringList failures;QVector<Pose> positions(2);QSet<QString> boxIDs;QStringList tokens;QVector<Pose> velocities(2);QVector<qint64> lastMove(2);QVector<bool> following(2);
    auto& vm=VariableManager::instance();
    for(int i=0;i<2;++i) {
        auto* script=workers[i];script->ProjectName=scope;script->ID=QString("shared-%1").arg(i);
        attachRecovery(*script);connectDetector(*script,bridge);
        connect(script,&GcodeScript::DetectorRequest,this,[&](quint64,QString,QString action,QString,QVariantMap args){if(action=="pocketcomplete")tokens<<args["token"].toString();});
        connect(&bridge,&VisionScriptBridge::replied,script,[&,i](quint64,QString,QVariantMap result,QString){if(result["Found"].toBool() && result["CoordinateTarget"].toString()==QString("robot%1").arg(i) && result.contains("Placed"))boxIDs.insert(result["UID"].toString());});
        connect(script,&GcodeScript::ExecutionFinished,this,[&](bool ok,QString reason){++finished;success+=ok;if(!ok)failures<<reason;});
        connect(script,&GcodeScript::SendGcodeToDevice,this,[&,i,script](QString device,QString command){
            QCOMPARE(device,QString("robot%1").arg(i));
            if(command.startsWith("SYNC")) {
                auto m=QRegularExpression("SYNC \\(([-+0-9.eE]+),([-+0-9.eE]+),([-+0-9.eE]+)\\)").match(command);
                QVERIFY2(m.hasMatch(),qPrintable(command));velocities[i].x=m.captured(1).toDouble();velocities[i].y=m.captured(2).toDouble();velocities[i].z=m.captured(3).toDouble();
            }
            const auto now=clock.elapsed();
            if(following[i]) {const double dt=(now-lastMove[i])/1000.;positions[i].x+=velocities[i].x*dt;positions[i].y+=velocities[i].y*dt;positions[i].z+=velocities[i].z*dt;}
            lastMove[i]=now;
            if(command.startsWith("G01")) {
                following[i]=command.contains(" SYNC");
                auto matches=QRegularExpression("([XYZW])([-+0-9.eE]+)").globalMatch(command);
                while(matches.hasNext()) {auto m=matches.next();double x=m.captured(2).toDouble();if(m.captured(1)=="X")positions[i].x=x;if(m.captured(1)=="Y")positions[i].y=x;if(m.captured(1)=="Z")positions[i].z=x;if(m.captured(1)=="W")positions[i].w=x;}
            }
            if(command=="M03") {
                const auto p=positions[i];const double localY=(p.y+80*i)/.8;
                QVERIFY2(std::abs(p.z-(-300+.6*localY))<.001,qPrintable(command));
                double error=1e9;for(int part=0;part<partsPerRobot;++part)error=qMin(error,std::abs(localY-(10+100*i+20*part+clock.elapsed()*.005)));QVERIFY(error<5);
                QCOMPARE(p.w,i?180.:0.);if(loseEncoder)encoderLost=true;
                vm.updateVarScoped(scope,r.workers[i].feedback,1,VariableManager::Persistence::Runtime);++grips;
            }
            if(command=="M05") {
                QCOMPARE(positions[i].x,80.);QCOMPARE(positions[i].z,-250.);QCOMPARE(positions[i].w,i?45.:-30.);
                const double worldY=positions[i].y+40*i;const double box=std::round(((clock.elapsed()-motionStart)*.08-worldY)/50.);QVERIFY(std::abs(worldY-((clock.elapsed()-motionStart)*.08-box*50))<3);
                vm.updateVarScoped(scope,r.workers[i].feedback,0,VariableManager::Persistence::Runtime);++placed;
            }
            QTimer::singleShot(loseEncoder && command=="M03"?350:0,script,[script,device]{script->GetResponse(device,"Ok");});
        });
    }
    first.ExecuteGcode(built.programs[1].source,GcodeScript::BEGIN);
    // The second robot starts after the objects have left the camera image.
    QTimer::singleShot(250,&second,[&]{second.ExecuteGcode(built.programs[2].source,GcodeScript::BEGIN);});
    QTRY_COMPARE_WITH_TIMEOUT(finished,2,5000);
    if(loseEncoder) {QVERIFY(success<2);QCOMPARE(placed,0);QVERIFY2(failures.join(';').contains("Pocket") || failures.join(';').contains("encoder"),qPrintable(failures.join(';')));return;}
    QVERIFY2(success==2,qPrintable(failures.join(';')));QCOMPARE(boxIDs.size(),2*partsPerRobot);QCOMPARE(tokens.size(),2*partsPerRobot);QCOMPARE(QSet<QString>(tokens.cbegin(),tokens.cend()).size(),tokens.size());
    QVERIFY2(success==2,qPrintable(failures.join(';')));QCOMPARE(grips,2*partsPerRobot);QCOMPARE(placed,2*partsPerRobot);
    QSet<QString> uids;int completed=0;
    for(const auto& event:cycles) {const auto e=event.first().toJsonObject();if(e["phase"].toString()=="completed"){++completed;uids.insert(e["uid"].toString());}}
    QCOMPARE(completed,2*partsPerRobot);QCOMPARE(uids.size(),2*partsPerRobot);
}

void GScriptRuntimeTest::automationWithVisionBridge_data()
{
    QTest::addColumn<int>("kind"); QTest::addColumn<QString>("scenario");
    QTest::newRow("two-independent-conveyors") << 6 << QString("ok");
    QTest::newRow("three-camera-verification") << 18 << QString("ok");
    QTest::newRow("expired-output-encoder") << 6 << QString("stale-encoder");
    QTest::newRow("native-angle-to-joint") << 9 << QString("native");
    QTest::newRow("native-qr-route") << 19 << QString("native");
    QTest::newRow("native-ambiguous-angle") << 9 << QString("invalid-angle");
    QTest::newRow("angle-wrong-UID") << 9 << QString("uid");
    QTest::newRow("code-wrong-UID") << 19 << QString("uid");
    QTest::newRow("unconfigured-class") << 7 << QString("class");
    QTest::newRow("reject-NG") << 8 << QString("ng");
}
void GScriptRuntimeTest::automationWithVisionBridge()
{
    QFETCH(int,kind); QFETCH(QString,scenario);
    auto r=liveRecipe(Automation::Kind(kind)); r.timeoutMs=400; r.outputBelt.tracking=1;
    if (scenario=="native" || scenario=="invalid-angle") {
        r.angleVariable.clear(); r.angleUidVariable.clear();
        r.barcodeVariable.clear(); r.barcodeUidVariable.clear();
        if (kind==19) r.jobs[1].code="12,34";
    }
    QVERIFY(CalibrationFixtures::commission(r));
    const auto build=Automation::compile(r); QVERIFY2(build.valid(),qPrintable(build.errors.join('\n')));
    VisionScriptBridge bridge;
    for (const auto& id : {r.camera,r.targetCamera,r.verifyCamera}) {
        MultiVision::Config c; c.id=id; c.blobs=true; c.qr=r.algorithm=="QR"; c.orientation=true;
        bridge.configure(c,1); bridge.state(c.id,"Opening");
    }
    bridge.registerEncoder(0); bridge.registerEncoder(1);
    QElapsedTimer clock; clock.start(); const auto base=clock.msecsSinceReference();
    for(int encoder=0;encoder<2;++encoder) {
        bridge.encoderSample(encoder,-10,base-100); bridge.encoderSample(encoder,0,base);
    }
    auto& vars=VariableManager::instance();
    auto update=[&](QString name,QVariant value) {vars.updateVarScoped(scope,name,value,VariableManager::Persistence::Runtime);};
    update("Grip0",0); update("Adapter.Angle",20); update("Adapter.UID", "99"); update("Adapter.Code","A");
    bool loseOutputEncoder=false; quint64 frame=0; QTimer frames;
    connect(&frames,&QTimer::timeout,this,[&] {
        const auto time=base+clock.elapsed();
        bridge.encoderSample(0,clock.elapsed()*.1,time);
        if(!loseOutputEncoder)bridge.encoderSample(1,clock.elapsed()*.1,time);
        for (const auto& id : {r.camera,r.targetCamera,r.verifyCamera}) {
            auto result=detectorFrame(++frame); result.cameraId=id; result.capturedMs=time-10;
            if(id==r.targetCamera)result.detections[0].worldCenter.setX(90);
            if(scenario=="ng")result.verdict="NG";
            if(scenario=="class")result.detections[0].classId=99;
            result.detections[0].algorithm=r.algorithm;
            result.detections[0].worldAngle=30;
            result.detections[0].worldAngleValid=scenario!="invalid-angle";
            result.detections[0].code=scenario=="native" ? "12,34" : "B";
            result.tracks=result.detections;
            bridge.update(result);
        }
    });
    frames.start(10);
    GcodeScript script; attachRecovery(script); script.ProjectName=scope; script.ID="automation-bridge";
    connectDetector(script,bridge);
    QSignalSpy finished(&script,&GcodeScript::ExecutionFinished);
    QStringList commands,completedCameras;
    connect(&script,&GcodeScript::DetectorRequest,this,[&](quint64,QString,QString action,QString camera,QVariantMap) {
        if(action=="visioncomplete")completedCameras<<camera;
    });
    connect(&script,&GcodeScript::SendGcodeToDevice,this,[&](QString device,QString command) {
        commands<<command;
        if(command==r.tools[0].on)update("Grip0",1);
        if(command==r.tools[0].off)update("Grip0",0);
        const bool delay=scenario=="stale-encoder"&&command==r.tools[0].on;
        if(delay)loseOutputEncoder=true;
        QTimer::singleShot(delay?220:0,&script,[&script,device]{script.GetResponse(device,"Ok");});
    });
    script.ExecuteGcode(build.programs[0].source,GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(),1,5000);
    const bool success=scenario=="ok"||scenario=="ng"||scenario=="native";
    QCOMPARE(finished.first().first().toBool(),success);
    if(success) {
        QVERIFY(commands.contains(r.tools[0].on)); QVERIFY(commands.contains(r.tools[0].off));
        QVERIFY(completedCameras.contains(r.camera));
        if(kind==6||kind==18)QVERIFY(completedCameras.contains(r.targetCamera));
        if(scenario=="ng" || (scenario=="native" && kind==19))
            QVERIFY(commands.join('\n').contains("X100 Y40"));
        if (scenario=="native" && kind==9) {
            auto values=r.calibration["angle"].toObject()["values"].toObject();
            const auto ns="Auto_"+QString(r.id).remove('-')+"_R0.SW";
            QCOMPARE(vars.getVarScoped(scope,ns).toDouble(),
                     30*values["scale"].toDouble(1)+values["offset"].toDouble());
        }
    } else if(scenario=="stale-encoder") {
        QVERIFY2(finished.first().at(1).toString().contains("encoder"),qPrintable(finished.first().at(1).toString()));
        QVERIFY(!commands.contains(r.tools[0].off)); QVERIFY(!completedCameras.contains(r.targetCamera));
    } else {
        QVERIFY(commands.isEmpty());
        QVERIFY(finished.first().at(1).toString().contains(
            scenario=="invalid-angle" ? "angle" : scenario=="uid"?"UID":"destination"));
    }
}

void GScriptRuntimeTest::detectorPickPlacePrograms_data()
{
    QTest::addColumn<bool>("conveyor"); QTest::addColumn<bool>("dry"); QTest::addColumn<bool>("lose");
    QTest::newRow("tray-dry") << false << true << false;
    QTest::newRow("conveyor-dry") << true << true << false;
    QTest::newRow("tray-pick-place") << false << false << false;
    QTest::newRow("conveyor-pick-place") << true << false << false;
    QTest::newRow("tray-lost-object") << false << false << true;
    QTest::newRow("conveyor-stale-encoder") << true << false << true;
}
void GScriptRuntimeTest::detectorPickPlacePrograms()
{
    QFETCH(bool, conveyor); QFETCH(bool, dry); QFETCH(bool, lose);
    VisionScriptBridge bridge;
    MultiVision::Config c; c.id = "camera-a"; c.blobs = true;
    bridge.configure(c, 1); bridge.registerEncoder(0); bridge.state(c.id, "Opening");
    GcodeScript script; script.ProjectName = scope; script.ID = "pick-place";
    connectDetector(script, bridge);
    QStringList commands, events;
    bool loseSource = false;
    QElapsedTimer clock; clock.start(); const auto base = clock.msecsSinceReference();
    bridge.encoderSample(0, -10, base - 100); bridge.encoderSample(0, 0, base);
    quint64 frame = 0;
    QTimer source;
    connect(&source, &QTimer::timeout, this, [&] {
        const auto time = base + clock.elapsed();
        if (!loseSource || !conveyor) bridge.encoderSample(0, (time - base) * .1, time);
        auto r = detectorFrame(++frame); r.capturedMs = time - 30;
        if (conveyor) {
            r.detections[0].worldCenter.setY(34 + (r.capturedMs - base) * .1);
            r.tracks = r.detections;
        } else if (loseSource) { r.detections.clear(); r.tracks.clear(); }
        bridge.update(r);
    });
    source.start(20);
    connect(&script, &GcodeScript::DetectorRequest, this,
        [&](quint64, QString, QString action, QString, QVariantMap) { events << action; });
    connect(&script, &GcodeScript::SendGcodeToDevice, this,
        [&](QString device, QString command) {
            QCOMPARE(device, QString("robot0"));
            commands << command; events << command;
            const bool approach = command.startsWith("G01 X") && !loseSource && lose;
            if (approach) loseSource = true;
            QTimer::singleShot(approach ? 250 : 1, &script, [&script, device] { script.GetResponse(device, "Ok"); });
        });
    GScriptDetectorPickOptions options; options.cameraId = c.id; options.conveyor = conveyor;
    options.minX = options.minY = -1000; options.maxX = options.maxY = 1000;
    QString program = GScriptEditorSupport::detectorPickTemplate(options);
    QVERIFY(!program.isEmpty()); QVERIFY(!GScriptAnalyzer::analyze(program).hasErrors());
    const auto exportDir = qEnvironmentVariable("DELTA_PICK_EXAMPLE_DIR");
    if (dry && !exportDir.isEmpty()) {
        QDir().mkpath(exportDir);
        auto exampleOptions = options;
        exampleOptions.minX = exampleOptions.minY = -180;
        exampleOptions.maxX = exampleOptions.maxY = 180;
        QFile example(exportDir + (conveyor ? "/conveyor-pick-place.gcode" : "/tray-pick-place.gcode"));
        QVERIFY(example.open(QIODevice::WriteOnly));
        example.write(GScriptEditorSupport::detectorPickTemplate(exampleOptions).toUtf8());
    }
    program.replace("JUMP R0_PICK_LOOP", "M98 PlogMessage(\"Cycle finished\")");
    if (!dry) {
        program.replace("#R0DryRun = 1", "#R0DryRun = 0");
        program.replace("#R0Configured = 0", "#R0Configured = 1");
        program.replace("#R0SafeZ = 0", "#R0SafeZ = -100");
        program.replace("#R0PickZ = 0", "#R0PickZ = -150");
        program.replace("#R0PlaceZ = 0", "#R0PlaceZ = -145");
    }
    QSignalSpy done(&script, &GcodeScript::ExecutionFinished);
    script.ExecuteGcode(program, GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
    if (lose) {
        QVERIFY(!done.first().first().toBool());
        QVERIFY(!commands.contains("M03"));
        QVERIFY(!events.contains("visioncomplete"));
    } else {
        QVERIFY2(done.first().first().toBool(), qPrintable(done.first().at(1).toString()));
        if (dry) { QVERIFY(commands.isEmpty()); QVERIFY(events.contains("visionrelease")); }
        else {
            QCOMPARE(commands.count("M03"), 1); QCOMPARE(commands.count("M05"), 2);
            QCOMPARE(events.count("visionrefresh"), 2); QCOMPARE(events.count("visioncomplete"), 1);
            QVERIFY(events.indexOf("visioncomplete") > events.indexOf("M03"));
            QVERIFY(events.lastIndexOf("M05") > events.indexOf("visioncomplete"));
            QVERIFY(commands.last().startsWith("G01 Z-100"));
            if (conveyor) {
                QVERIFY2(std::any_of(commands.cbegin(), commands.cend(), [](const QString& cmd) {
                    QString compact = cmd; compact.remove(' ');
                    if (!compact.startsWith("SYNC(") || !compact.endsWith(')')) return false;
                    const auto values = compact.mid(5, compact.size() - 6).split(',');
                    return values.size() == 3 && std::abs(values[0].toDouble()) < .001 &&
                           std::abs(values[1].toDouble() - 100.) < .01 && std::abs(values[2].toDouble()) < .001;
                }), qPrintable(commands.join(" | ")));
                QVERIFY(VariableManager::instance().getVarScoped(scope, "R0Pick.Y").toDouble() > 34);
            }
        }
    }
}

void GScriptRuntimeTest::detectorReadClaimAndComplete()
{
    VisionScriptBridge bridge;
    MultiVision::Config c; c.id = "camera-a"; c.blobs = true;
    bridge.configure(c, 1); bridge.update(detectorFrame());
    GcodeScript script; script.ProjectName = scope; script.ID = "vision0";
    connectDetector(script, bridge);
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QSignalSpy hardware(&script, &GcodeScript::SendGcodeToDevice);
    script.ExecuteGcode(QStringLiteral(
        "#Camera = \"camera-a\"\n"
        "M98 PvisionRead(#Camera, #Vision)\n"
        "M98 Passert(#Vision.Ready == 1)\n"
        "M98 Passert(#Vision.Count == 1)\n"
        "M98 PvisionObject(#Camera, 0, #Object)\n"
        "M98 Passert(#Object.Found == 1)\n"
        "M98 Passert(#Object.PixelX == 5)\n"
        "M98 PvisionClaim(#Camera, #Pick, Blob, -1, 5000)\n"
        "M98 Passert(#Pick.Found == 1)\n"
        "M98 Passert(#Pick.X == 12)\n"
        "M98 PvisionRelease(#Camera, #Pick.Token)\n"
        "M98 PvisionClaim(#Camera, #Pick)\n"
        "M98 Passert(#Pick.Found == 1)\n"
        "M98 PvisionComplete(#Camera, #Pick.Token)\n"
        "M98 PvisionClaim(#Camera, #Next)\n"
        "M98 Passert(#Next.Found == 0)\n"), GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 2000);
    QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()));
    QCOMPARE(hardware.count(), 0);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Pick.Y").toDouble(), 34.);
    QVERIFY(!GScriptAnalyzer::analyze(VisionScriptBridge::readTemplate(c.id)).hasErrors());
}


void GScriptRuntimeTest::unifiedObjectCommandsRouteAndRejectForeignHandles()
{
    VisionScriptBridge bridge;
    MultiVision::Config c; c.id = "camera-a"; c.blobs = true;
    bridge.configure(c, 1); bridge.update(detectorFrame());
    GcodeScript script; script.ProjectName = scope;
    connectDetector(script, bridge);
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QSignalSpy legacy(&script, &GcodeScript::ReleaseObjectRequest);
    QSignalSpy hardware(&script, &GcodeScript::SendGcodeToDevice);
    script.ExecuteGcode(
        "M98 PobjectClaim(\"camera:camera-a\", #Unified)\n"
        "M98 Passert(#Unified.Found == 1)\n"
        "M98 Passert(#Unified.Source == \"camera:camera-a\")\n"
        "M98 PobjectRelease(\"camera:camera-a\", #Unified)\n"
        "M98 PobjectClaim(\"camera:camera-a\", #Unified)\n"
        "M98 PobjectComplete(\"camera:camera-a\", #Unified)\n", GcodeScript::BEGIN);
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()));
    QCOMPARE(legacy.count(), 0); QCOMPARE(hardware.count(), 0);
    bridge.configure(c, 2); auto fresh = detectorFrame(); fresh.revision = 2; bridge.update(fresh);
    finished.clear();
    script.ExecuteGcode(
        "M98 PobjectClaim(\"camera:camera-a\", #Unified)\n"
        "M98 PobjectRelease(\"tracking:0\", #Unified)\n", GcodeScript::BEGIN);
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(!finished.first().first().toBool());
    QCOMPARE(legacy.count(), 0); QCOMPARE(hardware.count(), 0);
}
void GScriptRuntimeTest::unifiedLegacyObjectsUseRunOwnerAndCancelOnFinish()
{
    GcodeScript script; script.ProjectName = scope;
    QString owner;
    int claims = 0, completes = 0;
    connect(&script, &GcodeScript::ClaimObjectRequest, &script,
        [&](int tracking, const QString& prefix, const QString& who, float, float, float, float, int, int) {
            QCOMPARE(tracking, 0); ++claims; owner = who;
            auto& variables = VariableManager::instance();
            variables.updateVarScoped(scope, prefix + ".Found", true, VariableManager::Persistence::Runtime);
            variables.updateVarScoped(scope, prefix + ".UID", 17, VariableManager::Persistence::Runtime);
            QTimer::singleShot(0, &script, [&script, who] { script.GetResponse("tracking0:" + who, "Claimed"); });
        });
    connect(&script, &GcodeScript::CompleteObjectRequest, &script,
        [&](int tracking, int uid, const QString& who) {
            QCOMPARE(tracking, 0); QCOMPARE(uid, 17); QCOMPARE(who, owner); ++completes;
            QTimer::singleShot(0, &script, [&script, who] { script.GetResponse("tracking0:" + who, "Ok"); });
        });
    QSignalSpy cancelled(&script, &GcodeScript::TrackingCancel);
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    script.ExecuteGcode(
        "M98 PobjectClaim(\"tracking:0\", #Legacy, 0, 100, 0, 100)\n"
        "M98 Passert(#Legacy.Found == 1)\n"
        "M98 PobjectComplete(\"tracking:0\", #Legacy)\n", GcodeScript::BEGIN);
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()));
    QCOMPARE(claims, 1); QCOMPARE(completes, 1);
    QCOMPARE(cancelled.last().first().toString(), owner);
    // Even a caller setting Found back cannot reuse a previous run's handle.
    VariableManager::instance().updateVarScoped(scope, "Legacy.Found", true, VariableManager::Persistence::Runtime);
    finished.clear();
    script.ExecuteGcode("M98 PobjectComplete(\"tracking:0\", #Legacy)", GcodeScript::BEGIN);
    QTRY_COMPARE(finished.count(), 1); QVERIFY(!finished.first().first().toBool());
    QCOMPARE(completes, 1);
}

void GScriptRuntimeTest::detectorConcurrentWorkersAndTour()
{
    VisionScriptBridge bridge;
    MultiVision::Config c; c.id = "camera-a"; c.blobs = true;
    bridge.configure(c, 1); bridge.update(detectorFrame());
    QThread firstThread, secondThread;
    auto first = new GcodeScript;
    auto second = new GcodeScript;
    first->ProjectName = second->ProjectName = scope;
    first->ID = "worker1"; second->ID = "worker2";
    connectDetector(*first, bridge); connectDetector(*second, bridge);
    first->moveToThread(&firstThread); second->moveToThread(&secondThread);
    connect(&firstThread, &QThread::finished, first, &QObject::deleteLater);
    connect(&secondThread, &QThread::finished, second, &QObject::deleteLater);
    int finished = 0, successes = 0, hardware = 0;
    for (auto script : {first, second}) {
        connect(script, &GcodeScript::ExecutionFinished, this, [&](bool ok, QString) {
            ++finished; successes += int(ok);
        });
        connect(script, &GcodeScript::SendGcodeToDevice, this, [&](QString, QString) { ++hardware; });
    }
    firstThread.start(); secondThread.start();
    const auto stopThreads = qScopeGuard([&] {
        QMetaObject::invokeMethod(first, &GcodeScript::Stop, Qt::BlockingQueuedConnection);
        QMetaObject::invokeMethod(second, &GcodeScript::Stop, Qt::BlockingQueuedConnection);
        firstThread.quit(); secondThread.quit(); firstThread.wait(); secondThread.wait();
    });
    const auto run = [](GcodeScript* script, const QString& target) {
        const QString source = QString(
            "M98 PvisionClaim(camera-a, #%1)\n"
            "IF #%1.Found == 1 THEN\n"
            " M98 Pdelay(100)\n"
            " M98 PvisionComplete(camera-a, #%1.Token)\n"
            "ENDIF\n").arg(target);
        QMetaObject::invokeMethod(script, [script, source] { script->ExecuteGcode(source, GcodeScript::BEGIN); }, Qt::QueuedConnection);
    };
    run(first, "Worker1"); run(second, "Worker2");
    QTRY_COMPARE_WITH_TIMEOUT(finished, 2, 2000);
    QCOMPARE(successes, 2); QCOMPARE(hardware, 0);
    auto& vm = VariableManager::instance();
    QCOMPARE(vm.getVarScoped(scope, "Worker1.Found").toInt() +
             vm.getVarScoped(scope, "Worker2.Found").toInt(), 1);

    // Exercise the distributed operator example against a synthetic source.
    QFile example(QFINDTESTDATA("../../script-example/gscript-command-tour/15-object-detector.gcode"));
    QVERIFY(example.open(QIODevice::ReadOnly));
    GcodeScript tour; tour.ProjectName = scope; tour.ID = "tour";
    connectDetector(tour, bridge);
    connect(&bridge, &VisionScriptBridge::controlRequested, this, [&](QString id, bool start) {
        bridge.state(id, start ? "Opening" : "Stopped");
        if (start) QTimer::singleShot(20, &bridge, [&bridge] { bridge.update(detectorFrame(2)); });
    });
    QSignalSpy done(&tour, &GcodeScript::ExecutionFinished);
    QSignalSpy controls(&bridge, &VisionScriptBridge::controlRequested);
    QSignalSpy tourHardware(&tour, &GcodeScript::SendGcodeToDevice);
    tour.ExecuteGcode(QString::fromUtf8(example.readAll()), GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 2000);
    QVERIFY2(done.first().first().toBool(), qPrintable(done.first().at(1).toString()));
    QCOMPARE(controls.count(), 2); QCOMPARE(tourHardware.count(), 0);
}

void GScriptRuntimeTest::detectorWaitStopAndTimeout()
{
    VisionScriptBridge bridge;
    MultiVision::Config c; c.id = "camera-a"; c.blobs = true;
    bridge.configure(c, 1); bridge.state(c.id, "Opening");
    GcodeScript script; script.ProjectName = scope; script.ID = "vision_wait";
    connectDetector(script, bridge);
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QSignalSpy hardware(&script, &GcodeScript::SendGcodeToDevice);
    QSignalSpy requests(&script, &GcodeScript::DetectorRequest);
    const QString wait = "M98 PvisionWait(camera-a, #Vision, 500)\n";
    script.ExecuteGcode(wait, GcodeScript::BEGIN);
    QTRY_COMPARE(requests.count(), 1);
    QTest::qWait(30);
    script.GetResponse("robot0", "ok");
    QCOMPARE(finished.count(), 0);
    bridge.update(detectorFrame());
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(finished.first().first().toBool());
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Vision.Ready").toInt(), 1);
    finished.clear();
    script.ExecuteGcode(wait, GcodeScript::BEGIN);
    QTRY_COMPARE(requests.count(), 2);
    const auto pending = requests.last();
    script.Stop();
    const auto stopped = script.State();
    auto fake = VisionScriptBridge::emptyResult(); fake["Ready"] = 1;
    script.DetectorReply(pending.at(0).toULongLong(), pending.at(1).toString(), fake, {});
    QCOMPARE(script.State(), stopped);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Vision.Ready").toInt(), 0);
    QTest::qWait(30);
    finished.clear();
    script.ExecuteGcode("M98 PvisionWait(camera-a, #Vision, 50)\n", GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 1000);
    QVERIFY(!finished.first().first().toBool());
    QCOMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    QCOMPARE(VariableManager::instance().getVarScoped(scope, "Vision.Ready").toInt(), 0);
    QCOMPARE(hardware.count(), 0);
}

void GScriptRuntimeTest::detectorInvalidArguments_data()
{
    QTest::addColumn<QString>("source");
    QTest::newRow("prefix") << "M98 PvisionRead(camera-a, #Bad-Name)\n";
    QTest::newRow("wait-timeout") << "M98 PvisionWait(camera-a, #Vision, 0)\n";
    QTest::newRow("object-index") << "M98 PvisionObject(camera-a, -1, #Object)\n";
    QTest::newRow("claim-class") << "M98 PvisionClaim(camera-a, #Object, Blob, 1.5)\n";
    QTest::newRow("conveyor-z-invalid") << "M98 PvisionConveyor(camera-a, 0, 0, 1, 0, invalid)\n";
    QTest::newRow("conveyor-too-many") << "M98 PvisionConveyor(camera-a, 0, 0, 1, 0, 1, 2)\n";
    QTest::newRow("claim-lease") << "M98 PvisionClaim(camera-a, #Object, Blob, -1, 99)\n";
}
void GScriptRuntimeTest::detectorInvalidArguments()
{
    QFETCH(QString, source);
    GcodeScript script; script.ProjectName = scope;
    QSignalSpy requests(&script, &GcodeScript::DetectorRequest);
    QSignalSpy hardware(&script, &GcodeScript::SendGcodeToDevice);
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
    QCOMPARE(requests.count(), 0); QCOMPARE(hardware.count(), 0);
}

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
        "M98 PtestRuntime(#Product, 6, 7)\ntestRuntime(#DirectProduct, 6, 8)\n");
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

    QCOMPARE(VariableManager::instance().getVarScoped(scope, "DirectProduct").toDouble(), 48.0);

    const QList<GScriptDiagnostic> invalid = script.Validate(
        QStringLiteral("testRuntime(#Product, 6)\n"));
    QVERIFY(std::any_of(invalid.cbegin(), invalid.cend(),
                        [](const GScriptDiagnostic& diagnostic) {
        return diagnostic.code == QStringLiteral("GS1920");
    }));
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

    QCOMPARE(script.State(), GcodeScript::ExecutionState::Completed);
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
    auto programs = QDir(root).entryList({"*.gcode"}, QDir::Files);
    programs.append("../object-detector-pick-place/upstream-speed-only.gcode");
    programs.append("../object-detector-pick-place/belt-speed-tune.gcode");
    for (const auto& name : programs) {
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
    QFile runtime(QFINDTESTDATA("../../src/GScriptRuntimeExpressions.cpp"));
    QVERIFY(runtime.open(QIODevice::ReadOnly));
    const QString runtimeSource = QString::fromUtf8(runtime.readAll());
    const QRegularExpression functions(R"rx(if \(fname == "([a-z0-9]+)")rx");
    auto calls = functions.globalMatch(runtimeSource);
    int functionCount = 0;
    while (calls.hasNext()) {
        const auto name = calls.next().captured(1);
        ++functionCount;
        const QRegularExpression pattern("#" + name + "\\s*\\(", QRegularExpression::CaseInsensitiveOption);
        QVERIFY2(pattern.match(examples).hasMatch(), qPrintable("Missing function example: " + name));
    }
    QVERIFY(functionCount > 0);
    QFile analyzer(QFINDTESTDATA("../../src/GScriptAnalyzer.cpp"));
    QVERIFY(analyzer.open(QIODevice::ReadOnly));
    const QString analyzerSource = QString::fromUtf8(analyzer.readAll());
    const auto inventory = QRegularExpression("exactTargets = \\{([^}]+)\\}").match(analyzerSource);
    QVERIFY(inventory.hasMatch());
    auto names = QRegularExpression("\"([a-z]+)\"").globalMatch(inventory.captured(1));
    int primitiveCount = 0;
    while (names.hasNext()) {
        const auto name = names.next().captured(1);
        ++primitiveCount;
        const QRegularExpression pattern("\\bM98\\s+P" + name + "\\b", QRegularExpression::CaseInsensitiveOption);
        QVERIFY2(pattern.match(examples).hasMatch(), qPrintable("Missing primitive example: " + name));
    }
    QVERIFY(primitiveCount > 0);
}

void GScriptRuntimeTest::visualBeltSpeedTune_data()
{
    QTest::addColumn<bool>("runMotion");
    QTest::addColumn<QString>("position");
    QTest::newRow("preview") << false << QString();
    QTest::newRow("level-strokes") << true << QString("0,0,-238,0");
    QTest::newRow("wrong-height") << true << QString("0,0,-260,0");
}

void GScriptRuntimeTest::visualBeltSpeedTune()
{
    QFETCH(bool, runMotion);
    QFETCH(QString, position);
    QFile file(QFINDTESTDATA("../../script-example/object-detector-pick-place/belt-speed-tune.gcode"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QString source = QString::fromUtf8(file.readAll());
    source.replace("#BeltTune.Angle = 0", "#BeltTune.Angle = -30");
    source.replace("#BeltTune.Cycles = 3", "#BeltTune.Cycles = 2");
    if (runMotion)
        source.replace("#BeltTune.Move = 0", "#BeltTune.Move = 1");
    QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());

    GcodeScript script;
    script.ProjectName = scope;
    attachRecovery(script);
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QSignalSpy messages(&script, &GcodeScript::LogMessage);
    QStringList commands;
    connect(&script, &GcodeScript::SendGcodeToDevice, &script,
            [&](const QString& device, const QString& command) {
        QCOMPARE(device, QString("robot0"));
        commands.append(command);
        const auto response = command == "Position" ? position : QString("Ok");
        QTimer::singleShot(0, &script, [&,device,response] { script.GetResponse(device, response); });
    });
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3500);
    auto& variables = VariableManager::instance();
    const auto bx = variables.getVarScoped(scope, "BeltTune.Bx").toDouble();
    const auto by = variables.getVarScoped(scope, "BeltTune.By").toDouble();
    QVERIFY(std::abs(bx - 51.9615) < .01);
    QVERIFY(std::abs(by + 30) < .01);
    QVERIFY2(finished.first()[0].toBool(), qPrintable(finished.first()[1].toString()));
    if (!runMotion) {
        QVERIFY(commands.isEmpty());
    } else if (position.contains("-260")) {
        QVERIFY(std::any_of(messages.cbegin(), messages.cend(), [](const auto& message) {
            return message[0].toString().contains("test height");
        }));
        QCOMPARE(commands, QStringList{"Position"});
        QCOMPARE(variables.getVarScoped(scope, "BeltTune.Completed").toInt(), 0);
    } else {
        QCOMPARE(commands.size(), 8);
        QCOMPARE(commands.last(), QString("Position"));
        QCOMPARE(commands[0], QString("Position"));
        QCOMPARE(commands[1], QString("G90"));
        const auto backToA = QString("G01 X0 Y0 Z-238 F90");
        for (int i : {2, 4, 6})
            QCOMPARE(commands[i], backToA);
        for (int i : {3, 5})
            QVERIFY2(QRegularExpression("^G01 X51\\.96[0-9]* Y-30 Z-238 F35$").match(commands[i]).hasMatch(),
                     qPrintable(commands[i]));
        QCOMPARE(variables.getVarScoped(scope, "BeltTune.Completed").toInt(), 2);
    }
}

void GScriptRuntimeTest::liveBeltControls_data()
{
    QTest::addColumn<bool>("legacy");
    QTest::addColumn<bool>("continuous");
    QTest::addColumn<bool>("missA");
    QTest::newRow("finite") << false << false << false;
    QTest::newRow("legacy-finite") << true << false << false;
    QTest::newRow("legacy-continuous") << true << true << false;
    QTest::newRow("position-mismatch") << false << true << true;
}

void GScriptRuntimeTest::liveBeltControls()
{
    QFETCH(bool, legacy);
    QFETCH(bool, continuous);
    QFETCH(bool, missA);
    QFile file(QFINDTESTDATA("../../script-example/object-detector-pick-place/belt-speed-tune.gcode"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QString source = QString::fromUtf8(file.readAll());
    source.replace("#BeltTune.Move = 0", "#BeltTune.Move = 1");
    if (continuous) {
        source.replace("FOR #BeltTune.Cycle = 1 TO #BeltTune.Cycles", "WHILE #BeltTune.StopAfterCycle == 0")
              .replace("ENDFOR", "ENDWHILE")
              .replace("#BeltTune.Completed = #BeltTune.Cycle", "#BeltTune.Completed = #BeltTune.Completed + 1")
              .replace("#BeltTune.Completed = 0", "#BeltTune.Completed = 0\n#BeltTune.StopAfterCycle = 0");
    }
    if (legacy) {
        source.replace("PbeltCycle(300)", "Pdelay(300)")
              .replace("#BeltCycle.Outbound", "#BeltTune.Speed")
              .replace("#BeltCycle.Return", "#BeltTune.ReturnSpeed")
              .replace("PbeltAtA()", "PlogMessage(\"Belt speed test complete. Robot returned to A.\")");
    }
    QTemporaryDir dir;
    auto recovery = std::make_shared<CellRecovery>(scope, dir.path());
    GcodeScript script;
    script.ProjectName = scope;
    script.setRecoveryStore(recovery);
    QSignalSpy finished(&script, &GcodeScript::ExecutionFinished);
    QStringList moves;
    quint64 run = 0;
    int positions = 0;
    connect(&script, &GcodeScript::SendGcodeToDevice, &script, [&](QString device, QString command) {
        QString reply = "Ok";
        if (command == "Position") {
            ++positions;
            reply = (positions == 2 && missA) ? "1,0,-238,0" : "0,0,-238,0";
        } else if (command.startsWith("G01")) {
            moves << command;
            if (moves.size() == 2) {
                run = script.beltControls().run;
                QVERIFY(run);
                QVERIFY(!script.queueBeltSpeeds(run, 0, 150));
                QVERIFY(!script.queueBeltSpeeds(run, 150, 80));
                QVERIFY(!script.queueBeltSpeeds(run+1, 80, 150));
                QVERIFY(script.queueBeltSpeeds(run, 80, 150));
            }
            if (moves.size() == 4) {
                QVERIFY(script.requestBeltStopAtA(run));
                QVERIFY(!script.queueBeltSpeeds(run, 81, 150));
            }
        }
        QTimer::singleShot(0, &script, [&,device,reply] { script.GetResponse(device,reply); });
    });
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 4500);
    const QString a = "G01 X0 Y0 Z-238 F", b = "G01 X60 Y0 Z-238 F";
    QCOMPARE(moves, QStringList({a+"90",b+"35",a+"90",b+"80",a+"150"}));
    QCOMPARE(positions, 2);
    QCOMPARE(recovery->required(), missA);
    QCOMPARE(finished.first()[0].toBool(), !missA);
    QVERIFY(!script.requestBeltStopAtA(run));
    if (!missA) {
        script.ExecuteGcode("#Edited = 1", GcodeScript::BEGIN);
        QTRY_COMPARE(finished.size(), 2);
        QVERIFY(finished.last()[0].toBool());
    }
}

void GScriptRuntimeTest::commandTour_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<QString>("completionVariable");
    QTest::newRow("automation") << "17-automation-state-machine.gcode" << "AutomationPassed";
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
    GcodeScript script; attachRecovery(script);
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
    int areaQueries = 0;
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
    QSignalSpy added(&script, &GcodeScript::AddObject);
    QSignalSpy cleared(&script, qOverload<QString>(&GcodeScript::DeleteAllObjects));
    QSignalSpy deleted(&script, &GcodeScript::DeleteObject);
    QSignalSpy pause(&script, &GcodeScript::PauseCamera);
    QSignalSpy capture(&script, &GcodeScript::CaptureCamera);
    QSignalSpy resume(&script, &GcodeScript::ResumeCamera);
    script.ExecuteGcode(source, GcodeScript::BEGIN);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    if (completionVariable.isEmpty()) {
        QCOMPARE(script.State(), GcodeScript::ExecutionState::Faulted);
        QVERIFY(!finished.first().first().toBool());
        QVERIFY(finished.first().at(1).toString().contains("EXPECTED"));
        QVERIFY(!variables.containsFullKeyScoped(scope, "Examples.Unreachable"));
    } else {
        QVERIFY2(finished.first().first().toBool(), qPrintable(finished.first().at(1).toString()));
        QCOMPARE(script.State(), GcodeScript::ExecutionState::Completed);
        QCOMPARE(variables.getVarScoped(scope, "Examples." + completionVariable).toInt(), 1);
    }
    if (fileName == "10-device-routing.gcode") {
        QCOMPARE(dispatched.size(), 12);
        QVERIFY(dispatched.contains("robot0:G01 X15 F200"));
        QVERIFY(dispatched.contains("robot1:G01 X20"));
        QVERIFY(dispatched.contains("conveyor0:M311 S10"));
        QVERIFY(dispatched.contains("encoder0:M317"));
        QVERIFY(dispatched.contains("slider0:M320"));
        QVERIFY(dispatched.contains("device0:M42 P0"));
        QVERIFY(dispatched.contains("robot0:SYNC (10,0,0)"));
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
        QCOMPARE(captures, 1); QCOMPARE(updates, 1); QCOMPARE(claims, 2);
        QCOMPARE(releases, 1); QCOMPARE(completions, 1);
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

QTEST_MAIN(GScriptRuntimeTest)
#include "tst_gscript_runtime.moc"
