#pragma once

#include <QSerialPortInfo>
#include <QSet>

namespace SerialPorts {
inline QString pathKey(QString path)
{
    path = path.trimmed();
#ifdef Q_OS_WIN
    if (path.startsWith(QStringLiteral("\\\\.\\")))
        path.remove(0, 4);
    return path.toUpper();
#elif defined(Q_OS_MACOS)
    if (path.startsWith(QStringLiteral("/dev/")))
        path.remove(0, 5);
    if (path.startsWith(QStringLiteral("cu.")))
        path.replace(0, 3, QStringLiteral("tty."));
    return path;
#else
    return path.startsWith(QStringLiteral("/dev/")) ? path.mid(5) : path;
#endif
}

inline QString path(const QSerialPortInfo& port)
{
#ifdef Q_OS_WIN
    return port.portName();
#else
    return port.systemLocation().isEmpty() ? port.portName() : port.systemLocation();
#endif
}

inline QString identity(const QSerialPortInfo& port)
{
    const QString serial = port.serialNumber().trimmed();
    if (serial.isEmpty() || !port.hasVendorIdentifier() || !port.hasProductIdentifier())
        return {};
    return QStringLiteral("%1:%2:%3").arg(port.vendorIdentifier(), 4, 16, QLatin1Char('0'))
        .arg(port.productIdentifier(), 4, 16, QLatin1Char('0')).arg(serial);
}

inline bool isScanCandidate(const QSerialPortInfo& port)
{
    return !port.description().contains(QStringLiteral("Bluetooth"), Qt::CaseInsensitive)
        && !port.portName().contains(QStringLiteral("Bluetooth"), Qt::CaseInsensitive)
        && !port.portName().contains(QStringLiteral("debug-console"), Qt::CaseInsensitive);
}

inline QList<QSerialPortInfo> available()
{
    QList<QSerialPortInfo> ports;
    QSet<QString> seen;
    const auto listed = QSerialPortInfo::availablePorts();
#ifdef Q_OS_MACOS
    // The callout endpoint does not wait for a modem carrier signal.
    for (const auto& port : listed) {
        if (port.portName().startsWith(QStringLiteral("cu."))) {
            seen.insert(pathKey(path(port)));
            ports.append(port);
        }
    }
#endif
    for (const auto& port : listed) {
        const QString key = pathKey(path(port));
        if (!seen.contains(key)) {
            seen.insert(key);
            ports.append(port);
        }
    }
    return ports;
}
}
