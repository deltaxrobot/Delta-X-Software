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
    static bool IsTcpAddress(const QString& address);
    QString GetSerialPortName();
    int GetSerialPortBaudrate();
    bool IsOpen();
    int ID();
    void SetIDName(QString idName);
    QSerialPort* GetPort();
    // Optional: set socket endpoint explicitly
    void SetSocketAddress(const QString& host, int port);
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
    void transportClosed(QString deviceId, QString reason);

public slots:
    void Run();
    void OpenAtAddress(QString address, int serialBaudrate = 0);
    virtual void Connect();
    virtual void Disconnect();

    void Delay(int msec);

    QString GetResponse(int timeout = 2000);
    void WriteData(QString data);
    void ReadData();
    QString ReadLine();

protected:
    QSerialPort* serialPort = nullptr;
    QTcpSocket* tcpSocket = nullptr;
    QJsonObject jsonObject;
    QString idName;
    void publishConnection(const QString& operation, const QString& error = {});
    void adoptSerialPort(QSerialPort* verifiedPort);
    virtual void deliverLine(const QString& line);

private:
    QString serialPortName;
    int baudrate;
    QString confirmRequest;
    QString confirmResponse;
    QString feedback;
    QByteArray rxBuffer; // line buffer for partial reads (serial/socket)
    // Socket endpoint
    QString hostName;
    int tcpPort = 0;
    std::atomic<ConnectionType> connType{ConnectionType::None};
    std::atomic_bool connectionOpen{false};
    mutable QReadWriteLock stateLock;

    QIODevice* activeIODevice() const;
    void watchSerialErrors();
    void closeTransport(const QString& reason, bool publishIfClosed = false);
};

#endif // DEVICE_H
