#include "RunJournal.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMutex>
#include <QStandardPaths>
namespace RunJournal
{
QString path(const QString& scope)
{
    const QString name = scope == "application"
                             ? scope
                             : QString::fromLatin1(QCryptographicHash::hash(
                                                       scope.toUtf8(), QCryptographicHash::Sha256)
                                                       .toHex()
                                                       .left(24));
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/logs/" + name +
           ".jsonl";
}
bool append(const QString& scope, const QString& event, const QJsonObject& fields)
{
    static QMutex mutex;
    QMutexLocker lock(&mutex);
    const QString target = path(scope);
    if (!QDir().mkpath(QFileInfo(target).absolutePath()))
        return false;
    auto record = fields;
    record["event"] = event.left(128);
    record["scope"] = scope.left(128);
    record["at"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QByteArray bytes = QJsonDocument(record).toJson(QJsonDocument::Compact);
    if (bytes.size() > 8192)
    {
        record = {{"event", event.left(128)},
                  {"scope", scope.left(128)},
                  {"at", record["at"]},
                  {"truncated", true}};
        bytes = QJsonDocument(record).toJson(QJsonDocument::Compact);
    }
    bytes += '\n';
    if (QFileInfo(target).size() + bytes.size() > 5 * 1024 * 1024)
    {
        QFile::remove(target + ".3");
        for (int i = 2; i >= 1; --i)
            if (QFileInfo::exists(target + '.' + QString::number(i)))
                if (!QFile::rename(target + '.' + QString::number(i),
                                   target + '.' + QString::number(i + 1)))
                    return false;
        if (!QFile::rename(target, target + ".1"))
            return false;
    }
    QFile output(target);
    return output.open(QIODevice::WriteOnly | QIODevice::Append) &&
           output.write(bytes) == bytes.size() && output.flush();
}
} // namespace RunJournal
