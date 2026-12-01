#ifndef DEVICEMANAGER_H
#define DEVICEMANAGER_H

#include <QObject>
#include <device/robot.h>
#include <device/slider.h>
#include <device/conveyor.h>
#include <device/encoder.h>
#include <QThread>
#include "CellSimulation.h"

class DeviceManager : public QObject
{
    Q_OBJECT
public:
    enum
    {
        ROBOT = 0,
        CONVEYOR,
        ENCODER,
        SLIDER,
        DEVICE
    };

    explicit DeviceManager(const QString& project = QStringLiteral("project0"));
    static constexpr int MaxDevicesPerType = 32;
    ~DeviceManager();

    QList<Robot*> Robots;
    QList<Slider*> Sliders;
    QList<Device*> Devices;
    QList<Conveyor*> Conveyors;
    QList<Encoder*> Encoders;

    int SelectedRobotID = 0;
    int SelectedSliderID = 0;
    int SelectedDeviceID = 0;
    int SelectedConveyorID = 0;
    int SelectedEncoderID = 0;
    QString ProjectName = "project0";
    std::shared_ptr<CellSimulation> simulation() const {return m_simulation;}
signals:
    void GotEncoderPosition(int id, float position);
    void DeviceNotAvailable(QString device, QString reason);
    void DeviceResponded(QString id, QString response);
    void GotDeviceInfo(QString jsonDeviceInfo);
    void Log(QString device, QString msg, int direction);

public slots:
    void shutdown();
    void SetSelectedDevice(int deviceType, int id);
    void SetRobotModel(int id, QString model);
    void SetEncoderLinkedConveyor(int encoderId, int conveyorId);
    void AddRobot(QString address);
    void AddConveyor(QString address);
    void AddEncoder(QString address);
    void AddSlider(QString address);
    void AddDevice(QString address);
    void SetDeviceState(QString deviceName, bool isOpen, QString address);
    void RequestDeviceInfo(int deviceType);
    void SendGcode(int deviceType, QString gcode);
    void SendGcode(QString deviceName, QString gcode);
private:
    void publishSceneDevice(const QString& id, const QString& command = {});
    QString m_sceneMoveCommand;
    int m_encoderInterval = 0, m_encoderElapsed = 0;
    std::shared_ptr<CellSimulation> m_simulation;
};

#endif // DEVICEMANAGER_H
