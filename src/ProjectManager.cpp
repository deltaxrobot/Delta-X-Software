#include "ProjectManager.h"
#include "SoftwareManager.h"

ProjectManager::ProjectManager(QWidget* parent) : QWidget(parent)
{
    SubProject = new QStackedWidget(this);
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

void ProjectManager::AddNewTab(QWidget* newTab, QStackedWidget* stack)
{
    if (newTab == NULL)
    {
        newTab = new QWidget();
    }

    int tabID = twProjectManager->count() - 1;

    if (stack != NULL)
    {
        twProjectManager->insertTab(tabID, stack, QString("project " + QString::number(tabID)));
        twProjectManager->setCurrentWidget(stack);

        stack->addWidget(newTab);
    }
    else
    {
        twProjectManager->insertTab(tabID, newTab, QString("project " + QString::number(tabID)));
    }
}

void ProjectManager::AddNewTab(QStackedWidget *stack,  int id, QString name = "")
{
    if (name == "")
    {
        name = QString("project " + QString::number(id));
    }

    twProjectManager->insertTab(id, stack, name);
    twProjectManager->setCurrentWidget(stack);
}


QString ProjectManager::GetProjectName(int index)
{
    QWidget* page = twProjectManager ? twProjectManager->widget(index) : nullptr;
    return page ? page->property("projectScope").toString() : QString();
}

QString ProjectManager::GetProjectName(QWidget *widget)
{
    return GetProjectName(twProjectManager->indexOf(widget));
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
    if (twProjectManager->widget(index) == tabAddNewButton)
    {
        if (IsNewTabSlotOutside == false)
        {
            AddNewTab();
        }

        NewTab_Signal(index);
    }
    else
    {
        CurrentRobotWindow = index >= 0 && index < RobotWindows.size() ? RobotWindows.at(index) : nullptr;
    }
}

void ProjectManager::ChangeProjectName(int tabIndex)
{
    if (tabIndex < 0 || tabIndex >= RobotWindows.size()) return;
    QString oldTabName = twProjectManager->tabText(tabIndex);

    bool ok;
    QString newTabName = QInputDialog::getText(this, tr("Change project name"), tr("New name:"), QLineEdit::Normal, oldTabName, &ok);

    if (ok && !newTabName.isEmpty())
    {
        twProjectManager->setTabText(tabIndex, newTabName);
        VariableManager::instance().updateVarScoped(RobotWindows.at(tabIndex)->ProjectName, "DisplayName", newTabName);
        VariableManager::instance().scheduleSave();
    }
}

void ProjectManager::CloseProject(int tabIndex)
{
    if (!twProjectManager || tabIndex < 0 || tabIndex >= RobotWindows.size()) return;
    auto* project = RobotWindows.at(tabIndex);
    if (SoftwareManager::GetInstance()->RunningScriptCount() > 0) {
        QMessageBox::information(this, tr("Close cell"), tr("Stop running programs before closing a cell."));
        return;
    }
    if (QMessageBox::question(this, twProjectManager->tabText(tabIndex),
                              tr("Save and close this cell?")) != QMessageBox::Yes) return;
    project->saveWorkspace();
    auto& variables = VariableManager::instance();
    const auto previousScopes = variables.getVar("Workspace.Projects").toStringList();
    auto scopes = previousScopes;
    scopes.removeAll(project->ProjectName);
    variables.updateVar("Workspace.Projects", scopes);
    QString error;
    if(!variables.saveNow(&error)) {
        variables.updateVar("Workspace.Projects",previousScopes);
        QMessageBox::warning(this,tr("Cell not saved"),error);return;
    }
    if (!project->prepareForDestruction(&error)) {
        variables.updateVar("Workspace.Projects", previousScopes);
        QString saveError;
        if (!variables.saveNow(&saveError)) error += "\n" + saveError;
        QMessageBox::warning(this, tr("Waiting for worker"), error);
        return;
    }
    QWidget* page = twProjectManager->widget(tabIndex);
    RobotWindows.removeAt(tabIndex);
    CurrentRobotWindow = nullptr;
    twProjectManager->removeTab(tabIndex);
    delete page;
    const int next = qMin(tabIndex, RobotWindows.size() - 1);
    if (next >= 0) twProjectManager->setCurrentIndex(next);
    ChangeProjectTab(next);
}
