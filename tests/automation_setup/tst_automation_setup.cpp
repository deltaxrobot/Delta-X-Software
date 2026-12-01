#include "AutomationCalibrationPanel.h"
#include "AutomationRecipe.h"
#include "AutomationWorkflow.h"
#include "AutomationWorkflowDialog.h"
#include "VariableManager.h"
#include <QTreeWidget>
#include <QLineEdit>
#include "EncoderPocketPlanner.h"
#include "AutomationSetupDialog.h"
#include "CalibrationFixtures.h"
#include "GScriptAnalyzer.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest>
#include <QStandardPaths>
#include <QUuid>
using namespace Automation;
class AutomationSetupTest : public QObject
{
    Q_OBJECT
  private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName("DeltaXTests");
        QCoreApplication::setApplicationName("AutomationSetupTests-"+QUuid::createUuid().toString(QUuid::Id128));
        QStandardPaths::setTestModeEnabled(true);
        QSettings().clear();
    }
    void genericWorkflowStarterImportsWithoutRecipeDependencies()
    {
        Workflow::Document doc;QString error;QVERIFY2(Workflow::load(QFINDTESTDATA("../../docs/examples/inspection-station.workflow.json"),&doc,&error),qPrintable(error));QVERIFY(doc.dryRun);QVERIFY(doc.operations.isEmpty());QCOMPARE(doc.workers[0].robot,-1);const auto b=Workflow::compile(doc);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));QVERIFY(Calibration::checkProgram(b.programs[0].source,{},&error));
    }
    void workflowTemplatesBecomeComposableOperations()
    {
        namespace W=Automation::Workflow;
        for(const auto& use:catalog()) {
            auto r=defaults(use.kind);auto d=W::fromRecipe(r);
            const auto b=W::compile(d);QVERIFY2(b.valid(),qPrintable(use.name+": "+b.errors.join(';')));
            QCOMPARE(d.operations.size(),1);QVERIFY(!d.workers.isEmpty());
            QString error;for(const auto& p:b.programs)QVERIFY2(Calibration::checkProgram(p.source,{},&error),qPrintable(error));
        }
    }
    void workflowSupportsBranchesProceduresWaitsAndIndependentWorkers()
    {
        namespace W=Automation::Workflow;
        auto d=W::blank();
        auto assign=W::step("assign");assign["args"]=QJsonObject{{"variable","Batch.Done"},{"expression","#Batch.Done + 1"}};
        d.procedures["countPart"]={assign};
        auto call=W::step("call");call["args"]=QJsonObject{{"procedure","countPart"}};
        auto loop=W::step("repeat");loop["steps"]=QJsonArray{call};
        auto branch=W::step("condition");branch["steps"]=QJsonArray{loop};
        auto wait=W::step("wait");wait["steps"]=QJsonArray{branch};wait["otherwise"]=QJsonArray{W::step("log")};
        auto lock=W::step("resource");lock["steps"]=QJsonArray{wait};d.workers[0].steps={lock};
        W::Worker other;other.id="worker2";other.name="Inspection";other.robot=1;other.steps={W::step("detect")};d.workers.append(other);
        const auto b=W::compile(d);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));QCOMPARE(b.programs.size(),2);
        QVERIFY(b.programs[0].source.contains("_Proc_countPart()"));QVERIFY(b.programs[0].source.contains("ELSE"));
        QVERIFY(!b.programs[0].source.contains("M98 PresourceLock("));QVERIFY(!b.programs[1].source.contains("M98 PvisionWait("));
        d.dryRun=false;const auto live=W::compile(d);QVERIFY2(live.valid(),qPrintable(live.errors.join(';')));
        QVERIFY(live.programs[0].source.contains("M98 PwaitUntil("));QVERIFY(live.programs[0].source.contains("M98 PresourceLock("));QVERIFY(live.programs[1].source.contains("M98 PvisionWait("));
    }
    void workflowValidationRejectsUnsafeOrMalformedGraphs()
    {
        namespace W=Automation::Workflow;
        auto d=W::blank();auto a=W::step("assign");d.workers[0].steps={a,a};QVERIFY(!W::compile(d).valid());
        d.workers[0].steps={W::step("break")};QVERIFY(!W::compile(d).valid());
        auto call=W::step("call");call["args"]=QJsonObject{{"procedure","recursive"}};d.procedures["recursive"]={call};d.workers[0].steps={};QVERIFY(!W::compile(d).valid());
        d=W::blank();auto output=W::step("output");auto args=output["args"].toObject();args["command"]="G01 X100";output["args"]=args;d.workers[0].steps={output};QVERIFY(!W::compile(d).valid());
        args["command"]="M03 D1\nG01 X100";output["args"]=args;d.workers[0].steps={output};QVERIFY(!W::compile(d).valid());
        a=W::step("assign");args=a["args"].toObject();args["expression"]="1; M03";a["args"]=args;d.workers[0].steps={a};QVERIFY(!W::compile(d).valid());
        a=W::step("log");a["type"]="futureUnsupportedAction";d.workers[0].steps={a};QVERIFY(!W::compile(d).valid());
        d=W::blank();W::Worker duplicate;duplicate.id="second";d.workers.append(duplicate);QVERIFY(!W::compile(d).valid());
        d=W::blank();auto child=W::step("log");for(int i=0;i<18;++i){auto parent=W::step("repeat");parent["steps"]=QJsonArray{child};child=parent;}d.workers[0].steps={child};QVERIFY(!W::compile(d).valid());
        d=W::blank();auto resource=W::step("resource");resource["steps"]=QJsonArray{W::step("break")};auto repeat=W::step("repeat");repeat["steps"]=QJsonArray{resource};d.workers[0].steps={repeat};QVERIFY(!W::compile(d).valid());
    }
    void workflowImportDisarmsAndProductionKeepsCalibrationGuards()
    {
        namespace W=Automation::Workflow;
        auto r=defaults(Kind::Tray);r.sourceGrid.columns=2;r.cycles=1;r.allowTimedGrip=true;
        QString error;QVERIFY2(CalibrationFixtures::commission(r,&error),qPrintable(error));
        auto d=W::fromRecipe(r);d.dryRun=false;
        const auto b=W::compile(d);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));
        QVERIFY2(Calibration::checkProgram(b.programs[0].source,r.calibrationContext,&error),qPrintable(error));
        auto changed=b.programs[0].source;changed.replace("Recipe complete","Changed program");QVERIFY(!Calibration::checkProgram(changed,r.calibrationContext,&error));
        auto context=r.calibrationContext;context["cell"]="different-cell";QVERIFY(!Calibration::checkProgram(b.programs[0].source,context,&error));
        QTemporaryDir dir;const auto path=dir.filePath("flow.json");QVERIFY(W::save(path,d,&error));W::Document loaded;QVERIFY(W::load(path,&loaded,&error));QVERIFY(loaded.dryRun);
        QCOMPARE(loaded.operations.first().sourceGrid.columns,2);QCOMPARE(loaded.workers[0].steps,d.workers[0].steps);
        auto json=d.toJson();json["schema"]=999;QVERIFY(!W::Document::fromJson(json,&loaded,&error));
        json=d.toJson();json["executionLimit"]=1.5;QVERIFY(!W::Document::fromJson(json,&loaded,&error));
        auto program=b.programs[0].source;const auto ns="Flow_"+d.id+"_"+d.workers[0].id+"_operation1";
        QCOMPARE(program.count("#"+ns+".SourceIndex = 0"),1);QVERIFY(program.contains("Pattern exhausted"));
    }
    void workflowSharedConveyorSeparatesPreparationFromWorkers()
    {
        namespace W=Automation::Workflow;
        auto r=defaults(Kind::MultiRobot);r.camera="source";r.sharedConveyor=r.movingPockets=r.controlBelts=true;r.outputBelt.tracking=1;
        auto d=W::fromRecipe(r);QCOMPARE(d.workers.size(),4);QCOMPARE(d.workers[0].stage,QString("prepare"));QCOMPARE(d.workers[0].steps.size(),2);
        const auto b=W::compile(d);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));
        QCOMPARE(d.workers.last().stage,QString("shutdown"));
        d.workers[0].stage="production";QVERIFY(!W::compile(d).valid());
    }
    void workflowUiEditsBranchesAndPersistsDraft()
    {
        namespace W=Automation::Workflow;
        const QString scope="workflow-ui";auto d=W::blank();auto branch=W::step("condition");branch["steps"]=QJsonArray{W::step("log")};d.workers[0].steps={branch};
        {
            AutomationWorkflowDialog dialog(scope,{},nullptr);dialog.setDocument(d);dialog.show();
            auto* tree=dialog.findChild<QTreeWidget*>("workflowSteps");QVERIFY(tree);QCOMPARE(tree->topLevelItemCount(),1);QCOMPARE(tree->topLevelItem(0)->childCount(),2);QVERIFY(tree->selectedItems().isEmpty());
            tree->setCurrentItem(tree->topLevelItem(0)->child(1));
            auto* palette=dialog.findChild<QComboBox*>("workflowStepType");palette->setCurrentIndex(palette->findData("assign"));dialog.findChild<QPushButton*>("workflowAddStep")->click();
            QCOMPARE(dialog.document().workers[0].steps[0].toObject()["otherwise"].toArray().size(),1);
            dialog.findChild<QPushButton*>("workflowDuplicate")->click();QCOMPARE(tree->topLevelItem(0)->child(1)->childCount(),2);
            QVERIFY2(dialog.result().valid(),qPrintable(dialog.result().errors.join(';')));dialog.persistDraft();
        }
        AutomationWorkflowDialog reopened(scope,{},nullptr);QCOMPARE(reopened.document().workers[0].steps[0].toObject()["otherwise"].toArray().size(),2);QVERIFY(reopened.document().dryRun);
        VariableManager::instance().removeVarScoped(scope);
    }

    void workflowRejectsTransitiveLocksAndConflictingStopPolicies()
    {
        namespace W=Automation::Workflow;
        auto d=W::blank();auto lock=W::step("resource");lock["steps"]=QJsonArray{W::step("log")};d.procedures["holdStation"]={lock};
        auto call=W::step("call");call["args"]=QJsonObject{{"procedure","holdStation"}};
        auto outer=W::step("resource");outer["steps"]=QJsonArray{call};d.workers[0].steps={outer};
        QVERIFY(W::compile(d).errors.join(';').contains("recursive acquisition"));
        auto localLoop=W::step("repeat");localLoop["steps"]=QJsonArray{W::step("break")};d.procedures["holdStation"]={localLoop};auto callerLoop=W::step("repeat");callerLoop["steps"]=QJsonArray{outer};d.workers[0].steps={callerLoop};QVERIFY2(W::compile(d).valid(),qPrintable(W::compile(d).errors.join(';')));
        d=W::blank();auto first=W::step("output"),second=W::step("output");auto args=second["args"].toObject();args["retainOnStop"]=true;second["args"]=args;d.workers[0].steps={first,second};
        QVERIFY(W::compile(d).errors.join(';').contains("conflicting Stop"));
        auto r=defaults(Kind::Fixed);d=W::fromRecipe(r);first=W::step("output");args=first["args"].toObject();args["command"]="M03 D0";args["stopCommand"]="M05 D0";first["args"]=args;d.workers[0].steps.prepend(first);
        QVERIFY(W::compile(d).errors.join(';').contains("gripper"));
        args["retainOnStop"]=true;first["args"]=args;d.workers[0].steps[0]=first;const auto b=W::compile(d);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));QVERIFY(W::stopCommands(b.programs[0].source).isEmpty());
        d=W::blank();d.workers[0].robot=-1;d.workers[0].steps={W::step("log")};QVERIFY(W::compile(d).valid());
        for(int i=0;i<17;++i){auto c=W::step("call");c["args"]=QJsonObject{{"procedure","proc"+QString::number(i+1)}};d.procedures["proc"+QString::number(i)]={c};}d.procedures["proc17"]={W::step("log")};
        QVERIFY(W::compile(d).errors.join(';').contains("call depth"));
    }
    void workflowLibraryPreservesFlowsAndRenamesProcedureReferences()
    {
        namespace W=Automation::Workflow;const QString scope="workflow-library";
        AutomationWorkflowDialog dialog(scope,{},nullptr);auto d=W::blank();auto call=W::step("call");call["args"]=QJsonObject{{"procedure","procedure1"}};d.workers[0].steps={call};d.procedures["procedure1"]={W::step("log")};dialog.setDocument(d);dialog.persistDraft();
        auto* roots=dialog.findChild<QComboBox*>("workflowRoot");roots->setCurrentIndex(roots->findData("procedure/procedure1"));auto* name=dialog.findChild<QLineEdit*>("workflowWorkerName");QVERIFY(name->isEnabled());name->setText("finishBatch");QMetaObject::invokeMethod(name,"editingFinished",Qt::DirectConnection);
        auto renamed=dialog.document();QVERIFY(renamed.procedures.contains("finishBatch"));QCOMPARE(renamed.workers[0].steps[0].toObject()["args"].toObject()["procedure"].toString(),QString("finishBatch"));QVERIFY(dialog.result().valid());
        dialog.importRecipe(defaults(Kind::Tray));auto* library=dialog.findChild<QComboBox*>("workflowLibrary");QVERIFY(library->count()>=2);library->setCurrentIndex(library->findData(d.id));QVERIFY(dialog.document().procedures.contains("finishBatch"));QVERIFY(dialog.document().dryRun);
        VariableManager::instance().removeVarScoped(scope);
    }
    void calibratedPathCanPositionWithoutActivatingTool()
    {
        auto r=defaults(Kind::Path);r.pathToolEnabled=false;QString error;QVERIFY2(CalibrationFixtures::commission(r,&error),qPrintable(error));
        for(const auto& task:Calibration::tasks(r))QVERIFY(task.method!="io");
        r.dryRun=false;auto d=Workflow::fromRecipe(r);d.dryRun=false;const auto b=Workflow::compile(d);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));QVERIFY2(Calibration::checkProgram(b.programs[0].source,r.calibrationContext,&error),qPrintable(error));
        Recipe old;auto json=r.toJson();json.remove("pathToolEnabled");QVERIFY(Recipe::fromJson(json,&old,&error));QVERIFY(old.pathToolEnabled);
    }

    void spoonGuideStarterImportsDisarmedAndCompiles() {
        const auto path=QFINDTESTDATA("../../docs/examples/spoon-two-belts.recipe.json");QVERIFY(!path.isEmpty());
        Recipe r;QString error;QVERIFY2(load(path,&r,&error),qPrintable(error));QVERIFY(r.dryRun);QVERIFY(!r.commissioned);QVERIFY(r.movingPockets);QCOMPARE(r.workers.size(),2);
        const auto b=compile(r);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));QCOMPARE(b.programs.size(),5);
        QVERIFY(!Calibration::pending(r).isEmpty());for(const auto& program:b.programs)QVERIFY(!program.source.contains("M98 PpocketArm"));
    }
    void movingPocketRecipeHasSeparateOutputCalibrationAndPrograms() {
        auto r=defaults(Kind::MultiRobot);r.sharedConveyor=r.movingPockets=r.orientParts=true;r.camera="spoons";r.outputBelt.tracking=1;
        r.disjointWorkspaces=true;r.allowTimedGrip=true;r.runContinuously=true;
        for(auto& w:r.workers)w.axes=4;
        QString error;QVERIFY2(CalibrationFixtures::commission(r,&error),qPrintable(error));
        int cameras=0,belts=0,outputs=0,angles=0;
        for(const auto& t:Calibration::tasks(r)) {cameras+=t.method=="camera";belts+=t.method=="belt";outputs+=t.key.startsWith("frame/output");angles+=t.key.startsWith("angle/");}
        QCOMPARE(cameras,1);QCOMPARE(belts,2);QCOMPARE(outputs,2);QCOMPARE(angles,2);
        r.dryRun=false;auto b=compile(r);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));QCOMPARE(b.programs.size(),3);
        QVERIFY(b.programs[0].source.contains("PpocketArm"));
        for(const auto& p:b.programs)QVERIFY2(Calibration::checkProgram(p.source,r.calibrationContext,&error),qPrintable(error));
        for(int i=1;i<b.programs.size();++i) {
            const auto& source=b.programs[i].source;QVERIFY(source.contains("PpocketClaim"));QVERIFY(source.contains("PpocketRefresh"));QVERIFY(source.contains("PpocketComplete"));
            QVERIFY(source.contains(".ConveyorAngle"));QVERIFY(source.contains("WHILE 1"));QVERIFY(source.contains("CONTINUE"));
            QVERIFY(source.indexOf("PpocketClaim")<source.indexOf("PvisionPick"));
            QVERIFY(!source.contains("PvisionStart(\"\")"));
        }
        Recipe copy;QVERIFY2(Recipe::fromJson(r.toJson(),&copy,&error),qPrintable(error));QVERIFY(copy.movingPockets);QVERIFY(copy.runContinuously);
        QCOMPARE(copy.workers[1].outputFrame,r.workers[1].outputFrame);QCOMPARE(copy.pocketPitch,r.pocketPitch);
        r.outputBelt.tracking=0;QVERIFY(!compile(r).valid());r.outputBelt.tracking=1;
        r.workers[0].axes=3;QVERIFY(!compile(r).valid());r.workers[0].axes=4;
        r.pocketPitch=0;QVERIFY(!compile(r).valid());
    }
    void beltControlsAreSealedAndAvoidGripperOutputs() {
        auto r=defaults(Kind::MultiRobot);r.sharedConveyor=r.movingPockets=r.controlBelts=true;r.camera="one";r.outputBelt.tracking=1;r.disjointWorkspaces=true;r.allowTimedGrip=true;
        QString error;QVERIFY2(CalibrationFixtures::commission(r,&error),qPrintable(error));r.dryRun=false;
        const auto b=compile(r);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));QCOMPARE(b.programs.size(),5);
        QVERIFY(b.programs[1].source.contains("#DrivePhase.Ready == 1"));QVERIFY(b.programs[1].source.contains("M03 D1"));QVERIFY(b.programs[2].source.contains("M05 D2"));
        for(const auto& p:b.programs)QVERIFY2(Calibration::checkProgram(p.source,r.calibrationContext,&error),qPrintable(error));
        r.inputDriveOn="M03 D0";r.inputDriveOff="M05 D0";QVERIFY(!compile(r).valid());
        r.inputDriveOn="M03 D2";r.inputDriveOff="M05 D2";QVERIFY(!compile(r).valid());
        r.inputDriveOn="M03 D1";r.inputDriveOff="M05 D1";r.workers[0].off="M05 D1";QVERIFY(!compile(r).valid());
        r.workers[0].off="M05 D0";r.inputDriveOn="M03 D02";r.inputDriveOff="M05 D2";QVERIFY(!compile(r).valid());
    }
    void encoderPocketLongRunsKeepBoundedHistoryAndRejectPhaseJump() {
        EncoderPocketPlanner p;QVariantMap c{{"trackingId",1},{"pitch",50.},{"datum",0.},{"x",0.},{"y",0.},{"z",0.},{"dx",0.},{"dy",1.},{"dz",0.},{"travel",500.},{"maxSpeed",600.}};
        QVERIFY(p.setup(c).isEmpty());p.sample(0,850);p.sample(0,1000);QVERIFY(p.arm(1000).isEmpty());
        QJsonObject f{{"rotation",QJsonArray{1,0,0,0,1,0,0,0,1}},{"origin",QJsonArray{0,0,-250}}};QVERIFY(p.frame("a","robot0",f).isEmpty());
        QVariantMap b{{"robot","robot0"},{"minX",-10.},{"maxX",10.},{"minY",0.},{"maxY",500.},{"leadMs",0},{"leaseMs",1000}};QString error;
        for(int i=1;i<=10000;++i) {
            const qint64 t=1000+50*i;p.sample(i*25.,t);auto slot=p.claim("a",b,t,error);QVERIFY2(error.isEmpty(),qPrintable(error));
            if(slot["Found"].toBool())QVERIFY(p.finish("a",slot["Token"].toString(),true,t).isEmpty());
            QVERIFY(p.used.size()<=12);QVERIFY(p.leases.size()<=1);
        }
        QVERIFY(p.placed>4900);p.sample(0,501050);QVERIFY(!p.armed);QVERIFY(!p.fault.isEmpty());
    }
    void encoderPocketsReserveDistinctBoxesAndFollowOnlyOutputEncoder() {
        EncoderPocketPlanner p;
        QVariantMap c{{"trackingId",1},{"pitch",50.},{"datum",0.},{"x",100.},{"y",0.},{"z",0.},{"dx",0.},{"dy",1.},{"dz",0.},{"travel",500.},{"maxSpeed",300.}};
        QVERIFY(p.setup(c).isEmpty());QString error;
        auto f=QJsonObject{{"rotation",QJsonArray{1,0,0,0,1,0,0,0,1}},{"origin",QJsonArray{0,0,-250}}};
        p.sample(0,850);p.sample(0,1000);QVERIFY(p.arm(1000).isEmpty());
        QVERIFY(p.frame("a","robot0",f).isEmpty());f["origin"]=QJsonArray{0,-50,-250};QVERIFY(p.frame("b","robot1",f).isEmpty());
        for(int t=1050;t<=2100;t+=50)p.sample((t-1000)*.1,t);
        QVariantMap bounds{{"robot","robot0"},{"minX",90.},{"maxX",110.},{"minY",0.},{"maxY",150.},{"leadMs",0},{"leaseMs",5000}};
        auto a=p.claim("a",bounds,2100,error);QVERIFY2(error.isEmpty(),qPrintable(error));QCOMPARE(a["UID"].toString(),QString("0"));
        bounds["robot"]="robot1";bounds["maxY"]=50.;auto b=p.claim("b",bounds,2100,error);QVERIFY2(error.isEmpty(),qPrintable(error));QCOMPARE(b["UID"].toString(),QString("1"));
        QCOMPARE(a["Y"].toDouble(),110.);QCOMPARE(b["Y"].toDouble(),10.);QCOMPARE(a["Z"].toDouble(),-250.);
        p.sample(115,2150);auto next=p.refresh("a",a["Token"].toString(),2170,error);QVERIFY(error.isEmpty());QCOMPARE(next["Y"].toDouble(),117.);QCOMPARE(next["VelocityY"].toDouble(),100.);
        QVERIFY(!p.finish("b",a["Token"].toString(),true,2170).isEmpty());
        QVERIFY(p.finish("a",a["Token"].toString(),true,2170).isEmpty());QCOMPARE(p.placed,qint64(1));
        QVERIFY(!p.arm(2170).isEmpty());p.cancel("b");QCOMPARE(p.uncertain,qint64(1));p.cancel("a");QVERIFY(p.armed);p.invalidate("cell stopped");QVERIFY(!p.armed);
    }
    void encoderPocketsQuarantineExpiredAndStaleClaims() {
        EncoderPocketPlanner p;QVariantMap c{{"trackingId",1},{"pitch",50.},{"datum",0.},{"x",0.},{"y",0.},{"z",0.},{"dx",0.},{"dy",1.},{"dz",0.},{"travel",500.},{"maxSpeed",300.}};
        QVERIFY(p.setup(c).isEmpty());p.sample(0,850);p.sample(0,1000);QVERIFY(p.arm(1000).isEmpty());
        const QJsonObject f{{"rotation",QJsonArray{1,0,0,0,1,0,0,0,1}},{"origin",QJsonArray{0,0,-250}}};QVERIFY(p.frame("a","robot0",f).isEmpty());
        QVariantMap b{{"robot","robot0"},{"minX",-10.},{"maxX",10.},{"minY",0.},{"maxY",100.},{"leadMs",0},{"leaseMs",100}};
        QString error;auto a=p.claim("a",b,1000,error);QVERIFY(error.isEmpty());QVERIFY(a["Found"].toBool());
        p.sample(0,1050);p.sample(0,1100);p.poll(1100);QCOMPARE(p.uncertain,qint64(1));QVERIFY(!p.finish("a",a["Token"].toString(),true,1100).isEmpty());
        a=p.claim("a",b,1100,error);QVERIFY(error.isEmpty());QVERIFY(!a["Found"].toBool());
        p.poll(1300);QVERIFY(!p.armed);QVERIFY(p.fault.contains("stale"));
    }
    void movingPocketUiExposesOutputWithoutSecondCamera() {
        auto r=defaults(Kind::MultiRobot);r.sharedConveyor=true;r.movingPockets=true;r.orientParts=true;for(auto& w:r.workers)w.axes=4;
        AutomationSetupDialog d("pocket-ui",{},{});d.setRecipe(r);d.show();
        auto* enabled=d.findChild<QCheckBox*>("automation_movingPockets");QVERIFY(enabled);QVERIFY(enabled->isChecked());
        auto* table=d.findChild<QTableWidget*>("automation_workers");QVERIFY(table);QCOMPARE(table->columnCount(),27);
        auto* view=d.findChild<QComboBox*>("automationWorkerView");QVERIFY(view);view->setCurrentIndex(1);QTRY_VERIFY(!table->isColumnHidden(22));
        QVERIFY(d.recipe().movingPockets);QCOMPARE(d.recipe().workers[0].outputFrame,r.workers[0].outputFrame);
    }
    void unusedSharedSettingsPreserveLegacyCalibration() {
        auto r=defaults(Kind::MovingPick);r.camera="legacy";
        QString error;QVERIFY2(CalibrationFixtures::commission(r,&error),qPrintable(error));
        QVERIFY(Calibration::pending(r).isEmpty());
        for(const auto& t:Calibration::tasks(r)) {
            if(t.method=="camera" || t.method=="belt" || t.method=="latency") {
                QVERIFY(!t.binding.contains("sharedConveyor"));QVERIFY(!t.binding.contains("coordinateTarget"));
            }
        }
        r.queueTravelMm=5000;r.queueMaxAgeMs=45000;r.queueMergeMm=5;
        QVERIFY2(Calibration::pending(r).isEmpty(),qPrintable(Calibration::pending(r).join(';')));
        r.dryRun=false;r.allowTimedGrip=true;QVERIFY(CalibrationFixtures::commission(r,&error));
        const auto built=compile(r);QVERIFY2(built.valid(),qPrintable(built.errors.join(';')));
        QVERIFY2(Calibration::checkProgram(built.programs[0].source,r.calibrationContext,&error),qPrintable(error));
    }
    void sharedConveyorUiKeepsOneCameraAndPerRobotFrames() {
        auto r=defaults(Kind::MultiRobot);r.sharedConveyor=true;r.camera="shared";
        r.workers[1].conveyorFrame={{"rotation",QJsonArray{1,0,0,0,1,0,0,0,1}},{"origin",QJsonArray{0,-300,-250}}};
        AutomationSetupDialog dialog("shared-ui",{},{});dialog.setRecipe(r);dialog.show();
        auto* shared=dialog.findChild<QCheckBox*>("automation_sharedConveyor");QVERIFY(shared);QVERIFY(shared->isChecked());
        auto* table=dialog.findChild<QTableWidget*>("automation_workers");
        if(!table) for(auto* candidate:dialog.findChildren<QTableWidget*>()) if(candidate->columnCount()==22)table=candidate;
        QVERIFY(table);QTRY_VERIFY(table->isColumnHidden(1));QVERIFY(table->isColumnHidden(7));QVERIFY(!table->isColumnHidden(21));
        QCOMPARE(dialog.recipe().workers[1].conveyorFrame,r.workers[1].conveyorFrame);
        shared->setChecked(false);QTRY_VERIFY(!table->isColumnHidden(1));QVERIFY(table->isColumnHidden(21));
        QCOMPARE(dialog.recipe().workers[1].conveyorFrame,r.workers[1].conveyorFrame);
        shared->setChecked(true);QTRY_VERIFY(table->isColumnHidden(1));
        QCOMPARE(dialog.recipe().camera,QString("shared"));
    }
    void sharedConveyorHasOneCameraEncoderAndIndependentRobotFrames() {
        auto r=defaults(Kind::MultiRobot);r.sharedConveyor=true;r.camera="shared";
        r.calibrationContext["cameras"]=QJsonObject{{"shared",QJsonObject{{"width",640},{"height",480}}}};
        int cameras=0,belts=0,frames=0;
        for(const auto& task:Calibration::tasks(r)) {
            cameras+=task.method=="camera";belts+=task.method=="belt";frames+=task.method=="frame";
            if(task.method=="camera") {
                QCOMPARE(task.columns,QStringList({"Pixel X","Pixel Y","Conveyor X","Conveyor Y"}));
                QString error;QJsonObject effects;
                QVERIFY2(Calibration::apply(r,task,CalibrationFixtures::record(task),&effects,&error),qPrintable(error));
                auto map=effects["camera"].toObject()["geometry"].toObject()["mapping"].toObject();
                QCOMPARE(map["target"].toString(),QString("conveyor0"));QCOMPARE(map["plane"].toArray(),QJsonArray({0,0,0}));
            }
        }
        QCOMPARE(cameras,1);QCOMPARE(belts,1);QCOMPARE(frames,2);
        for(auto task:Calibration::tasks(r)) if(task.key.startsWith("frame/conveyor")) {
            QJsonArray fit,check;
            for(auto p:QVector<QPointF>{{0,0},{100,0},{0,100},{25,25},{70,20}}) {
                const double shift=task.binding["robot"].toInt()*200;
                QJsonArray row{p.x(),p.y(),0,p.x(),.8*p.y()-shift,.6*p.y()-300};
                if(fit.size()<3)fit.append(row);else check.append(row);
            }
            QString error;QJsonObject effects;
            QVERIFY2(Calibration::apply(r,task,{{"fit",fit},{"check",check},{"tolerance",.001}},&effects,&error),qPrintable(error));
        }
        // Restrict the measured robot pick zones below Safe Z.
        for(auto& w:r.workers)w.zone={-50,50,-50,0};r.safeZ=-100;
        auto b=compile(r);QVERIFY2(b.valid(),qPrintable(b.errors.join(';')));QCOMPARE(b.programs.size(),2);
        for(const auto& p:b.programs) {
            QVERIFY(p.source.contains("PvisionQueue(\"shared\""));QVERIFY(p.source.contains("PvisionRobotFrame(\"shared\", robot"+QString::number(p.robot)));
            QVERIFY(p.source.contains(".PlaneValid"));QVERIFY(p.source.contains(".NormalZ"));
            QVERIFY2(!GScriptAnalyzer::analyze(p.source).hasErrors(),qPrintable(p.source));
        }
        Recipe loaded;QString error;QVERIFY2(Recipe::fromJson(r.toJson(),&loaded,&error),qPrintable(error));
        QCOMPARE(loaded.workers[1].conveyorFrame,r.workers[1].conveyorFrame);QVERIFY(loaded.sharedConveyor);
        auto old=defaults(Kind::MultiRobot).toJson();old.remove("sharedConveyor");old.remove("queueTravelMm");old.remove("queueMergeMm");old.remove("queueMaxAgeMs");
        QVERIFY(Recipe::fromJson(old,&loaded,&error));QVERIFY(!loaded.sharedConveyor);
    }
    void webcamTravelChecksMeasuredDistanceAndSelectsBeltX()
    {
        auto recipe = defaults(Kind::MultiRobot);
        recipe.sharedConveyor = true;
        recipe.camera = "marks";
        recipe.workers.resize(1);
        const QJsonObject map{{"target", "conveyor0"}, {"width", 640}, {"height", 480}};
        const QJsonObject camera{{"beltMarkers", true}, {"beltTracking", 0}, {"source", "USB camera"},
                                 {"cameraDeviceId", "test-camera"}, {"geometry", QJsonObject{{"mapping", map}}}};
        recipe.calibrationContext["cameras"] = QJsonObject{{"marks", camera}};
        recipe.calibrationContext["trackings"] = QJsonObject{{"0", QJsonObject{
            {"type", "Webcam markers"}, {"camera", "marks"}}}};
        const auto tasks = Calibration::tasks(recipe);
        const auto task = std::find_if(tasks.cbegin(), tasks.cend(), [](const auto& entry) {
            return entry.key == "belt/input";
        });
        QVERIFY(task != tasks.cend());
        QCOMPARE(task->method, QString("optical"));
        QJsonObject record{{"check", QJsonArray{QJsonArray{50, 50.1}, QJsonArray{100, 99.9}}}};
        auto bad = record;
        bad["check"] = QJsonArray{QJsonArray{50, 48}, QJsonArray{100, 99.9}};
        QVERIFY(!Calibration::solve(*task, bad).valid);
        QJsonObject hardware;
        QString error;
        QVERIFY2(Calibration::apply(recipe, *task, record, &hardware, &error), qPrintable(error));
        QVERIFY(hardware.isEmpty());
        QCOMPARE(recipe.inputBelt.dx, 1.);
        QCOMPARE(recipe.inputBelt.dy, 0.);
        const auto build = compile(recipe);
        QVERIFY2(build.valid(), qPrintable(build.errors.join(", ")));
        QVERIFY(build.programs.first().source.contains("PvisionConveyor(\"marks\", 0, 1, 0"));
    }
    void upstreamSpeedUsesMeasuredTravelAndIndependentChecks()
    {
        auto r = defaults(Kind::MultiRobot);
        r.sharedConveyor = true; r.camera = "in"; r.workers.resize(1); r.workers.first().axes=4;
        r.calibrationContext["trackings"] = QJsonObject{{"0",QJsonObject{{"type","Virtual Encoder"}}}};
        const auto tasks = Calibration::tasks(r);
        auto it = std::find_if(tasks.begin(),tasks.end(),[](const auto& t){return t.key=="belt/input";});
        QVERIFY(it!=tasks.end()); QCOMPARE(it->method,"speed");
        QJsonObject record{{"fit",QJsonArray{QJsonArray{1000,35},QJsonArray{2000,70},QJsonArray{3000,105}}},
                           {"check",QJsonArray{QJsonArray{1200,42},QJsonArray{2400,84}}},{"tolerance",0.1}};
        auto bad = record; bad["check"] = QJsonArray{QJsonArray{1200,40},QJsonArray{2400,84}};
        QVERIFY(!Calibration::solve(*it,bad).valid);
        QJsonObject effect; QString error;
        QVERIFY2(Calibration::apply(r,*it,record,&effect,&error),qPrintable(error));
        QCOMPARE(effect["estimatedSpeed"].toObject()["speed"].toDouble(),35.);
        QCOMPARE(r.inputBelt.dx,1.);
        auto build = compile(r);
        QVERIFY2(build.valid(),qPrintable(build.errors.join(", ")));
        const auto source=build.programs.first().source;
        QVERIFY(source.contains("PvisionRoute("));
        QVERIFY(source.contains("PvisionMove("));
        QVERIFY(!GScriptAnalyzer::analyze(source).hasErrors());
    }
    void tiltedCameraAndEncoderUseMeasuredXYZ() {
        auto r=defaults(Kind::MovingPick); r.camera="in"; r.tiltedPlane=true;
        r.inputBelt={0,0,1,0,.08}; r.sourceZone={-100,0,-60,60};
        Calibration::Task camera,belt;
        for(auto t:Calibration::tasks(r)) { if(t.method=="camera") camera=t; if(t.method=="belt") belt=t; }
        QCOMPARE(camera.columns.size(),5); QCOMPARE(belt.columns.size(),4);
        QJsonArray fit,check;
        for(auto p:QVector<QPointF>{{0,0},{100,0},{0,100},{100,100},{30,20},{70,60}}) {
            // Oblique perspective, deliberately distinct from a simple affine map.
            const double den=1+.001*p.x()+.0005*p.y();
            double x=(.4*p.x()-40)/den,y=(.4*p.y()-30)/den;
            QJsonArray row{p.x(),p.y(),x,y,-250+.12*x+.08*y};
            if(fit.size()<4) fit.append(row); else check.append(row);
        }
        QJsonObject record{{"fit",fit},{"check",check},{"tolerance",.001}};
        auto solved=Calibration::solve(camera,record); QVERIFY2(solved.valid,qPrintable(solved.error));
        const auto plane=solved.values["plane"].toArray();
        QVERIFY(std::abs(plane[0].toDouble()-.12)<1e-6); QVERIFY(std::abs(plane[1].toDouble()-.08)<1e-6);
        auto wrong=check;auto row=wrong[0].toArray();row[4]=row[4].toDouble()+1;wrong[0]=row;record["check"]=wrong;
        QVERIFY(!Calibration::solve(camera,record).valid);
        QJsonArray bf,bc;
        for(int i=0;i<5;++i) {double raw=i*20,y=raw/std::hypot(1.,.08);QJsonArray q{raw,-80,y,-259.6+.08*y};if(i<3)bf.append(q);else bc.append(q);}
        auto bs=Calibration::solve(belt,{{"fit",bf},{"check",bc},{"tolerance",.001}});
        QVERIFY2(bs.valid,qPrintable(bs.error)); QVERIFY(std::abs(bs.values["scale"].toDouble()-1)<1e-8);
        QVERIFY(bs.values["direction"].toArray()[2].toDouble()>.079);
        auto geometry=QJsonObject{{"mapping",QJsonObject{{"plane",plane}}}};
        r.calibrationContext["cameras"]=QJsonObject{{"in",QJsonObject{{"geometry",geometry}}}};
        auto build=compile(r); QVERIFY2(build.valid(),qPrintable(build.errors.join(';')));
        const auto source=build.programs.first().source;
        QVERIFY(source.contains(".PlaneValid")); QVERIFY(source.contains(".VelocityZ")); QVERIFY(source.contains(".SNX"));
        r.inputBelt.dz=0; QVERIFY(!compile(r).valid()); r.inputBelt.dz=.08;
        r.safeZ=-245; QVERIFY(!compile(r).valid()); r.safeZ=-200;
        Recipe loaded;QString error;QVERIFY2(Recipe::fromJson(r.toJson(),&loaded,&error),qPrintable(error));
        QVERIFY(loaded.tiltedPlane);QCOMPARE(loaded.inputBelt.dz,.08);
        r.tiltedPlane=false;QVERIFY(!compile(r).valid());
    }
    void indexedBoxRecipeValidatesAndPreservesBindings()
    {
        auto r=defaults(Kind::MovingPick); r.indexedBoxes=true; r.camera="in"; r.cycles=3;
        r.destinationGrid={2,3,1,30,30,10};
        auto b=compile(r); QVERIFY2(b.valid(),qPrintable(b.errors.join('\n')));
        QVERIFY(b.programs.first().source.contains("Box sensor did not clear"));
        QVERIFY(b.programs.first().source.contains("Box removed during filling"));
        Recipe restored; QString error; QVERIFY2(Recipe::fromJson(r.toJson(),&restored,&error),qPrintable(error));
        QVERIFY(restored.indexedBoxes); QCOMPARE(restored.boxSensor,r.boxSensor); QCOMPARE(restored.cycles,3);
        r.boxConveyor=r.cakeConveyor; QVERIFY(!compile(r).valid()); r.boxConveyor=1;
        r.boxSensor=""; QVERIFY(!compile(r).valid()); r.boxSensor="robot0.Input0";
        r.kind=Kind::Pack; QVERIFY(!compile(r).valid()); r.kind=Kind::MovingPick;
        r.boxDebounceMs=9000; QVERIFY(!compile(r).valid());
    }
    void feederRequiresSeparateLiteralOutputChannels()
    {
        auto r=defaults(Kind::Pack);r.camera="feeder";r.feederEnabled=true;
        QVERIFY2(compile(r).valid(),qPrintable(compile(r).errors.join('\n')));
        r.feederOn="M3 D0";r.feederOff="M5 D0";QVERIFY(!compile(r).valid());
        r.feederOn="M03 D1";r.feederOff="M05 D2";QVERIFY(!compile(r).valid());
        r.feederOff="M05 D1";r.feederOn="G01 X30";QVERIFY(!compile(r).valid());
        r.feederOn="M03 D1";r.feederPulseMs=10;QVERIFY(!compile(r).valid());
    }
    void allRecipesCanBeCalibrated_data()
    {
        allWorkflowsCompile_data();
    }
    void allRecipesCanBeCalibrated()
    {
        QFETCH(int, kind);
        auto r = defaults(Kind(kind));
        r.camera = "in";
        r.targetCamera = "out";
        r.verifyCamera = "verify";
        for (auto& w : r.workers)
            w.camera = QString("cam%1").arg(w.robot);
        QString error;
        QVERIFY2(CalibrationFixtures::commission(r, &error), qPrintable(error));
        QVERIFY2(Calibration::pending(r).isEmpty(), qPrintable(Calibration::pending(r).join('\n')));
        auto copy = r;
        copy.travelFeed += 10;
        QVERIFY(!Calibration::pending(copy).isEmpty());
        auto evidence = Calibration::guardComment(r);
        evidence += "; @calibration-source " + Calibration::digest(evidence) + "\n";
        QVERIFY(Calibration::checkProgram(evidence, r.calibrationContext, &error));
        auto changed = r.calibrationContext;
        changed["newDevice"] = true;
        QVERIFY(!Calibration::checkProgram(evidence, changed, &error));
    }
    void calibrationCannotTransferToAnotherCell()
    {
        auto recipe = defaults(Kind::Fixed);
        recipe.calibrationContext["cell"] = "source";
        QString error;
        QVERIFY2(CalibrationFixtures::commission(recipe, &error), qPrintable(error));
        QVERIFY(Calibration::pending(recipe).isEmpty());
        auto source = Calibration::guardComment(recipe);
        source += "; @calibration-source " + Calibration::digest(source) + "\n";
        auto changed = recipe.calibrationContext; changed["cell"] = "destination";
        QVERIFY(!Calibration::checkProgram(source, changed, &error));
    }
    void calibrationRejectsBadChecksAndDegenerateGeometry()
    {
        auto r = defaults(Kind::Fixed);
        auto task = Calibration::tasks(r).first();
        auto record = CalibrationFixtures::record(task);
        auto checks = record["check"].toArray();
        auto row = checks[0].toArray();
        row[6] = 100;
        checks[0] = row;
        record["check"] = checks;
        QVERIFY(!Calibration::solve(task, record).valid);
        r = defaults(Kind::Tray);
        for (auto t : Calibration::tasks(r))
            if (t.method == "frame")
            {
                auto data = CalibrationFixtures::record(t);
                data["fit"] = QJsonArray{QJsonArray{0, 0, 0, 0, 0, 0}, QJsonArray{1, 0, 0, 1, 0, 0},
                                         QJsonArray{2, 0, 0, 2, 0, 0}};
                QVERIFY(!Calibration::solve(t, data).valid);
            }
    }
    void jointsAreNotEulerAnglesAndTcpUsesMeasuredPivots()
    {
        auto r = defaults(Kind::Fixed);
        r.axes = 6;
        r.tools[0].dx = 10;
        r.tools[0].dy = 5;
        r.tools[0].dz = -20;
        QString error;
        QVERIFY2(CalibrationFixtures::commission(r, &error), qPrintable(error));
        const auto expected = CalibrationFixtures::rotated({10, 5, -20}, 40, 20, -10);
        const auto actual = Calibration::toolOffset(r, 0, {40, 20, -10}, {10, 5, -20});
        for (int i = 0; i < 3; ++i)
            QVERIFY(std::abs(expected[i].toDouble() - actual[i].toDouble()) < 1e-6);
        auto corrupt = r.calibration["joint/0/W"].toObject();
        auto values = corrupt["values"].toObject();
        values["scale"] = 2;
        corrupt["values"] = values;
        r.calibration["joint/0/W"] = corrupt;
        QVERIFY(!Calibration::pending(r).isEmpty());
    }
    void calibrationPanelSolvesAppliesAndKeepsIndependentChecks()
    {
        auto r = defaults(Kind::Fixed);
        int writes = 0;
        AutomationCalibrationPanel panel([&] { return r; },
                                         [&](Recipe updated, const QJsonObject& effects, QString*)
                                         {
                                             if (!effects.isEmpty())
                                                 return false;
                                             r = updated;
                                             ++writes;
                                             return true;
                                         },
                                         [] { return QJsonObject{}; });
        panel.resize(1050, 600);
        panel.show();
        const auto task = Calibration::tasks(r).first();
        QCOMPARE(task.method, QString("tool"));
        auto data = CalibrationFixtures::record(task);
        for (auto name : {QString("fit"), QString("check")})
        {
            auto* table = panel.findChild<QTableWidget*>(name == "fit" ? "calibrationFit"
                                                                       : "calibrationCheck");
            auto rows = data[name].toArray();
            table->setRowCount(rows.size());
            for (int i = 0; i < rows.size(); ++i)
            {
                auto row = rows[i].toArray();
                row[8] = row[2].toDouble() - 25;
                for (int j = 0; j < row.size(); ++j)
                    table->setItem(i, j, new QTableWidgetItem(QString::number(row[j].toDouble())));
            }
        }
        auto* checks = panel.findChild<QTableWidget*>("calibrationCheck");
        checks->item(0, 8)->setText("-220");
        panel.findChild<QPushButton*>("calibrationApply")->click();
        QCOMPARE(writes, 0);
        QVERIFY(panel.findChild<QLabel*>("calibrationResult")->text().contains("exceeds"));
        checks->item(0, 8)->setText("-225");
        panel.findChild<QPushButton*>("calibrationSolve")->click();
        QVERIFY(panel.findChild<QLabel*>("calibrationResult")->text().startsWith("Max"));
        panel.findChild<QPushButton*>("calibrationApply")->click();
        QCOMPARE(writes, 1);
        QCOMPARE(r.tools[0].dz, -25.);
        QCOMPARE(
            Calibration::status(Calibration::tasks(r).first(), r.calibration[task.key].toObject()),
            QString("Ready"));
        Recipe loaded;
        QString error;
        QVERIFY2(Recipe::fromJson(r.toJson(), &loaded, &error), qPrintable(error));
        QCOMPARE(loaded.calibration, r.calibration);
        QVERIFY(loaded.dryRun);
        if (!qEnvironmentVariable("CALIBRATION_SCREENSHOT").isEmpty())
        {
            QTest::qWait(50);
            QVERIFY(panel.grab().save(qEnvironmentVariable("CALIBRATION_SCREENSHOT")));
        }
        r = defaults(Kind::Fixed);
        r.id = "different-recipe";
        panel.refresh();
        QCOMPARE(panel.findChild<QTableWidget*>("calibrationFit")->rowCount(), 0);
    }
    void hardwareEffectsIdentifyOnlyAppliedCalibration()
    {
        auto r = defaults(Kind::MovingPick);
        r.camera = "cam";
        QString error;
        QVERIFY2(CalibrationFixtures::commission(r, &error), qPrintable(error));
        for (auto task : Calibration::tasks(r))
            if (task.method == "camera" || task.method == "belt")
            {
                QJsonObject effects;
                QVERIFY2(Calibration::apply(r, task, CalibrationFixtures::record(task), &effects,
                                            &error),
                         qPrintable(error));
                QCOMPARE(effects["calibrationKey"].toString(), task.key);
                QVERIFY(effects.contains(task.method == "camera" ? "camera" : "encoder"));
            }
    }
    void generatedProgramCannotReuseCalibrationAfterEdit()
    {
        auto r = defaults(Kind::Fixed);
        QString error;
        r.tools[0].on = "M3 D0";
        r.tools[0].off = "M6 D0";
        r.tools[0].feedback = "Grip0";
        QVERIFY(CalibrationFixtures::commission(r, &error));
        r.dryRun = false;
        auto build = compile(r);
        QVERIFY2(build.valid(), qPrintable(build.errors.join("; ")));
        auto source = build.programs.first().source;
        QVERIFY2(Calibration::checkProgram(source, r.calibrationContext, &error),
                 qPrintable(error));
        auto windows = source;
        windows.replace("\n", "\r\n");
        QVERIFY(Calibration::checkProgram(windows, r.calibrationContext, &error));
        source.prepend("G01 X10\n");
        QVERIFY(!Calibration::checkProgram(source, r.calibrationContext, &error));
        QVERIFY(error.contains("changed"));
    }
    void latencyUsesMeasuredSpeedAndRejectsStaticBias()
    {
        auto r = defaults(Kind::MovingPick);
        Calibration::Task task;
        for (auto t : Calibration::tasks(r))
            if (t.method == "latency")
                task = t;
        QJsonObject data{
            {"fit", QJsonArray{QJsonArray{50, 5}, QJsonArray{100, 10}, QJsonArray{150, 15}}},
            {"check", QJsonArray{QJsonArray{75, 7.5}, QJsonArray{125, 12.5}}},
            {"tolerance", .1}};
        auto result = Calibration::solve(task, data);
        QVERIFY2(result.valid, qPrintable(result.error));
        QVERIFY(std::abs(result.values["latencyMs"].toDouble() - 100) < 1e-8);
        data["check"] = QJsonArray{QJsonArray{75, 8.5}, QJsonArray{125, 13.5}};
        QVERIFY(!Calibration::solve(task, data).valid);
    }
    void cameraHeightAndPipelineChangesInvalidateMeasurements()
    {
        auto r = defaults(Kind::MovingPick);
        r.camera = "cam";
        QString error;
        QVERIFY2(CalibrationFixtures::commission(r, &error), qPrintable(error));
        auto ready = [&](QString key)
        {
            for (auto task : Calibration::tasks(r))
                if (task.key == key)
                    return Calibration::status(task, r.calibration[key].toObject()) == "Ready";
            return false;
        };
        QVERIFY(ready("camera/cam"));
        QVERIFY(ready("latency/input"));
        r.source.z += 1;
        QVERIFY(!ready("camera/cam"));
        QVERIFY(!ready("latency/input"));
        r.source.z -= 1;
        auto cameras = r.calibrationContext["cameras"].toObject();
        auto camera = cameras["cam"].toObject();
        camera["geometry"] = QJsonObject{{"rotate", 90}};
        cameras["cam"] = camera;
        r.calibrationContext["cameras"] = cameras;
        QVERIFY(!ready("camera/cam"));
        QVERIFY(!ready("latency/input"));
    }
    void identifiesTiltedJointWithOffsetAndReversedGearing()
    {
        auto r = defaults(Kind::Fixed);
        r.axes = 4;
        auto task = Calibration::tasks(r).first();
        QJsonArray fit, check;
        const double root = std::sqrt(.5), rad = std::acos(-1) / 180;
        // Independent analytical circle: axis (sqrt(.5),sqrt(.5),0), pivot (3,-4,8),
        // marker radius 10 along Z, physical angle = -0.5 * commanded angle.
        for (int i = 0; i < 6; ++i)
        {
            const double cmd = i < 4 ? i * 40 : 20 + (i - 4) * 60, angle = -.5 * cmd * rad;
            QJsonArray row{cmd, 3 + 10 * root * std::sin(angle), -4 - 10 * root * std::sin(angle),
                           8 + 10 * std::cos(angle)};
            if (i < 4)
                fit.append(row);
            else
                check.append(row);
        }
        QJsonObject data{{"fit", fit}, {"check", check}, {"tolerance", .001}};
        const auto result = Calibration::solve(task, data);
        QVERIFY2(result.valid, qPrintable(result.error));
        const auto axis = result.values["axis"].toArray(),
                   origin = result.values["origin"].toArray();
        QVERIFY(std::abs(axis[0].toDouble() + root) < 1e-6);
        QVERIFY(std::abs(axis[1].toDouble() + root) < 1e-6);
        QVERIFY(std::abs(origin[0].toDouble() - 3) < 1e-6);
        QVERIFY(std::abs(origin[1].toDouble() + 4) < 1e-6);
        QVERIFY(std::abs(origin[2].toDouble() - 8) < 1e-6);
        QVERIFY(std::abs(result.values["scale"].toDouble() - .5) < 1e-6);
        QString error;
        QVERIFY(Calibration::apply(r, task, data, nullptr, &error));
        auto offset = Calibration::toolOffset(r, 0, {180, 0, 0}, {3, -4, 18});
        QVERIFY(std::abs(offset[0].toDouble() - (3 - 10 * root)) < 1e-6);
        QVERIFY(std::abs(offset[1].toDouble() - (-4 + 10 * root)) < 1e-6);
        QVERIFY(std::abs(offset[2].toDouble() - 8) < 1e-6);
    }
    void invalidAxisCountsDoNotCrashCalibration()
    {
        for (int axes : {-5, 2, 7, 10000})
        {
            auto r = defaults(Kind::Fixed);
            r.axes = axes;
            QVERIFY(!compile(r).valid());
            r = defaults(Kind::MultiRobot);
            r.workers[0].axes = axes;
            QVERIFY(!compile(r).valid());
        }
    }
    void malformedRecipesAreRejected()
    {
        const auto original = defaults(Kind::Fixed).toJson();
        Recipe r;
        QString error;
        auto bad = original;
        bad["source"] = QJsonObject{{"z", "oops"}};
        QVERIFY(!Recipe::fromJson(bad, &r, &error));
        QVERIFY(error.contains("field"));
        bad = original;
        bad["cycles"] = 1.5;
        QVERIFY(!Recipe::fromJson(bad, &r, &error));
        bad = original;
        bad.remove("tools");
        QVERIFY(!Recipe::fromJson(bad, &r, &error));
        bad = original;
        QJsonArray rows;
        for (int i = 0; i < 9; ++i)
            rows.append(original["tools"].toArray().first());
        bad["tools"] = rows;
        QVERIFY(!Recipe::fromJson(bad, &r, &error));
    }
    void invalidCellConfigurationsAreBlocked()
    {
        auto r = defaults(Kind::Tray);
        r.cycles = 7;
        QVERIFY(!compile(r).valid());
        r = defaults(Kind::Pack);
        r.destinationGrid.layers = 10;
        QVERIFY(!compile(r).valid());
        r = defaults(Kind::Fixed);
        r.axes = 3;
        r.source.u = 1;
        QVERIFY(!compile(r).valid());
        r = defaults(Kind::Fixed);
        r.tools[0].on = "M3\nG01 X100";
        QVERIFY(!compile(r).valid());
        r = defaults(Kind::Sort);
        r.jobs[1].type = r.jobs[0].type;
        QVERIFY(!compile(r).valid());
        r = defaults(Kind::MultiTool);
        r.tools.resize(1);
        QVERIFY(!compile(r).valid());
        r = defaults(Kind::MultiRobot);
        r.workers[1].robot = 0;
        QVERIFY(!compile(r).valid());
        r = defaults(Kind::MultiRobot);
        r.workers[0].camera = "cam";
        r.workers[1].camera = "cam";
        QVERIFY(!compile(r).valid());
        r = defaults(Kind::MultiTool);
        r.axes = 4;
        r.source.w = 20;
        QVERIFY(compile(r).valid()); // Dry preview; motion needs measured joint/TCP calibration.
    }
    void workersKeepIndependentHardwareAndSixAxes()
    {
        auto r = defaults(Kind::MultiRobot);
        r.workers[0].camera = "static-camera";
        r.workers[0].inputBelt.tracking = -1;
        auto& w = r.workers[1];
        w.robot = 5;
        w.axes = 6;
        w.camera = "belt-camera";
        w.inputBelt = {3, 1, 0};
        w.pickZ = -260;
        w.destination = {50, 60, -270, 15, 20, 25};
        w.on = "M3 D3";
        w.off = "M6 D3";
        w.feedback = "R5.Grip";
        Recipe copy;
        QString error;
        QVERIFY2(Recipe::fromJson(r.toJson(), &copy, &error), qPrintable(error));
        QCOMPARE(copy.workers[1].axes, 6);
        QCOMPARE(copy.workers[1].destination.v, 25.);
        QCOMPARE(copy.workers[1].inputBelt.tracking, 3);
        QCOMPARE(copy.workers[1].on, QString("M3 D3"));
        auto b = compile(copy);
        QVERIFY2(b.valid(), qPrintable(b.errors.join('\n')));
        QVERIFY(b.programs[0].source.contains("PvisionConveyor(\"static-camera\", -1"));
        QVERIFY(!b.programs[0].source.contains("SYNC robot"));
        QVERIFY(b.programs[1].source.contains("PvisionConveyor(\"belt-camera\", 3, 1, 0, 0)"));
        QVERIFY(b.programs[1].source.contains("Psend(robot5, \"M3 D3\""));
        QVERIFY(b.programs[1].source.contains(" V["));
    }
    void dialogAllWorkflowsAndLiveCameraValidation()
    {
        const QJsonArray cameras{QJsonObject{{"algorithms", QJsonArray{"Blob"}},
                                             {"id", "camera"},
                                             {"name", "Input"},
                                             {"mapped", true},
                                             {"tracking", true},
                                             {"target", "robot0"}}};
        AutomationSetupDialog dialog("ui-test", cameras, {});
        auto* list = dialog.findChild<QListWidget*>("automationCatalog");
        QVERIFY(list);
        QCOMPARE(list->count(), 20);
        auto* create = dialog.findChild<QPushButton*>("automationCreatePrograms");
        QVERIFY(create);
        for (int i = 0; i < 20; ++i)
        {
            list->setCurrentRow(i);
            QCOMPARE(int(dialog.recipe().kind), i + 1);
            QVERIFY2(dialog.result().valid(), qPrintable(dialog.result().errors.join('\n')));
            QVERIFY(create->isEnabled());
        }
        auto r = defaults(Kind::Random);
        r.camera = "camera";
        r.dryRun = false;
        r.commissioned = true;
        r.tools[0].feedback = "R0.Grip";
        QString calibrationError;
        QVERIFY2(CalibrationFixtures::commission(r, &calibrationError),
                 qPrintable(calibrationError));
        dialog.setRecipe(r);
        QVERIFY2(dialog.result().valid(), qPrintable(dialog.result().errors.join('\n')));
        r.algorithm = "YOLO";
        dialog.setRecipe(r);
        QVERIFY(!dialog.result().valid());
        r.algorithm = "Blob";
        r.robot = 2;
        dialog.setRecipe(r);
        QVERIFY(!dialog.result().valid());
        QVERIFY(!create->isEnabled());
        r.camera = "missing";
        dialog.setRecipe(r);
        QVERIFY(!dialog.result().valid());
        r = defaults(Kind::Fixed);
        r.axes = 6;
        r.source.u = 12;
        r.source.v = 24;
        dialog.setRecipe(r);
        QCOMPARE(dialog.recipe().source.u, 12.);
        QCOMPARE(dialog.recipe().source.v, 24.);
        list->setCurrentRow(1);
        list->setCurrentRow(0);
        QCOMPARE(dialog.recipe().axes, 6);
        QCOMPARE(dialog.recipe().source.v, 24.);
        dialog.show();
        QTest::qWait(30);
        if (!qEnvironmentVariable("DELTA_AUTOMATION_SCREENSHOT").isEmpty())
            QVERIFY(dialog.grab().save(qEnvironmentVariable("DELTA_AUTOMATION_SCREENSHOT")));
        create->click();
        QCOMPARE(dialog.result().programs.size(), 1);
        AutomationSetupDialog restored("ui-test", cameras, {});
        QCOMPARE(restored.recipe().axes, 6);
        QCOMPARE(restored.recipe().source.v, 24.);
        QVERIFY(restored.recipe().dryRun);
        QVERIFY(!restored.recipe().commissioned);
    }

    void allWorkflowsCompile_data()
    {
        QTest::addColumn<int>("kind");
        for (auto c : catalog())
            QTest::newRow(qPrintable(c.name)) << int(c.kind);
    }
    void allWorkflowsCompile()
    {
        QFETCH(int, kind);
        auto r = defaults(Kind(kind));
        auto b = compile(r);
        QVERIFY2(b.valid(), qPrintable(b.errors.join("\n")));
        QCOMPARE(b.programs.size(), kind == 17 ? 2 : 1);
        for (auto p : b.programs)
            QVERIFY(!GScriptAnalyzer::analyze(p.source).hasErrors());
    }
    void nativeAngleAndQrRecipesUseClaimedMetadata()
    {
        auto orient=defaults(Kind::Orient);orient.camera="parts";
        auto built=compile(orient);QVERIFY2(built.valid(),qPrintable(built.errors.join(';')));
        QVERIFY(built.programs.first().source.contains("Part.AngleValid"));
        QVERIFY(built.programs.first().source.contains("Part.Angle)"));
        orient.angleVariable="External.Angle";QVERIFY(!compile(orient).valid());
        orient.angleUidVariable="External.UID";QVERIFY(compile(orient).valid());
        auto trace=defaults(Kind::Trace);trace.camera="codes";
        QCOMPARE(trace.algorithm,QString("QR"));built=compile(trace);QVERIFY(built.valid());
        QVERIFY(built.programs.first().source.contains("Part.CodeValid"));
        QVERIFY(built.programs.first().source.contains("Part.Code\n"));
        trace.algorithm="YOLO";QVERIFY(!compile(trace).valid());
        trace.barcodeVariable="Reader.Code";QVERIFY(!compile(trace).valid());
        trace.barcodeUidVariable="Reader.UID";QVERIFY(compile(trace).valid());
    }
    void liveRequiresBindings()
    {
        for (auto c : catalog())
        {
            auto r = defaults(c.kind);
            r.dryRun = false;
            QVERIFY(!compile(r).valid());
        }
    }
    void saveLoadIsPortableAndDisarmed()
    {
        QTemporaryDir dir;
        auto r = defaults(Kind::Fixed);
        r.axes = 6;
        r.source.u = 12;
        r.destination.v = 30;
        r.commissioned = true;
        r.dryRun = false;
        QString error;
        QVERIFY(save(dir.filePath("recipe.json"), r, &error));
        Recipe loaded;
        QVERIFY2(load(dir.filePath("recipe.json"), &loaded, &error), qPrintable(error));
        QCOMPARE(loaded.id, r.id);
        QCOMPARE(loaded.source.u, 12.);
        QCOMPARE(loaded.destination.v, 30.);
        QVERIFY(loaded.dryRun);
        QVERIFY(!loaded.commissioned);
    }
};
QTEST_MAIN(AutomationSetupTest)
#include "tst_automation_setup.moc"
