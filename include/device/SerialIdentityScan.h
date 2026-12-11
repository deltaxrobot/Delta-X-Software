#pragma once

#include <QObject>
#include <QElapsedTimer>
#include <QSerialPort>
#include <QTimer>
#include <QHash>
#include <functional>

// Owns the temporary ports until one is handed to the device on its worker thread.
class SerialIdentityScan : public QObject
{
public:
    using Completion = std::function<void(QSerialPort*, const QString&)>;
    SerialIdentityScan(QObject* parent, QByteArray query, QByteArray reply, QString label,
                       Completion completed);
    void start(QStringList candidates, const QString& preferred, int baudrate);
    void cancel();
    bool active() const { return m_tick.isActive(); }

private:
    struct Probe {
        QElapsedTimer elapsed;
        int attempts = 0;
        bool confirmed = false;
    };
    void pump();
    void readReply(QSerialPort* port);
    void finish(QSerialPort* match, const QString& error);
    QByteArray m_query;
    QByteArray m_reply;
    QString m_label;
    Completion m_completed;
    QTimer m_tick;
    QElapsedTimer m_elapsed;
    QHash<QSerialPort*, Probe> m_probes;
    QStringList m_remaining;
    QString m_preferred;
    int m_baudrate = 0;
};
