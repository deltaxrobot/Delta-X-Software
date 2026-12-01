#include <QtTest>
#include <QApplication>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QUuid>

#include <atomic>
#include <future>

#include "VariableManager.h"

class VariableManagerTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();
    void scopesAreIndependent();
    void staleRevisionCannotOverwriteOrDelete();
    void concurrentAddsPreserveAllUpdates();
    void removalRespectsKeyBoundaries();
    void runtimeValuesAreExcludedFromPersistenceSnapshot();
    void emitsAfterReleasingWriteLock();
    void objectSnapshotsAreCopiedAndScoped();
    void batchSnapshotsRemainAtomicUnderConcurrentAccess();
    void nonNumericCommaStringRemainsAString();
    void typedStringsPreserveNumericCommaPayloads();
    void geometryPersistenceUsesExplicitTypeMetadata();
    void scalarTypesSurviveFreshProcess();
    void unchangedBatchDoesNotMarkWorkspaceDirty();

private:
    const QString scopeA = "vm_test_a";
    const QString scopeB = "vm_test_b";
};

void VariableManagerTest::init()
{
    VariableManager::instance().removeVar(scopeA);
    VariableManager::instance().removeVar(scopeB);
}

void VariableManagerTest::cleanup()
{
    VariableManager::instance().removeVar(scopeA);
    VariableManager::instance().removeVar(scopeB);
    VariableManager::instance().removeObjectSnapshot(scopeA, "Objects");
    VariableManager::instance().removeObjectSnapshot(scopeB, "Objects");
    VariableManager::instance().saveToQSettings();
}

void VariableManagerTest::unchangedBatchDoesNotMarkWorkspaceDirty()
{
    auto& variables = VariableManager::instance();
    const QHash<QString, QVariant> values{{"Speed", 125}, {"Name", QString("robot")}};
    QSignalSpy states(&variables, &VariableManager::SaveStateChanged);
    variables.updateBatchScoped(scopeA, values);
    QCOMPARE(states.size(), 1);
    states.clear();
    variables.updateBatchScoped(scopeA, values);
    QVERIFY(states.isEmpty());
    variables.updateBatchScoped(scopeA, {{"Speed", 126}});
    QCOMPARE(states.size(), 1);
    states.clear();
    variables.updateBatchScoped(scopeA, values, VariableManager::Persistence::Runtime);
    QVERIFY(states.isEmpty());
    variables.updateBatchScoped(scopeA, values);
    QCOMPARE(states.size(), 1); // Promoting runtime values is a persistent change.
    states.clear();
    variables.updateBatchScoped(scopeB, values, VariableManager::Persistence::Runtime);
    variables.removeVarScoped(scopeB);
    QVERIFY(states.isEmpty()); // Runtime-only removal does not change the saved workspace.
    variables.updateVarScoped(scopeB, "Saved", true);
    states.clear();
    variables.removeVarScoped(scopeB);
    QCOMPARE(states.size(), 1);
}

void VariableManagerTest::staleRevisionCannotOverwriteOrDelete()
{
    auto& vars = VariableManager::instance();
    const auto runtime = VariableManager::Persistence::Runtime;
    vars.updateTypedVarScoped(scopeA, "Count", 5, runtime);
    const auto old = vars.readVersioned(scopeA, "Count");
    QCOMPARE(old.value.toInt(), 5);
    vars.updateTypedBatchScoped(scopeA, {{"Count", 6}}, runtime);
    vars.updateTypedVarScoped(scopeA, "Count", 5, runtime);
    QVERIFY(!vars.writeIfRevision(scopeA, "Count", old.revision, 9));
    QVERIFY(!vars.removeIfRevision(scopeA + ".Count", old.revision));

    const auto current = vars.readVersioned(scopeA, "Count");
    QVERIFY(vars.writeIfRevision(scopeA, "Count", current.revision, 9));
    QVERIFY(!vars.snapshot(false).contains(scopeA + ".Count"));
    QVERIFY(!vars.removeIfRevision(scopeA + ".Count", current.revision));
    const auto updated = vars.readVersioned(scopeA, "Count");
    QVERIFY(vars.removeIfRevision(scopeA + ".Count", updated.revision));
    QVERIFY(vars.writeIfRevision(scopeA, "Count", 0, 10));
    QVERIFY(!vars.writeIfRevision(scopeA, "Count", updated.revision, 99));
    QCOMPARE(vars.getVarScoped(scopeA, "Count").toInt(), 10);
    vars.updateVarScoped(scopeA, "Saved", 1);
    const auto saved = vars.readVersioned(scopeA, "Saved");
    QVERIFY(!vars.writeBatchIfRevisions(scopeA, {{"Count", 11}, {"Saved", 2}},
                                        {{"Count", updated.revision}, {"Saved", saved.revision}}, runtime));
    QCOMPARE(vars.getVarScoped(scopeA, "Saved").toInt(), 1);
    const auto recreated = vars.readVersioned(scopeA, "Count");
    QVERIFY(vars.writeBatchIfRevisions(scopeA, {{"Count", 11}, {"Saved", 2}},
                                       {{"Count", recreated.revision}, {"Saved", saved.revision}}, runtime));
    QCOMPARE(vars.getVarScoped(scopeA, "Count").toInt(), 11);
    QCOMPARE(vars.snapshot(false).value(scopeA + ".Saved").toInt(), 2);
}

void VariableManagerTest::concurrentAddsPreserveAllUpdates()
{
    auto& vars = VariableManager::instance();
    vars.updateVarScoped(scopeA, "Count", 0, VariableManager::Persistence::Runtime);
    const auto add = [&] {
        for (int i = 0; i < 2000; ++i)
            if (!vars.addNumberScoped(scopeA, "Count", 1)) return false;
        return true;
    };
    auto a = std::async(std::launch::async, add);
    auto b = std::async(std::launch::async, add);
    const bool c = add();
    QVERIFY(a.get());
    QVERIFY(b.get());
    QVERIFY(c);
    QCOMPARE(vars.getVarScoped(scopeA, "Count").toInt(), 6000);
    QVERIFY(!vars.snapshot(false).contains(scopeA + ".Count"));
}

void VariableManagerTest::scopesAreIndependent()
{
    VariableManager& variables = VariableManager::instance();
    variables.updateVarScoped(scopeA, "Robot.Speed", 125);
    variables.updateVarScoped(scopeB, "Robot.Speed", 450);

    QCOMPARE(variables.getVarScoped(scopeA, "Robot.Speed").toInt(), 125);
    QCOMPARE(variables.getVarScoped(scopeB, "Robot.Speed").toInt(), 450);
    QCOMPARE(variables.scopedKey(scopeA, "#Robot.Speed"),
             scopeA + ".Robot.Speed");
    QCOMPARE(variables.scopedKey(scopeA, scopeA + ".Robot.Speed"),
             scopeA + ".Robot.Speed");
}

void VariableManagerTest::removalRespectsKeyBoundaries()
{
    VariableManager& variables = VariableManager::instance();
    variables.updateVar("vm_test_a.Value", 1);
    variables.updateVar("vm_test_ab.Value", 2);

    variables.removeVar(scopeA);

    QVERIFY(!variables.containsSubKey(scopeA));
    QCOMPARE(variables.getVar("vm_test_ab.Value").toInt(), 2);
    variables.removeVar("vm_test_ab");
}

void VariableManagerTest::runtimeValuesAreExcludedFromPersistenceSnapshot()
{
    VariableManager& variables = VariableManager::instance();
    variables.updateVarScoped(scopeA, "Calibration.Scale", 2.5,
                              VariableManager::Persistence::Persistent);
    variables.updateVarScoped(scopeA, "Objects.Count", 3,
                              VariableManager::Persistence::Runtime);

    const QHash<QString, QVariant> persistent = variables.snapshot(false);
    QVERIFY(persistent.contains(scopeA + ".Calibration.Scale"));
    QVERIFY(!persistent.contains(scopeA + ".Objects.Count"));
    QCOMPARE(variables.getVarScoped(scopeA, "Objects.Count").toInt(), 3);
}

void VariableManagerTest::emitsAfterReleasingWriteLock()
{
    VariableManager& variables = VariableManager::instance();
    bool callbackReadSucceeded = false;
    const QMetaObject::Connection connection = connect(
        &variables, &VariableManager::varUpdated, &variables,
        [&](const QString& key, const QVariant&) {
            if (key == scopeA + ".LockProbe")
                callbackReadSucceeded = variables.getVar(key).toInt() == 99;
        }, Qt::DirectConnection);

    variables.updateVarScoped(scopeA, "LockProbe", 99);
    disconnect(connection);
    QVERIFY(callbackReadSucceeded);
}

void VariableManagerTest::objectSnapshotsAreCopiedAndScoped()
{
    VariableManager& variables = VariableManager::instance();
    ObjectInfo object(42, 7, QVector3D(10, 20, 30), 40, 50, 60);
    object.confirmed = true;
    object.claimOwner = "robot0";
    QVector<ObjectInfo> source{object};

    variables.updateObjectSnapshot(scopeA, "#Objects", source);
    source[0].center.setX(999);
    source[0].claimOwner.clear();

    QCOMPARE(variables.getVarScoped(scopeA, "Objects.0.X").toFloat(), 10.0f);
    QCOMPARE(variables.getVarScoped(scopeA, "Objects.0.UID").toInt(), 42);
    QCOMPARE(variables.getVarScoped(scopeA, "Objects.0.State").toString(),
             QString("CLAIMED"));
    QVERIFY(!variables.getVarScoped(scopeB, "Objects.0.X").isValid());
}

void VariableManagerTest::batchSnapshotsRemainAtomicUnderConcurrentAccess()
{
    VariableManager& variables = VariableManager::instance();
    std::atomic_bool start{false};
    std::atomic_bool mismatch{false};

    auto writer = std::async(std::launch::async, [&]() {
        while (!start.load(std::memory_order_acquire)) {}
        for (int version = 1; version <= 2000; ++version) {
            variables.updateBatchScoped(
                scopeA, {{"Batch.Left", version}, {"Batch.Right", version}},
                VariableManager::Persistence::Runtime, false);
        }
    });
    auto reader = std::async(std::launch::async, [&]() {
        start.store(true, std::memory_order_release);
        for (int i = 0; i < 5000; ++i) {
            const QHash<QString, QVariant> values = variables.snapshot();
            const QVariant left = values.value(scopeA + ".Batch.Left");
            const QVariant right = values.value(scopeA + ".Batch.Right");
            if (left.isValid() != right.isValid() ||
                (left.isValid() && left.toInt() != right.toInt())) {
                mismatch.store(true, std::memory_order_release);
                break;
            }
        }
    });

    writer.get();
    reader.get();
    QVERIFY(!mismatch.load(std::memory_order_acquire));
    QCOMPARE(variables.getVarScoped(scopeA, "Batch.Left").toInt(), 2000);
    QCOMPARE(variables.getVarScoped(scopeA, "Batch.Right").toInt(), 2000);
}

void VariableManagerTest::typedStringsPreserveNumericCommaPayloads()
{
    auto& vars=VariableManager::instance();
    vars.updateTypedVarScoped(scopeA,"Scanner.Code",QString("12,34"));
    vars.updateTypedVarScoped(scopeA,"Scanner.Runtime",QString("1,2,3"),VariableManager::Persistence::Runtime);
    vars.updateVarScoped(scopeA,"Legacy.Point",QString("12,34"));
    QCOMPARE(vars.getVarScoped(scopeA,"Scanner.Code").metaType().id(),int(QMetaType::QString));
    QCOMPARE(vars.getVarScoped(scopeA,"Scanner.Code").toString(),QString("12,34"));
    QCOMPARE(vars.getVarScoped(scopeA,"Scanner.Runtime").toString(),QString("1,2,3"));
    QCOMPARE(vars.getVarScoped(scopeA,"Legacy.Point").toPointF(),QPointF(12,34));
    vars.saveToQSettings();
    QCOMPARE(vars.getSettings()->value("__variable_types/"+scopeA+".Scanner.Code").toString(),QString("QString"));
    QVERIFY(!vars.getSettings()->contains(scopeA+".Scanner.Runtime"));
}
void VariableManagerTest::nonNumericCommaStringRemainsAString()
{
    VariableManager& variables = VariableManager::instance();
    variables.updateVarScoped(scopeA, "Recipe.Sku", "SKU,RED");
    const QVariant value = variables.getVarScoped(scopeA, "Recipe.Sku");
    QCOMPARE(value.metaType().id(), int(QMetaType::QString));
    QCOMPARE(value.toString(), QString("SKU,RED"));
}

void VariableManagerTest::geometryPersistenceUsesExplicitTypeMetadata()
{
    VariableManager& variables = VariableManager::instance();
    QPolygonF polygon;
    polygon << QPointF(1.25, 2.5) << QPointF(10.0, 20.0);
    variables.updateVarScoped(scopeA, "Vision.Area", QRectF(3, 4, 50, 60));
    variables.updateVarScoped(scopeA, "Vision.Warp", polygon);
    variables.saveToQSettings();

    QSettings* settings = variables.getSettings();
    QCOMPARE(settings->value("__variable_types/" + scopeA + ".Vision.Area").toString(),
             QString("QRectF"));
    QCOMPARE(settings->value("__variable_types/" + scopeA + ".Vision.Warp").toString(),
             QString("QPolygonF"));
}

void VariableManagerTest::scalarTypesSurviveFreshProcess()
{
    auto& v=VariableManager::instance();
    v.updateTypedBatchScoped(scopeA, {{"valid",true},{"disabled",false},{"scale",1.25},{"home",-303.5f},{"count",42},{"wide",QVariant::fromValue<qulonglong>(9007199254740993ULL)},{"text",QString("00123")}});
    QString error; QVERIFY2(v.saveNow(&error),qPrintable(error));
    const auto portable = v.exportPortableScope(scopeA, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QHash<QString, QVariant> decoded;
    QVERIFY2(VariableManager::decodePortableScope(portable, &decoded, &error), qPrintable(error));
    QCOMPARE(decoded.value("home").toDouble(), -303.5);
    QProcess child; auto env=QProcessEnvironment::systemEnvironment();
    env.insert("DELTA_VM_TEST_PROFILE",QCoreApplication::applicationName()); child.setProcessEnvironment(env);
    child.start(QCoreApplication::applicationFilePath(),{"--verify-scalars"});
    QVERIFY(child.waitForFinished(10000)); QCOMPARE(child.exitCode(),0);
}
int main(int argc, char** argv)
{
    QApplication app(argc,argv); QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName("DeltaXTests");
    QCoreApplication::setApplicationName(qEnvironmentVariable("DELTA_VM_TEST_PROFILE","vm-types-"+QUuid::createUuid().toString(QUuid::Id128)));
    if (app.arguments().contains("--verify-scalars")) {
        auto& v=VariableManager::instance(); v.loadFromQSettings();
        const auto check=[&](const char* key,int type,QVariant expected) { const auto value=v.getVarScoped("vm_test_a",key); return value.metaType().id()==type && value==expected; };
        return check("valid",QMetaType::Bool,true) && check("disabled",QMetaType::Bool,false) &&
            check("scale",QMetaType::Double,1.25) && check("home",QMetaType::Double,-303.5) && check("count",QMetaType::Int,42) &&
            check("wide",QMetaType::ULongLong,QVariant::fromValue<qulonglong>(9007199254740993ULL)) &&
            check("text",QMetaType::QString,QString("00123")) ? 0 : 1;
    }
    VariableManagerTest test; return QTest::qExec(&test,argc,argv);
}
#include "tst_variable_manager.moc"
