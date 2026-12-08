#ifndef DEVICEMANAGER_H
#define DEVICEMANAGER_H

#include <QObject>
#include <QHash>
#include <QSet>
#include <device/robot.h>
#include <device/slider.h>
#include <device/conveyor.h>
#include <device/encoder.h>
#include <QThread>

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

    explicit DeviceManager(QString project = QStringLiteral("project0"));
    ~DeviceManager();

    QList<Robot*> Robots;
    QList<Slider*> Sliders;
    QList<Device*> Devices;
    QList<Conveyor*> Conveyors;
    QList<Encoder*> Encoders;
    QList<QThread*> Threads;

    int SelectedRobotID = 0;
    int SelectedSliderID = 0;
    int SelectedDeviceID = 0;
    int SelectedConveyorID = 0;
    int SelectedEncoderID = 0;
    QString ProjectName = "project0";
signals:
    void GotEncoderPosition(int id, float position);
    void EncoderUnavailable(int id);
    void DeviceNotAvailable(QString device, QString reason);
    void DeviceResponded(QString id, QString response);
    void GotDeviceInfo(QString jsonDeviceInfo);
    void ConveyorScanFinished(QString device, QString error);
    void Log(QString device, QString msg, int direction);

public slots:
    void SetDeviceExcluded(const QString& device, bool excluded);
    void EnsureRegistered(int deviceType, int id);
    void SetSelectedDevice(int deviceType, int id);
    void SetRobotModel(int id, QString model);
    void SetEncoderLinkedConveyor(int encoderId, int conveyorId, int channel = -1);
    void AddRobot(QString address);
    void AddConveyor(QString address);
    void AddEncoder(QString address);
    void AddSlider(QString address);
    void AddDevice(QString address);
    void SetDeviceState(QString deviceName, bool isOpen, QString address, int baudrate = 0);
    void ScanConveyorSerial(const QString& device, const QString& preferredPath,
                            const QString& preferredIdentity, const QStringList& portsInUse);
    void CancelConveyorSerialScan(const QString& device);
    void RequestDeviceInfo(int deviceType);
    void SendGcode(int deviceType, QString gcode);
    void SendGcode(QString deviceName, QString gcode);
    void GetCommand(QString cmd);

private:
    QSet<QString> m_excludedDevices;
    QHash<int, int> m_encoderChannels;
    void wireTransport(Device* device);
    void reportUnavailable(const QString& device, const QString& reason);
};

#endif // DEVICEMANAGER_H
