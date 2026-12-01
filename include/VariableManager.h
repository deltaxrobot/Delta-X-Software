#ifndef VARIABLEMANAGER_H
#define VARIABLEMANAGER_H

#include <QObject>
#include <QJsonObject>
#include <QHash>
#include <QPointer>
#include <QReadWriteLock>
#include <QSet>
#include <QSettings>
#include <QStandardItemModel>
#include <QTimer>
#include <QVariant>
#include <QVector>
#include <QVector3D>

#include <ObjectInfo.h>

class VariableManager final : public QObject
{
    Q_OBJECT
public:
    enum class Persistence {
        Persistent,
        Runtime
    };
    Q_ENUM(Persistence)

    static VariableManager& instance();

    // Keys passed to the legacy API are absolute. Project-owned components
    // must use the scoped API; no mutable global prefix exists anymore.
    static QString normalizeKey(const QString& key);
    static QString scopedKey(const QString& scope, const QString& key);

    void addItemModel(QStandardItemModel* model);

    void addVar(const QString& absoluteKey, const QVariant& value);
    void addVarSilent(const QString& absoluteKey, const QVariant& value);
    void updateVar(const QString& absoluteKey, const QVariant& value);
    void updateVarSilent(const QString& absoluteKey, const QVariant& value);
    void updateVarAbsolute(const QString& absoluteKey, const QVariant& value);

    void updateVarScoped(const QString& scope, const QString& key,
                         const QVariant& value,
                         Persistence persistence = Persistence::Persistent);
    // Values from typed protocols must retain their declared type (e.g. QR "12,34").
    void updateTypedVarScoped(const QString& scope, const QString& key, const QVariant& value,
                             Persistence persistence = Persistence::Persistent);
    void updateVarScopedSilent(const QString& scope, const QString& key,
                               const QVariant& value,
                               Persistence persistence = Persistence::Persistent);
    void updateBatchAbsolute(const QHash<QString, QVariant>& values,
                             Persistence persistence = Persistence::Persistent,
                             bool notify = true);
    void updateBatchScoped(const QString& scope,
                           const QHash<QString, QVariant>& values,
                           Persistence persistence = Persistence::Persistent,
                           bool notify = true);

    void updateTypedBatchScoped(const QString& scope, const QHash<QString, QVariant>& values,
                               Persistence persistence = Persistence::Persistent);

    // Atomic runtime handoff. Missing keys never match; initialize before starting workers.
    bool compareExchangeScoped(const QString& scope, const QString& key,
                               const QVariant& expected, const QVariant& desired);

    struct VersionedValue {
        QVariant value;
        quint64 revision = 0;
    };
    VersionedValue readVersioned(const QString& scope, const QString& key) const;
    bool writeIfRevision(const QString& scope, const QString& key, quint64 expected,
                         const QVariant& value, Persistence newKeyPersistence = Persistence::Runtime,
                         bool normalize = false);
    bool removeIfRevision(const QString& absoluteKey, quint64 expected);
    bool writeBatchIfRevisions(const QString& scope, const QHash<QString, QVariant>& values,
                               const QHash<QString, quint64>& expected, Persistence newKeyPersistence);
    bool addNumberScoped(const QString& scope, const QString& key, double delta);

    QVariant getVar(const QString& absoluteKey,
                    QVariant defaultValue = QVariant()) const;
    QVariant getVarScoped(const QString& scope, const QString& key,
                          QVariant defaultValue = QVariant()) const;

    void removeVar(const QString& absoluteKey);
    void removeVarScoped(const QString& scope, const QString& key = QString());
    bool containsSubKey(const QString& absoluteKey) const;
    bool containsSubKeyScoped(const QString& scope, const QString& key = QString()) const;
    bool containsFullKey(const QString& absoluteKey) const;
    bool containsFullKeyScoped(const QString& scope, const QString& key) const;

    // Copy-based object snapshots replace the former raw QVector pointer map.
    // A reader can never race a tracking writer or dereference a stale pointer.
    void updateObjectSnapshot(const QString& scope, const QString& listName,
                              const QVector<ObjectInfo>& objects);
    void removeObjectSnapshot(const QString& scope, const QString& listName);

    QJsonObject exportPortableScope(const QString& scope, QString* error = nullptr) const;
    static bool decodePortableScope(const QJsonObject& object, QHash<QString, QVariant>* values, QString* error = nullptr);

    QHash<QString, QVariant> snapshot(bool includeRuntime = true) const;
    QStringList keys(const QString& scope = QString(),
                     bool includeRuntime = true) const;

    void scheduleSave(int delayMs = 750);
    QSettings* getSettings();
    bool saveNow(QString* error = nullptr);
    static bool validateVersion(const QString& path, QString* error = nullptr);
    bool restoreVersion(const QString& path, QString* error = nullptr);
    QString storagePath() const { return m_settings.fileName(); }
    QVariant savedVarScoped(const QString& scope,const QString& key);
    QJsonObject automationDraft(const QString& scope);
    void setAutomationDraft(const QString& scope, const QJsonObject& draft);
    void markDirty();

public slots:
    void saveToQSettings();
    void loadFromQSettings();
    void UpdateVarToModel(QString key, QVariant value);
    void UpdateVarsToModels(QHash<QString, QVariant> values);

signals:
    void SaveFailed(QString reason);
    void SaveStateChanged(QString state, QString detail);
    void WorkspaceAboutToReload();
    void WorkspaceReloaded();
    void varAdded(QString key, QVariant value);
    void varRemoved(QString key);
    void varUpdated(QString key, QVariant value);
    void varsUpdated(QHash<QString, QVariant> values);
    void varsRemoved(QStringList keys);

private:
    static bool readVersion(const QString& path, QByteArray* bytes, QHash<QString, QVariant>* loaded, QString* error);
    explicit VariableManager(QObject* parent = nullptr);
    Q_DISABLE_COPY_MOVE(VariableManager)

    QVariant getQualifiedVar(const QString& key, const QVariant& fallback) const;
    bool assignLocked(const QString& key, const QVariant& value, Persistence persistence);
    QVariant getObjectInfoValue(const QString& absoluteKey) const;
    QVariant normalizeInputValue(const QVariant& value) const;
    void writeOne(const QString& absoluteKey, const QVariant& value,
                  Persistence persistence, bool notify, bool addedSignal, bool normalize = true);
    bool writeBatch(const QHash<QString, QVariant>& values, Persistence persistence,
                    bool notify, bool normalize, const QHash<QString, quint64>* revisions = nullptr);
    Persistence lifetimeLocked(const QString& key) const;
    static bool isSameOrDescendant(const QString& candidate,
                                   const QString& root);
    static bool isValidKey(const QString& key);

    mutable QReadWriteLock m_dataLock;
    QHash<QString, QVariant> m_data;
    QSet<QString> m_runtimeKeys;
    QHash<QString, quint64> m_revisions;
    quint64 m_revision = 0;

    mutable QReadWriteLock m_objectLock;
    QHash<QString, QVector<ObjectInfo>> m_objectSnapshots;

    mutable QReadWriteLock m_modelLock;
    QList<QPointer<QStandardItemModel>> m_itemModels;

    QSettings m_settings;
    QTimer* m_saveTimer = nullptr;
    bool m_loaded = false;
    bool m_restoring = false;
    QByteArray m_diskDigest;
    QString m_loadError;
};

#endif // VARIABLEMANAGER_H
