#include "ProjectManager.h"
#include "SoftwareManager.h"
#include <QPointer>

ProjectManager::ProjectManager(QWidget* parent) : QWidget(parent)
{
    SubProject = new QStackedWidget();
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

void ProjectManager::RemoveTab(int tabIndex)
{

}

QString ProjectManager::GetProjectName(int index)
{
    return twProjectManager->tabText(index);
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
        CurrentRobotWindow = RobotWindows.at(index);
    }
}

void ProjectManager::ChangeProjectName(int tabIndex)
{
    QString oldTabName = twProjectManager->tabText(tabIndex);

    bool ok;
    QString newTabName = QInputDialog::getText(this, tr("Change project name"), tr("New name:"), QLineEdit::Normal, oldTabName, &ok);

    if (ok && !newTabName.isEmpty())
    {
        twProjectManager->setTabText(tabIndex, newTabName);
//        RobotManagers[tabIndex]->Name = newTabName;
    }
}

void ProjectManager::CloseProject(int tabIndex)
{
    QPointer<RobotWindow> project = RobotWindows.value(tabIndex);
    QPointer<QWidget> page = twProjectManager->widget(tabIndex);
    if (!project || !page ||
        !RobotWindow::confirmCloseWithPrograms(twProjectManager, {project.data()},
                                              twProjectManager->tabText(tabIndex),
                                              tr("Do you want to close this project?")))
        return;

    tabIndex = twProjectManager->indexOf(page);
    if (tabIndex < 0 || !project || RobotWindows.value(tabIndex) != project)
        return;

    twProjectManager->removeTab(tabIndex);
    VariableManager::instance().removeVar(QString("project") + QString::number(tabIndex));
    RobotWindows.removeAt(tabIndex);
    delete project.data();

    if (tabIndex > 0)
        twProjectManager->setCurrentIndex(tabIndex - 1);
    CurrentRobotWindow = RobotWindows.value(twProjectManager->currentIndex());
}
