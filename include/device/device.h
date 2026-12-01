#ifndef DEVICE_H
#define DEVICE_H

#include <QObject>
#include <QSerialPort>
#include <QSerialPortInfo>
#include <QTcpSocket>
#include <QIODevice>
#include <QMutex>
#include <QTimer>
#include <QEventLoop>
#include <QDebug>
#include <QTime>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QThread>
#include <QString>
#include <QReadWriteLock>
#include <atomic>

class Device : public QObject
{
    Q_OBJECT

public:
    enum class ConnectionType { None, Serial, Socket };

    explicit Device(QString COM = "auto", int baudrate = 115200, QString confirm_cmd = "", QString rev_msg = "Ok", bool is_open = true, QObject *parent = nullptr);
    ~Device();

    void SetSerialPortName(QString name);
    QString GetSerialPortName();
    int GetSerialPortBaudrate();
    bool IsOpen();
    quint64 connectionEpoch() const { return connectionGeneration.load(); }
    int ID();
    void SetIDName(QString idName);
    QSerialPort* GetPort();
    // Optional: set socket endpoint explicitly
    void SetSocketAddress(const QString& host, int port);
    // Thread-safe admission/cancellation. Never touch IO objects from the caller thread.
    quint64 PrepareConnectionAttempt();
    quint64 CancelConnectionAttempt();
    void OpenAtAddressForAttempt(QString address, int rate, quint64 attempt);
    void CloseCancelledConnection(quint64 attempt);
    ConnectionType connectionType() const
    {
        return connType.load(std::memory_order_acquire);
    }
    // Block or unblock IO device signals (serial or socket)
    void BlockIODeviceSignals(bool block);

    void MoveToThread(QThread* thread);

    QString ProjectName = "project0";

    bool IsGcodeDone = true;

    static QElapsedTimer DebugTimer;

signals:
    void receivedMsg(QString idName, QString);
    void infoReady(QString infoJson);

public slots:
    void Run();
    void OpenAtAddress(QString address);
    void OpenAtAddressWithBaudrate(QString address, int rate);
    void Connect();
    void Disconnect();

    void Delay(int msec);

    QString GetResponse(int timeout = 2000);
    void WriteData(QString data);
    void ReadData();
    QString ReadLine();

protected:
    QSerialPort* serialPort = nullptr;
    QTcpSocket* tcpSocket = nullptr;
    QMetaObject::Connection readDataConnection;
    QJsonObject jsonObject;
    QString idName;

private:
    QString serialPortName;
    int baudrate;
    QString confirmRequest;
    QString confirmResponse;
    QString feedback;
    QString rxBuffer; // line buffer for partial reads (serial/socket)
    // Socket endpoint
    QString hostName;
    int tcpPort = 0;
    std::atomic<ConnectionType> connType{ConnectionType::None};
    std::atomic_bool connectionOpen{false};
    std::atomic<quint64> connectionGeneration{0};
    mutable QReadWriteLock stateLock;

    QIODevice* activeIODevice() const;
    void connectForAttempt(quint64 attempt);
    void closeTransport(bool publish = true);
};

#endif // DEVICE_H
