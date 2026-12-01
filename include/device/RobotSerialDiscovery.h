#ifndef ROBOT_SERIAL_DISCOVERY_H
#define ROBOT_SERIAL_DISCOVERY_H

#include <QElapsedTimer>
#include <QIODevice>
#include <QSerialPort>
#include <QSerialPortInfo>
#include <algorithm>
#include <functional>

namespace RobotSerialDiscovery {

struct Candidate {
    QString portName;
    QString identity;
    bool usb = false;
};

inline QList<Candidate> prioritize(QList<Candidate> ports, const QString& preferredIdentity)
{
    std::stable_sort(ports.begin(), ports.end(),
                     [&preferredIdentity](const Candidate& a, const Candidate& b) {
        const int aRank = a.identity == preferredIdentity ? 0 : (a.usb ? 1 : 2);
        const int bRank = b.identity == preferredIdentity ? 0 : (b.usb ? 1 : 2);
        return aRank < bRank;
    });
    return ports;
}

inline QList<Candidate> candidates(const QList<QSerialPortInfo>& ports,
                                  const QString& preferredIdentity)
{
    QList<Candidate> result;
    for (const auto& port : ports) {
        const QString name = port.portName().toLower();
        const QString description = port.description().toLower();
        if (name.contains(QStringLiteral("bluetooth")) ||
            name.contains(QStringLiteral("debug-console")) ||
            description.contains(QStringLiteral("bluetooth")))
            continue;
        Candidate candidate;
        candidate.portName = port.systemLocation();
        candidate.usb = port.hasVendorIdentifier() ||
            name.contains(QStringLiteral("usb")) ||
            name.contains(QStringLiteral("acm"));
        // A reused port name must still identify the same USB adapter, and
        // every cached candidate still has to pass the live handshake.
        candidate.identity = QStringLiteral("%1|%2|%3|%4")
            .arg(candidate.portName)
            .arg(port.vendorIdentifier()).arg(port.productIdentifier())
            .arg(port.serialNumber());
        result.append(candidate);
    }
    return prioritize(result, preferredIdentity);
}

// Read complete lines, including boot messages and fragmented replies. Only
// the passive robot identification command may be retried here.
inline bool identify(QIODevice& port, int timeoutMs,
                     const std::function<bool()>& cancelled = [] { return false; })
{
    QElapsedTimer timer;
    timer.start();
    QByteArray pending;
    qint64 nextProbe = 0;
    while (timer.elapsed() < timeoutMs && port.isOpen() && !cancelled()) {
        if (timer.elapsed() >= nextProbe) {
            if (port.write("IsDelta\n") != 8)
                return false;
            nextProbe = timer.elapsed() + 200;
        }
        pending += port.readAll();
        int newline;
        while ((newline = pending.indexOf('\n')) >= 0) {
            const QByteArray line = pending.left(newline).trimmed();
            pending.remove(0, newline + 1);
            if (line == "YesDelta")
                return !cancelled();
        }
        // Reject a noisy endpoint without allowing unlimited buffering.
        if (pending.size() > 4096)
            return false;
        const int remaining = timeoutMs - int(timer.elapsed());
        if (remaining > 0)
            port.waitForReadyRead(qMin(40, remaining));
    }
    return false;
}

inline QString connect(QSerialPort& port, const QList<Candidate>& ports, int baudrate,
                       const std::function<bool()>& cancelled = [] { return false; })
{
    QElapsedTimer scanTimer;
    scanTimer.start();
    constexpr int scanBudgetMs = 4000;
    for (const Candidate& candidate : ports) {
        if (cancelled() || scanTimer.elapsed() >= scanBudgetMs)
            break;
        port.setPortName(candidate.portName);
        port.setBaudRate(baudrate);
        if (!port.open(QIODevice::ReadWrite))
            continue;
        // No fixed sleep: a ready controller returns immediately. Keep the
        // port open while retrying so a booting controller can become ready.
        const int remaining = scanBudgetMs - int(scanTimer.elapsed());
        if (identify(port, qMin(candidate.usb ? 1400 : 300, remaining), cancelled))
            return candidate.identity;
        port.close();
    }
    return QString();
}

} // namespace RobotSerialDiscovery

#endif
