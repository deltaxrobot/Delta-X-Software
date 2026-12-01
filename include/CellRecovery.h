#pragma once
#include <QHash>
#include <QJsonObject>
#include <QMutex>
#include <QString>
#include <memory>
class QLockFile;

// Methods are serialized and callable from script worker threads. Checkpoints
// are intent/outcome evidence; they never replay physical commands.
class CellRecovery final
{
  public:
    explicit CellRecovery(const QString& scope, const QString& directory = {});
    ~CellRecovery();
    QString path() const;
    QJsonObject snapshot() const;
    bool required() const;
    bool begin(const QString& run, const QString& worker, const QString& sourceSha256,
               QString* error);
    bool beforeCommand(const QString& run, const QString& device, const QString& command,
                       QString* error);
    bool checkpoint(const QString& run, const QJsonObject& record, QString* error);
    // 1 acquired, 0 busy, -1 invalid. Locks survive faults until reconciliation.
    int lockResource(const QString& run, const QString& name, QString* error);
    bool unlockResource(const QString& run, const QString& name, QString* error);
    bool exportReport(const QString& file, QString* error) const;
    bool finish(const QString& run, bool success, const QString& reason, QString* error);
    bool reconcile(qint64 revision, const QJsonObject& decisions, const QString& operatorName,
                   const QString& note, bool archiveDamaged, QString* error);

  private:
    bool save(const QJsonObject& next, QString* error);
    bool requiredLocked() const;
    QJsonObject snapshotLocked() const;
    QString m_scope, m_path, m_error;
    bool m_locked = false, m_damaged = false;
    std::unique_ptr<QLockFile> m_lock;
    mutable QMutex m_mutex;
    QJsonObject m_data;
    QHash<QString, QJsonObject> m_live;
};
