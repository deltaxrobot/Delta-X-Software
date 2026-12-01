#pragma once
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QSaveFile>
#include <QSettings>
#include <QTemporaryDir>

// Shared atomic persistence; never delete active data to make room for a write.
namespace StorageFiles
{
inline QByteArray digest(const QByteArray& bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}
inline bool read(const QString& path, QByteArray* bytes, QString* error)
{
    if (!QFileInfo::exists(path))
    {
        bytes->clear();
        return true;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 64 * 1024 * 1024)
    {
        if (error)
            *error = "Cannot read storage: " + path;
        return false;
    }
    *bytes = file.readAll();
    if (file.error() != QFile::NoError)
    {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}
inline QString historyDirectory(const QString& path)
{
    return QFileInfo(path).absolutePath() + "/backups/" + QFileInfo(path).completeBaseName();
}
inline QStringList versions(const QString& path)
{
    return QDir(historyDirectory(path))
        .entryList({"*.ini"}, QDir::Files, QDir::Name | QDir::Reversed);
}
inline bool atomic(const QString& path, const QByteArray& bytes, QString* error)
{
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    bool opened = file.open(QIODevice::WriteOnly);
#ifdef Q_OS_UNIX
    if (opened) opened = file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
#endif
    if (!opened || file.write(bytes) != bytes.size() || !file.commit())
    {
        if (error)
            *error = "Could not save " + path + ": " + file.errorString();
        return false;
    }
    return true;
}
inline bool commit(const QString& path, const QByteArray& bytes, const QByteArray& expected,
                   QString* error)
{
    if (bytes.size() > 64 * 1024 * 1024)
    {
        if (error)
            *error = "Storage exceeds 64 MiB";
        return false;
    }
    QLockFile lock(path + ".writer-lock");
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0))
    {
        if (error)
            *error = "Storage is in use by another writer";
        return false;
    }
    QByteArray old;
    if (!read(path, &old, error))
        return false;
    if (digest(old) != expected)
    {
        if (error)
            *error = "Storage changed outside this session; reopen before saving";
        return false;
    }
    if (old == bytes)
        return true;
    if (!old.isEmpty())
    {
        const auto directory = historyDirectory(path);
        if (!QDir().mkpath(directory))
        {
            if (error)
                *error = "Cannot create backup directory";
            return false;
        }
        auto stamp = QDateTime::currentDateTimeUtc().toString("yyyyMMddTHHmmsszzz");
        const auto existing = versions(path);
        if (!existing.isEmpty() && existing.first().section('-', 0, 0) >= stamp)
            stamp = QDateTime::fromString(existing.first().section('-', 0, 0), "yyyyMMddTHHmmsszzz")
                        .addMSecs(1)
                        .toString("yyyyMMddTHHmmsszzz");
        const auto name = stamp + "-" + QString::fromLatin1(digest(old)) + ".ini";
        if (!atomic(QDir(directory).filePath(name), old, error))
            return false;
    }
    if (!atomic(path, bytes, error))
        return false;
    const auto history = versions(path);
    for (int i = 20; i < history.size(); ++i)
        QFile::remove(QDir(historyDirectory(path)).filePath(history[i]));
    return true;
}
inline bool encodeIni(const QMap<QString, QVariant>& values, QByteArray* bytes, QString* error)
{
    QTemporaryDir dir;
    if (!dir.isValid())
    {
        if (error)
            *error = "Cannot create temporary storage";
        return false;
    }
    const auto path = dir.filePath("snapshot.ini");
    {
        QSettings file(path, QSettings::IniFormat);
        for (auto it = values.begin(); it != values.end(); ++it)
            file.setValue(it.key(), it.value());
        file.sync();
        if (file.status() != QSettings::NoError)
        {
            if (error)
                *error = "Cannot serialize storage";
            return false;
        }
    }
    return read(path, bytes, error);
}
} // namespace StorageFiles
