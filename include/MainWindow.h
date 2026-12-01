#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include "TabDashboard.h"
#include "RobotWindow.h"
#include <QSettings>
#include "QStackedWidget"
#include <QList>

#include "VersionManager.h"
#include "Authority.h"
#include "UnityTool.h"
#include <QFileInfo>

#include <QSettings>
#include <QElapsedTimer>
#include <QTimer>
#include <QHeaderView>
#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QFont>

class SettingsPanel;
class CustomerWorkspace;

namespace Ui {
class MainWindow;
}

//class SoftwareManager;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    // Page identifiers for better code readability
    enum PageType {
        PAGE_VARIABLE = 0,
        PAGE_OPERATOR = 1,
        PAGE_HOME = 2,
        PAGE_MARKET = 3,
        PAGE_DOCUMENT = 4,
        PAGE_AUTHORITY = 5,
        PAGE_COMMUNITY = 6,
        PAGE_SETTING = 7,
        PAGE_PROJECT = 8
    };

    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow();
    bool eventFilter(QObject* watched, QEvent* event) override;

    void InitVariables();
    void closeEvent(QCloseEvent *event);
    void InitProjectUX();
    void InitVisible();
    void InitProjectToOperator();
    void SaveOperatorSettings();
    void LoadOperatorSettings();
    bool saveWorkspaceNow(QString* error = nullptr);
    bool restoreWorkspaceVersion(const QString& path, QString* error = nullptr);
    void showWorkspaceHistory();
    void SetDefaultPage(PageType pageType);
    void InitVariableTreeView();

    TabDashboard* Dashboard;
    ProjectManager* SoftwareProjectManager;
    VersionManager* DeltaXVersionManager;
    SmartDialog* CloseDialog;
    Authority* SoftwareAuthority;
    SettingsPanel* m_settingsPanel;

    QStandardItemModel VariableTreeModel;
    quint64 variableEditRevision = 0;

public slots:
    QStackedWidget* CreateNewProject(int index);
    RobotWindow *AddNewProjectAndRobot(int index);
    RobotWindow* createSimulationCell(bool conveyorPacking = false);
    RobotWindow* createLayoutCell(const QJsonObject& layout, RobotWindow* copyFrom = nullptr, bool movingPick = false, bool upstreamPick = false);
    void OpenProjectFromFile();
    void ExportCellPackage();
    void SaveProjectToFile();
    void SelectedTab(QAbstractButton* tabButton);
    void Log(QString msg);

    void UpdateVarToTreeView(QString key, QVariant value);
    void RemoveVarFromTreeView(const QString &key);
    void SetLoadingIconRun(bool isRun);

    void onTreeViewItemClicked(const QModelIndex &index);

private slots:
    void on_pbApplyOperator_clicked();

    void on_pbSwitchProgramer_clicked();

    void on_pbAddVarToOperatorDisplay_clicked();

    void on_pbAddOperatorDisplayWidget_clicked();

    void on_pbDeleteOperatorDisplayWidget_clicked();

    void on_pbDeleteOperatorVar_clicked();

    void on_cbOperatorProject_currentIndexChanged(int index);



    void on_pbAddOperatorGcodeProgram_clicked();

    void on_pbDeleteOperatorGcodeProgram_clicked();

    void on_tbExpandLoggingBox_clicked();

    void on_pbUpdateVarDisplay_clicked();

    void on_pbDeleteSelectedVar_clicked();

private:
    void InitCustomerExperience();
    void OpenCustomerSetup(const QString& scope, const QString& section);
    CustomerWorkspace* m_customerWorkspace = nullptr;
    RobotWindow* addProject(const QString& scope);
    QTimer timer1;
    QLabel* m_saveStatus = nullptr;

    void openProject(QString fullName);

    Ui::MainWindow *ui;
};

#endif // MAINWINDOW_H
