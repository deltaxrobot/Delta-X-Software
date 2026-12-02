#ifndef CONVEYOR_H
#define CONVEYOR_H

#include "device.h"
#include <QHash>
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
    struct Probe {
        QElapsedTimer elapsed;
        QByteArray partialLine;
        int attempts = 0;
        bool confirmed = false;
    };
    void scanTick();
    void readProbe(QSerialPort* port);
    void finishScan(QSerialPort* match, const QString& error);
    QStringList m_scanPaths;
    QString m_preferredPath;
    QHash<QSerialPort*, Probe> m_probes;
    QElapsedTimer m_scanElapsed;
    QTimer* m_scanTimer;
    QString type;
    std::atomic<float> position{0.0f};
};

#endif // CONVEYOR_H
