#pragma once

#include <QMutex>
#include <QString>

class RotatingMessageLog
{
public:
    explicit RotatingMessageLog(QString path);
    static constexpr qint64 FileBytes = 4 * 1024 * 1024;

    bool append(QtMsgType type, const QString& message);

private:
    QString m_path;
    QMutex m_mutex;
};
