#include "SerialIdentityScan.h"
#include <iterator>

namespace {
constexpr int parallelLimit = 6;
constexpr int portTimeoutMs = 800;
constexpr int totalTimeoutMs = 3200;
constexpr int sendAtMs[] = {0, 180, 420, 630};
}

SerialIdentityScan::SerialIdentityScan(QObject* parent, QByteArray query, QByteArray reply,
                                       QString label, Completion completed)
    : QObject(parent), m_query(std::move(query)), m_reply(std::move(reply)),
      m_label(std::move(label)), m_completed(std::move(completed)), m_tick(this)
{
    m_tick.setInterval(20);
    connect(&m_tick, &QTimer::timeout, this, &SerialIdentityScan::pump);
}

void SerialIdentityScan::start(QStringList candidates, const QString& preferred, int baudrate)
{
    if (active())
        return;
    m_remaining = std::move(candidates);
    m_remaining.removeDuplicates();
    m_preferred = m_remaining.removeAll(preferred) ? preferred : QString();
    if (!m_preferred.isEmpty())
        m_remaining.prepend(m_preferred);
    m_baudrate = baudrate;
    m_elapsed.start();
    m_tick.start();
    pump();
}

void SerialIdentityScan::readReply(QSerialPort* port)
{
    auto probe = m_probes.find(port);
    if (probe == m_probes.end() || probe->confirmed)
        return;
    while (port->canReadLine()) {
        if (port->readLine().trimmed() == m_reply) {
            probe->confirmed = true;
            // A unique candidate can be adopted directly on readyRead, without a timer tick.
            if (!m_preferred.isEmpty() || (m_remaining.isEmpty() && m_probes.size() == 1))
                finish(port, {});
            return;
        }
    }
    if (port->bytesAvailable() > 1024)
        port->readAll();
}

void SerialIdentityScan::pump()
{
    QList<QSerialPort*> confirmed;
    for (auto* port : m_probes.keys()) {
        auto& probe = m_probes[port];
        if (!port->isOpen() || port->error() == QSerialPort::ResourceError ||
            port->error() == QSerialPort::ReadError || port->error() == QSerialPort::WriteError ||
            (!probe.confirmed && probe.elapsed.elapsed() >= portTimeoutMs)) {
            disconnect(port, nullptr, this, nullptr);
            port->close();
            port->deleteLater();
            m_probes.remove(port);
            m_preferred.clear();
        } else if (probe.confirmed) {
            confirmed.append(port);
        }
    }
    if (confirmed.size() > 1) {
        finish(nullptr, tr("Multiple %1 devices replied. Select the port under Serial.").arg(m_label));
        return;
    }
    if (m_elapsed.elapsed() >= totalTimeoutMs &&
        (!m_remaining.isEmpty() || m_probes.size() > confirmed.size())) {
        finish(nullptr, tr("%1 scan timed out. Select the port under Serial.").arg(m_label));
        return;
    }

    while (!m_remaining.isEmpty() && m_probes.size() < (m_preferred.isEmpty() ? parallelLimit : 1)) {
        auto* port = new QSerialPort(this);
        port->setPortName(m_remaining.takeFirst());
        if (!port->setBaudRate(m_baudrate) || !port->open(QIODevice::ReadWrite)) {
            port->deleteLater();
            m_preferred.clear();
            continue;
        }
        m_probes[port].elapsed.start();
        connect(port, &QSerialPort::readyRead, this, [this, port] { readReply(port); });
    }
    if (m_remaining.isEmpty() && m_probes.size() == confirmed.size()) {
        if (confirmed.isEmpty())
            finish(nullptr, tr("%1 not found. Check USB or select the port under Serial.").arg(m_label));
        else
            finish(confirmed.first(), {});
        return;
    }
    for (auto it = m_probes.begin(); it != m_probes.end(); ++it) {
        if (!it->confirmed && it->attempts < int(std::size(sendAtMs)) &&
            it->elapsed.elapsed() >= sendAtMs[it->attempts]) {
            ++it->attempts;
            it.key()->write(m_query);
        }
    }
}

void SerialIdentityScan::finish(QSerialPort* match, const QString& error)
{
    m_tick.stop();
    for (auto* port : m_probes.keys()) {
        disconnect(port, nullptr, this, nullptr);
        if (port != match) {
            port->close();
            port->deleteLater();
        }
    }
    m_probes.clear();
    m_remaining.clear();
    m_preferred.clear();
    m_completed(match, error);
}

void SerialIdentityScan::cancel()
{
    if (active())
        finish(nullptr, tr("%1 scan cancelled.").arg(m_label));
}
