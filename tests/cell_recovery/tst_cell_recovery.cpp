#include "CellRecovery.h"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>
namespace
{
QString digest()
{
    return QString(64, 'a');
}
QJsonObject step(QString phase, int tool = 0, QString uid = "part", int cycle = 1)
{
    return {{"phase", phase}, {"robot", "robot0"}, {"tool", tool},
            {"uid", uid},     {"cycle", cycle},    {"evidence", "sensor"}};
}
void begin(CellRecovery& r, QString id = "run")
{
    QString error;
    QVERIFY2(r.begin(id, "thread0", digest(), &error), qPrintable(error));
}
void checkpoint(CellRecovery& r, QString phase, int tool = 0, QString uid = "part", int cycle = 1)
{
    QString error;
    QVERIFY2(r.checkpoint("run", step(phase, tool, uid, cycle), &error), qPrintable(error));
}
QJsonObject decisions(const QJsonObject& snap)
{
    QJsonObject out;
    for (auto row : snap["pending"].toArray())
        out[row.toObject()["id"].toString()] = "removed";
    return out;
}
} // namespace
class CellRecoveryTest : public QObject
{
    Q_OBJECT
  private slots:
    void emptyToolOutcomeRequiresAnUnclaimedRobotMove_data()
    {
        QTest::addColumn<QString>("earlierCommand");
        QTest::addColumn<bool>("hasResource");
        QTest::addColumn<bool>("hasTool");
        QTest::addColumn<bool>("eligible");
        QTest::newRow("only movement") << "G01 X0" << false << false << true;
        QTest::newRow("output before movement") << "M03" << false << false << false;
        QTest::newRow("resource held") << "G01 X0" << true << false << false;
        QTest::newRow("object tracked") << "G01 X0" << false << true << false;
    }
    void emptyToolOutcomeRequiresAnUnclaimedRobotMove()
    {
        QFETCH(QString, earlierCommand);
        QFETCH(bool, hasResource);
        QFETCH(bool, hasTool);
        QFETCH(bool, eligible);
        QTemporaryDir dir;
        QString error;
        {
            CellRecovery recovery("cell", dir.path());
            begin(recovery);
            QVERIFY(recovery.beforeCommand("run", "robot0", earlierCommand, &error));
            if (hasResource)
                QCOMPARE(recovery.lockResource("run", "belt", &error), 1);
            if (hasTool)
                checkpoint(recovery, "approaching");
            QVERIFY(recovery.beforeCommand("run", "robot0", "G01 X100", &error));
            QVERIFY(recovery.finish("run", false, "Stopped", &error));
        }
        CellRecovery restored("cell", dir.path());
        QVERIFY(restored.required());
        const auto snap = restored.snapshot();
        const auto row = snap["pending"].toArray().first().toObject();
        QCOMPARE(row["canVerifyEmptyTool"].toBool(), eligible);
        QJsonObject outcome{{row["id"].toString(), "empty-tool-verified"}};
        QCOMPARE(restored.reconcile(snap["revision"].toInt(), outcome, "Operator",
                                    "Tool inspected", false, &error), eligible);
        QCOMPARE(restored.required(), !eligible);
        if (eligible)
            QCOMPARE(restored.snapshot()["history"].toArray().last().toObject()["decisions"].toObject(), outcome);
    }
    void namedResourcesSerializeWorkersAndRequireRecoveryAfterFault()
    {
        QTemporaryDir dir;
        CellRecovery r("cell", dir.path());
        begin(r, "run");
        begin(r, "other");
        QString error;
        QCOMPARE(r.lockResource("run", "pickup", &error), 1);
        QCOMPARE(r.lockResource("other", "pickup", &error), 0);
        QCOMPARE(r.lockResource("run", "alpha", &error), -1);
        QVERIFY(!r.unlockResource("other", "pickup", &error));
        QVERIFY(r.unlockResource("run", "pickup", &error));
        QCOMPARE(r.lockResource("other", "pickup", &error), 1);
        QVERIFY(r.finish("other", false, "stopped inside shared area", &error));
        QCOMPARE(r.lockResource("run", "pickup", &error), -1);
        QVERIFY(r.finish("run", false, "stopped", &error));
        const auto snap = r.snapshot();
        QVERIFY(r.required());
        QVERIFY(r.reconcile(snap["revision"].toInt(), decisions(snap), "Operator",
                            "Pickup area cleared", false, &error));
        begin(r, "fresh");
        QCOMPARE(r.lockResource("fresh", "pickup", &error), 1);
    }
    void reportsPreserveEvidenceAndEscapeCsv()
    {
        QTemporaryDir dir;
        CellRecovery r("cell", dir.path());
        begin(r);
        const QString uid = "=unsafe,\"quoted\"";
        for (auto phase : {"approaching", "gripping", "gripped", "placing", "released", "placed"})
            checkpoint(r, phase, 0, uid);
        QString error;
        QVERIFY(r.finish("run", true, "", &error));
        const auto csv = dir.filePath("report.csv"), json = dir.filePath("report.json");
        QVERIFY(r.exportReport(csv, &error));
        QVERIFY(r.exportReport(json, &error));
        QFile file(csv);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll();
        QVERIFY(bytes.contains("sensor"));
        QVERIFY(bytes.contains("'="));
        QVERIFY(bytes.contains("\"\"quoted\"\""));
        begin(r);
        checkpoint(r, "approaching", 0, "part-held");
        QVERIFY(r.finish("run", false, "interrupted", &error));
        const auto pending = r.snapshot();
        QVERIFY(r.reconcile(pending["revision"].toInt(), decisions(pending), "Operator",
                            "Removed object", false, &error));
        QVERIFY(r.exportReport(csv, &error));
        file.close();
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto reconciled = file.readAll();
        QVERIFY(reconciled.contains("part-held"));
        QVERIFY(reconciled.contains("removed"));
        QFile structured(json);
        QVERIFY(structured.open(QIODevice::ReadOnly));
        auto report = QJsonDocument::fromJson(structured.readAll()).object();
        QCOMPARE(report["format"].toString(), QString("DeltaX.ProductionReport"));
        QCOMPARE(report["totals"].toObject()["placed"].toInt(), 1);
        QVERIFY(!r.exportReport(dir.filePath("unsupported.txt"), &error));
    }
    void boundedHistoryDoesNotExhaustCheckpointStorage()
    {
        QTemporaryDir dir;
        {
            CellRecovery r("cell", dir.path());
            QString error;
            for (int cycle = 0; cycle < 40; ++cycle)
            {
                begin(r);
                for (auto phase :
                     {"approaching", "gripping", "gripped", "placing", "released", "placed"})
                {
                    auto record = step(phase);
                    record["cycle"] = cycle;
                    record["source"] = QJsonObject{{"note", QString(6500, 'x')}};
                    QVERIFY2(r.checkpoint("run", record, &error), qPrintable(error));
                }
                QVERIFY(r.finish("run", true, "", &error));
            }
            QCOMPARE(r.snapshot()["totals"].toObject()["placed"].toInt(), 40);
            QVERIFY(r.snapshot()["history"].toArray().size() < 80);
            QVERIFY(QFileInfo(r.path()).size() <= 262144);
        }
        CellRecovery reopened("cell", dir.path());
        QVERIFY(!reopened.required());
        QCOMPARE(reopened.snapshot()["totals"].toObject()["placed"].toInt(), 40);
    }
    void restartRetainsIntentAndBlocksNewRun()
    {
        QTemporaryDir dir;
        QString target;
        {
            CellRecovery r("cell", dir.path());
            begin(r);
            QString error;
            QVERIFY(r.beforeCommand("run", "robot0", "G01 X20", &error));
            target = r.path();
            QVERIFY(!r.required());
        }
        CellRecovery restored("cell", dir.path());
        QVERIFY(restored.required());
        auto snap = restored.snapshot();
        QCOMPARE(snap["pending"].toArray().size(), 1);
        QCOMPARE(snap["pending"]
                     .toArray()
                     .first()
                     .toObject()["commandTargets"]
                     .toObject()["X"]
                     .toDouble(),
                 20.0);
        QString error;
        QVERIFY(!restored.begin("new", "thread1", digest(), &error));
        QVERIFY(!restored.reconcile(snap["revision"].toInt() + 1, decisions(snap), "Operator",
                                    "Removed object", false, &error));
        QVERIFY(restored.reconcile(snap["revision"].toInt(), decisions(snap), "Operator",
                                   "Removed object", false, &error));
        QVERIFY(!restored.required());
        QVERIFY(QFileInfo::exists(target));
    }
    void multipleToolsCannotBeClearedByOnePlacement()
    {
        QTemporaryDir dir;
        CellRecovery r("cell", dir.path());
        begin(r);
        for (int tool = 0; tool < 2; ++tool)
        {
            auto approach = step("approaching", tool, QString::number(tool));
            approach["source"] = QJsonObject{{"X", tool == 0 ? 10 : 20}};
            QString error;
            QVERIFY(r.checkpoint("run", approach, &error));
            for (auto phase : {"gripping", "gripped"})
                checkpoint(r, phase, tool, QString::number(tool));
        }
        for (auto phase : {"placing", "released", "placed"})
            checkpoint(r, phase, 0, "0");
        QString error;
        QVERIFY(r.finish("run", true, "end", &error));
        QVERIFY(r.required());
        auto snap = r.snapshot();
        QCOMPARE(snap["pending"].toArray().size(), 2);
        for (const auto& value : snap["pending"].toArray())
        {
            const auto row = value.toObject();
            QCOMPARE(row["source"].toObject()["X"].toInt(), row["tool"].toInt() == 0 ? 10 : 20);
        }
        QCOMPARE(snap["totals"].toObject()["placed"].toInt(), 1);
        QVERIFY(!r.reconcile(snap["revision"].toInt(), {}, "Operator", "Checked", false, &error));
        QVERIFY(r.reconcile(snap["revision"].toInt(), decisions(snap), "Operator",
                            "Both tools checked", false, &error));
    }
    void successfulTransferIsIdempotentAndClearsRun()
    {
        QTemporaryDir dir;
        {
            CellRecovery r("cell", dir.path());
            begin(r);
            for (auto phase :
                 {"approaching", "gripping", "gripped", "placing", "released", "placed", "placed"})
                checkpoint(r, phase);
            QString error;
            QVERIFY(r.finish("run", true, "", &error));
            QVERIFY(!r.required());
            QCOMPARE(r.snapshot()["totals"].toObject()["placed"].toInt(), 1);
        }
        CellRecovery r("cell", dir.path());
        QVERIFY(!r.required());
        QCOMPARE(r.snapshot()["totals"].toObject()["sensorPlaced"].toInt(), 1);
    }
    void wrongUidAndInvalidSequenceLeaveOldCheckpoint()
    {
        QTemporaryDir dir;
        CellRecovery r("cell", dir.path());
        begin(r);
        checkpoint(r, "approaching");
        checkpoint(r, "gripping");
        QString error;
        const QJsonValue revision = r.snapshot()["revision"];
        QVERIFY(!r.checkpoint("run", step("placed"), &error));
        QVERIFY(!r.checkpoint("run", step("gripped", 0, "other"), &error));
        QCOMPARE(r.snapshot()["revision"], revision);
        QVERIFY(!r.checkpoint("run", step("gripped", 1), &error));
        auto invalidEvidence = step("gripped");
        invalidEvidence["evidence"] = "controller";
        QVERIFY(!r.checkpoint("run", invalidEvidence, &error));
        checkpoint(r, "gripped");
    }
    void corruptedFileRequiresExplicitArchive()
    {
        QTemporaryDir dir;
        QString target;
        {
            CellRecovery r("cell", dir.path());
            begin(r);
            checkpoint(r, "approaching");
            target = r.path();
        }
        QFile file(target);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("broken");
        file.close();
        CellRecovery r("cell", dir.path());
        QVERIFY(r.required());
        QVERIFY(r.snapshot()["canArchiveDamaged"].toBool());
        QString error;
        QVERIFY(!r.reconcile(0, {}, "Operator", "Complete cell checked", false, &error));
        QVERIFY(r.reconcile(0, {}, "Operator", "Complete cell checked", true, &error));
        QVERIFY(!r.required());
        QCOMPARE(QDir(dir.path()).entryList({"*.damaged-*"}, QDir::Files).size(), 1);
    }
    void failedWritePreventsCommandAndPreservesRecoveryLock()
    {
        QTemporaryDir dir;
        CellRecovery r("cell", dir.path());
        begin(r);
        QVERIFY(QDir().mkdir(r.path()));
        QString error;
        QVERIFY(!r.beforeCommand("run", "robot0", "G01 X1", &error));
        QVERIFY(r.required());
        QVERIFY(!error.isEmpty());
        QVERIFY(r.finish("run", false, "disk failure", &error));
    }
    void concurrentInstanceCannotOperateOrReconcile()
    {
        QTemporaryDir dir;
        CellRecovery first("cell", dir.path());
        CellRecovery second("cell", dir.path());
        QVERIFY(second.required());
        QVERIFY(!second.snapshot()["ownsCell"].toBool());
        QString error;
        QVERIFY(!second.begin("run", "thread0", digest(), &error));
        QVERIFY(!second.reconcile(0, {}, "Operator", "Checked", true, &error));
    }
    void readOnlyAndDryRunDoNotCreatePhysicalRecovery()
    {
        QTemporaryDir dir;
        {
            CellRecovery r("cell", dir.path());
            begin(r);
            QString error;
            QVERIFY(r.beforeCommand("run", "robot0", "Position", &error));
            auto dry = step("approaching");
            dry["evidence"] = "dry-run";
            QVERIFY(r.checkpoint("run", dry, &error));
            QVERIFY(r.finish("run", false, "stopped", &error));
            QVERIFY(!QFileInfo::exists(r.path()));
        }
        CellRecovery r("cell", dir.path());
        QVERIFY(!r.required());
        QVERIFY(r.snapshot()["totals"].toObject().isEmpty());
    }
    void failedWorkerBlocksOtherWorkersBeforeNextCommand()
    {
        QTemporaryDir dir;
        CellRecovery r("cell", dir.path());
        begin(r, "run");
        begin(r, "run2");
        QString error;
        QVERIFY(r.beforeCommand("run", "robot0", "G01 X1", &error));
        QVERIFY(r.finish("run", false, "communication failure", &error));
        QVERIFY(!r.beforeCommand("run2", "robot1", "G01 X1", &error));
        auto snap = r.snapshot();
        QVERIFY(!r.reconcile(snap["revision"].toInt(), decisions(snap), "Operator", "Checked",
                             false, &error));
        QVERIFY(r.finish("run2", false, "stopped", &error));
        snap = r.snapshot();
        QVERIFY(r.reconcile(snap["revision"].toInt(), decisions(snap), "Operator", "Checked", false,
                            &error));
    }
};
QTEST_GUILESS_MAIN(CellRecoveryTest)
#include "tst_cell_recovery.moc"
