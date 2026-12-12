#include "device.h"
#include "SerialPortIdentity.h"
#include <QRegularExpression>

namespace {
constexpr qsizetype maxReplyBytes = 64 * 1024;

QString tcpAddressPart(const QString& address)
{
    QString endpoint = address.trimmed();
    if (endpoint.startsWith(QStringLiteral("tcp://"), Qt::CaseInsensitive))
        endpoint.remove(0, 6);
    return endpoint;
}

int tcpPortSeparator(const QString& endpoint)
{
    return endpoint.startsWith(QStringLiteral("COM"), Qt::CaseInsensitive)
        ? -1 : endpoint.indexOf(QLatin1Char(':'));
}
}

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
    connectionOpen.store(false, std::memory_order_release);
    if (tcpSocket)
        tcpSocket->abort();
    if (serialPort && serialPort->isOpen())
        serialPort->close();
}

void Device::SetSerialPortName(QString name)
{
    QWriteLocker locker(&stateLock);
    serialPortName = name;
    // Detect and parse optional socket endpoint formatted as "host:port" or "tcp://host:port"
    const QString n = tcpAddressPart(name);
    const int idx = tcpPortSeparator(n);
    hostName.clear();
    tcpPort = 0;
    if (idx > 0) {
        hostName = n.left(idx);
        bool ok = false;
        int p = n.mid(idx + 1).toInt(&ok);
        if (ok && p > 0 && p <= 65535) {
            tcpPort = p;
        }
    }
}

bool Device::IsTcpAddress(const QString& address)
{
    return tcpPortSeparator(tcpAddressPart(address)) > 0;
}

void Device::Connect()
{
    // Determine if this should be a socket connection based on provided name
    const QString n = tcpAddressPart(serialPortName);
    const int idx = tcpPortSeparator(n);
    const bool looksLikeSocket = idx > 0;
    if (looksLikeSocket) {
        if (hostName.isEmpty()) hostName = n.left(idx);
        if (tcpPort == 0) tcpPort = n.mid(idx + 1).toInt();
    }

    if (looksLikeSocket && (hostName.isEmpty() || tcpPort <= 0 || tcpPort > 65535)) {
        publishConnection("connect", tr("Invalid TCP endpoint"));
        return;
    }
    if (looksLikeSocket) {
        if (tcpSocket == nullptr) {
            tcpSocket = new QTcpSocket(this);
            tcpSocket->setReadBufferSize(maxReplyBytes + 1);
            connect(tcpSocket, &QTcpSocket::disconnected, this, [this]() {
                closeTransport(tr("TCP connection lost"));
            });
            connect(tcpSocket, &QTcpSocket::readyRead, this, &Device::ReadData);
        }
        if (tcpSocket->state() != QAbstractSocket::ConnectedState) {
            tcpSocket->connectToHost(hostName, tcpPort);
            if (!tcpSocket->waitForConnected(500)) {
                const auto error = tcpSocket->errorString();
                tcpSocket->abort();
                publishConnection("connect", error);
                return;
            }
        }
        connType = ConnectionType::Socket;
        connectionOpen.store(
            tcpSocket->state() == QAbstractSocket::ConnectedState,
            std::memory_order_release);

        publishConnection("connect");
        if (tcpSocket->bytesAvailable())
            ReadData();
        return;
    }

    // Serial path (default)
    if (serialPort == nullptr)
    {
        serialPort = new QSerialPort(this);
        watchSerialErrors();
    }

    if (serialPort->isOpen()) {
        connectionOpen.store(true, std::memory_order_release);
        return;
    }

    if (serialPortName.toLower() == "auto" && confirmRequest != "")
    {
        QList<QSerialPortInfo> availablePorts = QSerialPortInfo::availablePorts();

        for (int i = 0; i < availablePorts.size(); ++i)
        {
            QString portName = availablePorts.at(i).portName();
            serialPort->setPortName(portName);
            if (!serialPort->setBaudRate(baudrate))
                continue;

            if (serialPort->open(QIODevice::ReadWrite))
            {
                QThread::msleep(500);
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

    if (serialPortName.toLower() != "auto")
    {
        serialPort->setPortName(serialPortName);
        if (serialPort->setBaudRate(baudrate)) {
            serialPort->open(QIODevice::ReadWrite);
        }
    }

    connType = serialPort->isOpen() ? ConnectionType::Serial : ConnectionType::None;
    connectionOpen.store(serialPort->isOpen(), std::memory_order_release);
    if (serialPort->isOpen()) {
        connect(serialPort, &QSerialPort::readyRead, this, &Device::ReadData, Qt::UniqueConnection);
    }
    publishConnection("connect", IsOpen() ? QString() : serialPort->errorString());
    if (IsOpen() && serialPort->bytesAvailable())
        ReadData();
}

void Device::watchSerialErrors()
{
    serialPort->setReadBufferSize(maxReplyBytes + 1);
    connect(serialPort, &QSerialPort::errorOccurred, this, [this](QSerialPort::SerialPortError error) {
        if (error == QSerialPort::ResourceError || error == QSerialPort::DeviceNotFoundError ||
            error == QSerialPort::PermissionError || error == QSerialPort::ReadError ||
            error == QSerialPort::WriteError)
            closeTransport(serialPort->errorString());
    });
}

void Device::adoptSerialPort(QSerialPort* verifiedPort)
{
    delete serialPort;
    serialPort = verifiedPort;
    serialPort->setParent(this);
    SetSerialPortName(SerialPorts::path(QSerialPortInfo(*serialPort)));
    if (GetSerialPortName().isEmpty())
        SetSerialPortName(serialPort->portName());
    {
        QWriteLocker locker(&stateLock);
        baudrate = serialPort->baudRate();
    }
    rxBuffer.clear();
    watchSerialErrors();
    connect(serialPort, &QSerialPort::readyRead, this, &Device::ReadData);
    connType = ConnectionType::Serial;
    connectionOpen.store(true, std::memory_order_release);
    publishConnection("connect");
    if (serialPort->bytesAvailable())
        ReadData();
}

void Device::Disconnect()
{
    closeTransport(tr("Device disconnected"), true);
}

void Device::closeTransport(const QString& reason, bool publishIfClosed)
{
    const bool wasOpen = connectionOpen.exchange(false, std::memory_order_acq_rel);
    if (!wasOpen && !publishIfClosed)
        return;
    connType = ConnectionType::None;
    rxBuffer.clear();
    if (tcpSocket && tcpSocket->state() != QAbstractSocket::UnconnectedState)
        tcpSocket->abort();
    if (serialPort && serialPort->isOpen())
        serialPort->close();
    emit transportClosed(idName, reason);
    publishConnection("disconnect", reason);
}

void Device::publishConnection(const QString& operation, const QString& error)
{
    const QString address = GetSerialPortName();
    const bool tcp = IsTcpAddress(address);
    jsonObject["id"] = ID();
    jsonObject["state"] = IsOpen() ? "open" : "close";
    jsonObject["com_name"] = IsOpen() && !tcp && serialPort ? serialPort->portName() : address;
    jsonObject["baudrate"] = tcp ? 0 : GetSerialPortBaudrate();
    jsonObject["serial_identity"] = IsOpen() && !tcp && serialPort
        ? SerialPorts::identity(QSerialPortInfo(*serialPort)) : QString();
    jsonObject["gcode"] = operation;
    jsonObject["connection_error"] = error;
    emit infoReady(QString::fromUtf8(QJsonDocument(jsonObject).toJson()));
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
        if (dev->canReadLine() || dev->bytesAvailable() > maxReplyBytes) {
            break;
        }
    }
    return ReadLine();
}

void Device::WriteData(QString data)
{
    if (!data.endsWith("\n"))
        data.append("\n");

    QIODevice* dev = activeIODevice();
    if (!dev) {
        emit transportClosed(idName, tr("Device is not connected"));
        return;
    }
    IsGcodeDone = false;
    const auto bytes = data.toLocal8Bit();
    if (dev->write(bytes) != bytes.size())
        closeTransport(tr("Could not write the complete device command"));
}

void Device::ReadData()
{
    if (!IsOpen())
        return;
    QIODevice* dev = activeIODevice();
    if (!dev) return;
    const QByteArray chunk = dev->readAll();
    qsizetype start = 0;
    while (start < chunk.size() && IsOpen()) {
        const auto newline = chunk.indexOf('\n', start);
        const auto length = (newline < 0 ? chunk.size() : newline) - start;
        if (rxBuffer.size() + length > maxReplyBytes) {
            closeTransport(tr("Device reply exceeds 64 KiB"));
            return;
        }
        rxBuffer.append(chunk.constData() + start, length);
        if (newline < 0)
            return;
        const auto line = QString::fromLocal8Bit(rxBuffer).remove('\r');
        rxBuffer.clear();
        if (!line.isEmpty())
            deliverLine(line);
        start = newline + 1;
    }
}

void Device::deliverLine(const QString& line)
{
    IsGcodeDone = true;
    emit receivedMsg(idName, line);
}

QString Device::ReadLine(){
    QIODevice* dev = activeIODevice();
    if (!dev) return QString();
    const auto bytes = dev->readAll();
    if (bytes.size() > maxReplyBytes && !bytes.contains('\n')) {
        closeTransport(tr("Device reply exceeds 64 KiB"));
        return {};
    }
    const QString data = QString::fromUtf8(bytes);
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

void Device::OpenAtAddress(QString address, int serialBaudrate)
{
    if (IsOpen())
        Disconnect();
    rxBuffer.clear();
    if (serialBaudrate > 0) {
        QWriteLocker locker(&stateLock);
        baudrate = serialBaudrate;
    }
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
