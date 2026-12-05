       #ifndef PROJECTMANAGER_H
#define PROJECTMANAGER_H

#include <QWidget>
#include <QTabWidget>
#include <QPushButton>
#include <QTabBar>
#include <QInputDialog>
#include <QMessageBox>
#include <QHBoxLayout>
#include <QStackedWidget>
#include <QSettings>
#include "RobotWindow.h"

class RobotWindow;

class ProjectManager : public QWidget
{
    Q_OBJECT
public:
    ProjectManager(QWidget* parent = NULL);
    void InitTabManager(QTabWidget* tabWidget);
    void InitAddNewTab(QWidget* addNewTab);
    void addProjectTab(QStackedWidget* page, const QString& name, RobotWindow* project);
    static QStringList savedProjectIds();
    static QString displayName(const QString& id);
    static QString nextProjectId();
    RobotWindow *GetProject(QString name);

    bool IsNewTabSlotOutside = false;


    QList<RobotWindow*> RobotWindows;

public slots:
    void ChangeProjectTab(int index);
    void ChangeProjectName(int tabIndex);
    void CloseProject(int tabIndex);

    signals:
    void NewTab_Signal(int index);

private:
    QTabWidget* twProjectManager;
    QWidget* tabAddNewButton;
};

#endif // PROJECTMANAGER_H
