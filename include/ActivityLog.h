#pragma once

#include <QDateTime>
#include <QObject>

struct ActivityEntry
{
    ActivityEntry() = default;
    ActivityEntry(const QString& text, const QString& projectId = {}, const QString& deviceId = {})
        : message(text), project(projectId), device(deviceId) {}

    QString message;
    QString project;
    QString device;
    int worker = -1;
    int line = 0;
    QString file;
    QString sourceLine;
    bool error = false;
    bool validation = false;
    QDateTime time = QDateTime::currentDateTime();

    bool hasTarget() const { return !device.isEmpty() || (worker >= 0 && line > 0); }
};
Q_DECLARE_METATYPE(ActivityEntry)

void recordActivity(const ActivityEntry& entry, bool newline = true);

class ActivityLog : public QObject
{
    Q_OBJECT
public:
    static ActivityLog& instance()
    {
        static ActivityLog log;
        return log;
    }

signals:
    void recorded(ActivityEntry entry);
    void resolved(QString project, QString device, int worker, bool validationOnly = false);
};
