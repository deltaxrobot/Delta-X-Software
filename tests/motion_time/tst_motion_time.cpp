#include <QFile>
#include <QStringList>
#include <QTextStream>
#include <QtTest>

#include <cstdlib>

#include "DeltaX2MotionModel.h"

using namespace Delta::Motion::X2;

namespace {

FirmwareModel homedModel()
{
    FirmwareModel model;
    model.applyLine("G28");
    model.applyLine("M204 A7000");
    model.applyLine("M205 S40");
    model.applyLine("G01 X0 Y0 Z-350 F600");
    return model;
}

double exactDouble(const QString& text)
{
    // %.17g round-trips exactly through strtod.
    return std::strtod(text.toLatin1().constData(), nullptr);
}

} // namespace

class MotionTimeTest : public QObject
{
    Q_OBJECT

private slots:
    void replaysFirmwareGoldenTimeline();
    void timerPeriodMatchesMapleSetPeriod();
    void okArrivesBeforeLongMovesEnd();
    void shortMovesReplyAlmostImmediately();
    void disablingAlmostDoneMovesOkToTheEnd();
    void stepLimitStretchesSteepMoves();
    void onlyFeedrateOnTheMoveLineChangesTiming();
    void higherFeedrateCanSlowShortMoves();
    void sOnTheMoveLineRepliesAtOnce();
    void degenerateFeedrateDoesNotReplayForever();
    void rejectedTargetsLeaveStateUnchanged();
    void serialTransferUsesTenBitsPerByte();
};

void MotionTimeTest::replaysFirmwareGoldenTimeline()
{
    // Produced by compiling the deltax2 firmware's Planner/Motion/Stepper/
    // DeltaKinematics/Tool sources on the host with a libmaple timer model.
    QFile file(QFINDTESTDATA("deltax2_firmware_golden.txt"));
    QVERIFY2(file.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(file.fileName()));

    FirmwareModel model;
    QTextStream stream(&file);
    int moves = 0;
    int stretched = 0;
    int lineNumber = 0;
    while (!stream.atEnd()) {
        const QString text = stream.readLine();
        ++lineNumber;
        if (text.isEmpty() || text.startsWith('#'))
            continue;
        const QStringList fields = text.split('|');
        const MoveTiming timing = model.applyLine(fields.first().toStdString());
        if (fields.size() == 1)
            continue;
        QCOMPARE(fields.size(), 8);

        const QString where = QStringLiteral("line %1: %2").arg(lineNumber).arg(fields.first());
        const bool moved = fields.at(1) == "1";
        QVERIFY2(moved == (timing.status == MoveStatus::Moved), qPrintable(where));
        QVERIFY2(timing.endPeriodUs == exactDouble(fields.at(7)), qPrintable(where));
        if (!moved)
            continue;

        ++moves;
        QVERIFY2(timing.totalInterrupts == fields.at(2).toUInt(), qPrintable(where));
        if (fields.at(3).toUInt() != 0)
            QVERIFY2(timing.feedbackInterrupt == fields.at(3).toUInt(), qPrintable(where));
        QVERIFY2(timing.okUs == exactDouble(fields.at(4)), qPrintable(where));
        QVERIFY2(timing.lastStepUs == exactDouble(fields.at(5)), qPrintable(where));
        QVERIFY2(timing.motionUs == exactDouble(fields.at(6)), qPrintable(where));

        const double planned = std::round(timing.distance / timing.segments / timing.velocity * 1e6 / 150.0);
        if (timing.totalInterrupts > planned * timing.segments + timing.segments)
            ++stretched;
    }
    QVERIFY2(moves >= 300, qPrintable(QString::number(moves)));
    QVERIFY2(stretched >= 50, qPrintable(QString::number(stretched)));
}

void MotionTimeTest::timerPeriodMatchesMapleSetPeriod()
{
    // setPeriod(uint32 us): truncated microseconds, (ARR + 1) * prescaler / 72 MHz.
    QCOMPARE(timerPeriodUs(150.0f), 10801.0 / 72.0);
    QCOMPARE(timerPeriodUs(150.9f), 10801.0 / 72.0);
    QCOMPARE(timerPeriodUs(2250.0f), 54001.0 * 3.0 / 72.0);
    QCOMPARE(timerPeriodUs(6000.0f), 61715.0 * 7.0 / 72.0);
}

void MotionTimeTest::okArrivesBeforeLongMovesEnd()
{
    FirmwareModel model = homedModel();
    const MoveTiming timing = model.applyLine("G01 X0 Y100 Z-400");
    QCOMPARE(timing.status, MoveStatus::Moved);
    QVERIFY(timing.feedbackInterrupt > 1);
    // NOTICE_TIME_IS_ABOUT_TO_END is 50 ms; the planner's estimate lands close to it.
    const double earlyMs = (timing.motionUs - timing.okUs) / 1000.0;
    QVERIFY2(earlyMs > 40.0 && earlyMs < 60.0, qPrintable(QString::number(earlyMs)));
    QVERIFY(timing.lastStepUs <= timing.motionUs);
}

void MotionTimeTest::shortMovesReplyAlmostImmediately()
{
    FirmwareModel model = homedModel();
    const MoveTiming timing = model.applyLine("G01 X3 Y0 Z-350");
    QCOMPARE(timing.status, MoveStatus::Moved);
    QVERIFY(timing.feedbackInterrupt <= 2);
    QVERIFY(timing.okUs < 5000.0);
    QVERIFY(timing.motionUs > 50000.0);  // the ramp keeps short moves near M205 speed
}

void MotionTimeTest::disablingAlmostDoneMovesOkToTheEnd()
{
    FirmwareModel model = homedModel();
    model.applyLine("M504 E0");
    const MoveTiming timing = model.applyLine("G01 X0 Y100 Z-400");
    QCOMPARE(timing.feedbackInterrupt, 0u);
    QCOMPARE(timing.okUs, timing.motionUs);
}

void MotionTimeTest::stepLimitStretchesSteepMoves()
{
    FirmwareModel model;
    model.applyLine("G28");
    model.applyLine("M204 A30000");
    model.applyLine("M205 S40");
    model.applyLine("G01 X0 Y0 Z-300 F900");
    const MoveTiming vertical = model.applyLine("G01 Z-440 F900");
    QCOMPARE(vertical.status, MoveStatus::Moved);
    const double distanceOnly = FirmwareModel::estimateDistanceUs(vertical.distance, model.settings());
    // One step per interrupt at most: the steep joint motion dominates.
    QVERIFY2(vertical.motionUs > distanceOnly * 1.4,
             qPrintable(QStringLiteral("%1 vs %2").arg(vertical.motionUs).arg(distanceOnly)));
}

void MotionTimeTest::onlyFeedrateOnTheMoveLineChangesTiming()
{
    FirmwareModel plain = homedModel();
    FirmwareModel extras = plain;
    FirmwareModel faster = plain;
    FirmwareModel m204 = plain;

    const MoveTiming base = plain.applyLine("G01 X50 Y20 Z-380");
    QCOMPARE(extras.applyLine("G01 X50 Y20 Z-380 A99999 E5 J7").motionUs, base.motionUs);
    QVERIFY(faster.applyLine("G01 X50 Y20 Z-380 F900").motionUs != base.motionUs);
    m204.applyLine("M204 A1000");
    QVERIFY(m204.applyLine("G01 X50 Y20 Z-380").motionUs > base.motionUs);
}

void MotionTimeTest::higherFeedrateCanSlowShortMoves()
{
    // The SmoothStep ramp lasts (F - S) / A, so a higher F starts more gently.
    // Confirmed against the firmware sources: 61.6 mm takes 221.8 ms at F600
    // and 282.9 ms at F900, while 240 mm is fastest at F900.
    auto arrival = [](const char* approach, const char* move) {
        FirmwareModel model;
        model.applyLine("G28");
        model.applyLine("M204 A7000");
        model.applyLine("M205 S40");
        model.applyLine(approach);
        return model.applyLine(move).lastStepUs;
    };
    QVERIFY(arrival("G01 X0 Y0 Z-350 F600", "G01 X50 Y20 Z-380 F900") >
            arrival("G01 X0 Y0 Z-350 F600", "G01 X50 Y20 Z-380 F600"));
    QVERIFY(arrival("G01 X-120 Y0 Z-400 F600", "G01 X120 Y0 Z-400 F900") <
            arrival("G01 X-120 Y0 Z-400 F600", "G01 X120 Y0 Z-400 F600"));
}

void MotionTimeTest::sOnTheMoveLineRepliesAtOnce()
{
    FirmwareModel model = homedModel();
    const MoveTiming timing = model.applyLine("G01 X0 Y0 Z-380 S100");
    QCOMPARE(timing.status, MoveStatus::Moved);
    QCOMPARE(timing.okUs, 0.0);
    QVERIFY(timing.motionUs > 0.0);
}

void MotionTimeTest::degenerateFeedrateDoesNotReplayForever()
{
    FirmwareModel model = homedModel();
    const Settings working = model.settings();
    QElapsedTimer elapsed;
    elapsed.start();
    const MoveTiming stalled = model.applyLine("G01 X0 Y80 Z-380 F0");
    QCOMPARE(stalled.status, MoveStatus::Moved);
    QVERIFY(stalled.motionUs > 3600.0 * 1e6);  // the MCU would crawl for hours
    QVERIFY(FirmwareModel::estimateDistanceUs(1e9f, working) > 0.0);
    QCOMPARE(FirmwareModel::estimateDistanceUs(100.0f, model.settings()), 0.0);  // F0
    QVERIFY(elapsed.elapsed() < 2000);
}

void MotionTimeTest::rejectedTargetsLeaveStateUnchanged()
{
    FirmwareModel model = homedModel();
    const Point before = model.currentPoint();
    const double periodBefore = model.loadedTimerPeriodUs();

    QCOMPARE(model.applyLine("G01 X300 Y0 Z-350").status, MoveStatus::OutsideWorkspace);
    QCOMPARE(model.applyLine("G01 X0 Y0 Z-500").status, MoveStatus::OutsideWorkspace);
    QCOMPARE(model.applyLine("G01 X0 Y0 Z-350.1").status, MoveStatus::NoMotion);
    QCOMPARE(model.currentPoint().x, before.x);
    QCOMPARE(model.currentPoint().y, before.y);
    QCOMPARE(model.currentPoint().z, before.z);
    QCOMPARE(model.loadedTimerPeriodUs(), periodBefore);
}

void MotionTimeTest::serialTransferUsesTenBitsPerByte()
{
    QCOMPARE(serialTransferUs(12, 115200), 12.0 * 10.0 * 1e6 / 115200.0);
    QCOMPARE(serialTransferUs(5, 0), 0.0);
}

QTEST_APPLESS_MAIN(MotionTimeTest)

#include "tst_motion_time.moc"
