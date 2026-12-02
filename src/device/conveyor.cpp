#include "conveyor.h"
#include "DeviceReplies.h"
#include "SerialPortIdentity.h"
#include <iterator>

namespace {
constexpr int maxParallelProbes = 6;
constexpr int portTimeoutMs = 780;
constexpr int scanTimeoutMs = 2600;
constexpr int attemptsAtMs[] = {0, 160, 380, 580};
constexpr int scanBaudrate = 115200;
}

Conveyor::Conveyor(QString COM, int baudrate, bool is_open, QObject *parent)
    : Device(COM, baudrate, "IsXConveyor", "YesXConveyor", is_open, parent),
      m_scanTimer(new QTimer(this))
{
//    qDebug() << "Conveyor init";

    jsonObject["device"] = "conveyor";

    connect(this, SIGNAL(receivedMsg(QString, QString)), this, SLOT(ProcessResponse(QString, QString)));
    m_scanTimer->setInterval(40);
    connect(m_scanTimer, &QTimer::timeout, this, &Conveyor::scanTick);

}

void Conveyor::ScanSerial(const QString& preferredPath, const QString& preferredIdentity,
                          const QStringList& portsInUse)
{
    QSet<QString> excluded;
    for (const auto& path : portsInUse)
        excluded.insert(SerialPorts::pathKey(path));

    QStringList paths;
    QStringList matchingIdentity;
    QString preferred;
    for (const auto& port : SerialPorts::available()) {
        const QString path = SerialPorts::path(port);
        if (excluded.contains(SerialPorts::pathKey(path)))
            continue;
        if (port.description().contains(QStringLiteral("Bluetooth"), Qt::CaseInsensitive))
            continue;
#ifdef Q_OS_MACOS
        if (port.portName().contains(QStringLiteral("Bluetooth-Incoming-Port")) ||
            port.portName().contains(QStringLiteral("debug-console")))
            continue;
#endif
        paths.append(path);
        const bool samePath = SerialPorts::pathKey(path) == SerialPorts::pathKey(preferredPath);
        const QString identity = SerialPorts::identity(port);
        if (!preferredIdentity.isEmpty() && identity == preferredIdentity)
            matchingIdentity.append(path);
        if (samePath && (preferredIdentity.isEmpty() || identity == preferredIdentity))
            preferred = path;
    }
    if (!preferredIdentity.isEmpty()) {
        if (matchingIdentity.isEmpty()) {
            emit SerialScanFinished(idName, tr("Saved conveyor not found. Select its port under Serial."));
            return;
        }
        paths = matchingIdentity;
        if (paths.size() == 1)
            preferred = paths.first();
    }
    ScanSerialPaths(paths, preferred);
}

void Conveyor::ScanSerialPaths(QStringList paths, const QString& preferredPath)
{
    if (m_scanTimer->isActive())
        return;
    if (IsOpen()) {
        emit SerialScanFinished(idName, tr("Disconnect the conveyor before scanning."));
        return;
    }
    if (!preferredPath.isEmpty() && paths.removeAll(preferredPath))
        paths.prepend(preferredPath);
    m_scanPaths = std::move(paths);
    m_preferredPath = SerialPorts::pathKey(preferredPath);
    m_scanElapsed.start();
    m_scanTimer->start();
    scanTick();
}

void Conveyor::readProbe(QSerialPort* port)
{
    auto it = m_probes.find(port);
    if (it == m_probes.end() || it->confirmed)
        return;
    it->partialLine.append(port->readAll());
    qsizetype end = -1;
    while ((end = it->partialLine.indexOf('\n')) >= 0) {
        const QByteArray line = it->partialLine.first(end).trimmed();
        it->partialLine.remove(0, end + 1);
        if (line == "YesXConveyor") {
            it->confirmed = true;
            if (!m_preferredPath.isEmpty() && SerialPorts::pathKey(port->portName()) == m_preferredPath)
                finishScan(port, {});
            return;
        }
    }
    if (it->partialLine.size() > 512)
        it->partialLine.clear();
}

void Conveyor::scanTick()
{
    if (!m_scanTimer->isActive())
        return;

    const auto elapsed = m_scanElapsed.elapsed();
    QList<QSerialPort*> confirmed;
    int remaining = 0;
    for (auto* port : m_probes.keys()) {
        auto it = m_probes.find(port);
        const auto error = port->error();
        const bool unavailable = !port->isOpen() || error == QSerialPort::ResourceError ||
            error == QSerialPort::ReadError || error == QSerialPort::WriteError;
        if (unavailable || (!it->confirmed && it->elapsed.elapsed() >= portTimeoutMs)) {
            disconnect(port, nullptr, this, nullptr);
            port->close();
            m_probes.erase(it);
            port->deleteLater();
        } else if (it->confirmed) {
            confirmed.append(port);
        } else {
            ++remaining;
        }
    }
    if (elapsed >= scanTimeoutMs && (!m_scanPaths.isEmpty() || remaining)) {
        finishScan(nullptr, tr("Scan timed out. Select the port under Serial."));
        return;
    }
    if (confirmed.size() > 1 && m_preferredPath.isEmpty()) {
        finishScan(nullptr, tr("Multiple conveyors replied. Select the port under Serial."));
        return;
    }
    while (!m_scanPaths.isEmpty() && remaining < maxParallelProbes &&
           m_scanElapsed.elapsed() < scanTimeoutMs) {
        auto* port = new QSerialPort(this);
        port->setPortName(m_scanPaths.takeFirst());
        port->setBaudRate(scanBaudrate);
        if (!port->open(QIODevice::ReadWrite)) {
            port->deleteLater();
            continue;
        }
        auto& probe = m_probes[port];
        probe.elapsed.start();
        connect(port, &QSerialPort::readyRead, this, [this, port] { readProbe(port); });
        ++remaining;
    }

    if (!remaining && m_scanPaths.isEmpty()) {
        if (confirmed.size() == 1)
            finishScan(confirmed.first(), {});
        else if (confirmed.isEmpty())
            finishScan(nullptr, tr("X Conveyor not found. Check the USB connection or select the port under Serial."));
        else
            finishScan(nullptr, tr("Multiple conveyors replied. Select the port under Serial."));
        return;
    }
    for (auto* port : m_probes.keys()) {
        auto& probe = m_probes[port];
        if (!probe.confirmed && probe.attempts < int(std::size(attemptsAtMs)) &&
            probe.elapsed.elapsed() >= attemptsAtMs[probe.attempts]) {
            ++probe.attempts;
            port->write("IsXConveyor\n");
        }
    }
}

void Conveyor::finishScan(QSerialPort* match, const QString& error)
{
    m_scanTimer->stop();
    for (auto* port : m_probes.keys()) {
        disconnect(port, nullptr, this, nullptr);
        if (port != match) {
            port->close();
            port->deleteLater();
        }
    }
    m_probes.clear();
    m_scanPaths.clear();
    if (match)
        adoptSerialPort(match);
    emit SerialScanFinished(idName, error);
}

void Conveyor::CancelSerialScan()
{
    if (m_scanTimer->isActive())
        finishScan(nullptr, tr("Conveyor scan cancelled."));
}

Conveyor::~Conveyor()
{

}

float Conveyor::CurrentPosition() const
{
    return position.load(std::memory_order_acquire);
}

QString Conveyor::GetInfo()
{
    jsonObject["id_name"] = idName;
    jsonObject["id"] = ID();

    jsonObject["type"] = type;

    QJsonDocument jsonDocument;
    jsonDocument.setObject(jsonObject);
    QString jsonString = jsonDocument.toJson(QJsonDocument::Indented);

    emit infoReady(jsonString);

    return jsonString;
}

void Conveyor::ProcessResponse(QString, QString response)
{
    int channel;
    float value;
    if (DeviceReplies::encoder(response, &value, &channel)) {
        position.store(value, std::memory_order_release);
        emit GotEncoderPosition(ID(), channel, value);
    }
}
