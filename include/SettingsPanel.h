#ifndef SETTINGSPANEL_H
#define SETTINGSPANEL_H

#include "SettingsManager.h"

#include <QObject>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QTabWidget;
class QWidget;

// Builds the General tab of the application settings page and keeps it in
// step with SettingsManager. Other tabs, such as Plugins, are added by their
// owners.
class SettingsPanel : public QObject
{
    Q_OBJECT

public:
    explicit SettingsPanel(QTabWidget* tabWidget, QObject* parent = nullptr);
    ~SettingsPanel() override;

    void loadSettingsToUI();
    void saveUIToSettings();
    // Saves the page when the window closes. Safe while widgets are going away.
    void autoSaveSettings();
    void resetToDefaults();

public slots:
    void onSaveSettings();
    void onResetSettings();
    void onBackupSettings();
    void onRestoreSettings();
    void onSettingsChanged();

signals:
    void settingsUpdated();
    void settingsError(const QString& error);

private:
    void createGeneralSettingsTab();
    QWidget* createSettingsGroup(const QString& title, QWidget* parent);
    void addSettingsRow(QFormLayout* layout, const QString& label, QWidget* control,
                        const QString& tooltip = QString());

    SettingsManager* m_settingsManager;
    QTabWidget* m_tabWidget;
    QComboBox* m_cbTheme = nullptr;
    QCheckBox* m_chkCheckUpdates = nullptr;
};

#endif // SETTINGSPANEL_H
