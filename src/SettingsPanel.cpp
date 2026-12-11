#include "SettingsPanel.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QMessageBox>
#include <QScrollArea>
#include <QTabWidget>
#include <QVBoxLayout>

SettingsPanel::SettingsPanel(QTabWidget* tabWidget, QObject* parent)
    : QObject(parent)
    , m_settingsManager(&SettingsManager::instance())
    , m_tabWidget(tabWidget)
{
    createGeneralSettingsTab();
    loadSettingsToUI();
    if (m_cbTheme)
        connect(m_cbTheme, &QComboBox::currentIndexChanged, this, &SettingsPanel::onSettingsChanged);
    if (m_chkCheckUpdates)
        connect(m_chkCheckUpdates, &QCheckBox::toggled, this, &SettingsPanel::onSettingsChanged);
}

SettingsPanel::~SettingsPanel()
{
    // Widgets may already be gone here; MainWindow saves through autoSaveSettings.
}

void SettingsPanel::createGeneralSettingsTab()
{
    QWidget* generalTab = m_tabWidget->findChild<QWidget*>("tabGeneral");
    if (!generalTab) return;

    QScrollArea* scrollArea = generalTab->findChild<QScrollArea*>("saGeneral");
    if (!scrollArea) return;

    QWidget* contentWidget = scrollArea->widget();
    QVBoxLayout* contentLayout = qobject_cast<QVBoxLayout*>(contentWidget->layout());
    if (!contentLayout) return;

    QWidget* appearanceGroup = createSettingsGroup("Appearance", contentWidget);
    QFormLayout* appearanceLayout = new QFormLayout(appearanceGroup);
    m_cbTheme = new QComboBox();
    m_cbTheme->setObjectName("cbSettingsTheme");
    m_cbTheme->addItems({"Dark", "Light", "Auto"});
    addSettingsRow(appearanceLayout, "Theme:", m_cbTheme,
                   "Dark, Light, or Auto to follow the operating system. Applies when you save.");
    contentLayout->addWidget(appearanceGroup);

    QWidget* updatesGroup = createSettingsGroup("Updates", contentWidget);
    QFormLayout* updatesLayout = new QFormLayout(updatesGroup);
    m_chkCheckUpdates = new QCheckBox();
    m_chkCheckUpdates->setObjectName("chkSettingsCheckUpdates");
    addSettingsRow(updatesLayout, "Automatic updates:", m_chkCheckUpdates,
                   "Check GitHub and download verified updates. Installation requires a confirmed restart.");
    contentLayout->addWidget(updatesGroup);

    contentLayout->addStretch();
}

QWidget* SettingsPanel::createSettingsGroup(const QString& title, QWidget* parent)
{
    QString displayTitle = title;
    displayTitle.replace('&', QStringLiteral("&&"));
    QGroupBox* groupBox = new QGroupBox(displayTitle, parent);
    groupBox->setProperty("settingsGroup", true);
    return groupBox;
}

void SettingsPanel::addSettingsRow(QFormLayout* layout, const QString& label, QWidget* control, const QString& tooltip)
{
    QLabel* labelWidget = new QLabel(label);
    labelWidget->setProperty("textRole", "hint");
    
    if (!tooltip.isEmpty()) {
        labelWidget->setToolTip(tooltip);
        control->setToolTip(tooltip);
    }
    
    layout->addRow(labelWidget, control);
}

void SettingsPanel::loadSettingsToUI()
{
    if (!m_settingsManager) return;
    const auto general = m_settingsManager->getGeneralSettings();
    if (m_cbTheme) m_cbTheme->setCurrentText(general.theme);
    if (m_chkCheckUpdates) m_chkCheckUpdates->setChecked(general.checkUpdates);
}

void SettingsPanel::saveUIToSettings()
{
    if (!m_settingsManager) return;
    auto general = m_settingsManager->getGeneralSettings();
    if (m_cbTheme) general.theme = m_cbTheme->currentText();
    if (m_chkCheckUpdates) general.checkUpdates = m_chkCheckUpdates->isChecked();
    m_settingsManager->setGeneralSettings(general);
    m_settingsManager->saveSettings();
}

void SettingsPanel::autoSaveSettings()
{
    // This method can be called safely even during destruction
    // It only saves if all widgets are still valid
    if (m_settingsManager) {
        try {
            saveUIToSettings();
        } catch (...) {
            // Ignore errors during auto-save (widgets may be destroyed)
        }
    }
}

void SettingsPanel::onSaveSettings()
{
    saveUIToSettings();
    emit settingsUpdated();
}

void SettingsPanel::onResetSettings()
{
    int ret = QMessageBox::question(nullptr, "Reset Settings", 
        "Are you sure you want to reset all settings to defaults?\nThis action cannot be undone.",
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    
    if (ret == QMessageBox::Yes) {
        resetToDefaults();
        loadSettingsToUI();
        emit settingsUpdated();
    }
}

void SettingsPanel::resetToDefaults()
{
    if (m_settingsManager) {
        m_settingsManager->resetToDefaults();
    }
}

void SettingsPanel::onBackupSettings()
{
    const QString fileName = QFileDialog::getSaveFileName(m_tabWidget, tr("Backup application settings"),
        QString("settings_backup_%1.ini").arg(QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss")),
        tr("Settings files (*.ini)"));
    if (fileName.isEmpty())
        return;

    QString error;
    if (m_settingsManager->backupSettings(fileName, &error))
        QMessageBox::information(m_tabWidget, tr("Backup complete"), tr("Application settings backed up."));
    else
        QMessageBox::warning(m_tabWidget, tr("Backup failed"), error);
}

void SettingsPanel::onRestoreSettings()
{
    const QString fileName = QFileDialog::getOpenFileName(m_tabWidget, tr("Restore application settings"), {},
        tr("Settings backups (*.ini *.json);;All files (*)"));
    if (fileName.isEmpty() ||
        QMessageBox::question(m_tabWidget, tr("Restore application settings"),
                              tr("Replace application preferences with the values from this backup?"),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;

    QString error;
    if (!m_settingsManager->restoreSettings(fileName, &error)) {
        QMessageBox::warning(m_tabWidget, tr("Restore failed"), error);
        return;
    }
    loadSettingsToUI();
    emit settingsUpdated();
    QMessageBox::information(m_tabWidget, tr("Restore complete"), tr("Application settings restored."));
}

void SettingsPanel::onSettingsChanged()
{
    emit settingsUpdated();
}
