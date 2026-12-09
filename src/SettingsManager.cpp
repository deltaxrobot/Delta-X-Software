#include "SettingsManager.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>

SettingsManager* SettingsManager::s_instance = nullptr;

SettingsManager& SettingsManager::instance()
{
    if (!s_instance) {
        s_instance = new SettingsManager();
    }
    return *s_instance;
}

SettingsManager::SettingsManager(QObject* parent)
    : QObject(parent)
    , m_settings(nullptr)
{
    m_settingsPath = getSettingsFilePath();
    m_settings = new QSettings(m_settingsPath, QSettings::IniFormat, this);
    
    loadSettings();
}

SettingsManager::~SettingsManager()
{
    saveSettings();
}

QString SettingsManager::getSettingsFilePath() const
{
    QString appDataPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(appDataPath);
    return appDataPath + "/settings.ini";
}

QString SettingsManager::getBackupFilePath() const
{
    QString appDataPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return appDataPath + "/settings_backup.ini";
}

void SettingsManager::loadSettings()
{
    loadGeneral();
    emit settingsLoaded();
}

void SettingsManager::saveSettings()
{
    saveGeneral(*m_settings);
    m_settings->sync();
    if (m_settings->status() == QSettings::NoError)
        emit settingsSaved();
    else
        emit settingsError(tr("Could not write application settings."));
}

void SettingsManager::loadGeneral()
{
    const GeneralSettings defaults;
    m_settings->beginGroup(QStringLiteral("General"));
    m_generalSettings.theme = m_settings->value(QStringLiteral("theme"), defaults.theme).toString();
    m_generalSettings.checkUpdates =
        m_settings->value(QStringLiteral("checkUpdates"), defaults.checkUpdates).toBool();
    m_settings->endGroup();
}

void SettingsManager::saveGeneral(QSettings& settings) const
{
    settings.beginGroup(QStringLiteral("General"));
    settings.setValue(QStringLiteral("theme"), m_generalSettings.theme);
    settings.setValue(QStringLiteral("checkUpdates"), m_generalSettings.checkUpdates);
    settings.endGroup();
}

SettingsManager::GeneralSettings SettingsManager::getGeneralSettings() const
{
    return m_generalSettings;
}

void SettingsManager::setGeneralSettings(const GeneralSettings& settings)
{
    m_generalSettings = settings;
    emit settingsChanged(QStringLiteral("General"), QStringLiteral("all"));
}

void SettingsManager::resetToDefaults()
{
    m_generalSettings = GeneralSettings();
    saveSettings();
    emit settingsChanged(QStringLiteral("General"), QStringLiteral("all"));
}

namespace {
bool settingsFileError(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}
}

bool SettingsManager::backupSettings(const QString& backupPath, QString* error)
{
    const QString target = backupPath.isEmpty() ? getBackupFilePath() : backupPath;
    if (QFileInfo(target) == QFileInfo(m_settingsPath))
        return settingsFileError(error, tr("Choose a different file for the backup."));

    // QSettings atomically replaces the INI on sync. An open temporary file
    // handle prevents that replacement on Windows, so give it a private path.
    QTemporaryDir staging;
    if (!staging.isValid())
        return settingsFileError(error, staging.errorString());
    const QString iniPath = staging.filePath(QStringLiteral("preferences.ini"));
    QSettings backup(iniPath, QSettings::IniFormat);
    saveGeneral(backup);
    backup.sync();
    if (backup.status() != QSettings::NoError)
        return settingsFileError(error, tr("Could not prepare the settings backup."));

    // Reopen by path because QSettings replaces the staging file on sync.
    QFile source(iniPath);
    if (!source.open(QIODevice::ReadOnly))
        return settingsFileError(error, source.errorString());
    const auto bytes = source.readAll();
    if (source.error() != QFile::NoError)
        return settingsFileError(error, source.errorString());
    QSaveFile destination(target);
    if (!destination.open(QIODevice::WriteOnly) || destination.write(bytes) != bytes.size() ||
        !destination.commit())
        return settingsFileError(error, destination.errorString());
    return true;
}

bool SettingsManager::restoreSettings(const QString& backupPath, QString* error)
{
    const QString path = backupPath.isEmpty() ? getBackupFilePath() : backupPath;
    const QFileInfo source(path);
    if (!source.isFile() || !source.isReadable())
        return settingsFileError(error, tr("The backup file cannot be read."));
    if (source == QFileInfo(m_settingsPath))
        return settingsFileError(error, tr("Choose a saved backup file."));

    QSettings backup(path, QSettings::IniFormat);
    const auto keys = backup.allKeys();
    if (backup.status() != QSettings::NoError)
        return settingsFileError(error, tr("The backup file is invalid."));

    QTemporaryDir staging;
    if (!staging.isValid())
        return settingsFileError(error, staging.errorString());
    QSettings schema(staging.filePath(QStringLiteral("schema.ini")), QSettings::IniFormat);
    saveGeneral(schema);

    QHash<QString, QVariant> incoming;
    for (const auto& key : keys) {
        if (schema.contains(key))
            incoming.insert(key, backup.value(key));
    }
    if (incoming.isEmpty())
        return settingsFileError(error, tr("The file contains no application settings."));

    // Preferences and project data share an INI file. Merge only the
    // recognized preference keys and let QSettings commit atomically.
    QSettings destination(m_settingsPath, QSettings::IniFormat);
    destination.sync();
    if (destination.status() != QSettings::NoError)
        return settingsFileError(error, tr("Could not read the current settings."));
    QHash<QString, QVariant> previous;
    for (auto it = incoming.cbegin(); it != incoming.cend(); ++it) {
        previous.insert(it.key(), destination.value(it.key()));
        destination.setValue(it.key(), it.value());
    }
    destination.sync();
    if (destination.status() != QSettings::NoError) {
        // Remove the failed transaction from QSettings' shared pending state
        // before a later save can retry it.
        for (auto it = previous.cbegin(); it != previous.cend(); ++it) {
            if (it.value().isValid())
                destination.setValue(it.key(), it.value());
            else
                destination.remove(it.key());
        }
        return settingsFileError(error, tr("Could not write application settings."));
    }

    m_settings->sync();
    loadSettings();
    return true;
}
