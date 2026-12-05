#include "ProjectManager.h"
#include "VariableManager.h"
#include <QRegularExpression>
#include <algorithm>
#include <limits>
#include <QPointer>

ProjectManager::ProjectManager(QWidget* parent) : QWidget(parent)
{
}

void ProjectManager::InitTabManager(QTabWidget *tabWidget)
{
    twProjectManager = tabWidget;

    connect(twProjectManager, SIGNAL(tabBarClicked(int)), this, SLOT(ChangeProjectTab(int)));
    connect(twProjectManager, SIGNAL(tabBarDoubleClicked(int)), this, SLOT(ChangeProjectName(int)));
    connect(twProjectManager, SIGNAL(tabCloseRequested(int)), this, SLOT(CloseProject(int)));
}

void ProjectManager::InitAddNewTab(QWidget *addNewTab)
{
    tabAddNewButton = addNewTab;

    if (twProjectManager != NULL)
    {
        int index = twProjectManager->indexOf(addNewTab);
        QTabBar* tb = twProjectManager->tabBar();

        if (index >= 0 && tb != nullptr)
        {
            if (QWidget *btn = tb->tabButton(index, QTabBar::RightSide))
            {
                btn->deleteLater();
            }
            tb->setTabButton(index, QTabBar::RightSide, nullptr);
        }
    }
}

void ProjectManager::addProjectTab(QStackedWidget* page, const QString& name, RobotWindow* project)
{
    RobotWindows.append(project);
    twProjectManager->insertTab(twProjectManager->indexOf(tabAddNewButton), page, name);
    twProjectManager->setCurrentWidget(page);
}

QStringList ProjectManager::savedProjectIds()
{
    static const QRegularExpression projectKey(QStringLiteral("^(project(?:0|[1-9][0-9]*))(?:\\.|$)"));
    QSet<QString> ids;
    for (const auto& key : VariableManager::instance().keys({}, false)) {
        const auto match = projectKey.match(key);
        if (match.hasMatch())
            ids.insert(match.captured(1));
    }
    QStringList sorted(ids.begin(), ids.end());
    std::sort(sorted.begin(), sorted.end(), [](const QString& left, const QString& right) {
        return left.size() != right.size() ? left.size() < right.size() : left < right;
    });
    return sorted;
}

QString ProjectManager::displayName(const QString& id)
{
    return VariableManager::instance().getVarScoped(id, "Project.DisplayName", id).toString();
}

QString ProjectManager::nextProjectId()
{
    const auto ids = savedProjectIds();
    if (ids.isEmpty())
        return QStringLiteral("project0");
    bool numeric = false;
    const auto last = ids.last().mid(7).toULongLong(&numeric);
    if (numeric && last < std::numeric_limits<qulonglong>::max())
        return QStringLiteral("project%1").arg(last + 1);
    int index = 0;
    while (ids.contains(QStringLiteral("project%1").arg(index)))
        ++index;
    return QStringLiteral("project%1").arg(index);
}

RobotWindow *ProjectManager::GetProject(QString name)
{
    foreach(RobotWindow* robot, RobotWindows)
    {
        if (robot->ProjectName == name)
            return robot;
    }

    return NULL;
}

void ProjectManager::ChangeProjectTab(int index)
{
    if (twProjectManager->widget(index) == tabAddNewButton && IsNewTabSlotOutside)
        emit NewTab_Signal(index);
}

void ProjectManager::ChangeProjectName(int tabIndex)
{
    auto* stack = qobject_cast<QStackedWidget*>(twProjectManager->widget(tabIndex));
    QPointer<RobotWindow> project = stack ? qobject_cast<RobotWindow*>(stack->currentWidget()) : nullptr;
    if (!project)
        return;
    bool ok = false;
    const auto name = QInputDialog::getText(twProjectManager, tr("Rename project"), tr("Name"), QLineEdit::Normal,
                                            twProjectManager->tabText(tabIndex), &ok).trimmed();
    if (ok && !name.isEmpty() && project) {
        VariableManager::instance().updateVarScoped(project->ProjectName, "Project.DisplayName", name);
        VariableManager::instance().scheduleSave();
        twProjectManager->setTabText(twProjectManager->indexOf(project->parentWidget()), name);
    }
}

void ProjectManager::CloseProject(int tabIndex)
{
    QPointer<QStackedWidget> page = qobject_cast<QStackedWidget*>(twProjectManager->widget(tabIndex));
    QPointer<RobotWindow> project = page ? qobject_cast<RobotWindow*>(page->currentWidget()) : nullptr;
    if (!project)
        return;
    const auto canClose = [&] {
        if (!project || !project->hasActiveProjectWork())
            return true;
        QMessageBox::information(twProjectManager, tr("Project is busy"),
                                 tr("Wait for device commands to finish or stop the program before closing."));
        return false;
    };
    if (!canClose() ||
        !RobotWindow::confirmCloseWithPrograms(twProjectManager, {project.data()},
                                              twProjectManager->tabText(tabIndex), {}))
        return;

    tabIndex = twProjectManager->indexOf(page);
    if (!page || !project || tabIndex < 0 || !canClose())
        return;

    auto& vars = VariableManager::instance();
    project->flushPendingUpdates();
    vars.updateVarScoped(project->ProjectName, "Project.Closed", true);
    if (!vars.saveToQSettings()) {
        vars.updateVarScoped(project->ProjectName, "Project.Closed", false);
        QMessageBox::warning(twProjectManager, tr("Could not close project"),
                             tr("Could not save the project. Check the settings folder and try again."));
        return;
    }

    const auto id = project->ProjectName;
    RobotWindows.removeOne(project.data());
    twProjectManager->removeTab(tabIndex);
    delete page.data();
    vars.clearRuntimeScoped(id);
}
