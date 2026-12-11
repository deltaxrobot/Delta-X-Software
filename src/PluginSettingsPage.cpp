#include "PluginSettingsPage.h"

#include "PluginManager.h"
#include "PluginManagerWidget.h"

#include <QLabel>
#include <QVBoxLayout>

PluginSettingsPage::PluginSettingsPage(const QString& builtInDirectory, QWidget* parent)
    : QWidget(parent), m_builtInDirectory(builtInDirectory)
{
    auto* layout = new QVBoxLayout(this);
    m_project = new QLabel(this);
    m_project->setObjectName(QStringLiteral("pluginSettingsProject"));
    m_project->setWordWrap(true);
    layout->addWidget(m_project);
    layout->addStretch();
    showProject(nullptr);
}

PluginManagerWidget* PluginSettingsPage::managerWidget() const
{
    return m_widget;
}

void PluginSettingsPage::showProject(PluginManager* manager)
{
    m_project->setText(manager ? tr("Plugins of the selected project. Enabling a plugin or granting a "
                                    "permission applies to every project after a restart.")
                               : tr("Open a project to see and manage its plugins."));
    if (manager && manager == m_manager && m_widget)
        return;

    disconnect(m_managerGone);
    delete m_widget;
    m_manager = manager;
    if (!manager)
        return;
    m_widget = new PluginManagerWidget(manager, m_builtInDirectory, this);
    auto* layout = static_cast<QVBoxLayout*>(this->layout());
    layout->insertWidget(1, m_widget, 1);
    m_managerGone = connect(manager, &QObject::destroyed, this, [this] { showProject(nullptr); });
}
