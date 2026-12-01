#ifndef SOFTWAREMANAGER_H
#define SOFTWAREMANAGER_H

#include <QList>
#include <atomic>
#include <QString>
#include "ScriptActivity.h"

class ProjectManager;
class MainWindow;

class SoftwareManager
{

protected:
    SoftwareManager()
    {
    }

public:
    SoftwareManager(SoftwareManager &other) = delete;
    void operator=(const SoftwareManager &) = delete;

    static SoftwareManager *GetInstance();
    void ScriptStarted() { ScriptActivity::started(); }
    void ScriptFinished() { ScriptActivity::finished(); }
    int RunningScriptCount() const { return ScriptActivity::count(); }

    MainWindow* SoftwarePointer = NULL;

    ProjectManager* SoftwareProjectManager = nullptr;

    QString SoftwarePath = "";
};

#endif // SOFTWAREMANAGER_H
