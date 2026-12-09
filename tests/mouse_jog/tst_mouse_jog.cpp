#include <QtTest>
#include "../common/MouseDrag.h"
#include <QLabel>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <limits>
#include <cmath>
#include "MouseJogController.h"
#include "MouseJogPanel.h"
#include "MouseReach.h"
#include "MouseWorkspaceMap.h"
#include <QPushButton>
#include <QComboBox>
#include <QToolButton>
#include <QTabWidget>
#include <QTabBar>
#include <QVector2D>
#include <QVBoxLayout>
#include "GcodeMotionPlanner.h"
#include "DeltaX2MotionModel.h"

using namespace GcodeMotion;
namespace {
double value(const QString& command, QChar key)
{
    for (const auto& token : command.split(' '))
        if (token.startsWith(key)) return token.mid(1).toDouble();
    return 0;
}
QVector3D endpoint(const QString& command)
{
    return {float(value(command, 'X')), float(value(command, 'Y')), float(value(command, 'Z'))};
}
// The emulated controller starts its next queued move without a host round trip.
// Time estimates only model the protocol; these tests do not prove real motion.
class RobotEmulator : public QObject {
public:
    explicit RobotEmulator(DeviceCommandBroker& broker, bool deltaX2 = false)
        : broker(broker), deltaX2(deltaX2) {
        broker.setDeltaX2Robot("robot1", deltaX2);
        connect(&broker, &DeviceCommandBroker::DispatchCommand, this,
            [this](const QString& device, const QString& command) {
                if (device != "robot1") return;
                if (command == "M205 S0" || command == "G04 P1") {
                    if (command == "G04 P1" && !queue.isEmpty()) fenceWaiting = true;
                    else acknowledge(1);
                    return;
                }
                if (!command.startsWith("G01 ")) return;
                commands.append(command);
                if (queue.isEmpty() && value(command, 'S') != 0) restartedFromRest = false;
                Limits limits;
                limits.speed = int(value(command, 'F'));
                if (command.contains(" A")) limits.acceleration = int(value(command, 'A'));
                if (command.contains(" J")) limits.jerk = int(value(command, 'J'));
                const auto dest = endpoint(command);
                const auto distance = (dest - tail).length();
                double seconds = duration(distance, int(value(command, 'S')), int(value(command, 'E')), limits);
                if (this->deltaX2) {
                    Delta::Motion::X2::Settings settings;
                    settings.velocity = limits.speed;
                    seconds = Delta::Motion::X2::FirmwareModel::estimateDistanceUs(distance, settings) / 1e6;
                }
                finite = finite && std::isfinite(seconds);
                queue.append({dest, std::isfinite(seconds) ? qMax(minimumMoveMs, qCeil(seconds * 1000)) : 1});
                tail = dest;
                maxDepth = qMax(maxDepth, queue.size());
                if (queue.size() == 1) next();
                // X2 can reply while still moving. S is the output command,
                // including S0, on that firmware's G01.
                if (this->deltaX2) {
                    vacuumOn |= command.contains(" S");
                    acknowledge(1);
                }
            });
    }
    void acknowledge(int delay) {
        QTimer::singleShot(delay, Qt::PreciseTimer, this, [this]() { broker.HandleDeviceResponse("robot1", "Ok"); });
    }
    void next() {
        if (queue.isEmpty()) return;
        QTimer::singleShot(queue.first().second, Qt::PreciseTimer, this, [this]() {
            position = queue.takeFirst().first;
            next();
            if (!deltaX2 || fenceWaiting) acknowledge(ackDelayMs);
            fenceWaiting = false;
        });
    }
    DeviceCommandBroker& broker;
    QVector<QPair<QVector3D, int>> queue;
    QStringList commands;
    QVector3D position{10, 20, -300}, tail{position};
    qsizetype maxDepth = 0;
    bool finite = true;
    int ackDelayMs = 0;
    int minimumMoveMs = 1;
    bool restartedFromRest = true;
    const bool deltaX2;
    bool fenceWaiting = false;
    bool vacuumOn = false;
};
QString reply(QVector3D p)
{
    return QString("%1,%2,%3").arg(p.x()).arg(p.y()).arg(p.z());
}
// The Robot tab in miniature: the panel on one tab page, a second page to switch to.
struct PanelRig {
    explicit PanelRig(const QString& model = "Delta X 2")
        : robot(broker, model == "Delta X 2") {
        auto* page = new QWidget;
        auto* layout = new QVBoxLayout(page);
        panel = new MouseJogPanel(&broker);
        layout->addWidget(panel);
        tabs.addTab(page, "Manual");
        tabs.addTab(new QWidget, "Setup");
        tabs.resize(460, 520);
        panel->setRobotModel(model);
        panel->setRobot("robot1", true);
        map = panel->findChild<MouseWorkspaceMap*>();
    }
    // Replies to the next dispatch of this command that has not been answered yet.
    bool answer(const QString& command, const QString& text) {
        int found = -1;
        const bool sentIt = QTest::qWaitFor([&] {
            for (int i = seen; i < sent.size(); ++i)
                if (sent[i][1].toString() == command) { found = i; return true; }
            return false;
        }, 1500);
        if (!sentIt) return false;
        seen = found + 1;
        broker.HandleDeviceResponse("robot1", text);
        return true;
    }
    bool probe() { return answer("PositionOffset", reply(robot.position)) && answer("Position", reply(robot.position)); }
    bool startSession() {
        return answer("jogging (0, 0, 0)", "Ok") && answer("G90", "Ok") && probe();
    }
    QPoint at(QPointF mm) const { return map->pixelAt(mm).toPoint(); }
    QVector3D aimed(QPointF mm, float z = -300) const {
        const auto p = map->millimetresAt(at(mm));
        return {float(p.x()), float(p.y()), z};
    }
    bool idle() const { return broker.findChildren<GcodeMotionStream*>().isEmpty(); }
    DeviceCommandBroker broker;
    RobotEmulator robot;
    QSignalSpy sent{&broker, &DeviceCommandBroker::DispatchCommand};
    QTabWidget tabs;
    MouseJogPanel* panel = nullptr;
    MouseWorkspaceMap* map = nullptr;
    int seen = 0;
};
}

class MouseJogTest : public QObject
{
    Q_OBJECT
    static void initialize(DeviceCommandBroker& broker, MouseJogController& control) {
        control.setLimits({1000, -2000, 0}, -2000);
        QVERIFY(control.start());
        broker.HandleDeviceResponse("robot1", "Ok");
        broker.HandleDeviceResponse("robot1", "Ok");
        broker.HandleDeviceResponse("robot1", "10,20,-300");
        broker.HandleDeviceResponse("robot1", "10,20,-300");
        QVERIFY(control.ready());
    }
    // Moves the absolute target by a displacement, as a pointer drag would.
    static void nudge(MouseJogController& control, float x, float y, float z) {
        QVERIFY(control.aim(control.target() + QVector3D(x, y, z)));
    }
private slots:
    void targetVelocityIsBoundedAndExpires() {
        LiveTargetTracker tracker;
        tracker.reset({}, 0);
        for (int i = 1; i <= 10; ++i) tracker.observe({float(i), 0, 0}, i * 10);
        QCOMPARE(tracker.velocity(100, 150), QVector3D(100, 0, 0));
        QCOMPARE(tracker.velocity(100, 50), QVector3D(50, 0, 0));
        QCOMPARE(tracker.velocity(160, 150), QVector3D(50, 0, 0));
        QVERIFY(tracker.velocity(180, 150).isNull());
        tracker.observe({9, 0, 0}, 110);
        QVERIFY(tracker.velocity(110, 150).isNull());
        tracker.observe({8, 0, 0}, 120);
        QCOMPARE(tracker.velocity(120, 150), QVector3D(-100, 0, 0));
        tracker.observe({200, 0, 0}, 1000);
        QVERIFY(tracker.velocity(1000, 150).isNull());
        tracker.reset({}, 0);
        for (int i = 0; i < 100; ++i) tracker.observe({float(i), 0, 0}, 0);
        QVERIFY(tracker.velocity(0, 150).isNull());
    }
    void livePlanPredictionAndLimits() {
        Limits limits;
        limits.segmentLength = 8;
        QString error;
        auto moves = follow({{}, {}, 0}, {10, 0, 0}, {100, 0, 0}, 0.1, limits, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(!moves.isEmpty());
        QCOMPARE(moves.last().end, QVector3D(13, 0, 0));
        QVERIFY((moves.first().end - moves.first().start).length() > 2);
        for (const auto& move : moves) {
            QVERIFY(std::isfinite(move.seconds));
            QVERIFY(move.feed <= limits.speed);
            QCOMPARE(move.acceleration, limits.acceleration);
            QCOMPARE(move.jerk, limits.jerk);
        }
        moves = follow({{}, {}, 0}, {10, 0, 0}, {}, 0.1, limits, &error);
        QCOMPARE(moves.last().end, QVector3D(10, 0, 0));
        QCOMPARE(moves.last().exit, 0);
        moves = follow({{}, {1, 0, 0}, 60}, {-10, 0, 0}, {-100, 0, 0}, 0, limits, &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(moves.size(), 1);
        QVERIFY(moves.first().end.x() > 0);
        QCOMPARE(moves.first().exit, 0);
        moves = follow({{124.285f, 0, 0}, {1, 0, 0}, 78}, {130, 0, 0}, {}, 0, limits, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(moves.size(), 1);
        QCOMPARE(moves.first().end, QVector3D(130, 0, 0));
        QCOMPARE(moves.first().exit, 0);
        limits.jerk = 0;
        QVERIFY(follow({{}, {}, 0}, {10, 0, 0}, {}, 0, limits, &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }
    void liveTrackingLatency_data() {
        QTest::addColumn<bool>("curved");
        QTest::newRow("straight") << false;
        QTest::newRow("curved") << true;
    }
    void stationaryFollowerHonorsMinimumCorrection() {
        const Limits limits;
        const State start{{10, 20, -300}, {}, 0};
        QString error;
        for (const float residual : {-0.2f, -0.1f, -0.02f, 0.02f, 0.1f, 0.2f}) {
            const auto moves = follow(start, start.position + QVector3D(residual, 0, 0),
                                      {}, 0, limits, &error);
            QVERIFY2(error.isEmpty(), qPrintable(error));
            QVERIFY(moves.isEmpty());
        }
        const auto target = start.position + QVector3D(0.25f, 0, 0);
        const auto moves = follow(start, target, {}, 0, limits, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(!moves.isEmpty());
        QCOMPARE(moves.last().end, target);
        QCOMPARE(moves.last().exit, 0);
    }
    void liveTrackingLatency() {
        QFETCH(bool, curved);
        DeviceCommandBroker broker;
        RobotEmulator robot(broker);
        MouseJogController control(&broker, "robot1", "Delta X 3");
        initialize(broker, control);
        QVERIFY(control.beginHold());
        const auto origin = robot.position;
        QVector3D last;
        QElapsedTimer clock;
        clock.start();
        double lag = 0;
        int samples = 0;
        qint64 previousInputMs = 0, maximumInputGapMs = 0;
        // Exercise the normal application event loop for both input and device
        // timers, instead of using repeated qWait polling as the simulation clock.
        QEventLoop eventLoop;
        QTimer inputTimer, finishTimer;
        inputTimer.setTimerType(Qt::PreciseTimer);
        inputTimer.setInterval(10);
        finishTimer.setTimerType(Qt::PreciseTimer);
        finishTimer.setSingleShot(true);
        connect(&inputTimer, &QTimer::timeout, &eventLoop, [&]() {
            const auto now = clock.elapsed();
            maximumInputGapMs = qMax(maximumInputGapMs, now - previousInputMs);
            previousInputMs = now;
            const double seconds = now / 1000.0;
            const QVector3D target(float((curved ? 45 : 80) * seconds),
                                   curved ? float(6 * std::sin(4 * seconds)) : 0, 0);
            const auto delta = target - last;
            nudge(control, delta.x(), delta.y(), 0);
            last = target;
            if (seconds > 0.3) {
                lag += (origin + target - robot.position).length();
                ++samples;
            }
        });
        connect(&finishTimer, &QTimer::timeout, &eventLoop, &QEventLoop::quit);
        inputTimer.start();
        finishTimer.start(1500);
        eventLoop.exec();
        inputTimer.stop();
        QVERIFY(samples > 0);
        qInfo() << "Live tracking mean acknowledged-endpoint lag (mm):" << lag / samples
                << "commands:" << robot.commands.size() << "samples:" << samples
                << "maximum input gap (ms):" << maximumInputGapMs;
        QVERIFY2(lag / samples < (curved ? 13.0 : 30.0), "Live following lag regressed toward the fixed-2-mm baseline");
        // Prediction can leave a residue smaller than the controller's minimum
        // move. Require the documented correction resolution, not 0.02 mm that
        // the firmware cannot represent. Exact fixed-path tests remain separate.
        const auto finalError = [&]() { return (robot.position - origin - last).length(); };
        QTRY_VERIFY2_WITH_TIMEOUT(finalError() < Limits{}.minimumLength,
            qPrintable(QString("Final tracking error: %1 mm; ready: %2")
                .arg(finalError()).arg(control.ready())), 6000);
        QTRY_COMPARE_WITH_TIMEOUT(broker.pendingCommandCount("robot1"), 0, 2000);
        QTest::qWait(150); // The prediction window is 80 ms.
        const auto settled = robot.position;
        const auto commandCount = robot.commands.size();
        QTest::qWait(150);
        QCOMPARE(robot.position, settled);
        QCOMPARE(robot.commands.size(), commandCount);
        QVERIFY(finalError() < Limits{}.minimumLength);
        QVERIFY(control.ready());
        QVERIFY(robot.finite);
        QVERIFY(robot.maxDepth <= 2);
        control.endHold();
    }
    void plannerContinuousStraightPath() {
        Limits limits;
        QString error;
        const auto moves = plan({{0, 0, -300}, {}, 0}, {{20, 0, -300}, {60, 0, -300}}, limits, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(moves.size() > 2);
        QCOMPARE(moves.first().entry, 0);
        QCOMPARE(moves.last().exit, 0);
        double seconds = 0, stoppedSeconds = 0;
        for (int i = 0; i < moves.size(); ++i) {
            const auto& move = moves[i];
            if (i) {
                QCOMPARE(move.entry, moves[i - 1].exit);
                QVERIFY(move.entry > 0);
            }
            QVERIFY(move.entry <= move.feed - 2 && move.exit <= move.feed - 2);
            QVERIFY(transitionDistance(move.entry, move.exit, limits) <= (move.end - move.start).length() + 0.001);
            QVERIFY(std::isfinite(move.seconds));
            QVERIFY(move.gcode().size() <= 79);
            seconds += move.seconds;
            stoppedSeconds += duration((move.end - move.start).length(), 0, 0, limits);
        }
        QCOMPARE(moves.last().end, QVector3D(60, 0, -300));
        QVERIFY(seconds < stoppedSeconds * 0.6);
    }
    void plannerCornersAndInvalidPaths() {
        Limits limits;
        QString error;
        auto moves = plan({{}, {}, 0}, {{10, 0, 0}, {10, 10, 0}, {10, 0, 0}}, limits, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        for (const auto& move : moves)
            if (move.end == QVector3D(10, 0, 0) || move.end == QVector3D(10, 10, 0)) QCOMPARE(move.exit, 0);
        moves = plan({{}, {}, 0}, {{10, 0, 0}, {20, 1, 0}}, limits, &error);
        QVERIFY(error.isEmpty());
        bool smoothJunction = false;
        for (const auto& move : moves)
            if (move.end == QVector3D(10, 0, 0)) smoothJunction = move.exit > 0;
        QVERIFY(smoothJunction);
        QVERIFY(plan({{}, {}, 0}, {{0.1f, 0, 0}, {0.1f, 1, 0}}, limits, &error).isEmpty());
        QVERIFY(!error.isEmpty());
        limits.jerk = 0;
        QVERIFY(plan({{}, {}, 0}, {{10, 0, 0}}, limits, &error).isEmpty());
        limits.jerk = 15000;
        QVERIFY(plan({{}, {}, 0}, {{std::numeric_limits<float>::infinity(), 0, 0}}, limits, &error).isEmpty());
        QVERIFY(plan({{}, {1, 0, 0}, 40}, {{-10, 0, 0}}, limits, &error).isEmpty());
        const auto stopping = brake({{}, {1, 0, 0}, 40}, limits);
        QCOMPARE(stopping.exit, 0);
        QVERIFY(stopping.end.x() >= transitionDistance(40, 0, limits));
        QVERIFY(std::isfinite(stopping.seconds));
    }
    void brokerFifoAndTelemetry() {
        DeviceCommandBroker broker;
        QVERIFY(broker.acquireManualControl("stream", "robot1"));
        QSignalSpy sent(&broker, &DeviceCommandBroker::DispatchCommand);
        QSignalSpy replies(&broker, &DeviceCommandBroker::ResponseForOwner);
        const auto a = broker.SubmitMotion("stream", "robot1", "G01 X1 S0 E10");
        const auto b = broker.SubmitMotion("stream", "robot1", "G01 X2 S10 E0");
        QVERIFY(a && b);
        QCOMPARE(sent.size(), 2);
        QVERIFY(!broker.SubmitMotion("stream", "robot1", "G01 X3"));
        broker.HandleDeviceResponse("robot1", "I0 V1");
        QCOMPARE(replies.size(), 0);
        QCOMPARE(broker.pendingCommandCount("robot1"), 2);
        broker.HandleDeviceResponse("robot1", "Ok");
        QCOMPARE(replies[0][3].toULongLong(), a);
        broker.releaseManualControl("stream", "robot1");
        QVERIFY(!broker.Submit("plugin", "robot1", "G28", DeviceCommandBroker::Origin::Plugin));
        broker.HandleDeviceResponse("robot1", "Ok");
        QCOMPARE(replies[1][3].toULongLong(), b);
        QVERIFY(broker.acquireManualControl("other", "robot1"));
    }
    void x2BrokerRejectsToolWordInMouseMove() {
        DeviceCommandBroker broker;
        broker.setDeltaX2Robot("robot1", true);
        QVERIFY(broker.acquireManualControl("mouse", "robot1"));
        QSignalSpy sent(&broker, &DeviceCommandBroker::DispatchCommand);
        QVERIFY(!broker.SubmitMotion("mouse", "robot1", "G01 X8 F100 S0"));
        QCOMPARE(sent.size(), 0);
        QVERIFY(broker.SubmitMotion("mouse", "robot1", "G01 X8 F100"));
        QVERIFY(!broker.SubmitMotion("mouse", "robot1", "G01 X16 F100"));
        broker.HandleDeviceResponse("robot1", "Ok");
        QVERIFY(broker.SubmitMotion("mouse", "robot1", "G04 P1"));
        QCOMPARE(sent.size(), 2);
        broker.HandleDeviceResponse("robot1", "Ok");
        QVERIFY(!broker.needsReconnect("robot1"));
    }
    void brokerFaultQuarantinesLateReplies_data() {
        QTest::addColumn<QString>("kind");
        QTest::newRow("error") << QString("error");
        QTest::newRow("timeout") << QString("timeout");
        QTest::newRow("disconnect") << QString("disconnect");
        QTest::newRow("safety") << QString("safety");
    }
    void brokerFaultQuarantinesLateReplies() {
        QFETCH(QString, kind);
        DeviceCommandBroker broker;
        QSignalSpy replies(&broker, &DeviceCommandBroker::ResponseForOwner);
        QVERIFY(broker.acquireManualControl("stream", "robot1"));
        QVERIFY(broker.SubmitMotion("stream", "robot1", "G01 X1", kind == "timeout" ? 20 : 3000));
        QVERIFY(broker.SubmitMotion("stream", "robot1", "G01 X2"));
        if (kind == "error") broker.HandleDeviceResponse("robot1", "Unknown:Position");
        if (kind == "disconnect") broker.HandleDeviceUnavailable("robot1", "Disconnected");
        if (kind == "safety") broker.Submit("safety", "robot1", "M84", DeviceCommandBroker::Origin::Safety, false);
        QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 2, 500);
        broker.releaseManualControl("stream", "robot1");
        QVERIFY(!broker.acquireManualControl("new", "robot1"));
        QVERIFY(!broker.Submit("new", "robot1", "Position", DeviceCommandBroker::Origin::Manual));
        broker.HandleDeviceResponse("robot1", "Ok");
        QCOMPARE(replies.size(), 2);
    }
    void startupAndLease() {
        DeviceCommandBroker broker;
        QSignalSpy sent(&broker, &DeviceCommandBroker::DispatchCommand);
        MouseJogController control(&broker, "robot1", "Delta X 3");
        initialize(broker, control);
        QCOMPARE(sent.count(), 4);
        QCOMPARE(sent[0][1].toString(), QString("jogging (0, 0, 0)"));
        QCOMPARE(sent[1][1].toString(), QString("G90"));
        QCOMPARE(sent[2][1].toString(), QString("PositionOffset"));
        QCOMPARE(sent[3][1].toString(), QString("Position"));
        QVERIFY(!broker.Submit("script", "robot1", "G28", DeviceCommandBroker::Origin::GScript));
        QVERIFY(!control.aim({20, 30, -290}));
        QTest::qWait(40);
        QCOMPARE(sent.count(), 4);
    }
    void mouseDisplacement_data() {
        QTest::addColumn<int>("events");
        QTest::newRow("one-fast-event") << 1;
        QTest::newRow("many-small-events") << 100;
    }
    void mouseDisplacement() {
        QFETCH(int, events);
        DeviceCommandBroker broker;
        RobotEmulator robot(broker);
        MouseJogController control(&broker, "robot1", "Delta X 3");
        initialize(broker, control);
        QVERIFY(control.beginHold());
        for (int i = 0; i < events; ++i) nudge(control, 15.0f / events, -6.0f / events, 3.0f / events);
        QTRY_VERIFY_WITH_TIMEOUT((robot.position - QVector3D(25, 14, -297)).length() < 0.01f, 5000);
        QVERIFY(robot.maxDepth == 2);
        QVERIFY(robot.finite);
        bool sawNonzeroJoin = false;
        for (int i = 1; i < robot.commands.size(); ++i)
            sawNonzeroJoin |= value(robot.commands[i], 'S') > 0 &&
                             value(robot.commands[i], 'S') == value(robot.commands[i - 1], 'E');
        QVERIFY(sawNonzeroJoin);
        QCOMPARE(value(robot.commands.last(), 'E'), 0.0);
        control.endHold();
    }
    void subThresholdAccumulates() {
        DeviceCommandBroker broker;
        RobotEmulator robot(broker);
        MouseJogController control(&broker, "robot1", "Delta X 3");
        initialize(broker, control);
        QVERIFY(control.beginHold());
        nudge(control, 0.1f, 0, 0);
        QTest::qWait(50);
        QVERIFY(robot.commands.isEmpty());
        nudge(control, 0.2f, 0, 0);
        QTRY_VERIFY((robot.position - QVector3D(10.3f, 20, -300)).length() < 0.001f);
    }
    void stoppedInputSettlesWithoutReleasing() {
        DeviceCommandBroker broker;
        RobotEmulator robot(broker);
        MouseJogController control(&broker, "robot1", "Delta X 3");
        initialize(broker, control);
        QVERIFY(control.beginHold());
        for (int i = 0; i < 40; ++i) {
            nudge(control, 0.2f, 0, 0);
            QTest::qWait(10);
        }
        QTRY_VERIFY_WITH_TIMEOUT((robot.position - QVector3D(18, 20, -300)).length() < 0.201f, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(broker.pendingCommandCount("robot1"), 0, 2000);
        QTest::qWait(150);
        const auto sent = robot.commands.size();
        const auto settled = robot.position;
        QTest::qWait(150);
        QCOMPARE(robot.commands.size(), sent);
        QCOMPARE(robot.position, settled);
        QVERIFY(control.ready());
        control.endHold();
    }
    void releaseCancelsPrediction() {
        DeviceCommandBroker broker;
        RobotEmulator robot(broker);
        MouseJogController control(&broker, "robot1", "Delta X 3");
        initialize(broker, control);
        QVERIFY(control.beginHold());
        for (int i = 0; i < 10; ++i) {
            nudge(control, 1, 0, 0);
            QTest::qWait(10);
        }
        QVERIFY(!robot.commands.isEmpty());
        const auto committed = robot.commands.size();
        control.endHold();
        QTRY_COMPARE_WITH_TIMEOUT(broker.pendingCommandCount("robot1"), 0, 2000);
        QTest::qWait(150);
        QVERIFY(robot.commands.size() <= committed + 1);
        QCOMPARE(value(robot.commands.last(), 'E'), 0.0);
        const auto stopped = robot.position;
        QTest::qWait(100);
        QCOMPARE(robot.position, stopped);
        QVERIFY(robot.finite);
    }
    void reversalAndReleaseBrake() {
        DeviceCommandBroker broker;
        RobotEmulator robot(broker);
        MouseJogController control(&broker, "robot1", "Delta X 3");
        initialize(broker, control);
        QVERIFY(control.beginHold());
        nudge(control, 30, 0, 0);
        QTRY_VERIFY(robot.commands.size() >= 2);
        nudge(control, -40, 0, 0);
        QTRY_VERIFY2_WITH_TIMEOUT((robot.position - QVector3D(0, 20, -300)).length() < 0.01f,
            qPrintable(QString("x=%1; ready=%2; %3").arg(robot.position.x()).arg(control.ready()).arg(robot.commands.mid(qMax(0, robot.commands.size() - 6)).join("; "))), 6000);
        const auto before = robot.commands.size();
        nudge(control, 100, 0, 0);
        QTRY_VERIFY(robot.commands.size() >= before + 2);
        const auto committed = robot.commands.size();
        control.endHold();
        QTRY_COMPARE_WITH_TIMEOUT(broker.pendingCommandCount("robot1"), 0, 2000);
        QTest::qWait(40);
        QVERIFY(robot.commands.size() <= committed + 1);
        QCOMPARE(value(robot.commands.last(), 'E'), 0.0);
        QVERIFY(robot.position.x() < 15);
        QVERIFY(robot.finite);
        QVERIFY(control.beginHold());
    }
    void fixedPathRetainsCorners() {
        DeviceCommandBroker broker;
        RobotEmulator robot(broker);
        QVERIFY(broker.acquireManualControl("path", "robot1"));
        auto* stream = new GcodeMotionStream(&broker, "path", "robot1", robot.position,
                                             GcodeMotionStream::Profile::EdgeSpeeds);
        QString error;
        QVERIFY2(stream->setPath({{15, 20, -300}, {15, 25, -300}, {10, 25, -300}}, &error), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT((robot.position - QVector3D(10, 25, -300)).length() < 0.01f, 5000);
        bool cornerA = false, cornerB = false;
        for (const auto& command : robot.commands) {
            cornerA |= endpoint(command) == QVector3D(15, 20, -300) && value(command, 'E') == 0;
            cornerB |= endpoint(command) == QVector3D(15, 25, -300) && value(command, 'E') == 0;
        }
        QVERIFY(cornerA && cornerB);
        stream->close();
    }
    void delayedAcknowledgementsDrainBeforeRestarting() {
        DeviceCommandBroker broker;
        RobotEmulator robot(broker);
        robot.ackDelayMs = 200;
        MouseJogController control(&broker, "robot1", "Delta X 3");
        initialize(broker, control);
        QVERIFY(control.beginHold());
        nudge(control, 8, 0, 0);
        QTRY_VERIFY_WITH_TIMEOUT((robot.position - QVector3D(18, 20, -300)).length() < 0.01f, 6000);
        QVERIFY(robot.restartedFromRest);
        QVERIFY(robot.maxDepth <= 2);
        control.endHold();
    }
    void lowFeedFitsLiveBudget() {
        DeviceCommandBroker broker;
        RobotEmulator robot(broker);
        MouseJogController control(&broker, "robot1", "Delta X 3");
        initialize(broker, control);
        control.setSpeed(10);
        auto* stream = broker.findChild<GcodeMotionStream*>();
        QVERIFY(stream);
        QSignalSpy metrics(stream, &GcodeMotionStream::progress);
        QVERIFY(control.beginHold());
        nudge(control, 3, 0, 0);
        QTRY_VERIFY_WITH_TIMEOUT((robot.position - QVector3D(13, 20, -300)).length() < 0.01f, 4000);
        for (const auto& row : metrics) {
            QVERIFY(row[2].toInt() <= 2);
            QVERIFY(row[3].toDouble() <= 0.255);
        }
        QVERIFY(robot.finite);
    }
    void closeKeepsBrakingTailAndOwnership() {
        DeviceCommandBroker broker;
        RobotEmulator robot(broker);
        auto* control = new MouseJogController(&broker, "robot1", "Delta X 3");
        initialize(broker, *control);
        QVERIFY(control->beginHold());
        nudge(*control, 30, 0, 0);
        QTRY_VERIFY(robot.commands.size() >= 2);
        delete control;
        QVERIFY(!broker.acquireManualControl("other", "robot1"));
        QTRY_COMPARE_WITH_TIMEOUT(broker.pendingCommandCount("robot1"), 0, 2000);
        QTRY_VERIFY(broker.findChildren<GcodeMotionStream*>().isEmpty());
        QVERIFY(broker.acquireManualControl("other", "robot1"));
        QCOMPARE(value(robot.commands.last(), 'E'), 0.0);
    }
    void invalidPositionAndMissingReply() {
        DeviceCommandBroker broker;
        MouseJogController control(&broker, "robot1", "Delta X 3");
        QVERIFY(!control.start());
        QVERIFY(!broker.hasActiveCommand("robot1"));
        control.setLimits({1000, -2000, 0}, -2000);
        QVERIFY(control.start());
        broker.HandleDeviceResponse("robot1", "Ok");
        broker.HandleDeviceResponse("robot1", "Ok");
        broker.HandleDeviceResponse("robot1", "nan,0,0");
        QVERIFY(!control.ready());
        QVERIFY(broker.hasActiveCommand("robot1"));
        QTRY_VERIFY_WITH_TIMEOUT(!broker.hasActiveCommand("robot1"), 4000);
        QVERIFY(!control.start());
        QVERIFY(broker.ResetDeviceCommunication("robot1"));
        initialize(broker, control);
        QVERIFY(control.beginHold());
        nudge(control, 20, 0, 0);
        QTRY_VERIFY(broker.hasActiveCommand("robot1"));
        QTRY_VERIFY_WITH_TIMEOUT(!control.ready(), 4000);
        QVERIFY(!control.start());
    }
    void cellStateAndSafetyPreempt() {
        DeviceCommandBroker broker;
        MouseJogController control(&broker, "robot1", "Delta X 3");
        initialize(broker, control);
        broker.SetCellState("AutoRunning");
        QTRY_VERIFY(!control.ready());
        broker.SetCellState("Ready");
        initialize(broker, control);
        QVERIFY(broker.Submit("safety", "robot1", "M112", DeviceCommandBroker::Origin::Safety, false));
        QVERIFY(!control.ready());
    }
    void initTestCase() {
        QCoreApplication::setOrganizationName("DeltaXTests");
        QCoreApplication::setApplicationName("tst_mouse_jog");
    }
    void init() { QSettings().remove("MouseControl"); }
    void reachClampsToCylinderAndFloor() {
        const auto x2 = MouseReach::forModel("Delta X 2");
        QVERIFY(x2.valid());
        QCOMPARE(x2.radius, 160.0);
        QVERIFY(MouseReach::forModel("Delta X 3").valid());
        QVERIFY(!MouseReach::forModel("Delta X 1").valid());
        QVERIFY(!MouseReach::forModel("Delta X S").valid());
        QVector3D out;
        bool clamped = true;
        QVERIFY(clampMouseTarget(x2, {}, -450, {10, 20, -300}, &out, &clamped));
        QCOMPARE(out, QVector3D(10, 20, -300));
        QVERIFY(!clamped);
        QVERIFY(clampMouseTarget(x2, {}, -450, {300, 0, -300}, &out, &clamped));
        QVERIFY(clamped);
        QVERIFY(qAbs(out.x() - 160) < 0.001f && qAbs(out.y()) < 0.001f);
        QVERIFY(clampMouseTarget(x2, {}, -320, {0, 0, -400}, &out));
        QCOMPARE(out.z(), -320.0f);
        QVERIFY(clampMouseTarget(x2, {}, -450, {0, 0, -100}, &out));
        QCOMPARE(out.z(), -235.0f);
        // Origin moved 50 mm along X and 10 mm up: the robot axis sits at G-code X -50.
        QVERIFY(clampMouseTarget(x2, {50, 0, 10}, -450, {200, 0, -240}, &out, &clamped));
        QVERIFY(clamped);
        QVERIFY(qAbs(out.x() - 110) < 0.001f);
        QCOMPARE(out.z(), -245.0f);
        QVERIFY(!clampMouseTarget(x2, {}, -200, {0, 0, -300}, &out));
        QVERIFY(!clampMouseTarget(x2, {}, -450, {float(qQNaN()), 0, -300}, &out));
        QVERIFY(!clampMouseTarget({}, {}, -450, {0, 0, -300}, &out));
    }
    void mapMapsPixelsAndHolds() {
        MouseWorkspaceMap map;
        map.resize(400, 300);
        map.setReach(MouseReach::forModel("Delta X 2"), {20, -10, 0}, -450);
        const auto back = map.millimetresAt(map.pixelAt({40, -25}));
        QVERIFY(qAbs(back.x() - 40) < 1e-6 && qAbs(back.y() + 25) < 1e-6);
        QVERIFY(map.pixelAt({10, 0}).x() > map.pixelAt({0, 0}).x());
        QVERIFY(map.pixelAt({0, 10}).y() < map.pixelAt({0, 0}).y());
        QSignalSpy pressed(&map, &MouseWorkspaceMap::pressed);
        QSignalSpy released(&map, &MouseWorkspaceMap::released);
        const QPoint point = map.pixelAt({0, 0}).toPoint();
        QTest::mousePress(&map, Qt::LeftButton, {}, point);
        QTest::mouseRelease(&map, Qt::LeftButton, {}, point);
        QCOMPARE(pressed.size(), 0);
        map.setActive(true);
        QTest::mousePress(&map, Qt::LeftButton, {}, point);
        QCOMPARE(pressed.size(), 1);
        map.setActive(false);
        QCOMPARE(released.size(), 1);
        QTest::mouseRelease(&map, Qt::LeftButton, {}, point);
        QCOMPARE(released.size(), 1);
    }
    void panelHoldFollowsAndReleaseStops() {
        PanelRig rig;
        rig.tabs.show();
        QVERIFY(QTest::qWaitForWindowExposed(&rig.tabs));
        QVERIFY(rig.probe());
        auto* position = rig.panel->findChild<QLabel*>("mouseJogPosition");
        QTRY_VERIFY(position->text().contains("X 10.0"));
        QVERIFY(rig.robot.commands.isEmpty());

        const auto first = rig.aimed({40, 20});
        QTest::mousePress(rig.map, Qt::LeftButton, {}, rig.at({40, 20}));
        QVERIFY(rig.startSession());
        const bool reached = QTest::qWaitFor([&] { return (rig.robot.position - first).length() < 0.01f; }, 4000);
        QVERIFY2(reached, qPrintable(QString("Expected %1, got %2. Status: %3")
            .arg(reply(first), reply(rig.robot.position),
                 rig.panel->findChild<QLabel*>("mouseJogStatus")->text())));
        const auto second = rig.aimed({-30, 50});
        dragMouseTo(rig.map, rig.at({-30, 50}));
        QTRY_VERIFY_WITH_TIMEOUT((rig.robot.position - second).length() < 0.01f, 4000);
        QVERIFY(rig.robot.maxDepth <= 2);

        QTest::mouseRelease(rig.map, Qt::LeftButton, {}, rig.at({-30, 50}));
        QTRY_VERIFY(rig.idle());
        QCOMPARE(value(rig.robot.commands.last(), 'E'), 0.0);
        QVERIFY(rig.probe());
        QTRY_VERIFY(position->text().contains(QString("X %1").arg(second.x(), 0, 'f', 1)));
        QTRY_VERIFY(!rig.broker.hasActiveCommand("robot1"));
        QVERIFY(rig.broker.acquireManualControl("other", "robot1"));
        rig.broker.releaseManualControl("other", "robot1");
        // A drag after release moves nothing.
        const auto commands = rig.robot.commands.size();
        QTest::mouseMove(rig.map, rig.at({0, 0}));
        QTest::qWait(60);
        QCOMPARE(rig.robot.commands.size(), commands);
    }
    void panelStopsWhileHeld_data() {
        QTest::addColumn<QString>("method");
        for (const char* method : {"escape", "deactivate", "tab-change", "disconnect"})
            QTest::newRow(method) << QString::fromLatin1(method);
    }
    void x2WaitsForPhysicalCompletionWithoutTouchingVacuum() {
        PanelRig rig;
        rig.robot.minimumMoveMs = 120;
        rig.tabs.show();
        QVERIFY(QTest::qWaitForWindowExposed(&rig.tabs));
        QVERIFY(rig.probe());
        const auto point = rig.at({100, 40});
        QTest::mousePress(rig.map, Qt::LeftButton, {}, point);
        QVERIFY(rig.startSession());
        QTRY_VERIFY(rig.robot.commands.size() > 1);
        QTRY_VERIFY(rig.robot.fenceWaiting);
        const auto moves = rig.robot.commands.size();
        QTest::mouseRelease(rig.map, Qt::LeftButton, {}, point);
        QVERIFY(!rig.broker.acquireManualControl("next", "robot1"));
        QTRY_VERIFY(rig.idle());
        QVERIFY(rig.robot.queue.isEmpty());
        QCOMPARE(rig.robot.maxDepth, 1);
        QCOMPARE(rig.robot.commands.size(), moves);
        QVERIFY(!rig.robot.vacuumOn);
        for (const auto& dispatch : rig.sent) {
            const auto command = dispatch[1].toString();
            QVERIFY(!command.startsWith("M03") && !command.startsWith("M05") &&
                    !command.startsWith("M205") && !command.startsWith("M360"));
            if (command.startsWith("G01"))
                QVERIFY(QRegularExpression("^G01(?: [XYZF]-?[0-9]+(?:\\.[0-9]+)?)+$").match(command).hasMatch());
        }
        QVERIFY(!rig.broker.needsReconnect("robot1"));
    }
    void panelStopsWhileHeld() {
        QFETCH(QString, method);
        PanelRig rig;
        rig.tabs.show();
        QVERIFY(QTest::qWaitForWindowExposed(&rig.tabs));
        rig.tabs.activateWindow();
        QVERIFY(rig.probe());
        QTest::mousePress(rig.map, Qt::LeftButton, {}, rig.at({150, 20}));
        QVERIFY(rig.startSession());
        QTRY_VERIFY(rig.robot.commands.size() >= 2);

        if (method == "escape") QTest::keyClick(rig.map, Qt::Key_Escape);
        if (method == "deactivate") {
            QEvent deactivate(QEvent::WindowDeactivate);
            QApplication::sendEvent(&rig.tabs, &deactivate);
        }
        if (method == "tab-change") rig.tabs.setCurrentIndex(1);
        if (method == "disconnect") rig.panel->setRobot("robot1", false);
        QTRY_VERIFY(rig.idle());
        QVERIFY(rig.robot.position.x() < 140);
        const auto stopped = rig.robot.position;
        QTest::qWait(60);
        QCOMPARE(rig.robot.position, stopped);
        QTest::mouseRelease(rig.map, Qt::LeftButton, {}, rig.at({150, 20}));

        if (method == "tab-change") rig.tabs.setCurrentIndex(0);
        if (method == "disconnect") rig.panel->setRobot("robot1", true);
        QVERIFY(rig.probe());
        QTest::mousePress(rig.map, Qt::LeftButton, {}, rig.at({0, 0}));
        QVERIFY(rig.startSession());
        QTRY_VERIFY_WITH_TIMEOUT((rig.robot.position - rig.aimed({0, 0})).length() < 0.01f, 4000);
        QTest::mouseRelease(rig.map, Qt::LeftButton, {}, rig.at({0, 0}));
        QTRY_VERIFY(rig.idle());
    }
    void panelHoldsAtEdgeAndFloor() {
        PanelRig rig;
        rig.panel->findChild<QDoubleSpinBox*>("mouseJogFloor")->setValue(-310);
        rig.panel->findChild<QCheckBox*>("mouseJogWheel")->setChecked(true);
        rig.tabs.show();
        QVERIFY(QTest::qWaitForWindowExposed(&rig.tabs));
        QVERIFY(rig.probe());
        QTest::mousePress(rig.map, Qt::LeftButton, {}, rig.at({400, 0}));
        QVERIFY(rig.startSession());
        auto* status = rig.panel->findChild<QLabel*>("mouseJogStatus");
        QTRY_VERIFY(status->text().contains("edge"));
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(QVector2D(rig.robot.position.toVector2D()).length() - 160) < 0.01f, 5000);
        const QPoint point = rig.at({400, 0});
        for (int i = 0; i < 30; ++i) {
            QWheelEvent wheel(point, rig.map->mapToGlobal(point), {}, QPoint(0, -120), Qt::LeftButton,
                              Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(rig.map, &wheel);
        }
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(rig.robot.position.z() + 310) < 0.01f, 5000);
        QTest::qWait(60);
        QVERIFY(rig.robot.position.z() >= -310.01f);
        QTest::mouseRelease(rig.map, Qt::LeftButton, {}, point);
        QTRY_VERIFY(rig.idle());
    }
    void unknownModelNeedsReach() {
        PanelRig rig("Delta X 1");
        rig.tabs.show();
        QVERIFY(QTest::qWaitForWindowExposed(&rig.tabs));
        QVERIFY(rig.probe());
        auto* reach = rig.panel->findChild<QLabel*>("mouseJogReach");
        QCOMPARE(reach->text(), QString("Reach not set"));
        QTest::mousePress(rig.map, Qt::LeftButton, {}, rig.at({0, 0}));
        QTest::mouseRelease(rig.map, Qt::LeftButton, {}, rig.at({0, 0}));
        QTest::qWait(30);
        QVERIFY(!rig.answer("jogging (0, 0, 0)", "Ok"));

        rig.panel->findChild<QDoubleSpinBox*>("mouseJogRadius")->setValue(150);
        rig.panel->findChild<QDoubleSpinBox*>("mouseJogZMin")->setValue(-400);
        rig.panel->findChild<QDoubleSpinBox*>("mouseJogZMax")->setValue(-250);
        QCOMPARE(rig.panel->findChild<QDoubleSpinBox*>("mouseJogFloor")->value(), -400.0);
        QVERIFY(reach->text().contains("R 150"));
        const auto target = rig.aimed({20, 0});
        QTest::mousePress(rig.map, Qt::LeftButton, {}, rig.at({20, 0}));
        QVERIFY(rig.startSession());
        QTRY_VERIFY_WITH_TIMEOUT((rig.robot.position - target).length() < 0.01f, 4000);
        QTest::mouseRelease(rig.map, Qt::LeftButton, {}, rig.at({20, 0}));
        QTRY_VERIFY(rig.idle());

        // The entered reach is kept for this robot and model.
        MouseJogPanel again(&rig.broker);
        again.setRobotModel("Delta X 1");
        again.setRobot("robot1", true);
        QVERIFY(again.findChild<QLabel*>("mouseJogReach")->text().contains("R 150"));
    }
    void mapRotatesAndDragsZ() {
        MouseWorkspaceMap map;
        map.resize(400, 300);
        map.setReach(MouseReach::forModel("Delta X 2"), {20, -10, 0}, -450);
        map.setActive(true);
        map.setRotation(1);
        // A quarter turn counterclockwise: +X points up, +Y points left.
        QVERIFY(map.pixelAt({10, 0}).y() < map.pixelAt({0, 0}).y());
        QVERIFY(map.pixelAt({0, 10}).x() < map.pixelAt({0, 0}).x());
        for (int turns = 0; turns < 4; ++turns) {
            map.setRotation(turns);
            const auto back = map.millimetresAt(map.pixelAt({40, -25}));
            QVERIFY(qAbs(back.x() - 40) < 1e-6 && qAbs(back.y() + 25) < 1e-6);
        }
        QVERIFY(qAbs(map.zAt(map.pixelForZ(-300)) + 300) < 1e-6);
        QSignalSpy zPressed(&map, &MouseWorkspaceMap::zPressed);
        QSignalSpy zDragged(&map, &MouseWorkspaceMap::zDragged);
        QSignalSpy zReleased(&map, &MouseWorkspaceMap::zReleased);
        QSignalSpy pressed(&map, &MouseWorkspaceMap::pressed);
        const int x = int(map.zBar().center().x());
        QTest::mousePress(&map, Qt::LeftButton, {}, QPoint(x, int(map.pixelForZ(-400))));
        dragMouseTo(&map, QPoint(x, int(map.pixelForZ(-300))));
        QTest::mouseRelease(&map, Qt::LeftButton, {}, QPoint(x, int(map.pixelForZ(-300))));
        QCOMPARE(pressed.size(), 0);
        QCOMPARE(zPressed.size(), 1);
        QVERIFY(qAbs(zPressed[0][0].toDouble() + 400) < 1.5);
        QCOMPARE(zDragged.size(), 1);
        QVERIFY(qAbs(zDragged[0][0].toDouble() + 300) < 1.5);
        QCOMPARE(zReleased.size(), 1);
    }
    void placeSnapsAndGoesOnlyOnGo() {
        PanelRig rig;
        rig.panel->setPointSource([] { return QVector<MousePoint>{{"Pick 1", {60, -40, -320}}}; });
        rig.panel->findChild<QComboBox*>("mouseJogRotation")->setCurrentIndex(1);
        QCOMPARE(rig.map->rotation(), 1);
        rig.panel->findChild<QToolButton*>("mouseJogPlace")->click();
        QCOMPARE(rig.panel->mode(), MouseJogPanel::Mode::Place);
        rig.tabs.show();
        QVERIFY(QTest::qWaitForWindowExposed(&rig.tabs));
        QVERIFY(rig.probe());
        auto* go = rig.panel->findChild<QPushButton*>("mouseJogGo");
        QVERIFY(!go->isEnabled());

        // Near a taught point: its XYZ. Nothing moves before Go.
        QTest::mouseClick(rig.map, Qt::LeftButton, {}, rig.at({60, -40}) + QPoint(3, -2));
        QCOMPARE(*rig.panel->placeTarget(), QVector3D(60, -40, -320));
        QVERIFY(rig.panel->findChild<QLabel*>("mouseJogTarget")->text().startsWith("Pick 1"));
        // Elsewhere: the 5 mm grid, keeping the target Z.
        QTest::mouseClick(rig.map, Qt::LeftButton, {}, rig.at({33.4, 21.7}));
        QCOMPARE(*rig.panel->placeTarget(), QVector3D(35, 20, -320));
        // Alt places freely.
        QTest::mouseClick(rig.map, Qt::LeftButton, Qt::AltModifier, rig.at({33.4, 21.7}));
        const auto free = *rig.panel->placeTarget();
        QVERIFY(qAbs(free.x() - 33.4f) < 1 && free.x() != 35.0f);
        QTest::mouseClick(rig.map, Qt::LeftButton, {}, rig.at({33.4, 21.7}));
        // The wheel sets Z without holding, and stops at the Z floor.
        rig.panel->findChild<QDoubleSpinBox*>("mouseJogFloor")->setValue(-325);
        const QPoint over = rig.at({0, 0});
        for (int i = 0; i < 12; ++i) {
            QWheelEvent wheel(over, rig.map->mapToGlobal(over), {}, QPoint(0, -120), Qt::NoButton,
                              Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(rig.map, &wheel);
        }
        QCOMPARE(*rig.panel->placeTarget(), QVector3D(35, 20, -325));
        QTest::qWait(30);
        QVERIFY(rig.robot.commands.isEmpty());
        QVERIFY(!rig.answer("jogging (0, 0, 0)", "Ok"));

        QVERIFY(go->isEnabled());
        QTest::keyClick(rig.map, Qt::Key_Return);
        QVERIFY(rig.startSession());
        QTRY_VERIFY_WITH_TIMEOUT((rig.robot.position - QVector3D(35, 20, -325)).length() < 0.01f, 5000);
        QTRY_VERIFY(rig.idle());
        QTRY_COMPARE(go->text(), QString("Go"));
        QVERIFY(rig.probe());
    }
    void placeStopsOnEscape() {
        PanelRig rig;
        rig.robot.minimumMoveMs = 120;
        rig.panel->setMode(MouseJogPanel::Mode::Place);
        rig.tabs.show();
        QVERIFY(QTest::qWaitForWindowExposed(&rig.tabs));
        rig.tabs.activateWindow();
        QVERIFY(rig.probe());
        QTest::mouseDClick(rig.map, Qt::LeftButton, {}, rig.at({150, 20}));
        QVERIFY(rig.startSession());
        QTRY_VERIFY(rig.robot.commands.size() >= 2);
        QCOMPARE(rig.panel->findChild<QPushButton*>("mouseJogGo")->text(), QString("Stop"));
        QTest::keyClick(rig.map, Qt::Key_Escape);
        QTRY_VERIFY(rig.idle());
        QVERIFY(rig.robot.position.x() < 140);
        const auto stopped = rig.robot.position;
        QTest::qWait(60);
        QCOMPARE(rig.robot.position, stopped);
        // The target stays for another Go.
        QCOMPARE(*rig.panel->placeTarget(), QVector3D(150, 20, -300));
    }
    void followZBarMovesOnlyZ() {
        PanelRig rig;
        rig.tabs.show();
        QVERIFY(QTest::qWaitForWindowExposed(&rig.tabs));
        QVERIFY(rig.probe());
        const int x = int(rig.map->zBar().center().x());
        const QPoint low(x, int(rig.map->pixelForZ(-350)));
        QTest::mousePress(rig.map, Qt::LeftButton, {}, low);
        QVERIFY(rig.startSession());
        const float lowZ = float(rig.map->zAt(low.y()));
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(rig.robot.position.z() - lowZ) < 0.01f, 5000);
        QVERIFY(qAbs(lowZ + 350) < 1.5f);
        QCOMPARE(rig.robot.position.toVector2D(), QVector2D(10, 20));
        const QPoint high(x, int(rig.map->pixelForZ(-280)));
        dragMouseTo(rig.map, high);
        const float highZ = float(rig.map->zAt(high.y()));
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(rig.robot.position.z() - highZ) < 0.01f, 5000);
        QCOMPARE(rig.robot.position.toVector2D(), QVector2D(10, 20));
        QTest::mouseRelease(rig.map, Qt::LeftButton, {}, high);
        QTRY_VERIFY(rig.idle());
    }
};
QTEST_MAIN(MouseJogTest)
#include "tst_mouse_jog.moc"
