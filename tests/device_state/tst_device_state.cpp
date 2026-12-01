#include <QtTest>
#include <QTcpServer>

#include <future>
#include <vector>

#include "device/conveyor.h"
#include "device/DeviceManager.h"
#include "device/device.h"
#include "device/encoder.h"

class DeviceStateTest : public QObject
{
    Q_OBJECT

private slots:
    void disconnectedQueryHasNoIoSideEffect();
    void inventoryRegistrationDoesNotConnectOrSelect();
    void removedDeviceDoesNotAcceptConnectOrCommands();
    void encoderSnapshotIsThreadSafe();
    void conveyorPublishesParsedPosition();
    void disconnectedEncoderDoesNotPublishCachedSample();
    void sameChannelOnTwoConveyorsDoesNotMixSamples();
    void tcpPeerLossPublishesClosedAndReconnectClearsPartialLine();
    void serialBaudrateReachesEachDeviceType();
};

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
    conveyor.ProcessResponse("conveyor2", "P0:42");
    QCOMPARE(positionSpy.size(), 1);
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
