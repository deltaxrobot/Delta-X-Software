#include "AppStoragePaths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

namespace AppStoragePaths {
namespace {
const QString kOperatorSettingsName = QStringLiteral("customUI.ini");

QString appDataDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}
} // namespace

QString writableRoot(const QString& applicationDirectory, const QString& appDataDirectory,
                     bool immutable)
{
    return QDir::cleanPath(immutable ? appDataDirectory : applicationDirectory);
}

bool migrateLegacyFile(const QString& legacyPath, const QString& targetPath)
{
    if (QFileInfo(legacyPath).absoluteFilePath() == QFileInfo(targetPath).absoluteFilePath() ||
        QFileInfo::exists(targetPath) || !QFileInfo(legacyPath).isFile())
        return false;
    QDir().mkpath(QFileInfo(targetPath).absolutePath());
    return QFile::copy(legacyPath, targetPath);
}

QString operatorSettingsFile(const QString& applicationDirectory,
                             const QString& appDataDirectory, bool immutable)
{
    const QString target = QDir(writableRoot(applicationDirectory, appDataDirectory, immutable))
                               .filePath(kOperatorSettingsName);
    migrateLegacyFile(QDir(applicationDirectory).filePath(kOperatorSettingsName), target);
    return target;
}

bool bundleIsImmutable()
{
#ifdef Q_OS_MACOS
    return true;
#else
    return false;
#endif
}

QString writableRoot()
{
    return writableRoot(QCoreApplication::applicationDirPath(), appDataDirectory(),
                        bundleIsImmutable());
}

QString operatorSettingsFile()
{
    return operatorSettingsFile(QCoreApplication::applicationDirPath(), appDataDirectory(),
                                bundleIsImmutable());
}

QString gcodeDirectory()
{
    return QDir(writableRoot()).filePath(QStringLiteral("gcode"));
}

QString imageDirectory()
{
    return QDir(writableRoot()).filePath(QStringLiteral("Images"));
}

QString logFile()
{
    if (!bundleIsImmutable())
        return QStringLiteral("mylog.txt");
    const QString root = writableRoot();
    QDir().mkpath(root);
    return QDir(root).filePath(QStringLiteral("mylog.txt"));
}

} // namespace AppStoragePaths
