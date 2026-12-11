#ifndef SETTINGSMANAGER_H
#define SETTINGSMANAGER_H

#include <QObject>
#include <QSettings>
#include <QString>

// Application preferences, stored in the General group of settings.ini.
// Project data shares that file, so only these keys are read or written.
class SettingsManager : public QObject
{
    Q_OBJECT

public:
    static SettingsManager& instance();

    struct GeneralSettings {
        // Dark, Light or Auto (follow the operating system).
        QString theme = "Dark";
        // Check GitHub for verified updates and download them.
        bool checkUpdates = true;
    };

    GeneralSettings getGeneralSettings() const;
    void setGeneralSettings(const GeneralSettings& settings);

    void loadSettings();
    void saveSettings();
    void resetToDefaults();
    bool backupSettings(const QString& backupPath = "", QString* error = nullptr);
    bool restoreSettings(const QString& backupPath, QString* error = nullptr);

signals:
    void settingsChanged(const QString& category, const QString& key);
    void settingsLoaded();
    void settingsSaved();
    void settingsError(const QString& error);

private:
    explicit SettingsManager(QObject* parent = nullptr);
    ~SettingsManager();

    void loadGeneral();
    void saveGeneral(QSettings& settings) const;
    QString getSettingsFilePath() const;
    QString getBackupFilePath() const;

    QSettings* m_settings;
    QString m_settingsPath;
    GeneralSettings m_generalSettings;

    static SettingsManager* s_instance;
};

#endif // SETTINGSMANAGER_H
