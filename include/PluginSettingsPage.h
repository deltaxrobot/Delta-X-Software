#pragma once

#include <QPointer>
#include <QWidget>

class PluginManager;
class PluginManagerWidget;
class QLabel;

// The Plugins category of the application settings. Each project loads its
// own plugins, so the page shows the plugin manager of the selected project.
class PluginSettingsPage final : public QWidget
{
    Q_OBJECT

public:
    explicit PluginSettingsPage(const QString& builtInDirectory, QWidget* parent = nullptr);

    // Shows the plugins loaded by the selected project. A null manager shows a
    // hint to open a project. When the manager is destroyed the page lets go
    // of it.
    void showProject(PluginManager* manager);

    PluginManagerWidget* managerWidget() const;

private:
    QString m_builtInDirectory;
    QLabel* m_project = nullptr;
    QPointer<PluginManager> m_manager;
    QPointer<PluginManagerWidget> m_widget;
    QMetaObject::Connection m_managerGone;
};
