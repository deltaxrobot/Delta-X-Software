#include "device.h"
#include <QRegularExpression>
#include <QSettings>
#include <QSignalBlocker>
#include "RobotSerialDiscovery.h"

QElapsedTimer Device::DebugTimer;

Device::Device(QString COM, int baudrate, QString confirm_cmd, QString rev_msg, bool is_open, QObject *parent) : QObject(parent),
    serialPortName(COM), baudrate(baudrate), confirmRequest(confirm_cmd), confirmResponse(rev_msg)
{

    jsonObject["device"] = "device";

    if (is_open == true) {
        Run();
    }
}

Device::~Device()
{
    if (tcpSocket) {
        if (tcpSocket->state() == QAbstractSocket::ConnectedState) {
            tcpSocket->disconnectFromHost();
            tcpSocket->waitForDisconnected(100);
        }
    }
    if (serialPort) {
        if (serialPort->isOpen()) {
            serialPort->close();
        }
    }
    connectionOpen.store(false, std::memory_order_release);
}

void Device::SetSerialPortName(QString name)
{
    QWriteLocker locker(&stateLock);
    serialPortName = name;
    // Detect and parse optional socket endpoint formatted as "host:port" or "tcp://host:port"
    QString n = name.trimmed();
    hostName.clear();
    tcpPort = 0;
    if (n.startsWith("serial+tcp://", Qt::CaseInsensitive)) n = n.mid(13);
    if (n.startsWith("tcp://", Qt::CaseInsensitive)) {
        n = n.mid(6);
    }
    int idx = n.indexOf(':');
    if (idx > 0 && !n.startsWith("COM", Qt::CaseInsensitive)) {
        hostName = n.left(idx);
        bool ok = false;
        int p = n.mid(idx + 1).toInt(&ok);
        if (ok) {
            tcpPort = p;
        }
    }
}

void Device::OpenAtAddressWithBaudrate(QString address, int rate)
{
    OpenAtAddressForAttempt(address, rate, PrepareConnectionAttempt());
}

quint64 Device::PrepareConnectionAttempt()
{
    return connectionGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
}

quint64 Device::CancelConnectionAttempt()
{
    return PrepareConnectionAttempt();
}

void Device::CloseCancelledConnection(quint64 attempt)
{
    if (attempt == connectionGeneration.load(std::memory_order_acquire)) closeTransport();
}

void Device::OpenAtAddressForAttempt(QString address, int rate, quint64 attempt)
{
    if (attempt != connectionGeneration.load(std::memory_order_acquire)) return;
    if (rate <= 0 || rate > 12000000)
        return;
    // Execute on the device thread, before discovery or serial open.
    closeTransport(false);
    { QWriteLocker locker(&stateLock); baudrate = rate; }
    SetSerialPortName(address);
    connectForAttempt(attempt);
}

void Device::Connect()
{
    connectForAttempt(PrepareConnectionAttempt());
}

void Device::connectForAttempt(quint64 attempt)
{
    const auto cancelled = [this, attempt] {
        return attempt != connectionGeneration.load(std::memory_order_acquire);
    };
    if (cancelled()) return;
    // Determine if this should be a socket connection based on provided name
    bool looksLikeSocket = false;
    QString n = serialPortName.trimmed();
    const bool remoteSerial = n.startsWith("serial+tcp://", Qt::CaseInsensitive);
    if (remoteSerial) n = n.mid(13);
    if (n.startsWith("tcp://", Qt::CaseInsensitive)) n = n.mid(6);
    int idx = n.indexOf(':');
    if (idx > 0 && !n.startsWith("COM", Qt::CaseInsensitive)) {
        looksLikeSocket = true;
        if (hostName.isEmpty()) hostName = n.left(idx);
        if (tcpPort == 0) tcpPort = n.mid(idx + 1).toInt();
    }

    if (looksLikeSocket && !hostName.isEmpty() && tcpPort > 0) {
        if (tcpSocket == nullptr) {
            tcpSocket = new QTcpSocket(this);
            connect(tcpSocket, &QTcpSocket::disconnected, this, [this]() {
                const bool wasOpen = connectionOpen.exchange(false, std::memory_order_acq_rel);
                connType.store(ConnectionType::None, std::memory_order_release);
                rxBuffer.clear();
                if (wasOpen) {
                    jsonObject["state"] = "close";
                    jsonObject["gcode"] = "disconnect";
                    emit infoReady(QString::fromUtf8(QJsonDocument(jsonObject).toJson()));
                }
            });
        }
        if (tcpSocket->state() != QAbstractSocket::ConnectedState) {
            tcpSocket->setReadBufferSize(65536);
            tcpSocket->connectToHost(hostName, tcpPort);
            if (!tcpSocket->waitForConnected(1500) || cancelled()) tcpSocket->abort();
            if (remoteSerial && tcpSocket->state() == QAbstractSocket::ConnectedState) {
                // The relay being reachable does not establish a robot connection.
                // Use the same firmware identity exchange as COM discovery.
                const QSignalBlocker blocker(tcpSocket);
                rxBuffer.clear();
                QByteArray identity;
                bool confirmed = false;
                tcpSocket->write((confirmRequest + "\n").toUtf8());
                QElapsedTimer timer;
                timer.start();
                while (!cancelled() && timer.elapsed() < 3000 && tcpSocket->state() == QAbstractSocket::ConnectedState) {
                    if (tcpSocket->bytesAvailable() == 0) tcpSocket->waitForReadyRead(50);
                    identity += tcpSocket->readAll();
                    if (identity.size() > 8192) break;
                    int newline;
                    while ((newline = identity.indexOf('\n')) >= 0) {
                        const QByteArray line = identity.left(newline).trimmed();
                        identity.remove(0, newline + 1);
                        if (line == confirmResponse.toUtf8() ||
                            line.startsWith(confirmResponse.toUtf8() + " ")) confirmed = true;
                    }
                    if (confirmed) break;
                }
                if (!confirmed || cancelled()) tcpSocket->abort();
            }
            connect(tcpSocket, &QTcpSocket::readyRead, this, &Device::ReadData, Qt::UniqueConnection);
        }
        if (cancelled()) tcpSocket->abort();
        connType = tcpSocket->state() == QAbstractSocket::ConnectedState ? ConnectionType::Socket : ConnectionType::None;
        connectionOpen.store(
            tcpSocket->state() == QAbstractSocket::ConnectedState,
            std::memory_order_release);

        jsonObject["id"] = ID();
        jsonObject["state"] = (tcpSocket->state() == QAbstractSocket::ConnectedState)?"open":"close";
        jsonObject["com_name"] = hostName + ":" + QString::number(tcpPort);
        jsonObject["connection_address"] = serialPortName;
        jsonObject["baudrate"] = 0;
        jsonObject["gcode"] = "connect";

        QJsonDocument jsonDocument;
        jsonDocument.setObject(jsonObject);
        QString jsonString = jsonDocument.toJson(QJsonDocument::Indented);
        emit infoReady(jsonString);
        return;
    }

    // Serial path (default)
    if (serialPort == nullptr)
    {
        serialPort = new QSerialPort(this);
        connect(serialPort, &QSerialPort::errorOccurred, this,
                [this](QSerialPort::SerialPortError error) {
            if (error == QSerialPort::ResourceError ||
                error == QSerialPort::DeviceNotFoundError ||
                error == QSerialPort::PermissionError) {
                connectionOpen.store(false, std::memory_order_release);
            }
        });
    }

    if (serialPort->isOpen()) {
        connectionOpen.store(true, std::memory_order_release);
        return;
    }

    bool noSerialPorts = false;
    if (serialPortName.toLower() == "auto" && confirmRequest != "")
    {
        if (confirmRequest == QStringLiteral("IsDelta") &&
            confirmResponse == QStringLiteral("YesDelta")) {
            QSettings settings;
            const QString cacheKey = QStringLiteral("RobotAutoConnect/%1/%2/port")
                .arg(QString::fromUtf8(ProjectName.toUtf8().toHex()),
                     QString::fromUtf8(idName.toUtf8().toHex()));
            QElapsedTimer scanTimer;
            scanTimer.start();
            QString identity;
            // A prior manual connection may have installed a readyRead slot.
            // Do not let it consume the discovery response.
            {
                const QSignalBlocker blocker(serialPort);
                const auto candidates = RobotSerialDiscovery::candidates(
                    QSerialPortInfo::availablePorts(), settings.value(cacheKey).toString());
                noSerialPorts = candidates.isEmpty();
                identity = RobotSerialDiscovery::connect(*serialPort, candidates, baudrate, cancelled);
            }
            if (!identity.isEmpty()) {
                settings.setValue(cacheKey, identity);
                rxBuffer.clear();
                readDataConnection = connect(serialPort, &QSerialPort::readyRead,
                    this, &Device::ReadData, Qt::UniqueConnection);
            }
            qDebug() << "Robot auto-connect:" << serialPort->portName()
                    << (identity.isEmpty() ? "not identified" : "identified")
                    << "in" << scanTimer.elapsed() << "ms";
        } else {
            QList<QSerialPortInfo> availablePorts = QSerialPortInfo::availablePorts();
            QElapsedTimer scanDeadline; scanDeadline.start();

            for (int i = 0; i < availablePorts.size(); ++i)
            {
                if (cancelled() || scanDeadline.elapsed() >= 4000) break;
                QString portName = availablePorts.at(i).portName();
                serialPort->setPortName(portName);
                serialPort->setBaudRate(baudrate);

                if (serialPort->open(QIODevice::ReadWrite))
                {
                    QElapsedTimer bootWait; bootWait.start();
                    while (!cancelled() && bootWait.elapsed() < 500) QThread::msleep(20);
                    if (cancelled()) { serialPort->close(); break; }
                    serialPort->blockSignals(true);
                    serialPort->write((confirmRequest + "\n").toLocal8Bit());
                    serialPort->waitForReadyRead(200);
                    QString response = QString(serialPort->readLine());
                    if (response.contains("Init"))
                    {
                        serialPort->write((confirmRequest + "\n").toLocal8Bit());
                        serialPort->waitForReadyRead(200);
                        response = QString(serialPort->readLine());
                    }
                    if (response.indexOf(confirmResponse) > -1) {
                        qDebug() << availablePorts.at(i).portName() << "is connected";
                        readDataConnection = connect(serialPort, SIGNAL(readyRead()), this, SLOT(ReadData()));
                        serialPort->blockSignals(false);
                        break;
                    }
                    else
                    {
                        serialPort->blockSignals(false);
                        serialPort->close();
                        continue;
                    }

                }
            }
        }
    }

    if (serialPortName.toLower() != "auto")
    {
        serialPort->setPortName(serialPortName);
        serialPort->setBaudRate(baudrate);

        if (serialPort->open(QIODevice::ReadWrite))
        {
            readDataConnection = connect(serialPort, SIGNAL(readyRead()), this, SLOT(ReadData()));
        }
        else
        {
        }
    }

    if (cancelled() && serialPort->isOpen()) serialPort->close();
    connType = serialPort->isOpen() ? ConnectionType::Serial : ConnectionType::None;
    connectionOpen.store(serialPort->isOpen(), std::memory_order_release);

    jsonObject["id"] = ID();
    jsonObject["state"] = (serialPort->isOpen())?"open":"close";
    jsonObject["com_name"] = serialPort->portName();
    jsonObject["connection_address"] = serialPort->portName();
    jsonObject["baudrate"] = serialPort->baudRate();
    jsonObject["gcode"] = "connect";

    auto connectionInfo = jsonObject;
    if (noSerialPorts && !cancelled())
        connectionInfo["connection_error"] = "no_serial_ports";
    emit infoReady(QString::fromUtf8(QJsonDocument(connectionInfo).toJson(QJsonDocument::Indented)));

}

void Device::Disconnect()
{
    CancelConnectionAttempt();
    closeTransport();
}

void Device::closeTransport(bool publish)
{
    rxBuffer.clear();
    jsonObject["gcode"] = "disconnect";
    if (tcpSocket && tcpSocket->state() != QAbstractSocket::UnconnectedState)
    {
        const QSignalBlocker blocker(tcpSocket);
        if (tcpSocket->state() == QAbstractSocket::ConnectedState) {
            tcpSocket->disconnectFromHost();
            if (tcpSocket->state() != QAbstractSocket::UnconnectedState)
                tcpSocket->waitForDisconnected(200);
        }
        tcpSocket->abort();
        jsonObject["state"] = "close";

        connType = ConnectionType::None;
    }
    if (serialPort && serialPort->isOpen())
    {
        // A queued stop may have just been written during controlled shutdown.
        // Allow a bounded transport flush before closing the serial descriptor.
        QElapsedTimer flushDeadline;
        flushDeadline.start();
        while (serialPort->bytesToWrite() > 0 && flushDeadline.elapsed() < 200) {
            if (!serialPort->waitForBytesWritten(200 - int(flushDeadline.elapsed()))) break;
        }
        serialPort->close();
        jsonObject["state"] = "close";

        connType = ConnectionType::None;
    }
    connectionOpen.store(false, std::memory_order_release);
    connType = ConnectionType::None;
    // A cancelled/failed attempt may never have opened a transport.
    jsonObject["state"] = "close";
    if (publish) emit infoReady(QString::fromUtf8(QJsonDocument(jsonObject).toJson()));
}

void Device::Delay(int msec) {
    QEventLoop loop;
    QTimer::singleShot(msec, &loop, SLOT(quit()));
    loop.exec();
}

QString Device::GetResponse(int timeout_ms) {
    QIODevice* dev = activeIODevice();
    if (!dev) return QString();
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeout_ms) {
        dev->waitForReadyRead(1);
        if (dev->canReadLine()) {
            break;
        }
    }
    return ReadLine();
}

void Device::WriteData(QString data)
{
    if (!data.endsWith("\n"))
        data.append("\n");

//    qDebug() << "Write time:" << DebugTimer.elapsed();
    QIODevice* dev = activeIODevice();
    if (!dev) return;
    if (serialPortName.startsWith("serial+tcp://", Qt::CaseInsensitive) &&
        (data.toUtf8().size() > 4096 || dev->bytesToWrite() + data.toUtf8().size() > 65536)) {
        tcpSocket->abort();
        return;
    }
    IsGcodeDone = false;
    dev->write(data.toLocal8Bit());
}

void Device::ReadData()
{
    QIODevice* dev = activeIODevice();
    if (!dev) return;
    QByteArray chunk = dev->readAll();
    if (chunk.isEmpty()) return;

    rxBuffer.append(QString::fromLocal8Bit(chunk));
    if (serialPortName.startsWith("serial+tcp://", Qt::CaseInsensitive) && rxBuffer.size() > 65536) {
        tcpSocket->abort();
        return;
    }

    int idx = -1;
    while ((idx = rxBuffer.indexOf('\n')) != -1) {
        QString line = rxBuffer.left(idx);
        rxBuffer.remove(0, idx + 1);
        line.replace("\r", "");
        if (line.isEmpty()) continue;
        IsGcodeDone = true;
        emit receivedMsg(idName, line);
    }
}

QString Device::ReadLine(){
    QIODevice* dev = activeIODevice();
    if (!dev) return QString();
    QString data = QString(dev->readAll());
    QStringList lines = data.split("\n");
    foreach(QString line, lines)
    {
        line.replace("\n", "").replace("\r", "");

        if (line == "")
            continue;

        IsGcodeDone = true;
        emit receivedMsg(idName, line);
    }
    return data;
}

QString Device::GetSerialPortName()
{
    QReadLocker locker(&stateLock);
    return serialPortName;
}

void Device::OpenAtAddress(QString address)
{
    SetSerialPortName(address);
    Connect();
}

int Device::GetSerialPortBaudrate()
{
    QReadLocker locker(&stateLock);
    return baudrate;
}

bool Device::IsOpen()
{
    return connectionOpen.load(std::memory_order_acquire);
}

int Device::ID()
{
    QRegularExpression re("\\d+");
    QRegularExpressionMatch match = re.match(idName);
    if (match.hasMatch()) {
        return match.captured(0).toInt();
    }
    return 0;
}

void Device::SetIDName(QString idName)
{
    this->idName = idName;
    jsonObject["id"] = ID();
}

QSerialPort *Device::GetPort()
{
    return serialPort;
}

void Device::MoveToThread(QThread *thread)
{
    if (serialPort) serialPort->setParent(nullptr);
    this->moveToThread(thread);
    if (serialPort) {
        serialPort->moveToThread(thread);
        serialPort->setParent(this);
    }
    if (tcpSocket) {
        tcpSocket->setParent(nullptr);
        tcpSocket->moveToThread(thread);
        tcpSocket->setParent(this);
    }
}

void Device::Run()
{
//    qDebug() << "Device run";

    feedback  = "";
}

void Device::SetSocketAddress(const QString &host, int port)
{
    QWriteLocker locker(&stateLock);
    hostName = host;
    tcpPort = port;
}

void Device::BlockIODeviceSignals(bool block)
{
    QIODevice* dev = activeIODevice();
    if (dev) dev->blockSignals(block);
}

QIODevice* Device::activeIODevice() const
{
    if (tcpSocket && tcpSocket->state() == QAbstractSocket::ConnectedState) return tcpSocket;
    if (serialPort && serialPort->isOpen()) return serialPort;
    return nullptr;
}
