#include "DeviceManager.h"

DeviceManager::DeviceManager(QString project) : ProjectName(std::move(project))
{
    for (int var = 0; var < 3; ++var) {
        AddRobot("auto");
        AddConveyor("auto");
        AddEncoder("auto");
        AddSlider("auto");
        AddDevice("auto");
    }
}

DeviceManager::~DeviceManager()
{
    for (int i = 0; i < Robots.count(); i++)
    {
        Robot* obj = Robots.at(i);
        QMetaObject::invokeMethod(obj, "Disconnect", Qt::BlockingQueuedConnection);
        // Read the thread first: once deleteLater is queued, the worker
        // thread may destroy obj before this thread touches it again.
        QThread* th = obj->thread();
        QMetaObject::invokeMethod(obj, "deleteLater", Qt::QueuedConnection);
        th->quit();
        th->wait();
        // Thread object was created with parent=this; it will be deleted with DeviceManager
    }

    for (int i = 0; i < Sliders.count(); i++)
    {
        Slider* obj = Sliders.at(i);
        QMetaObject::invokeMethod(obj, "Disconnect", Qt::BlockingQueuedConnection);
        // Read the thread first: once deleteLater is queued, the worker
        // thread may destroy obj before this thread touches it again.
        QThread* th = obj->thread();
        QMetaObject::invokeMethod(obj, "deleteLater", Qt::QueuedConnection);
        th->quit();
        th->wait();
    }

    for (int i = 0; i < Conveyors.count(); i++)
    {
        Conveyor* obj = Conveyors.at(i);
        QMetaObject::invokeMethod(obj, [obj] {
            obj->CancelSerialScan();
            obj->Disconnect();
        }, Qt::BlockingQueuedConnection);
        // Read the thread first: once deleteLater is queued, the worker
        // thread may destroy obj before this thread touches it again.
        QThread* th = obj->thread();
        QMetaObject::invokeMethod(obj, "deleteLater", Qt::QueuedConnection);
        th->quit();
        th->wait();
    }

    for (int i = 0; i < Encoders.count(); i++)
    {
        Encoder* obj = Encoders.at(i);
        QMetaObject::invokeMethod(obj, "Disconnect", Qt::BlockingQueuedConnection);
        // Read the thread first: once deleteLater is queued, the worker
        // thread may destroy obj before this thread touches it again.
        QThread* th = obj->thread();
        QMetaObject::invokeMethod(obj, "deleteLater", Qt::QueuedConnection);
        th->quit();
        th->wait();
    }
    for (int i = 0; i < Devices.count(); i++)
    {
        Device* obj = Devices.at(i);
        QMetaObject::invokeMethod(obj, "Disconnect", Qt::BlockingQueuedConnection);
        // Read the thread first: once deleteLater is queued, the worker
        // thread may destroy obj before this thread touches it again.
        QThread* th = obj->thread();
        QMetaObject::invokeMethod(obj, "deleteLater", Qt::QueuedConnection);
        th->quit();
        th->wait();
    }
}

void DeviceManager::SetDeviceExcluded(const QString& device, bool excluded)
{
    if (excluded) {
        m_excludedDevices.insert(device);
        // Also invalidate dependent encoder readings, without sending hardware commands.
        reportUnavailable(device, tr("Device was removed from the project"));
    } else {
        m_excludedDevices.remove(device);
    }
}

void DeviceManager::EnsureRegistered(int type, int id)
{
    if (id < 0 || id >= 20)
        return;
    switch (type) {
    case ROBOT: while (Robots.size() <= id) AddRobot("auto"); break;
    case CONVEYOR: while (Conveyors.size() <= id) AddConveyor("auto"); break;
    case ENCODER: while (Encoders.size() <= id) AddEncoder("auto"); break;
    case SLIDER: while (Sliders.size() <= id) AddSlider("auto"); break;
    case DEVICE: while (Devices.size() <= id) AddDevice("auto"); break;
    }
}

void DeviceManager::SetSelectedDevice(int deviceType, int id)
{
    id = qMax(0, id);
    switch (deviceType) {
    case ROBOT: SelectedRobotID = id; break;
    case CONVEYOR: SelectedConveyorID = id; break;
    case ENCODER: SelectedEncoderID = id; break;
    case SLIDER: SelectedSliderID = id; break;
    case DEVICE: SelectedDeviceID = id; break;
    default: break;
    }
}

void DeviceManager::SetRobotModel(int id, QString model)
{
    if (id < 0 || id >= Robots.size())
        return;
    Robot* robot = Robots.at(id);
    QMetaObject::invokeMethod(robot, [robot, model]() {
        robot->SetRobotModel(model);
    }, Qt::QueuedConnection);
}

void DeviceManager::SetEncoderLinkedConveyor(int encoderId, int conveyorId, int channel)
{
    if (encoderId < 0 || encoderId >= Encoders.size())
        return;
    auto* encoder = Encoders.at(encoderId);
    const int channelIndex = channel >= 0 ? channel - 1 : encoderId;
    if (encoder->LinkedConveyorId() != conveyorId ||
        (conveyorId >= 0 && m_encoderChannels.value(encoderId, encoderId) != channelIndex)) {
        encoder->SetLinkedConveyor(conveyorId);
        if (conveyorId >= 0)
            m_encoderChannels.insert(encoderId, channelIndex);
        else
            m_encoderChannels.remove(encoderId);
        emit EncoderUnavailable(encoderId);
    }
}

void DeviceManager::wireTransport(Device* device)
{
    connect(device, &Device::receivedMsg, this, &DeviceManager::DeviceResponded);
    connect(device, &Device::infoReady, this, &DeviceManager::GotDeviceInfo);
    connect(device, &Device::transportClosed, this, &DeviceManager::reportUnavailable);
}

void DeviceManager::reportUnavailable(const QString& device, const QString& reason)
{
    emit DeviceNotAvailable(device, reason);
    for (int id = 0; id < Encoders.size(); ++id) {
        const int source = Encoders.at(id)->LinkedConveyorId();
        const auto transport = source < 0 ? QStringLiteral("encoder%1").arg(id)
                                          : QStringLiteral("conveyor%1").arg(source);
        if (device == transport || device == QStringLiteral("encoder%1").arg(id))
            emit EncoderUnavailable(id);
    }
}

void DeviceManager::AddRobot(QString address="auto")
{
//    qDebug() << "Add robot";
    Robot* robot = new Robot(address, 115200, false);
    robot->ProjectName = ProjectName;
    robot->SetIDName(QString("robot") + QString::number(Robots.count()));
    Robots.append(robot);
    QThread* robotThread = new QThread(this);
    robot->moveToThread(robotThread);

    connect(robotThread, SIGNAL(started()), robot, SLOT(Run()));
    wireTransport(robot);
    connect(robot, &Robot::Log, this, &DeviceManager::Log);

    robotThread->start();
}

void DeviceManager::AddConveyor(QString address="auto")
{
//    qDebug() << "Add Conveyor";
    Conveyor* conveyor = new Conveyor(address, 115200, false);
    conveyor->ProjectName = ProjectName;
    conveyor->SetIDName(QString("conveyor") + QString::number(Conveyors.count()));
    Conveyors.append(conveyor);

    QThread* conveyorThread = new QThread(this);
    conveyor->moveToThread(conveyorThread);

    connect(conveyorThread, SIGNAL(started()), conveyor, SLOT(Run()));
    wireTransport(conveyor);
    connect(conveyor, &Conveyor::SerialScanFinished, this, &DeviceManager::ConveyorScanFinished);
    connect(conveyor, &Conveyor::GotEncoderPosition, this,
            [this](int conveyorId, int channel, float value) {
        if (m_excludedDevices.contains(QStringLiteral("conveyor%1").arg(conveyorId)))
            return;
        for (auto it = m_encoderChannels.cbegin(); it != m_encoderChannels.cend(); ++it) {
            if (it.value() == channel && Encoders.at(it.key())->LinkedConveyorId() == conveyorId &&
                !m_excludedDevices.contains(QStringLiteral("encoder%1").arg(it.key())))
                emit GotEncoderPosition(it.key(), value);
        }
    });

    conveyorThread->start();
}

void DeviceManager::AddEncoder(QString address = "auto")
{
//    qDebug() << "Add Encoder";
    Encoder* encoder = new Encoder(address, 115200, false);
    encoder->ProjectName = ProjectName;
    encoder->SetIDName(QString("encoder") + QString::number(Encoders.count()));
    Encoders.append(encoder);

    QThread* encoderThread = new QThread(this);
    encoder->moveToThread(encoderThread);

    connect(encoderThread, SIGNAL(started()), encoder, SLOT(Run()));
    wireTransport(encoder);
    connect(encoder, &Encoder::GotPosition, this, [this, encoder](int id, float value) {
        if (encoder->LinkedConveyorId() < 0 && !m_excludedDevices.contains(QStringLiteral("encoder%1").arg(id)))
            emit GotEncoderPosition(id, value);
    });

    encoderThread->start();
}

void DeviceManager::AddSlider(QString address="auto")
{
//    qDebug() << "Add slider";
    Slider* slider = new Slider(address, 115200, false);
    slider->ProjectName = ProjectName;
    slider->SetIDName(QString("slider") + QString::number(Sliders.count()));
    Sliders.append(slider);

    QThread* sliderThread = new QThread(this);
    slider->moveToThread(sliderThread);

    connect(sliderThread, SIGNAL(started()), slider, SLOT(Run()));
    wireTransport(slider);

    sliderThread->start();
}

void DeviceManager::AddDevice(QString address)
{
//    qDebug() << "Add device";
    Device* device = new Device(address, 115200, QString(), QStringLiteral("Ok"), false);
    device->ProjectName = ProjectName;
    device->SetIDName(QString("device") + QString::number(Devices.count()));
    Devices.append(device);

    QThread* deviceThread = new QThread(this);
    device->moveToThread(deviceThread);

    connect(deviceThread, SIGNAL(started()), device, SLOT(Run()));
    wireTransport(device);

    deviceThread->start();
}

void DeviceManager::SetDeviceState(QString deviceName, bool isOpen, QString address, int baudrate)
{
    static const QRegularExpression namePattern(QStringLiteral("^(robot|slider|conveyor|device|encoder)(\\d+)$"));
    const auto match = namePattern.match(deviceName);
    bool validId = false;
    const int id = match.captured(2).toInt(&validId);
    if (!validId)
        return;

    const QString type = match.captured(1);
    const QString canonical = type + QString::number(id);
    if (isOpen && m_excludedDevices.contains(canonical)) {
        reportUnavailable(canonical, tr("Device was removed from the project"));
        return;
    }
    if (type == "conveyor") {
        if (isOpen && address.trimmed().compare("auto", Qt::CaseInsensitive) == 0) {
            ScanConveyorSerial(canonical, {}, {}, {});
            return;
        }
        CancelConveyorSerialScan(canonical);
    }
    const auto change = [&](auto& devices, auto add) {
        if (isOpen && id == devices.size())
            (this->*add)(address);
        if (id >= devices.size()) {
            reportUnavailable(deviceName, tr("Device is not registered"));
            return;
        }
        auto* device = devices.at(id);
        if (isOpen) {
            QMetaObject::invokeMethod(device, [device, address, baudrate] {
                device->OpenAtAddress(address, baudrate);
            }, Qt::QueuedConnection);
        } else {
            QMetaObject::invokeMethod(device, &Device::Disconnect, Qt::QueuedConnection);
        }
    };
    if (type == "robot")
        change(Robots, &DeviceManager::AddRobot);
    else if (type == "slider")
        change(Sliders, &DeviceManager::AddSlider);
    else if (type == "conveyor")
        change(Conveyors, &DeviceManager::AddConveyor);
    else if (type == "device")
        change(Devices, &DeviceManager::AddDevice);
    else if (type == "encoder")
        change(Encoders, &DeviceManager::AddEncoder);
}

void DeviceManager::ScanConveyorSerial(const QString& device, const QString& preferredPath,
                                       const QString& preferredIdentity, const QStringList& portsInUse)
{
    bool valid = false;
    const int id = device.mid(8).toInt(&valid);
    if (!device.startsWith("conveyor") || !valid || id < 0 || id >= 20 ||
        m_excludedDevices.contains(device)) {
        emit ConveyorScanFinished(device, tr("Conveyor is not available in this project."));
        return;
    }
    EnsureRegistered(CONVEYOR, id);
    auto* conveyor = Conveyors.at(id);
    QMetaObject::invokeMethod(conveyor, [conveyor, preferredPath, preferredIdentity, portsInUse] {
        conveyor->ScanSerial(preferredPath, preferredIdentity, portsInUse);
    }, Qt::QueuedConnection);
}

void DeviceManager::CancelConveyorSerialScan(const QString& device)
{
    bool valid = false;
    const int id = device.mid(8).toInt(&valid);
    if (device.startsWith("conveyor") && valid && id >= 0 && id < Conveyors.size()) {
        auto* conveyor = Conveyors.at(id);
        QMetaObject::invokeMethod(conveyor, &Conveyor::CancelSerialScan, Qt::QueuedConnection);
    }
}

void DeviceManager::RequestDeviceInfo(int deviceType)
{
    if (deviceType == ROBOT)
    {
        while (SelectedRobotID > Robots.count() - 1)
        {
            AddRobot();
        }

        QMetaObject::invokeMethod(Robots[SelectedRobotID], "GetInfo", Qt::QueuedConnection);
    }

    if (deviceType == SLIDER)
    {
        while (SelectedSliderID > Sliders.count() - 1)
        {
            AddSlider();
        }

        QMetaObject::invokeMethod(Sliders[SelectedSliderID], "GetInfo", Qt::QueuedConnection);
    }

    if (deviceType == CONVEYOR)
    {
        while (SelectedConveyorID > Conveyors.count() - 1)
        {
            AddConveyor();
        }
        QMetaObject::invokeMethod(Conveyors[SelectedConveyorID], "GetInfo", Qt::QueuedConnection);
    }

    if (deviceType == ENCODER)
    {
        while (SelectedEncoderID > Encoders.count() - 1)
        {
            AddEncoder();
        }
        QMetaObject::invokeMethod(Encoders[SelectedEncoderID], "GetInfo", Qt::QueuedConnection);
    }

}

void DeviceManager::SendGcode(int deviceType, QString gcode)
{
    switch (deviceType) {
    case ROBOT: SendGcode(QString("robot%1").arg(SelectedRobotID), gcode); break;
    case DEVICE: SendGcode(QString("device%1").arg(SelectedDeviceID), gcode); break;
    case SLIDER: SendGcode(QString("slider%1").arg(SelectedSliderID), gcode); break;
    case CONVEYOR: SendGcode(QString("conveyor%1").arg(SelectedConveyorID), gcode); break;
    case ENCODER: SendGcode(QString("encoder%1").arg(SelectedEncoderID), gcode); break;
    }
}

void DeviceManager::SendGcode(QString deviceName, QString gcode)
{
    static const QRegularExpression namePattern(QStringLiteral("^(robot|slider|conveyor|device|encoder)(\\d*)$"));
    deviceName = deviceName.trimmed().toLower();
    const auto match = namePattern.match(deviceName);
    bool validId = false;
    const int id = match.captured(2).isEmpty() ? 0 : match.captured(2).toInt(&validId);
    if (!match.hasMatch() || (!match.captured(2).isEmpty() && !validId)) {
        reportUnavailable(deviceName, tr("Device is not registered"));
        return;
    }

    const QString type = match.captured(1);
    const QString canonical = type + QString::number(id);
    if (m_excludedDevices.contains(canonical)) {
        reportUnavailable(canonical, tr("Device was removed from the project"));
        return;
    }
    Device* device = nullptr;
    if (type == "robot")
        device = Robots.value(id);
    else if (type == "slider")
        device = Sliders.value(id);
    else if (type == "conveyor")
        device = Conveyors.value(id);
    else if (type == "encoder")
        device = Encoders.value(id);
    else if (type == "device")
        device = Devices.value(id);

    if (!device || !device->IsOpen()) {
        reportUnavailable(deviceName, device ? tr("Device is not connected") : tr("Device is not registered"));
        return;
    }

    if (type == "robot" || type == "slider") {
        QMetaObject::invokeMethod(device, "SendGcode", Qt::QueuedConnection, Q_ARG(QString, gcode));
    } else {
        QMetaObject::invokeMethod(device, "WriteData", Qt::QueuedConnection, Q_ARG(QString, gcode));
    }
    if (type != "robot")
        emit Log(deviceName, gcode, 1);
}

void DeviceManager::GetCommand(QString cmd)
{
    QStringList paras = cmd.split(" ");

    if (paras.isEmpty()) {
        return;
    }

    if (paras[0].contains("info"))
    {
//        get_info();
        return;
    }

    QStringList deviceNames = {"robot", "device", "conveyor", "slider", "encoder"};
    bool isSendDevice = false;
    for (int j = 0; j < deviceNames.count(); j++)
    {
        if (paras.at(0).contains(deviceNames[j]))
        {
            isSendDevice = true;
            break;
        }
    }

    if (isSendDevice == true)
    {
        QString msg = cmd.mid(paras[0].length() + 1);

        SendGcode(paras.at(0), msg);
    }

    if (paras[0].contains("move"))
    {
        if (paras[1].contains("C"))
        {
            if (paras.length() == 4)
            {
//                conveyor_station.move(paras[1], false, paras[2].toFloat(), paras[3].toFloat());
            }
            else
            {
//                conveyor_station.move(paras[1], true, 0.0, paras[2].toFloat());
            }
        }
        else if (paras[1].contains("robot"))
        {
            QString pos = cmd.mid(5 + paras[1].length() + 1);
            int id = paras[1].mid(5).toInt();
            Robot* robot = id >= 0 ? Robots.value(id) : nullptr;
            if (!robot || m_excludedDevices.contains(QStringLiteral("robot%1").arg(id)))
                return;
            if (pos.contains("home"))
            {
                robot->GoHome();
            }
            else
            {
                QString dir = paras[2];
                float step = paras[3].toFloat();
                robot->MoveStep(dir, step);
            }
        }
    }
    else if (paras[0].contains("read"))
    {
        if (paras[1].contains("C"))
        {
            int id = paras[1].mid(1).toInt() - 1;
//            qDebug() << conveyor_station.sub_encoders[id].read_position();
        }
    }

}
