#include "DeviceManager.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTimer>

DeviceManager::DeviceManager(const QString& project) : ProjectName(project)
{
    if(VariableManager::instance().getVarScoped(ProjectName,"Simulation.Enabled",false).toBool())
        m_simulation=CellSimulation::create(ProjectName, VariableManager::instance().getVarScoped(ProjectName,"Simulation.Scenario").toString()=="conveyor-box");
    if (m_simulation && VariableManager::instance().getVarScoped(project,"Simulation.Scenario")=="layout") {
        QString issue;
        m_simulation->enableSceneClock();
        if (!m_simulation->configureScene(VariableManager::instance().getVarScoped(project,"Simulation.Layout").toJsonObject(), &issue))
            qWarning() << "Invalid simulation layout" << issue;
    }
    if (m_simulation) {
        auto* timer = new QTimer(this);
        auto elapsed = std::make_shared<QElapsedTimer>(); elapsed->start();
        connect(timer, &QTimer::timeout, this, [this, elapsed] {
            m_simulation->advance(elapsed->restart() / 1000.0);
            const auto state = m_simulation->snapshot();
            if (state.contains("layout")) {
                if(!m_sceneMoveCommand.isEmpty() && !state["moving"].toBool()){
                    auto command=m_sceneMoveCommand;m_sceneMoveCommand.clear();
                    VariableManager::instance().updateBatchScoped(ProjectName,{{"robot0.X",state["x"].toDouble()},{"robot0.Y",state["y"].toDouble()},{"robot0.Z",state["z"].toDouble()},{"robot0.W",state["w"].toDouble()}},VariableManager::Persistence::Runtime);
                    publishSceneDevice("robot0",command);
                    emit DeviceResponded("robot0","Ok");
                }
                if (m_encoderInterval>0 && state["encoderOnline"].toBool()) {
                    m_encoderElapsed+=20;
                    if(m_encoderElapsed>=m_encoderInterval){m_encoderElapsed=0;emit GotEncoderPosition(0,float(state["encoder"].toDouble()));}
                }
                return;
            }
            if (!state["conveyorPacking"].toBool()) return;
            VariableManager::instance().updateBatchScoped(ProjectName, {{"Sim.BoxPresent",int(state["boxPresent"].toBool())}, {"Sim.Grip",int(state["held"].toBool())}},VariableManager::Persistence::Runtime);
        });
        timer->start(20);
    }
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
    const auto stopDevices = [](const auto& devices) {
        for (auto* device : devices) {
            // Capture the thread before scheduling deletion, never afterwards.
            QThread* thread = device->thread();
            device->CancelConnectionAttempt();
            QMetaObject::invokeMethod(device, "Disconnect", Qt::BlockingQueuedConnection);
            thread->quit();
            thread->wait();
        }
    };
    stopDevices(Robots);
    stopDevices(Sliders);
    stopDevices(Conveyors);
    stopDevices(Encoders);
    stopDevices(Devices);
}

void DeviceManager::shutdown()
{
    for (auto* timer : findChildren<QTimer*>())
        if (timer->thread() == QThread::currentThread()) timer->stop();
    const auto disconnectDevices = [](const auto& devices) {
        for (auto* device : devices) {
            device->CancelConnectionAttempt();
            QMetaObject::invokeMethod(device, "Disconnect", Qt::BlockingQueuedConnection);
        }
    };
    disconnectDevices(Robots); disconnectDevices(Sliders); disconnectDevices(Conveyors);
    disconnectDevices(Encoders); disconnectDevices(Devices);
}

void DeviceManager::SetSelectedDevice(int deviceType, int id)
{
    if (id < 0 || id >= MaxDevicesPerType) return;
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

void DeviceManager::SetEncoderLinkedConveyor(int encoderId, int conveyorId)
{
    if (encoderId < 0 || encoderId >= Encoders.size())
        return;
    Encoders.at(encoderId)->SetLinkedConveyor(conveyorId);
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
    connect(robotThread, &QThread::finished, robot, &QObject::deleteLater);

    connect(robotThread, SIGNAL(started()), robot, SLOT(Run()));
    connect(robot, &Robot::receivedMsg, this, [this](QString id, QString response){ emit DeviceResponded(id, response); });
    connect(robot, &Robot::infoReady, this, &DeviceManager::GotDeviceInfo);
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
    connect(conveyorThread, &QThread::finished, conveyor, &QObject::deleteLater);

    connect(conveyorThread, SIGNAL(started()), conveyor, SLOT(Run()));
    connect(conveyor, &Conveyor::receivedMsg, this, [this](QString id, QString response){ emit DeviceResponded(id, response); });
    connect(conveyor, &Conveyor::infoReady, this, &DeviceManager::GotDeviceInfo);
    connect(conveyor, &Conveyor::GotEncoderPosition, this, &DeviceManager::GotEncoderPosition);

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
    connect(encoderThread, &QThread::finished, encoder, &QObject::deleteLater);

    connect(encoderThread, SIGNAL(started()), encoder, SLOT(Run()));
    connect(encoder, &Encoder::receivedMsg, this, [this](QString id, QString response){ emit DeviceResponded(id, response); });
    connect(encoder, &Encoder::infoReady, this, &DeviceManager::GotDeviceInfo);
    connect(encoder, &Encoder::GotPosition, this, &DeviceManager::GotEncoderPosition);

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
    connect(sliderThread, &QThread::finished, slider, &QObject::deleteLater);

    connect(sliderThread, SIGNAL(started()), slider, SLOT(Run()));
    connect(slider, &Slider::receivedMsg, this, [this](QString id, QString response){ emit DeviceResponded(id, response); });
    connect(slider, &Slider::infoReady, this, &DeviceManager::GotDeviceInfo);

    sliderThread->start();
}

void DeviceManager::AddDevice(QString address)
{
//    qDebug() << "Add device";
    Device* device = new Device(address, 115200, "", "Ok", false);
    device->ProjectName = ProjectName;
    device->SetIDName(QString("device") + QString::number(Devices.count()));
    Devices.append(device);

    QThread* deviceThread = new QThread(this);
    device->moveToThread(deviceThread);
    connect(deviceThread, &QThread::finished, device, &QObject::deleteLater);

    connect(deviceThread, SIGNAL(started()), device, SLOT(Run()));
    connect(device, &Device::receivedMsg, this, [this](QString id, QString response){ emit DeviceResponded(id, response); });
    connect(device, &Device::infoReady, this, &DeviceManager::GotDeviceInfo);

    deviceThread->start();
}

void DeviceManager::SetDeviceState(QString deviceName, bool isOpen, QString address = "auto")
{
    if(m_simulation && m_simulation->customScene()) {
        if(!m_simulation->setDeviceConnected(deviceName,isOpen)) {emit DeviceNotAvailable(deviceName,"Device is absent from Layout");return;}
        if(deviceName=="robot0" && !isOpen && !m_sceneMoveCommand.isEmpty()){
            m_sceneMoveCommand.clear();emit DeviceResponded(deviceName,"error: robot disconnected during motion");
        }
        if(deviceName=="encoder0" && !isOpen)m_encoderInterval=0;
        publishSceneDevice(deviceName,isOpen?"connect":"disconnect");
        return;
    }
    if(isOpen && (m_simulation || QCoreApplication::instance()->property("deltaTraining").toBool())) {
        emit DeviceNotAvailable(deviceName,"Training uses simulated devices");return;
    }
    static const QRegularExpression pattern(QStringLiteral("^(robot|slider|conveyor|device|encoder)([0-9]+)$"));
    const auto match = pattern.match(deviceName);
    bool valid = false;
    const int id = match.captured(2).toInt(&valid);
    if (!match.hasMatch() || !valid || id < 0 || id >= MaxDevicesPerType) {
        emit DeviceNotAvailable(deviceName, QStringLiteral("Invalid device ID; supported range is 0–31"));
        return;
    }
    const QString kind = match.captured(1);
    Device* target = nullptr;
    if (kind == "robot") { while (Robots.size() <= id) AddRobot(); target = Robots.at(id); }
    else if (kind == "slider") { while (Sliders.size() <= id) AddSlider(); target = Sliders.at(id); }
    else if (kind == "conveyor") { while (Conveyors.size() <= id) AddConveyor(); target = Conveyors.at(id); }
    else if (kind == "encoder") { while (Encoders.size() <= id) AddEncoder(); target = Encoders.at(id); }
    else if (kind == "device") { while (Devices.size() <= id) AddDevice("auto"); target = Devices.at(id); }
    if (!target) return;
    if (isOpen) {
        const int rate = VariableManager::instance().getVarScoped(ProjectName, deviceName + ".COM.Baudrate", 115200).toInt();
        if (rate <= 0 || rate > 12000000) {
            emit DeviceNotAvailable(deviceName, QStringLiteral("Invalid serial baudrate"));
            return;
        }
        const auto attempt = target->PrepareConnectionAttempt();
        QMetaObject::invokeMethod(target, [target, address, rate, attempt] {
            target->OpenAtAddressForAttempt(address, rate, attempt);
        }, Qt::QueuedConnection);
    } else {
        const auto attempt = target->CancelConnectionAttempt();
        QMetaObject::invokeMethod(target, [target, attempt] {
            target->CloseCancelledConnection(attempt);
        }, Qt::QueuedConnection);
    }
}

void DeviceManager::publishSceneDevice(const QString& id, const QString& command)
{
    static const QRegularExpression pattern("^(robot|conveyor|encoder)([0-9]+)$");
    const auto match=pattern.match(id);if(!match.hasMatch())return;
    const auto s=m_simulation->snapshot();
    QJsonObject info{{"device",match.captured(1)},{"id",match.captured(2).toInt()},
        {"state",s["connected"].toArray().contains(id)?"open":"close"},{"com_name","Simulation"},
        {"gcode",command},{"x",s["x"]},{"y",s["y"]},{"z",s["z"]},{"w",s["w"]},{"home_z",-238}};
    emit GotDeviceInfo(QString::fromUtf8(QJsonDocument(info).toJson(QJsonDocument::Compact)));
}
void DeviceManager::RequestDeviceInfo(int deviceType)
{
    if(m_simulation && m_simulation->customScene()){
        if(deviceType==ROBOT)publishSceneDevice("robot"+QString::number(SelectedRobotID));
        if(deviceType==CONVEYOR)publishSceneDevice("conveyor"+QString::number(SelectedConveyorID));
        if(deviceType==ENCODER)publishSceneDevice("encoder"+QString::number(SelectedEncoderID));
        return;
    }
    if (SelectedRobotID < 0 || SelectedRobotID >= MaxDevicesPerType || SelectedSliderID < 0 || SelectedSliderID >= MaxDevicesPerType || SelectedConveyorID < 0 || SelectedConveyorID >= MaxDevicesPerType || SelectedEncoderID < 0 || SelectedEncoderID >= MaxDevicesPerType || SelectedDeviceID < 0 || SelectedDeviceID >= MaxDevicesPerType) return;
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
    if(m_simulation) {
        const QStringList names{"robot","conveyor","encoder","slider","device"};
        const QList<int> ids{SelectedRobotID,SelectedConveyorID,SelectedEncoderID,SelectedSliderID,SelectedDeviceID};
        if(deviceType>=0&&deviceType<names.size())SendGcode(names[deviceType]+QString::number(ids[deviceType]),gcode);
        return;
    }
    if(QCoreApplication::instance()->property("deltaTraining").toBool())return;
    if (SelectedRobotID < 0 || SelectedSliderID < 0 || SelectedConveyorID < 0 || SelectedEncoderID < 0 || SelectedDeviceID < 0) return;
    if (deviceType == ROBOT)
    {
        if (Robots.count() > SelectedRobotID)
        {
            QMetaObject::invokeMethod(Robots[SelectedRobotID], "SendGcode", Qt::QueuedConnection, Q_ARG(QString, gcode));
//            emit Log(QString("Robot %1").arg(SelectedRobotID), gcode, 1);
        }
    }

    if (deviceType == DEVICE)
    {
        if (Devices.count() > SelectedDeviceID)
        {
            QMetaObject::invokeMethod(Devices[SelectedDeviceID], "WriteData", Qt::QueuedConnection, Q_ARG(QString, gcode));
            emit Log(QString("device%1").arg(SelectedDeviceID), gcode, 1);
        }
    }

    if (deviceType == SLIDER)
    {
        if (Sliders.count() > SelectedSliderID)
        {
            QMetaObject::invokeMethod(Sliders[SelectedSliderID], "WriteData", Qt::QueuedConnection, Q_ARG(QString, gcode));
            emit Log(QString("slider%1").arg(SelectedSliderID), gcode, 1);
        }
    }

    if (deviceType == CONVEYOR)
    {
        if (Conveyors.count() > SelectedConveyorID)
        {
            QMetaObject::invokeMethod(Conveyors[SelectedConveyorID], "WriteData", Qt::QueuedConnection, Q_ARG(QString, gcode));
            emit Log(QString("conveyor%1").arg(SelectedConveyorID), gcode, 1);
        }
    }

    if (deviceType == ENCODER)
    {
        if (Encoders.count() > SelectedEncoderID)
        {
            const int linkedConveyor =
                Encoders[SelectedEncoderID]->LinkedConveyorId();
            if (linkedConveyor == -1)
            {
                if (Encoders[SelectedEncoderID]->IsOpen() == false)
                {
                    emit GotEncoderPosition(
                        SelectedEncoderID,
                        Encoders[SelectedEncoderID]->CurrentPosition());
                }
                else
                {
                    QMetaObject::invokeMethod(Encoders[SelectedEncoderID], "WriteData", Qt::QueuedConnection, Q_ARG(QString, gcode));
                    emit Log(QString("encoder%1").arg(SelectedEncoderID), gcode, 1);
                }
            }
            else
            {
                if (linkedConveyor < 0 || linkedConveyor >= Conveyors.size()) {
                    emit DeviceNotAvailable(QString("conveyor%1").arg(linkedConveyor),
                                            QStringLiteral("Linked conveyor is not registered"));
                    return;
                }
                if (Conveyors[linkedConveyor]->IsOpen() == false)
                {
                    emit GotEncoderPosition(
                        SelectedEncoderID,
                        Conveyors[linkedConveyor]->CurrentPosition());
                }
                else
                {
                    QMetaObject::invokeMethod(Conveyors[linkedConveyor], "WriteData",
                                              Qt::QueuedConnection, Q_ARG(QString, gcode));
                    emit Log(QString("conveyor%1").arg(SelectedEncoderID), gcode, 1);
                }
            }
        }
    }
}

void DeviceManager::SendGcode(QString deviceName, QString gcode)
{
    if(m_simulation) {
        auto reply=m_simulation->command(deviceName,gcode);
        const auto state=m_simulation->snapshot();
        VariableManager::instance().updateBatchScoped(ProjectName,{{"Sim.Grip",int(state["held"].toBool())},
            {"robot0.X",state["x"].toDouble()},{"robot0.Y",state["y"].toDouble()},{"robot0.Z",state["z"].toDouble()},{"robot0.W",state["w"].toDouble()}},VariableManager::Persistence::Runtime);
        emit Log(deviceName,gcode,1);
        if(state.contains("layout") && !reply.startsWith("error")){
            if(deviceName=="robot0"){
                if(!m_sceneMoveCommand.isEmpty() && !state["moving"].toBool()){
                    m_sceneMoveCommand.clear();emit DeviceResponded(deviceName,"error: motion interrupted");
                }
                publishSceneDevice(deviceName,gcode);
                if(state["moving"].toBool() && gcode.trimmed().startsWith('G',Qt::CaseInsensitive)){
                    m_sceneMoveCommand=gcode;return;
                }
            }
            if(deviceName=="encoder0" && gcode.startsWith("M317 T",Qt::CaseInsensitive))
                m_encoderInterval=qBound(0,gcode.mid(6).toInt(),60000);
        }
        if (deviceName == "encoder0" && !reply.startsWith("error") && (state["conveyorPacking"].toBool() || state.contains("layout")) && state["encoderOnline"].toBool())
            emit GotEncoderPosition(0, float(state["encoder"].toDouble()));
        const auto opcode=gcode.simplified().section(' ',0,0).toUpper();
        auto coordinates=QString("%1,%2,%3").arg(state["x"].toDouble(),0,'g',12).arg(state["y"].toDouble(),0,'g',12).arg(state["z"].toDouble(),0,'g',12);
        if(state.contains("w"))coordinates+=","+QString::number(state["w"].toDouble());
        if(deviceName=="robot0" && (opcode=="POSITION" || opcode=="M114") && !reply.startsWith("error")) reply=coordinates;
        QTimer::singleShot(state.contains("layout") || deviceName == "encoder0" ? 0 : 60,this,[this,deviceName,reply]{emit DeviceResponded(deviceName,reply);});
        // Match the firmware's homing acknowledgement followed by an axis vector.
        if(deviceName=="robot0" && opcode=="G28" && reply=="Ok")
            QTimer::singleShot(90,this,[this,deviceName,coordinates]{emit DeviceResponded(deviceName,coordinates);});
        return;
    }
    if(QCoreApplication::instance()->property("deltaTraining").toBool()) {
        emit DeviceNotAvailable(deviceName,"Create a simulation cell to send training commands");return;
    }
    static const QRegularExpression pattern(QStringLiteral("^(robot|slider|device|conveyor|encoder)([0-9]+)$"));
    const auto match = pattern.match(deviceName.trimmed().toLower());
    bool valid = false;
    const int id = match.captured(2).toInt(&valid);
    const QString device = match.captured(1);
    if (!match.hasMatch() || !valid || id < 0 || id >= MaxDevicesPerType) {
        emit DeviceNotAvailable(deviceName, QStringLiteral("Invalid device command target")); return;
    }
    Device* target = nullptr;
    if (device == "robot" && id < Robots.size()) target = Robots.at(id);
    else if (device == "slider" && id < Sliders.size()) target = Sliders.at(id);
    else if (device == "device" && id < Devices.size()) target = Devices.at(id);
    else if (device == "conveyor" && id < Conveyors.size()) target = Conveyors.at(id);
    else if (device == "encoder" && id < Encoders.size()) target = Encoders.at(id);
    if (!target || !target->IsOpen()) {
        emit DeviceNotAvailable(deviceName, QStringLiteral("Device is not registered or not connected")); return;
    }

    if (device.toLower() == "robot")
    {
        if (id < Robots.count())
        {
            if (!Robots[id]->IsOpen()) {
                emit DeviceNotAvailable(deviceName,
                                        QStringLiteral("Robot is not connected"));
                return;
            }
            QMetaObject::invokeMethod(Robots[id], "SendGcode", Qt::QueuedConnection, Q_ARG(QString, gcode));

//            emit Log(QString("Robot %1").arg(id), gcode, 1);
        }
        else
        {
            emit DeviceNotAvailable(deviceName,
                                    QStringLiteral("Robot is not registered"));
        }
    }

    if (device.toLower() == "slider")
    {
        if (id < Sliders.count())
        {
            QMetaObject::invokeMethod(Sliders[id], "SendGcode", Qt::QueuedConnection, Q_ARG(QString, gcode));

            emit Log(QString("slider%1").arg(id), gcode, 1);
        }
    }

    if (device.toLower() == "device")
    {
        if (id < Devices.count())
        {
            QMetaObject::invokeMethod(Devices[id], "WriteData", Qt::QueuedConnection, Q_ARG(QString, gcode));

            emit Log(QString("device%1").arg(id), gcode, 1);
        }
    }

    if (device.toLower() == "conveyor")
    {
        if (id < Conveyors.count())
        {
            if (Conveyors[id]->IsOpen() == false)
            {
                emit GotEncoderPosition(id, Conveyors[id]->CurrentPosition());
            }
            else
            {
                QMetaObject::invokeMethod(Conveyors[id], "WriteData", Qt::QueuedConnection, Q_ARG(QString, gcode));

                emit Log(QString("conveyor%1").arg(id), gcode, 1);
            }
        }
    }

    if (device.toLower() == "encoder")
    {
        if (id < Encoders.count())
        {
            const int linkedConveyor = Encoders[id]->LinkedConveyorId();
            if (linkedConveyor == -1)
            {
                if (Encoders[id]->IsOpen() == false)
                {
                    emit GotEncoderPosition(id, Encoders[id]->CurrentPosition());
                }
                else
                {
                    QMetaObject::invokeMethod(Encoders[id], "WriteData", Qt::QueuedConnection, Q_ARG(QString, gcode));

                    emit Log(QString("encoder%1").arg(id), gcode, 1);
                }
            }
            else
            {
                if (linkedConveyor < 0 || linkedConveyor >= Conveyors.size()) {
                    emit DeviceNotAvailable(QString("conveyor%1").arg(linkedConveyor),
                                            QStringLiteral("Linked conveyor is not registered"));
                    return;
                }
                if (Conveyors[linkedConveyor]->IsOpen() == false)
                {
                    emit GotEncoderPosition(id, Conveyors[linkedConveyor]->CurrentPosition());
                }
                else
                {
                    QMetaObject::invokeMethod(Conveyors[linkedConveyor], "WriteData",
                                              Qt::QueuedConnection, Q_ARG(QString, gcode));

                    emit Log(QString("conveyor%1").arg(id), gcode, 1);
                }
            }


        }
    }
}
