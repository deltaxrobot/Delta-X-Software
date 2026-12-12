#include <QtTest>
#include <QTcpServer>
#include <QSocketNotifier>

#include <future>
#include <vector>

#include "device/conveyor.h"
#include "device/DeviceManager.h"
#include "device/device.h"
#include "device/encoder.h"
#include "device/robot.h"
#include "DeltaX2MotionModel.h"
#include "SerialPortIdentity.h"
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <limits>

#ifdef Q_OS_UNIX
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>

namespace {
class SerialPeer {
public:
    SerialPeer()
    {
        fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (fd >= 0 && grantpt(fd) == 0 && unlockpt(fd) == 0) {
            if (const char* name = ptsname(fd))
                path = QString::fromLocal8Bit(name);
        }
    }
    ~SerialPeer()
    {
        notifier.reset();
        if (fd >= 0)
            ::close(fd);
    }

    void listen(const QByteArray& response, QByteArray query = "IsXConveyor")
    {
        notifier = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read);
        QObject::connect(notifier.get(), &QSocketNotifier::activated, notifier.get(),
                          [this, response, query] {
            char chunk[256];
            const auto count = ::read(fd, chunk, sizeof(chunk));
            if (count <= 0) {
                if (count == 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
                    notifier->setEnabled(false);
                return;
            }
            buffer.append(chunk, count);
            qsizetype end = -1;
            while ((end = buffer.indexOf('\n')) >= 0) {
                const QByteArray command = buffer.first(end).trimmed();
                buffer.remove(0, end + 1);
                commands.append(command);
                if (command == query && !response.isEmpty())
                    send(response);
            }
        });
    }

    void send(const QByteArray& line) { ::write(fd, line.constData(), line.size()); }

    QString path;
    QList<QByteArray> commands;

private:
    int fd = -1;
    QByteArray buffer;
    std::unique_ptr<QSocketNotifier> notifier;
};
}
#endif

class DeviceStateTest : public QObject
{
    Q_OBJECT

private slots:
    void heldJogCrossesZero_data();
    void heldJogCrossesZero();
    void disconnectedQueryHasNoIoSideEffect();
    void inventoryRegistrationDoesNotConnectOrSelect();
    void removedDeviceDoesNotAcceptConnectOrCommands();
    void encoderSnapshotIsThreadSafe();
    void conveyorPublishesParsedPosition();
    void robotScanTriesSavedPortAlone();
    void robotScanFallsBackAndRejectsAmbiguity();
    void conveyorScanRequiresExactReplyAndAdoptsThePort();
    void conveyorScanHandlesAmbiguityPreferenceAndCancel();
    void disconnectedEncoderDoesNotPublishCachedSample();
    void sameChannelOnTwoConveyorsDoesNotMixSamples();
    void builtInEncoderStaysSeparateFromHubChannelOne();
    void tcpPeerLossPublishesClosedAndReconnectClearsPartialLine();
    void oversizedPartialReplyClosesTransportAndReconnectsCleanly();
    void serialBaudrateReachesEachDeviceType();
    void deltaX2SyncKeepsRotationAndFeedrate();
    void deltaX2SyncTargetsTheFirmwareArrivalTime();
    void deltaX2SyncDwellFollowsSignedVectorAndWaitsForArrival();
    void syncSearchStopsForBeltsFasterThanTheRobot();
};

namespace {

QVector3D sentPosition(const QString& command)
{
    static const QRegularExpression axis(QStringLiteral("\\b([XYZ])(-?[0-9.]+(?:e[-+]?[0-9]+)?)"));
    QVector3D position;
    auto it = axis.globalMatch(command);
    while (it.hasNext()) {
        const auto match = it.next();
        const float value = match.captured(2).toFloat();
        if (match.captured(1) == "X") position.setX(value);
        if (match.captured(1) == "Y") position.setY(value);
        if (match.captured(1) == "Z") position.setZ(value);
    }
    return position;
}

const char* const kDeltaX2Preamble[] = {"G28", "M204 A7000", "M205 S40", "G01 X0 Y0 Z-350 F600"};

} // namespace

void DeviceStateTest::heldJogCrossesZero_data()
{
    QTest::addColumn<int>("axis");
    QTest::addColumn<int>("direction");
    for (int axis = 0; axis < 3; ++axis)
        for (int direction : {-1, 1})
            QTest::newRow(qPrintable(QString("XYZ").mid(axis, 1) +
                (direction > 0 ? "-increasing" : "-decreasing"))) << axis << direction;
}

void DeviceStateTest::heldJogCrossesZero()
{
    QFETCH(int, axis);
    QFETCH(int, direction);
    QTcpServer simulator;
    QVERIFY(simulator.listen(QHostAddress::LocalHost));
    Robot robot(QString("127.0.0.1:%1").arg(simulator.serverPort()), 115200, false);
    robot.Connect();
    QTRY_VERIFY(simulator.hasPendingConnections());
    auto* peer = simulator.nextPendingConnection();
    QSignalSpy replies(&robot, &Robot::receivedMsg);
    QVector3D position(11, -13, -240), step;
    position[axis] = -direction;
    step[axis] = direction;
    robot.SendGcode("Position");
    QTRY_VERIFY(peer->canReadLine());
    QCOMPARE(peer->readLine().trimmed(), QByteArray("Position"));
    peer->write(QString("%1,%2,%3\n").arg(position.x()).arg(position.y()).arg(position.z()).toLatin1());
    QTRY_COMPARE(replies.size(), 1);

    robot.SendGcode(QString("jogging (%1,%2,%3)").arg(step.x()).arg(step.y()).arg(step.z()));
    for (int i = 0; i < 2; ++i) {
        position += step;
        QTRY_VERIFY(peer->canReadLine());
        const auto words = peer->readLine().trimmed().split(' ');
        QCOMPARE(words.first(), QByteArray("G01"));
        for (int k = 0; k < 3; ++k) {
            const auto expected = QByteArray(1, "XYZ"[k]) + QByteArray::number(position[k]);
            QVERIFY2(words.contains(expected), words.join(' ').constData());
        }
        // Each step repeats the current end velocity and jerk, and nothing else.
        QCOMPARE(words.mid(4), QList<QByteArray>({"E" + QByteArray::number(robot.E),
                                                  "J" + QByteArray::number(robot.J)}));
        if (i == 0)
            peer->write("Ok\n");
    }
    robot.SendGcode("jogging (0,0,0)");
    replies.clear();
    peer->write("Ok\n");
    QTRY_COMPARE(replies.size(), 1);
    QCoreApplication::processEvents();
    QCOMPARE(peer->bytesAvailable(), 0);
    QCOMPARE(QVector3D(robot.X, robot.Y, robot.Z), position);
}

void DeviceStateTest::deltaX2SyncKeepsRotationAndFeedrate()
{
    Robot robot("auto", 115200, false);
    robot.SetRobotModel("Delta X 2");
    QSignalSpy log(&robot, &Robot::Log);
    for (const char* line : kDeltaX2Preamble)
        robot.SendGcode(line);
    robot.SendGcode("SYNC (0, 100, 0)");
    robot.SendGcode("G01 X20 Y-50 Z-380 W30 F500 SYNC");

    const QString sent = log.last().at(1).toString();
    QVERIFY2(sent.startsWith("G01 X"), qPrintable(sent));
    QVERIFY2(sent.contains(" W30") && sent.contains(" F500"), qPrintable(sent));
    QVERIFY2(!sent.contains("SYNC"), qPrintable(sent));
}

void DeviceStateTest::deltaX2SyncTargetsTheFirmwareArrivalTime()
{
    using namespace Delta::Motion::X2;
    Robot robot("auto", 115200, false);
    robot.SetRobotModel("Delta X 2");
    QSignalSpy log(&robot, &Robot::Log);
    FirmwareModel replica;
    for (const char* line : kDeltaX2Preamble) {
        robot.SendGcode(line);
        replica.applyLine(line);
    }

    // Queued behind the move that is still running (its Ok arrives early).
    robot.SendGcode("SYNC (0, 100, 0)");
    robot.SendGcode("G01 X20 Y-50 Z-380 F500 SYNC");
    const QString queued = log.last().at(1).toString();
    const QVector3D queuedTarget = sentPosition(queued);
    QCOMPARE(queuedTarget.x(), 20.0f);
    QCOMPARE(queuedTarget.z(), -380.0f);
    const double queuedSeconds = (queuedTarget.y() + 50.0) / 100.0;
    const MoveTiming queuedMove = replica.previewLine(queued.toStdString());
    QCOMPARE(queuedMove.status, MoveStatus::Moved);
    // Arrival = rest of the 0.358 s approach move + this move's own time.
    const double waited = queuedSeconds - queuedMove.lastStepUs / 1e6;
    QVERIFY2(waited > 0.30 && waited < 0.37, qPrintable(QString::number(waited)));
    replica.applyLine(queued.toStdString());

    // Idle robot: arrival = UART transfer + firmware time to the last step.
    QTest::qWait(1200);
    robot.SendGcode("G01 X-30 Y-60 Z-360 F700 SYNC");
    const QString idle = log.last().at(1).toString();
    const QVector3D idleTarget = sentPosition(idle);
    const double idleSeconds = (idleTarget.y() + 60.0) / 100.0;
    const MoveTiming idleMove = replica.previewLine(idle.toStdString());
    QCOMPARE(idleMove.status, MoveStatus::Moved);
    const double expected = (serialTransferUs(static_cast<std::size_t>(idle.size()) + 1) + idleMove.lastStepUs) / 1e6;
    // The queued move uses the live clock, so its committed pose can vary
    // slightly. For this fixture the idle intercept lies in [-36.10, -35.80]
    // mm; enumerate the wire's 0.0001 mm resolution there independently.
    // Across a firmware-timer jump, an exact fixed point may not exist.
    double optimalError = std::numeric_limits<double>::infinity();
    for (int units = -361000; units <= -358000; ++units) {
        const float y = units / 10000.0f;
        const QString candidate = QString("G01 X-30.0000 Y%1 Z-360.0000 F700").arg(y, 0, 'f', 4);
        const auto timing = replica.previewLine(candidate.toStdString());
        if (timing.status != MoveStatus::Moved)
            continue;
        const double intercept = (sentPosition(candidate).y() + 60.0) / 100.0;
        const double arrival = (serialTransferUs(static_cast<std::size_t>(candidate.size()) + 1)
                                + timing.lastStepUs) / 1e6;
        optimalError = std::min(optimalError, std::abs(intercept - arrival));
    }
    QVERIFY(idleTarget.y() >= -36.10f && idleTarget.y() <= -35.80f);
    QVERIFY2(std::abs(idleSeconds - expected) <= optimalError + 2e-6,
             qPrintable(QStringLiteral("%1 vs %2; minimum error %3 (%4, after %5)")
                            .arg(idleSeconds, 0, 'f', 8).arg(expected, 0, 'f', 8)
                            .arg(optimalError, 0, 'f', 8).arg(idle, queued)));
}

void DeviceStateTest::syncSearchStopsForBeltsFasterThanTheRobot()
{
    for (const char* model : {"Delta X 2", "Delta X 3"}) {
        Robot robot("auto", 115200, false);
        robot.SetRobotModel(model);
        QSignalSpy log(&robot, &Robot::Log);
        for (const char* line : kDeltaX2Preamble)
            robot.SendGcode(line);
        robot.SendGcode("SYNC (0, 5000, 0)");
        QElapsedTimer elapsed;
        elapsed.start();
        robot.SendGcode("G01 X0 Y0 Z-380 F200 SYNC");
        QVERIFY2(elapsed.elapsed() < 2000, model);
        QVERIFY2(log.last().at(1).toString().startsWith("G01"), model);
    }
}

void DeviceStateTest::deltaX2SyncDwellFollowsSignedVectorAndWaitsForArrival()
{
    using namespace Delta::Motion::X2;
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Robot robot("auto", 115200, false);
    robot.SetIDName("robot0");
    robot.SetRobotModel("Delta X 2");
    robot.OpenAtAddress(QString("127.0.0.1:%1").arg(server.serverPort()));
    QTRY_VERIFY(server.hasPendingConnections());
    auto* peer = server.nextPendingConnection();
    QVERIFY(robot.IsOpen());
    QSignalSpy replies(&robot, &Robot::receivedMsg);
    QSignalSpy log(&robot, &Robot::Log);
    robot.SendGcode("G04 P250 SYNC");
    QVERIFY(replies.last().at(1).toString().contains("error"));
    QVERIFY(log.isEmpty());

    FirmwareModel replica;
    for (const char* line : kDeltaX2Preamble) {
        robot.SendGcode(line);
        replica.applyLine(line);
    }
    robot.SendGcode("SYNC (70, -40, 10)");
    QCOMPARE(replies.last().at(1).toString(), QString("Ok"));
    replies.clear();
    robot.SendGcode("G04 P250 SYNC");
    QCOMPARE(log.size(), qsizetype(5));
    const QString sent = log.last().at(1).toString();
    QCOMPARE(sentPosition(sent), QVector3D(17.5, -10, -347.5));
    const auto timing = replica.previewLine(sent.toStdString());
    QCOMPARE(timing.status, MoveStatus::Moved);
    QVERIFY2(std::abs(timing.motionUs - 250000.0) < 12500.0,
             qPrintable(QString::number(timing.motionUs)));
    const auto remainingMs = (timing.motionUs - timing.okUs) / 1000.0;
    QVERIFY(remainingMs > 15.0);
    QElapsedTimer afterAck;
    afterAck.start();
    peer->write("Ok\n");
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 1000);
    QVERIFY(afterAck.elapsed() >= remainingMs - 5.0);
    QCOMPARE(replies.last().at(1).toString(), QString("Ok"));

    robot.SendGcode("SYNC (5000, 0, 0)");
    robot.SendGcode("G04 P250 SYNC");
    QCOMPARE(log.size(), qsizetype(5));
    QVERIFY(replies.last().at(1).toString().contains("error"));
}

void DeviceStateTest::inventoryRegistrationDoesNotConnectOrSelect()
{
    DeviceManager manager;
    QSignalSpy replies(&manager, &DeviceManager::DeviceResponded);
    manager.EnsureRegistered(DeviceManager::ROBOT, 4);
    manager.EnsureRegistered(DeviceManager::ROBOT, 4);
    manager.EnsureRegistered(DeviceManager::ROBOT, 20);
    QCOMPARE(manager.Robots.size(), 5);
    QCOMPARE(manager.SelectedRobotID, 0);
    for (auto* robot : manager.Robots) QVERIFY(!robot->IsOpen());
    QCOMPARE(replies.count(), 0);
}

void DeviceStateTest::removedDeviceDoesNotAcceptConnectOrCommands()
{
    DeviceManager manager;
    const auto slotsBefore = manager.Robots.size();
    QSignalSpy unavailable(&manager, &DeviceManager::DeviceNotAvailable);
    QSignalSpy info(&manager, &DeviceManager::GotDeviceInfo);
    manager.SetDeviceExcluded("robot0", true);
    manager.SetDeviceState("robot0", true, "auto");
    manager.SendGcode("robot", "G28");
    QCOMPARE(unavailable.size(), 3);
    for (const auto& rejection : unavailable)
        QCOMPARE(rejection.at(0).toString(), QString("robot0"));
    QCOMPARE(manager.Robots.size(), slotsBefore);
    for (auto* robot : manager.Robots)
        QVERIFY(!robot->IsOpen());
    QVERIFY(info.isEmpty());
    manager.SetDeviceExcluded("robot0", false);
    manager.EnsureRegistered(DeviceManager::ROBOT, 0);
    QCOMPARE(manager.Robots.size(), qMax<qsizetype>(slotsBefore, 1));
    QVERIFY(!manager.Robots.first()->IsOpen());
}

void DeviceStateTest::disconnectedQueryHasNoIoSideEffect()
{
    Device device(QStringLiteral("unused"), 115200, QString(), QString(), false);
    QCOMPARE(device.GetPort(), nullptr);

    std::vector<std::future<bool>> readers;
    for (int reader = 0; reader < 8; ++reader) {
        readers.push_back(std::async(std::launch::async, [&device]() {
            for (int iteration = 0; iteration < 1000; ++iteration) {
                if (device.IsOpen())
                    return false;
            }
            return true;
        }));
    }
    for (auto& reader : readers)
        QVERIFY(reader.get());

    QCOMPARE(device.GetPort(), nullptr);
}

void DeviceStateTest::encoderSnapshotIsThreadSafe()
{
    Encoder encoder(QStringLiteral("unused"), 115200, false);
    encoder.SetLinkedConveyor(2);
    encoder.ProcessResponse(QStringLiteral("encoder0"), QStringLiteral("P12.5"));

    QCOMPARE(encoder.LinkedConveyorId(), 2);
    QCOMPARE(encoder.CurrentPosition(), 12.5f);
}

void DeviceStateTest::conveyorPublishesParsedPosition()
{
    Conveyor conveyor(QStringLiteral("unused"), 115200, false);
    conveyor.SetIDName("conveyor2");
    QSignalSpy positionSpy(&conveyor, &Conveyor::GotEncoderPosition);
    conveyor.ProcessResponse(QStringLiteral("conveyor0"), QStringLiteral("P1:42.5"));

    QCOMPARE(conveyor.CurrentPosition(), 42.5f);
    QCOMPARE(positionSpy.size(), 1);
    QCOMPARE(positionSpy.first().at(0).toInt(), 2);
    QCOMPARE(positionSpy.first().at(1).toInt(), 0);
    QCOMPARE(positionSpy.first().at(2).toFloat(), 42.5f);
    conveyor.ProcessResponse("conveyor2", "Delta:Pause");
    conveyor.ProcessResponse("conveyor2", "P1:not-a-number");
    QCOMPARE(positionSpy.size(), 1);
    conveyor.ProcessResponse("conveyor2", "P0:42");
    QCOMPARE(positionSpy.size(), 2);
    QCOMPARE(positionSpy.last().at(1).toInt(), -1);
    QCOMPARE(positionSpy.last().at(2).toFloat(), 42.0f);
}

void DeviceStateTest::robotScanTriesSavedPortAlone()
{
#ifdef Q_OS_UNIX
    Robot robot("auto", 115200, false);
    SerialPeer saved, other;
    QVERIFY(!saved.path.isEmpty() && !other.path.isEmpty());
    QSignalSpy info(&robot, &Device::infoReady);
    robot.ScanSerialPaths({other.path, saved.path}, saved.path, 57600);
    saved.listen("Init\r\nNotYesDelta\r\nYes", "IsDelta");
    QTRY_VERIFY(!saved.commands.isEmpty());
    QVERIFY(!robot.IsOpen());
    // The parallel fallback must not even open the other port while the saved one is viable.
    QSerialPort untouched(other.path);
    QVERIFY(untouched.open(QIODevice::ReadWrite));
    saved.send("Delta\r\n");
    QTRY_VERIFY(robot.IsOpen());
    QCOMPARE(info.size(), 1);
    QCOMPARE(robot.GetSerialPortBaudrate(), 57600);
    QCOMPARE(SerialPorts::pathKey(robot.GetPort()->portName()), SerialPorts::pathKey(saved.path));
#else
    QSKIP("Pseudo terminals are required for this test.");
#endif
}

void DeviceStateTest::robotScanFallsBackAndRejectsAmbiguity()
{
#ifdef Q_OS_UNIX
    Robot robot("auto", 115200, false);
    QSignalSpy info(&robot, &Device::infoReady);
    SerialPeer stale, first, second;
    QVERIFY(!stale.path.isEmpty() && !first.path.isEmpty() && !second.path.isEmpty());
    robot.ScanSerialPaths({first.path, second.path, stale.path}, stale.path, 115200);
    stale.listen("NotYesDelta\n", "IsDelta");
    // Attach responders when the fallback opens. macOS returns EIO on PTY masters
    // with closed slaves, so start their read notifiers only after the first query.
    QTRY_VERIFY_WITH_TIMEOUT(stale.commands.size() >= 2, 600);
    QVERIFY(info.isEmpty());
    QTest::qWait(820);
    first.listen("YesDelta\n", "IsDelta");
    second.listen("YesDelta\n", "IsDelta");
    QTRY_COMPARE_WITH_TIMEOUT(info.size(), 1, 1500);
    QVERIFY(!robot.IsOpen());
    QVERIFY(info.last().first().toString().contains("Multiple"));
    QVERIFY(!first.commands.isEmpty() && !second.commands.isEmpty());

    SerialPeer replacement;
    QVERIFY(!replacement.path.isEmpty());
    robot.ScanSerialPaths({stale.path, replacement.path}, stale.path, 115200);
    QTest::qWait(850);
    replacement.listen("YesDelta\n", "IsDelta");
    QTRY_VERIFY_WITH_TIMEOUT(robot.IsOpen(), 1000);
    QCOMPARE(SerialPorts::pathKey(robot.GetPort()->portName()), SerialPorts::pathKey(replacement.path));
    robot.Disconnect();

    robot.ScanSerialPaths({stale.path}, stale.path, 115200);
    robot.Disconnect();
    const auto afterCancel = info.size();
    stale.send("YesDelta\n");
    QTest::qWait(100);
    QCOMPARE(info.size(), afterCancel);
    QVERIFY(!robot.IsOpen());
#else
    QSKIP("Pseudo terminals are required for this test.");
#endif
}

void DeviceStateTest::conveyorScanRequiresExactReplyAndAdoptsThePort()
{
#ifdef Q_OS_UNIX
    SerialPeer unrelated;
    SerialPeer xConveyor;
    QVERIFY(!unrelated.path.isEmpty());
    QVERIFY(!xConveyor.path.isEmpty());

    Conveyor conveyor("auto", 115200, false);
    conveyor.SetIDName("conveyor2");
    QSignalSpy finished(&conveyor, &Conveyor::SerialScanFinished);
    QSignalSpy info(&conveyor, &Device::infoReady);
    QSignalSpy reports(&conveyor, &Conveyor::GotEncoderPosition);
    conveyor.ScanSerialPaths({unrelated.path, xConveyor.path});
    unrelated.listen("Ok\r\nNotYesXConveyor\r\n");
    xConveyor.listen("Booting\r\nP0:0.00\r\nYesX");
    QTRY_VERIFY(!xConveyor.commands.isEmpty());
    QCOMPARE(xConveyor.commands.first(), QByteArray("IsXConveyor"));
    xConveyor.send("Conveyor\r\n");

    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 1800);
    QCOMPARE(finished.first().at(0).toString(), QString("conveyor2"));
    QVERIFY(finished.first().at(1).toString().isEmpty());
    QVERIFY(conveyor.IsOpen());
    QCOMPARE(conveyor.GetSerialPortBaudrate(), 115200);
    QCOMPARE(info.size(), 1);
    xConveyor.send("P0:12.40\r\n");
    QTRY_COMPARE(reports.size(), 1);
    QCOMPARE(reports.first().at(2).toFloat(), 12.4f);
    for (const auto& command : unrelated.commands)
        QCOMPARE(command, QByteArray("IsXConveyor"));
#else
    QSKIP("Pseudo terminals are required for this test.");
#endif
}

void DeviceStateTest::conveyorScanHandlesAmbiguityPreferenceAndCancel()
{
#ifdef Q_OS_UNIX
    Conveyor conveyor("auto", 115200, false);
    conveyor.SetIDName("conveyor0");
    QSignalSpy finished(&conveyor, &Conveyor::SerialScanFinished);
    {
        SerialPeer first;
        SerialPeer second;
        QVERIFY(!first.path.isEmpty());
        QVERIFY(!second.path.isEmpty());
        conveyor.ScanSerialPaths({first.path, second.path});
        first.listen("YesXConveyor\n");
        second.listen("YesXConveyor\n");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 1400);
        QVERIFY(!finished.first().at(1).toString().isEmpty());
        QVERIFY(!conveyor.IsOpen());
    }
    {
        SerialPeer first;
        SerialPeer preferred;
        QVERIFY(!first.path.isEmpty());
        QVERIFY(!preferred.path.isEmpty());
        conveyor.ScanSerialPaths({first.path, preferred.path}, preferred.path);
        first.listen("YesXConveyor\n");
        preferred.listen("YesXConveyor\n");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 1400);
        QVERIFY(finished.last().at(1).toString().isEmpty());
        QVERIFY(conveyor.IsOpen());
        QVERIFY(preferred.commands.contains("IsXConveyor"));
        QCOMPARE(SerialPorts::pathKey(conveyor.GetPort()->portName()), SerialPorts::pathKey(preferred.path));
        conveyor.Disconnect();
    }
    {
        SerialPeer silent;
        QVERIFY(!silent.path.isEmpty());
        conveyor.ScanSerialPaths({silent.path});
        silent.listen({});
        QTimer::singleShot(40, &conveyor, &Conveyor::CancelSerialScan);
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 3, 600);
        QVERIFY(!finished.last().at(1).toString().isEmpty());
        QVERIFY(!conveyor.IsOpen());
    }
#else
    QSKIP("Pseudo terminals are required for this test.");
#endif
}

void DeviceStateTest::disconnectedEncoderDoesNotPublishCachedSample()
{
    DeviceManager manager;
    QSignalSpy samples(&manager, &DeviceManager::GotEncoderPosition);
    QSignalSpy unavailable(&manager, &DeviceManager::DeviceNotAvailable);
    QSignalSpy invalidated(&manager, &DeviceManager::EncoderUnavailable);
    auto* encoder = manager.Encoders.at(0);
    QMetaObject::invokeMethod(encoder, [encoder] { encoder->ProcessResponse("encoder0", "P12.5"); },
                              Qt::BlockingQueuedConnection);
    QTRY_COMPARE(samples.size(), 1);
    samples.clear();
    manager.SendGcode("encoder0", "M317");
    QCOMPARE(unavailable.size(), 1);
    QCOMPARE(invalidated.size(), 1);
    QCOMPARE(samples.size(), 0);
    manager.SetEncoderLinkedConveyor(0, 1);
    manager.SendGcode("conveyor1", "M422 C1");
    QCOMPARE(unavailable.at(1).at(0).toString(), QString("conveyor1"));
    QCOMPARE(invalidated.last().at(0).toInt(), 0);
    QCOMPARE(samples.size(), 0);
}

void DeviceStateTest::sameChannelOnTwoConveyorsDoesNotMixSamples()
{
    DeviceManager manager;
    manager.SetEncoderLinkedConveyor(0, 1, 1);
    manager.SetEncoderLinkedConveyor(1, 0, 1);
    QSignalSpy samples(&manager, &DeviceManager::GotEncoderPosition);
    for (int id = 0; id < 2; ++id) {
        auto* conveyor = manager.Conveyors.at(id);
        QMetaObject::invokeMethod(conveyor, [conveyor, id] {
            conveyor->ProcessResponse(QString("conveyor%1").arg(id), QString("P1:%1").arg(10 + id));
        }, Qt::BlockingQueuedConnection);
    }
    QTRY_COMPARE(samples.size(), 2);
    QCOMPARE(samples.at(0).at(0).toInt(), 1);
    QCOMPARE(samples.at(0).at(1).toFloat(), 10.0f);
    QCOMPARE(samples.at(1).at(0).toInt(), 0);
    QCOMPARE(samples.at(1).at(1).toFloat(), 11.0f);
}

void DeviceStateTest::builtInEncoderStaysSeparateFromHubChannelOne()
{
    DeviceManager manager;
    manager.SetEncoderLinkedConveyor(2, 0, 0);
    manager.SetEncoderLinkedConveyor(0, 0, 1);
    QSignalSpy samples(&manager, &DeviceManager::GotEncoderPosition);
    auto* conveyor = manager.Conveyors.at(0);
    QMetaObject::invokeMethod(conveyor, [conveyor] {
        conveyor->ProcessResponse("conveyor0", "P0:14.25");
        conveyor->ProcessResponse("conveyor0", "P1:15.5");
    }, Qt::BlockingQueuedConnection);
    QTRY_COMPARE(samples.size(), 2);
    QCOMPARE(samples.at(0).at(0).toInt(), 2);
    QCOMPARE(samples.at(0).at(1).toFloat(), 14.25f);
    QCOMPARE(samples.at(1).at(0).toInt(), 0);
    QCOMPARE(samples.at(1).at(1).toFloat(), 15.5f);
}

void DeviceStateTest::tcpPeerLossPublishesClosedAndReconnectClearsPartialLine()
{
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const auto address = QString("127.0.0.1:%1").arg(server.serverPort());
    DeviceManager manager;
    QSignalSpy info(&manager, &DeviceManager::GotDeviceInfo);
    QSignalSpy unavailable(&manager, &DeviceManager::DeviceNotAvailable);
    QSignalSpy replies(&manager, &DeviceManager::DeviceResponded);
    manager.SetDeviceState("device0", true, address);
    QTRY_VERIFY(server.hasPendingConnections());
    auto* peer = server.nextPendingConnection();
    QTRY_VERIFY(manager.Devices.at(0)->IsOpen());
    peer->write("OldLine\nstale");
    QTRY_COMPARE(replies.size(), 1);
    peer->disconnectFromHost();
    QTRY_COMPARE(unavailable.size(), 1);
    QTRY_COMPARE(info.size(), 2);
    QVERIFY(!manager.Devices.at(0)->IsOpen());
    QCOMPARE(QJsonDocument::fromJson(info.last().at(0).toByteArray()).object().value("state").toString(),
             QString("close"));
    manager.SetDeviceState("device0", true, address);
    QTRY_VERIFY(server.hasPendingConnections());
    server.nextPendingConnection()->write("Ok\n");
    QTRY_COMPARE(replies.size(), 2);
    QCOMPARE(replies.last().at(1).toString(), QString("Ok"));
}

void DeviceStateTest::oversizedPartialReplyClosesTransportAndReconnectsCleanly()
{
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const auto address = QString("127.0.0.1:%1").arg(server.serverPort());
    Device device("", 115200, "", "", false);
    QSignalSpy closed(&device, &Device::transportClosed);
    QSignalSpy lines(&device, &Device::receivedMsg);
    device.OpenAtAddress(address);
    QTRY_VERIFY(server.hasPendingConnections());
    auto* peer = server.nextPendingConnection();
    const QByteArray halfLine(32 * 1024, 'x');
    peer->write(halfLine + halfLine + "\n");
    QTRY_COMPARE(lines.size(), 1);
    QCOMPARE(lines.at(0).at(1).toString().size(), 64 * 1024);
    peer->write("ready\r\n" + halfLine);
    QTRY_COMPARE(lines.size(), 2);
    QCOMPARE(lines.last().at(1).toString(), QString("ready"));
    peer->write(halfLine + "x");
    QTRY_COMPARE(closed.size(), 1);
    QVERIFY(!device.IsOpen());
    QCOMPARE(lines.size(), 2);
    device.OpenAtAddress(address);
    QTRY_VERIFY(server.hasPendingConnections());
    server.nextPendingConnection()->write("Ok\n");
    QTRY_COMPARE(lines.size(), 3);
    QCOMPARE(lines.last().at(1).toString(), QString("Ok"));
}

void DeviceStateTest::serialBaudrateReachesEachDeviceType()
{
    DeviceManager manager;
    QSignalSpy info(&manager, &DeviceManager::GotDeviceInfo);
    const QList<Device*> devices{manager.Robots.at(0), manager.Conveyors.at(0), manager.Encoders.at(0),
                                 manager.Sliders.at(0), manager.Devices.at(0)};
    const QStringList names{"robot0", "conveyor0", "encoder0", "slider0", "device0"};
    for (int i = 0; i < names.size(); ++i) {
        manager.SetDeviceState(names.at(i), true, "DeltaXAbsentTestPort", 230400);
        QTRY_COMPARE(info.size(), i + 1);
        auto* device = devices.at(i);
        QCOMPARE(device->GetSerialPortBaudrate(), 230400);
        qint32 actualBaudrate = 0;
        QMetaObject::invokeMethod(device, [device, &actualBaudrate] {
            if (device->GetPort())
                actualBaudrate = device->GetPort()->baudRate();
        }, Qt::BlockingQueuedConnection);
        QCOMPARE(actualBaudrate, 230400);
    }
}

QTEST_MAIN(DeviceStateTest)
#include "tst_device_state.moc"
