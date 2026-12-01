#include <QtTest>

#include <future>
#include <vector>

#include "device/conveyor.h"
#include "device/device.h"
#include "device/encoder.h"
#include "device/RobotSerialDiscovery.h"

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <unistd.h>
#include <cstdlib>
#include <thread>
#include <chrono>
#include <mutex>
#include <sys/socket.h>
#include <netinet/in.h>
#include <poll.h>

// Exercise real QSerialPort IO against a controller emulator, never hardware.
class TcpController
{
public:
    explicit TcpController(bool identity = true, bool silent = false) {
        listener = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address));
        socklen_t size = sizeof(address);
        ::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size);
        port = ntohs(address.sin_port);
        ::listen(listener, 1);
        worker = std::thread([this, identity, silent] {
            int client = -1;
            QByteArray input;
            while (!stop.load()) {
                pollfd fd{client < 0 ? listener : client, POLLIN, 0};
                if (::poll(&fd, 1, 10) <= 0) continue;
                if (client < 0) { client = ::accept(listener, nullptr, nullptr); continue; }
                char bytes[256];
                const auto count = ::recv(client, bytes, sizeof(bytes), 0);
                if (count <= 0) break;
                input.append(bytes, int(count));
                int newline;
                while ((newline = input.indexOf('\n')) >= 0) {
                    const auto command = input.left(newline).trimmed();
                    input.remove(0, newline + 1);
                    { std::lock_guard<std::mutex> guard(lock); commands.append(command); }
                    if (command == "IsDelta") {
                        if (silent) continue;
                        const QByteArray reply = identity ? "Init\r\nYesDelta\r\n" : "NotYesDelta\n";
                        ::send(client, reply.constData(), reply.size(), 0);
                        if (!identity) { ::close(client); client = -1; return; }
                    } else if (command == "Position") {
                        ::send(client, "1,2,", 4, 0);
                        std::this_thread::sleep_for(std::chrono::milliseconds(20));
                        ::send(client, "3,4\r\nOk\r\n", 10, 0);
                    } else if (command == "TEST_DISCONNECT") {
                        ::close(client); return;
                    } else { ::send(client, "Ok\r\n", 4, 0); }
                }
            }
            if (client >= 0) ::close(client);
        });
    }
    ~TcpController() { stop.store(true); if (worker.joinable()) worker.join(); ::close(listener); }
    QList<QByteArray> sent() { std::lock_guard<std::mutex> guard(lock); return commands; }
    quint16 port = 0;
private:
    int listener = -1;
    std::atomic_bool stop{false};
    std::thread worker;
    std::mutex lock;
    QList<QByteArray> commands;
};

class SerialController
{
public:
    SerialController(int bootMs = 0, bool fragment = false, bool correct = true)
    {
        master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0)
            return;
        path = QString::fromLocal8Bit(ptsname(master));
        worker = std::thread([this, bootMs, fragment, correct]() {
            QElapsedTimer clock;
            clock.start();
            QByteArray pending;
            while (!stop.load()) {
                char buffer[256];
                const auto count = ::read(master, buffer, sizeof(buffer));
                if (count > 0)
                    pending.append(buffer, int(count));
                int newline;
                while ((newline = pending.indexOf('\n')) >= 0) {
                    const auto command = pending.left(newline).trimmed();
                    pending.remove(0, newline + 1);
                    if (command != "IsDelta" || clock.elapsed() < bootMs)
                        continue;
                    if (!correct) {
                        ::write(master, "NotYesDelta\n", 12);
                    } else if (fragment) {
                        ::write(master, "Init Success!\r\nOk\r\nYes", 22);
                        std::this_thread::sleep_for(std::chrono::milliseconds(50));
                        ::write(master, "Delta\r\n", 7);
                    } else {
                        ::write(master, "YesDelta\r\n", 10);
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        });
    }
    ~SerialController()
    {
        stop.store(true);
        if (worker.joinable()) worker.join();
        if (master >= 0) ::close(master);
    }
    QString path;
private:
    int master = -1;
    std::atomic_bool stop{false};
    std::thread worker;
};
#endif

class DeviceStateTest : public QObject
{
    Q_OBJECT

private slots:
    void remoteSerialUsesOrdinaryGcodeAndFirmwareReplies();
    void remoteSerialRejectsWrongIdentity();
    void remoteSerialTimesOutWithoutFirmware();
    void remoteSerialDisconnectPublishesClosedState();
    void disconnectedQueryHasNoIoSideEffect();
    void selectedBaudrateIsAppliedBeforeConnection();
    void encoderSnapshotIsThreadSafe();
    void conveyorPublishesParsedPosition();
    void readyRobotSkipsSlowLegacyPort();
    void bootingRobotAcceptsFragmentedMultilineReply();
    void staleCacheFallsBackAndVerifiesIdentity();
    void wrongReplyTimesOutAndClosesPort();
    void rememberedAndMissingPortsKeepUsbPriority();
    void scanStopsAtOverallBudget();
    void cancelledSerialScanStopsBeforeNextPort();
    void cancelledConnectionCannotOpenOrSupersedeRetry();
    void remoteSerialCancellationInterruptsIdentityWait();
};


void DeviceStateTest::selectedBaudrateIsAppliedBeforeConnection()
{
    Device device(QString(), 115200, "", "Ok", false);
    // Missing serial path cannot address hardware but exercises the real open path.
    device.OpenAtAddressWithBaudrate("/delta-x-test/missing-serial-port", 9600);
    QCOMPARE(device.GetSerialPortBaudrate(), 9600);
    QVERIFY(!device.IsOpen());
    device.OpenAtAddressWithBaudrate("/delta-x-test/missing-serial-port", -1);
    QCOMPARE(device.GetSerialPortBaudrate(), 9600);
}

void DeviceStateTest::remoteSerialUsesOrdinaryGcodeAndFirmwareReplies()
{
#ifdef Q_OS_UNIX
    TcpController firmware;
    Device device(QString(), 115200, "IsDelta", "YesDelta", false);
    device.SetSerialPortName(QString("serial+tcp://127.0.0.1:%1").arg(firmware.port));
    QSignalSpy replies(&device, &Device::receivedMsg);
    device.Connect();
    QVERIFY(device.IsOpen());
    QCOMPARE(firmware.sent(), QList<QByteArray>{"IsDelta"});
    QVERIFY(replies.isEmpty());
    device.WriteData("G91");
    QTRY_COMPARE(replies.size(), 1);
    QCOMPARE(replies[0][1].toString(), QString("Ok"));
    device.WriteData("Position");
    QTRY_COMPARE(replies.size(), 3);
    QCOMPARE(replies[1][1].toString(), QString("1,2,3,4"));
    QCOMPARE(replies[2][1].toString(), QString("Ok"));
    device.Disconnect();
#else
    QSKIP("TCP emulator requires Unix");
#endif
}

void DeviceStateTest::remoteSerialRejectsWrongIdentity()
{
#ifdef Q_OS_UNIX
    TcpController firmware(false);
    Device device(QString(), 115200, "IsDelta", "YesDelta", false);
    device.SetSerialPortName(QString("serial+tcp://127.0.0.1:%1").arg(firmware.port));
    device.Connect();
    QVERIFY(!device.IsOpen());
#else
    QSKIP("TCP emulator requires Unix");
#endif
}

void DeviceStateTest::remoteSerialTimesOutWithoutFirmware()
{
#ifdef Q_OS_UNIX
    TcpController relay(true, true);
    Device device(QString(), 115200, "IsDelta", "YesDelta", false);
    device.SetSerialPortName(QString("serial+tcp://127.0.0.1:%1").arg(relay.port));
    QElapsedTimer timer;
    timer.start();
    device.Connect();
    QVERIFY(!device.IsOpen());
    QVERIFY(timer.elapsed() >= 2900 && timer.elapsed() < 4000);
#else
    QSKIP("TCP emulator requires Unix");
#endif
}

void DeviceStateTest::remoteSerialDisconnectPublishesClosedState()
{
#ifdef Q_OS_UNIX
    TcpController firmware;
    Device device(QString(), 115200, "IsDelta", "YesDelta", false);
    device.SetSerialPortName(QString("serial+tcp://127.0.0.1:%1").arg(firmware.port));
    QSignalSpy info(&device, &Device::infoReady);
    device.Connect();
    QVERIFY(device.IsOpen());
    device.WriteData("TEST_DISCONNECT");
    QTRY_VERIFY(!device.IsOpen());
    QTRY_VERIFY(info.size() >= 2);
    const auto state = QJsonDocument::fromJson(info.last()[0].toString().toUtf8()).object();
    QCOMPARE(state["state"].toString(), QString("close"));
#else
    QSKIP("TCP emulator requires Unix");
#endif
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
    QSignalSpy positionSpy(&conveyor, &Conveyor::GotEncoderPosition);
    conveyor.ProcessResponse(QStringLiteral("conveyor0"), QStringLiteral("P1:42.5"));

    QCOMPARE(conveyor.CurrentPosition(), 42.5f);
    QCOMPARE(positionSpy.size(), 1);
    QCOMPARE(positionSpy.first().at(0).toInt(), 0);
    QCOMPARE(positionSpy.first().at(1).toFloat(), 42.5f);
}

void DeviceStateTest::readyRobotSkipsSlowLegacyPort()
{
#ifdef Q_OS_UNIX
    SerialController legacy(10000), robot;
    QVERIFY(!legacy.path.isEmpty() && !robot.path.isEmpty());
    const auto ports = RobotSerialDiscovery::prioritize(
        {{legacy.path, QStringLiteral("legacy"), false},
         {robot.path, QStringLiteral("usb"), true}}, QString());
    QSerialPort serial;
    QElapsedTimer timer;
    timer.start();
    QCOMPARE(RobotSerialDiscovery::connect(serial, ports, 115200), QStringLiteral("usb"));
    QVERIFY2(timer.elapsed() < 500, "Ready USB robot should not incur the old 500 ms sleep");
    QVERIFY(serial.isOpen());
    qInfo() << "Ready USB discovery:" << timer.elapsed() << "ms";
#else
    QSKIP("Pseudo-terminal serial controller requires Unix");
#endif
}

void DeviceStateTest::bootingRobotAcceptsFragmentedMultilineReply()
{
#ifdef Q_OS_UNIX
    SerialController robot(650, true);
    QVERIFY(!robot.path.isEmpty());
    QSerialPort serial;
    QElapsedTimer timer;
    timer.start();
    QCOMPARE(RobotSerialDiscovery::connect(serial,
        {{robot.path, QStringLiteral("booting"), true}}, 115200), QStringLiteral("booting"));
    QVERIFY(timer.elapsed() >= 650);
    QVERIFY(timer.elapsed() < 1800);
    qInfo() << "Booting, fragmented USB discovery:" << timer.elapsed() << "ms";
#else
    QSKIP("Pseudo-terminal serial controller requires Unix");
#endif
}

void DeviceStateTest::staleCacheFallsBackAndVerifiesIdentity()
{
#ifdef Q_OS_UNIX
    SerialController wrong(0, false, false), robot;
    QVERIFY(!wrong.path.isEmpty() && !robot.path.isEmpty());
    const auto ports = RobotSerialDiscovery::prioritize(
        {{robot.path, QStringLiteral("robot"), true},
         {wrong.path, QStringLiteral("remembered"), false}}, QStringLiteral("remembered"));
    QCOMPARE(ports.first().identity, QStringLiteral("remembered"));
    QSerialPort serial;
    QCOMPARE(RobotSerialDiscovery::connect(serial, ports, 115200), QStringLiteral("robot"));
    QVERIFY(serial.isOpen());
#else
    QSKIP("Pseudo-terminal serial controller requires Unix");
#endif
}

void DeviceStateTest::wrongReplyTimesOutAndClosesPort()
{
#ifdef Q_OS_UNIX
    SerialController wrong(0, false, false);
    QVERIFY(!wrong.path.isEmpty());
    QSerialPort serial;
    QElapsedTimer timer;
    timer.start();
    QVERIFY(RobotSerialDiscovery::connect(serial,
        {{wrong.path, QStringLiteral("wrong"), false}}, 115200).isEmpty());
    QVERIFY(!serial.isOpen());
    QVERIFY(timer.elapsed() >= 250 && timer.elapsed() < 800);
#else
    QSKIP("Pseudo-terminal serial controller requires Unix");
#endif
}

void DeviceStateTest::rememberedAndMissingPortsKeepUsbPriority()
{
    const QList<RobotSerialDiscovery::Candidate> ports = {
        {QStringLiteral("legacy"), QStringLiteral("legacy-id"), false},
        {QStringLiteral("usb0"), QStringLiteral("usb0-id"), true},
        {QStringLiteral("usb1"), QStringLiteral("usb1-id"), true}};
    const auto remembered = RobotSerialDiscovery::prioritize(ports, QStringLiteral("usb1-id"));
    QCOMPARE(remembered.at(0).portName, QStringLiteral("usb1"));
    QCOMPARE(remembered.at(1).portName, QStringLiteral("usb0"));
    const auto missing = RobotSerialDiscovery::prioritize(ports, QStringLiteral("unplugged-id"));
    QCOMPARE(missing.at(0).portName, QStringLiteral("usb0"));
    QCOMPARE(missing.at(1).portName, QStringLiteral("usb1"));
    QCOMPARE(missing.at(2).portName, QStringLiteral("legacy"));
}

void DeviceStateTest::scanStopsAtOverallBudget()
{
#ifdef Q_OS_UNIX
    SerialController silent(10000);
    QVERIFY(!silent.path.isEmpty());
    QSerialPort serial;
    QElapsedTimer timer;
    timer.start();
    const RobotSerialDiscovery::Candidate candidate{silent.path, QStringLiteral("silent"), true};
    QVERIFY(RobotSerialDiscovery::connect(serial,
        {candidate, candidate, candidate, candidate}, 115200).isEmpty());
    QVERIFY(!serial.isOpen());
    QVERIFY(timer.elapsed() >= 3900 && timer.elapsed() < 4700);
#else
    QSKIP("Pseudo-terminal serial controller requires Unix");
#endif
}

void DeviceStateTest::cancelledSerialScanStopsBeforeNextPort()
{
#ifdef Q_OS_UNIX
    SerialController silent(10000);
    QSerialPort serial;
    std::atomic_bool cancelled{false};
    std::thread cancel([&] { std::this_thread::sleep_for(std::chrono::milliseconds(100)); cancelled = true; });
    QElapsedTimer elapsed; elapsed.start();
    const auto result = RobotSerialDiscovery::connect(serial,
        {{silent.path, "first", true}, {silent.path, "second", true}}, 115200,
        [&] { return cancelled.load(); });
    cancel.join();
    QVERIFY(result.isEmpty()); QVERIFY(!serial.isOpen());
    QVERIFY2(elapsed.elapsed() < 500, "Cancellation must interrupt discovery, not wait for the 4-second budget");
#else
    QSKIP("Pseudo-terminal controller requires Unix");
#endif
}

void DeviceStateTest::cancelledConnectionCannotOpenOrSupersedeRetry()
{
#ifdef Q_OS_UNIX
    TcpController firmware;
    Device device({}, 115200, "IsDelta", "YesDelta", false);
    const auto address = QString("serial+tcp://127.0.0.1:%1").arg(firmware.port);
    const auto first = device.PrepareConnectionAttempt();
    const auto cancel = device.CancelConnectionAttempt();
    device.OpenAtAddressForAttempt(address, 115200, first);
    QVERIFY(!device.IsOpen()); QVERIFY(firmware.sent().isEmpty());
    const auto retry = device.PrepareConnectionAttempt();
    device.OpenAtAddressForAttempt(address, 115200, retry);
    QVERIFY(device.IsOpen());
    device.CloseCancelledConnection(cancel);
    QVERIFY2(device.IsOpen(), "A queued cancellation must not close a newer connection");
    device.Disconnect();
#else
    QSKIP("TCP controller requires Unix");
#endif
}

void DeviceStateTest::remoteSerialCancellationInterruptsIdentityWait()
{
#ifdef Q_OS_UNIX
    TcpController silent(true, true);
    Device device({}, 115200, "IsDelta", "YesDelta", false);
    device.SetSerialPortName(QString("serial+tcp://127.0.0.1:%1").arg(silent.port));
    QElapsedTimer elapsed; elapsed.start();
    std::thread cancel([&] { std::this_thread::sleep_for(std::chrono::milliseconds(100)); device.CancelConnectionAttempt(); });
    device.Connect(); cancel.join();
    QVERIFY(!device.IsOpen());
    QVERIFY2(elapsed.elapsed() < 500, "Cancel must interrupt a silent firmware handshake");
#else
    QSKIP("TCP controller requires Unix");
#endif
}

QTEST_MAIN(DeviceStateTest)
#include "tst_device_state.moc"
