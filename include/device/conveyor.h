#ifndef CONVEYOR_H
#define CONVEYOR_H

#include "device.h"
#include "SerialIdentityScan.h"
#include <QObject>
#include <atomic>

class Conveyor : public Device
{
    Q_OBJECT
public:
    explicit Conveyor(QString COM = "auto", int baudrate = 115200, bool is_open = true, QObject *parent = nullptr);
    ~Conveyor();

    void SetType(QString type);
    QString GetType();    

    float CurrentPosition() const;
    void ScanSerialPaths(QStringList paths, const QString& preferredPath = {});

public slots:
    QString GetInfo();
    void ProcessResponse(QString idName, QString response = "");
    void ScanSerial(const QString& preferredPath, const QString& preferredIdentity,
                    const QStringList& portsInUse);
    void CancelSerialScan();

signals:
    void GotEncoderPosition(int conveyorId, int channel, float position);
    void SerialScanFinished(QString device, QString error);

private:
    SerialIdentityScan* m_serialScan;
    QString type;
    std::atomic<float> position{0.0f};
};

#endif // CONVEYOR_H
