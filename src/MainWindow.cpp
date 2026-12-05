#include "MainWindow.h"
#include "SoftwareManager.h"
#include "ui_MainWindow.h"
#include "SettingsManager.h"
#include "SettingsPanel.h"
#include "UiTheme.h"
#include "UpdateNotice.h"
#include "ProjectSocketStatus.h"
#include <QTabBar>
#include <QToolButton>
#include "GScriptCliBridge.h"
#include "sdk/DeltaXVersion.h"
#include <QStyle>
#include <QMenuBar>
#include <QMenu>
#include <QStatusBar>
#include <QMessageBox>
#include <QPointer>
#include <memory>


MainWindow::MainWindow(QWidget *parent) :
    QMainWindow(parent),
    ui(new Ui::MainWindow)
{
    ui->setupUi(this);
    // The application theme owns shared widget styling. MainWindow.ui kept its
    // legacy theme on centralWidget (not on the window), so clear every
    // Designer-level stylesheet before semantic roles are applied.
    ui->wgLeftPanel->setProperty("navigationRail", true);
    UiTheme::prepareForm(this);
    setWindowTitle(tr("Delta X Software - Version %1 (%2)")
                       .arg(QString::fromLatin1(DeltaXVersion::Application),
                            QString::fromLatin1(DeltaXVersion::Revision)));
    ui->teLoggingBox->setReadOnly(true);
    ui->teLoggingBox->setMinimumHeight(0);
    ui->teLoggingBox->setMaximumHeight(34);
    ui->tbExpandLoggingBox->setToolTip(tr("Show logs"));
    ui->tbExpandLoggingBox->setAccessibleName(tr("Toggle application logs"));

    InitVariables();
    new GScriptCliBridge(SoftwareProjectManager, this);

    auto* help = menuBar()->addMenu(tr("&Help"));
    auto* checkUpdates = help->addAction(tr("Check for Updates..."));
    help->addAction(tr("Update Settings..."), this, [this] { SetDefaultPage(PAGE_SETTING); });
    DeltaXVersionManager = new VersionManager(this, checkUpdates);
    auto& settings = SettingsManager::instance();
    const auto syncUpdates = [this, &settings] {
        DeltaXVersionManager->setAutomatic(settings.getGeneralSettings().checkUpdates);
    };
    connect(&settings, &SettingsManager::settingsLoaded, this, syncUpdates);
    connect(&settings, &SettingsManager::settingsChanged, this,
            [syncUpdates](const QString& category, const QString&) {
        if (category == "General") syncUpdates();
    });
    connect(DeltaXVersionManager, &VersionManager::notice, this, [this](const QString& message) {
        statusBar()->showMessage(message, 12000);
    });
    connect(DeltaXVersionManager, &VersionManager::restartRequested, this, [this] {
        m_installUpdateOnClose = true;
        close();
        m_installUpdateOnClose = false;
    });
    // A verified update stays visible in the status bar until it is installed
    // or hidden; the timed notice alone was easy to miss.
    m_updateNotice = new UpdateNotice(this);
    statusBar()->addPermanentWidget(m_updateNotice);
    connect(DeltaXVersionManager, &VersionManager::updateReady, m_updateNotice, &UpdateNotice::showReady);
    connect(m_updateNotice, &UpdateNotice::installRequested, DeltaXVersionManager,
            &VersionManager::restartRequested);
    syncUpdates();

    UiTheme::setControlRole(ui->pbStartSystem, QStringLiteral("success"));
    UiTheme::setControlRole(ui->pbStopSystem, QStringLiteral("danger"));
    UiTheme::setControlRole(ui->pbSaveSetting, QStringLiteral("primary"));
    UiTheme::setControlRole(ui->pbApplyOperator, QStringLiteral("primary"));
    UiTheme::setControlRole(ui->pbResetSettings, QStringLiteral("danger"));
    UiTheme::setControlRole(ui->pbRestoreSettings, QStringLiteral("warning"));
    UiTheme::setControlRole(ui->pbDeleteSelectedVar, QStringLiteral("danger"));
    UiTheme::setControlRole(ui->tbExpandLoggingBox, QStringLiteral("quiet"));
    UiTheme::polishWidgetTree(this);
}

void MainWindow::InitVariables()
{
    //-------- Variable -----------

    ui->tvVariables->setModel(&VariableTreeModel);
    VariableManager::instance().addItemModel(&VariableTreeModel);

    // Initialize and style the variable tree view
    InitVariableTreeView();

    VariableManager::instance().loadFromQSettings();

    connect(ui->tvVariables, &QTreeView::clicked, this, &MainWindow::onTreeViewItemClicked);
    
    // Enable context menu for better user interaction
    ui->tvVariables->setContextMenuPolicy(Qt::ActionsContextMenu);
    
    // Add context menu actions
    QAction* expandAllAction = new QAction("Expand All", this);
    QAction* collapseAllAction = new QAction("Collapse All", this);
    QAction* copyKeyAction = new QAction("Copy Key", this);
    QAction* copyValueAction = new QAction("Copy Value", this);
    
    ui->tvVariables->addAction(expandAllAction);
    ui->tvVariables->addAction(collapseAllAction);
    ui->tvVariables->addAction(copyKeyAction);
    ui->tvVariables->addAction(copyValueAction);
    
    connect(expandAllAction, &QAction::triggered, ui->tvVariables, &QTreeView::expandAll);
    connect(collapseAllAction, &QAction::triggered, ui->tvVariables, &QTreeView::collapseAll);
    connect(copyKeyAction, &QAction::triggered, [this]() {
        if (!ui->leUpdateKey->text().isEmpty()) {
            QApplication::clipboard()->setText(ui->leUpdateKey->text());
        }
    });
    connect(copyValueAction, &QAction::triggered, [this]() {
        if (!ui->leUpdateValue->text().isEmpty()) {
            QApplication::clipboard()->setText(ui->leUpdateValue->text());
        }
    });

    // -------------------------

    QElapsedTimer time;
    qint64 start = time.elapsed();

    SetLoadingIconRun(true);

    // ----- Init Pointer -----
    SoftwareManager::GetInstance()->SoftwarePointer = this;
    SoftwareManager::GetInstance()->SoftwarePath = QApplication::applicationDirPath();

    // ----- Init Settings Panel -----
    m_settingsPanel = new SettingsPanel(ui->twSettingsCategories, this);
    
    // Connect settings buttons
    connect(ui->pbSaveSetting, &QPushButton::clicked, m_settingsPanel, &SettingsPanel::onSaveSettings);
    connect(ui->pbResetSettings, &QPushButton::clicked, m_settingsPanel, &SettingsPanel::onResetSettings);
    connect(ui->pbBackupSettings, &QPushButton::clicked, m_settingsPanel, &SettingsPanel::onBackupSettings);
    connect(ui->pbRestoreSettings, &QPushButton::clicked, m_settingsPanel, &SettingsPanel::onRestoreSettings);

    //------- Dasboard --------
    Dashboard = new TabDashboard();
    Dashboard->InitPanel(ui->wgLeftPanel, ui->swPageStack);
    Dashboard->InitPage(ui->tbHome, ui->pOperator);
    Dashboard->InitPage(ui->tbProject, ui->pProject);
    Dashboard->InitPage(ui->tbVariable, ui->pVariable);
    Dashboard->InitPage(ui->tbSetting, ui->pSetting);
    Dashboard->InitPage(ui->tbMarket, ui->pMarket);
    Dashboard->InitPage(ui->tbDocument, ui->pDocument);
    Dashboard->InitPage(ui->tbCommunity, ui->pCommunity);
    Dashboard->InitPage(ui->tbAuthority, ui->pAuthority);
    connect(Dashboard, &TabDashboard::TabChanged, this, &MainWindow::SelectedTab);

    InitVisible();
    
    // Set Project page as default startup page
    SetDefaultPage(PAGE_PROJECT);

//    ui->tbHome->click();

    //-------- UX --------

    teSoftwareLog = ui->teLoggingBox;




    //------- Project Manager --------
    SoftwareProjectManager = new ProjectManager();
    SoftwareProjectManager->InitTabManager(ui->twProjectManager);
    SoftwareProjectManager->InitAddNewTab(ui->tabAddNewButton);
    SoftwareProjectManager->IsNewTabSlotOutside = true;
    m_socketStatus = new ProjectSocketStatus;
    statusBar()->addPermanentWidget(m_socketStatus);
    connect(m_socketStatus, &ProjectSocketStatus::phoneControlRequested, this, [this] {
        if (auto* project = selectedProject())
            emit project->webControlRequested();
    });
    m_projectSettings = new QToolButton(ui->twProjectManager);
    m_projectSettings->setObjectName("projectSettings");
    m_projectSettings->setAccessibleName(tr("Project Settings"));
    m_projectSettings->setToolTip(m_projectSettings->accessibleName());
    m_projectSettings->setIcon(QIcon(":/icon/settings_64px.png"));
    m_projectSettings->setIconSize(QSize(16, 16));
    m_projectSettings->setProperty("iconOnly", true);
    m_projectSettings->setFixedSize(32, 30);
    m_projectSettings->setAutoRaise(true);
    ui->twProjectManager->setCornerWidget(m_projectSettings, Qt::TopRightCorner);
    ui->twProjectManager->tabBar()->setUsesScrollButtons(true);
    connect(ui->twProjectManager, &QTabWidget::currentChanged, this, &MainWindow::refreshProjectControls);
    connect(m_projectSettings, &QToolButton::clicked, this, [this] {
        if (auto* project = selectedProject())
            emit project->projectSettingsRequested(ui->twProjectManager->tabText(ui->twProjectManager->currentIndex()));
    });
    refreshProjectControls();

    SoftwareManager::GetInstance()->SoftwareProjectManager = SoftwareProjectManager;

    connect(SoftwareProjectManager, &ProjectManager::NewTab_Signal, this, [this] {
        openProject(ProjectManager::nextProjectId());
    });
    for (const auto& id : ProjectManager::savedProjectIds()) {
        if (!VariableManager::instance().getVarScoped(id, "Project.Closed", false).toBool())
            openProject(id);
    }

    InitProjectUX();
    QTimer::singleShot(0, this, [this] {
        if (auto* project = selectedProject()) project->restoreLastUsbCamera();
    });

    //------------- Init Widgets -----------
    // Expand only top level items for better performance
    ui->tvVariables->expandToDepth(1);

    //--------- Init Dialog -------------
    CloseDialog = new SmartDialog(this);
    CloseDialog->SetType(CloseDialog->CLOSE_DIALOG);

    //--------- Authority ---------
    SoftwareAuthority = new Authority();
    SoftwareAuthority->wgOperatorDisplay = ui->wgOperatorDisplay;
    SoftwareAuthority->gvOperatorViewer = ui->gvOperatorViewer;
    SoftwareAuthority->twOperatorParameter = ui->twOperatorParameter;
    SoftwareAuthority->lwOperatorDisplayWidget = ui->lwOperatorDisplayWidget;
    SoftwareAuthority->lwOperatorDisplayVariable = ui->lwOperatorDisplayVariable;
    SoftwareAuthority->lwOperatorGcodeProgram = ui->lwOperatorRobotGcodeProgram;
    SoftwareAuthority->fOperatorRobotOnOffPanel = ui->fOperatorRobotOnOffPanel;
    SoftwareAuthority->layoutOperatorRobotOnOff = ui->layoutOperatorRobotOnOff;


    connect(&VariableManager::instance(), SIGNAL(varUpdated(QString, QVariant)), SoftwareAuthority, SLOT(UpdateVariableToDisplay(QString, QVariant)));

    Dashboard->SoftwareAuthority = SoftwareAuthority;

//    InitProjectToOperator();

//    on_pbApplyOperator_clicked();

    SetLoadingIconRun(false);

//    qDebug() << time.elapsed() - start;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    const auto projects = SoftwareProjectManager ? SoftwareProjectManager->RobotWindows
                                                 : QList<RobotWindow*>{};
    const auto idle = [&projects] {
        for (auto* project : projects)
            if (project && !project->canRestartForUpdate()) return false;
        return true;
    };
    bool install = m_installUpdateOnClose;
    bool asked = false;
    // Closing while an update waits is the natural moment to install it: ask in
    // the close question itself, and offer it only when the cell is idle.
    const auto ready = DeltaXVersionManager ? DeltaXVersionManager->readyVersion() : QString();
    if (!install && !ready.isEmpty()) {
        std::unique_ptr<QMessageBox> question(UpdateNotice::createCloseQuestion(this, ready, idle()));
        question->exec();
        const auto* clicked = question->clickedButton();
        if (!clicked || clicked == question->button(QMessageBox::Cancel)) {
            event->ignore();
            return;
        }
        install = clicked == UpdateNotice::installButton(question.get());
        asked = true;
    }
    const auto canUpdate = [this, &install, &idle] {
        if (!install || idle()) return true;
        QMessageBox::warning(this, tr("Software Update"),
            tr("Stop automation and disconnect all robot, conveyor and other control devices "
               "from Delta X before installing the update."));
        return false;
    };
    // An empty question skips the plain close question when it was already asked.
    if (!canUpdate() ||
        !RobotWindow::confirmCloseWithPrograms(this, projects,
            install ? tr("Install software update") : tr("Close software"),
            asked ? QString()
                  : install ? tr("Close Delta X to install the verified update?")
                            : tr("Do you want to close the software?")) ||
        !canUpdate()) {
        event->ignore();
        return;
    }
    if (m_settingsPanel)
        m_settingsPanel->autoSaveSettings();
    for (auto* window : projects)
        if (window)
            window->flushPendingUpdates();
    if (!VariableManager::instance().saveToQSettings()) {
        QMessageBox::warning(this, tr("Could not save projects"),
                             tr("Check the settings folder and try closing Delta X again."));
        event->ignore();
        return;
    }
    if (install) {
        QString error;
        if (!DeltaXVersionManager->launchInstaller(&error)) {
            QMessageBox::warning(this, tr("Software Update"), error);
            event->ignore();
            return;
        }
    }
    qApp->exit();
    event->accept();
}

void MainWindow::InitProjectUX()
{
    auto* openMenu = new QMenu(ui->tbOpenProject);
    ui->tbOpenProject->setMenu(openMenu);
    ui->tbOpenProject->setPopupMode(QToolButton::InstantPopup);
    ui->tbOpenProject->setText(tr("Open project"));
    ui->tbOpenProject->setAccessibleName(tr("Open project"));
    ui->tbOpenProject->setToolTip(tr("Open a saved project"));
    connect(openMenu, &QMenu::aboutToShow, this, [this, openMenu] {
        openMenu->clear();
        openMenu->addAction(tr("New project"), this, [this] { openProject(ProjectManager::nextProjectId()); });
        const auto ids = ProjectManager::savedProjectIds();
        if (!ids.isEmpty())
            openMenu->addSeparator();
        for (const auto& id : ids) {
            auto* action = openMenu->addAction(ProjectManager::displayName(id), this, [this, id] { openProject(id); });
            action->setData(id);
        }
    });
    connect(ui->tbSaveProject, &QToolButton::clicked, this, &MainWindow::SaveProjectToFile);
}

void MainWindow::InitVisible()
{
    ui->tbSetting->setVisible(false);
    ui->tbHome->setVisible(false);
    ui->tbCommunity->setVisible(false);
    ui->tbDocument->setVisible(false);
    ui->tbMarket->setVisible(false);
    ui->tbAuthority->setVisible(false);
    ui->tbSaveProject->setVisible(true);
    ui->tbOpenProject->setVisible(true);

    // ----- Load custom UI ----
//    QSettings settings("customUI.ini", QSettings::IniFormat);
//    QString softwareName = settings.value("SoftwareName", "Delta X Software").toString();

//    softwareName = QString("%1 - %2").arg(softwareName).arg(DeltaXVersionManager->CurrentVersion);
//    this->setWindowTitle(softwareName);

//    QString systemName = settings.value("SystemName", "Delta Robot System").toString();
//    ui->leOperatorTitle->setText(systemName);
//    ui->lbOperatorTitile->setText(systemName);

//    LoadOperatorSettings();
}

void MainWindow::InitProjectToOperator()
{
    if (ui->cbOperatorProject->count() > 0)
        ui->cbOperatorProject->clear();

    if (ui->cbOperatorRobotDisplay->count() > 0)
        ui->cbOperatorRobotDisplay->clear();

    if (ui->cbOperatorRobot->count() > 0)
        ui->cbOperatorRobot->clear();

    foreach(RobotWindow* robotWindow, SoftwareProjectManager->RobotWindows)
    {
        ui->cbOperatorProject->addItem(robotWindow->ProjectName);
    }

    if (ui->cbOperatorProject->count() > 0)
    {
        ui->cbOperatorProject->setCurrentIndex(0);
    }
}

void MainWindow::SaveOperatorSettings()
{
    const QString settingsPath =
        QCoreApplication::applicationDirPath() + "/customUI.ini";
    QFile file(settingsPath);
    if (!file.exists())
    {
        if (!file.open(QIODevice::WriteOnly))
        {
            qWarning() << "Unable to create operator settings:" << settingsPath
                       << file.errorString();
            return;
        }
        file.close();
    }

    QSettings settings(settingsPath, QSettings::IniFormat);
    settings.setValue("AdminPassword", ui->leAuthorityPassword->text());

    QString widgetList = "";
    for (int i = 0; i < ui->lwOperatorDisplayWidget->count(); i++)
    {
        widgetList += ui->lwOperatorDisplayWidget->item(i)->text() + "\n";
    }
    settings.setValue("OperatorDisplayWidget", widgetList);

    QString variableList = "";
    for (int i = 0; i < ui->lwOperatorDisplayVariable->count(); i++)
    {
        variableList += ui->lwOperatorDisplayVariable->item(i)->text() + "\n";
    }
    settings.setValue("OperatorDisplayVariable", variableList);

    QString propramList = "";
    for (int i = 0; i < ui->lwOperatorRobotGcodeProgram->count(); i++)
    {
        propramList += ui->lwOperatorRobotGcodeProgram->item(i)->text() + "\n";
    }
    settings.setValue("OperatorRobotGcodeProgram", propramList);
}

void MainWindow::LoadOperatorSettings()
{
    QSettings settings("customUI.ini", QSettings::IniFormat);

    ui->leAuthorityPassword->setText(settings.value("AdminPassword", "1234").toString());

    QString widgetList = settings.value("OperatorDisplayWidget", "").toString();

    foreach(QString str, widgetList.split('\n'))
    {
        if (str == "")
            continue;

        ui->lwOperatorDisplayWidget->addItem(str);
    }

    QString variableList = settings.value("OperatorDisplayVariable", "").toString();

    foreach(QString str, variableList.split('\n'))
    {
        if (str == "")
            continue;

        ui->lwOperatorDisplayVariable->addItem(str);
    }

    QString propramList = settings.value("OperatorRobotGcodeProgram", "").toString();

    foreach(QString str, propramList.split('\n'))
    {
        if (str == "")
            continue;

        ui->lwOperatorRobotGcodeProgram->addItem(str);
    }
}

RobotWindow* MainWindow::selectedProject() const
{
    const auto* page = qobject_cast<QStackedWidget*>(ui->twProjectManager->currentWidget());
    return page ? qobject_cast<RobotWindow*>(page->currentWidget()) : nullptr;
}

void MainWindow::refreshProjectControls()
{
    const auto* project = selectedProject();
    m_socketStatus->setEndpoint(project ? project->serverEndpoint() : QString());
    QStringList otherPhoneProjects;
    for (int i = 0; i < ui->twProjectManager->count(); ++i) {
        const auto* page = qobject_cast<QStackedWidget*>(ui->twProjectManager->widget(i));
        const auto* other = page ? qobject_cast<RobotWindow*>(page->currentWidget()) : nullptr;
        if (other && other != project && other->phoneControlActive())
            otherPhoneProjects.append(ui->twProjectManager->tabText(i));
    }
    m_socketStatus->setPhoneControl(project && project->phoneControlActive(),
                                    project ? project->phoneControlDeviceCount() : 0, otherPhoneProjects);
    m_socketStatus->setVisible(project != nullptr);
    m_projectSettings->setVisible(project != nullptr);
}

RobotWindow* MainWindow::openProject(const QString& id)
{
    if (auto* project = SoftwareProjectManager->GetProject(id)) {
        ui->twProjectManager->setCurrentWidget(project->parentWidget());
        return project;
    }

    auto& vars = VariableManager::instance();
    const auto name = ProjectManager::displayName(id);
    const bool known = vars.containsFullKeyScoped(id, "Project.DisplayName");
    const bool wasClosed = vars.getVarScoped(id, "Project.Closed", false).toBool();
    if (!known || wasClosed) {
        vars.updateBatchScoped(id, {{"Project.DisplayName", name}, {"Project.Closed", false}});
        vars.scheduleSave();
    }
    auto* stack = new QStackedWidget;
    auto* project = new RobotWindow(stack, id);
    // QMainWindow defaults to a top-level window even with a parent.
    project->setWindowFlags(Qt::Widget);
    project->SetMainStackedWidgetAndPages(ui->stackedWidget, ui->page, ui->pFullTabDisplay, ui->layoutFullTabDisplay);
    project->SetSubStackedWidget(ui->swPageStack);
    stack->addWidget(project);
    SoftwareProjectManager->addProjectTab(stack, name, project);
    connect(project, &RobotWindow::phoneControlStateChanged, this, &MainWindow::refreshProjectControls);
    refreshProjectControls();
    SoftwareLog(tr("Open project: %1").arg(name));
    return project;
}

void MainWindow::SaveProjectToFile()
{
    QPointer<RobotWindow> project = selectedProject();
    if (!project || !RobotWindow::confirmCloseWithPrograms(this, {project.data()}, {}, {}, true) || !project)
        return;
    project->flushPendingUpdates();
    if (VariableManager::instance().saveToQSettings())
        statusBar()->showMessage(tr("Project saved"), 4000);
    else
        QMessageBox::warning(this, tr("Could not save project"),
                             tr("Check the settings folder and try again."));
}

void MainWindow::SelectedTab(QAbstractButton *tabButton)
{
    if (tabButton->text() == "Admin")
    {
        QString currentProject = ui->cbOperatorProject->currentText();

        InitProjectToOperator();

        ui->cbOperatorProject->setCurrentText(currentProject);

        on_cbOperatorProject_currentIndexChanged(ui->cbOperatorProject->currentIndex());
    }
}

void MainWindow::Log(QString msg)
{
    ui->teLoggingBox->moveCursor (QTextCursor::End);
    ui->teLoggingBox->insertPlainText(msg);
    ui->teLoggingBox->moveCursor(QTextCursor::End);
}

void MainWindow::UpdateVarToTreeView(QString key, QVariant value)
{
    QStandardItem *parent = VariableTreeModel.invisibleRootItem();
    QStringList parts = key.split('.');

    for (int i = 0; i < parts.count() - 1; ++i) {
        QString part = parts[i];
        QStandardItem *child = nullptr;
        for (int j = 0; j < parent->rowCount(); ++j) {
            if (parent->child(j)->text() == part) {
                child = parent->child(j);
                break;
            }
        }
        if (!child) {
            child = new QStandardItem(part);
            // Style parent/folder items
            child->setForeground(QColor(150, 255, 150)); // Light green for folders
            child->setFont(QFont("Consolas", 10, QFont::Bold));
            parent->appendRow(child);
        }
        parent = child;
    }
    bool found = false;
    for (int i = 0; i < parent->rowCount(); ++i) {
        if (parent->child(i)->text() == parts.last()) {
            // Update existing value with proper styling
            QStandardItem* valueItem = parent->child(i, 1);
            if (valueItem) {
                valueItem->setText(value.toString());
                valueItem->setForeground(QColor(255, 255, 180)); // Light yellow for values
                valueItem->setFont(QFont("Consolas", 10, QFont::Normal));
            }
            found = true;
            break;
        }
    }
    if (!found) {
        QStandardItem* keyItem = new QStandardItem(parts.last());
        QStandardItem* valueItem = new QStandardItem(value.toString());
        
        // Style the key item
        keyItem->setForeground(QColor(180, 180, 255)); // Light blue for keys
        keyItem->setFont(QFont("Consolas", 10, QFont::Bold));
        
        // Style the value item  
        valueItem->setForeground(QColor(255, 255, 180)); // Light yellow for values
        valueItem->setFont(QFont("Consolas", 10, QFont::Normal));
        
        parent->appendRow(QList<QStandardItem*>() << keyItem << valueItem);
    }
}

void MainWindow::RemoveVarFromTreeView(const QString &key)
{
    QStandardItem *parent = VariableTreeModel.invisibleRootItem();
    QStringList parts = key.split('.');

    for (int i = 0; i < parts.count() - 1; ++i) {
        QString part = parts[i];
        QStandardItem *child = nullptr;
        for (int j = 0; j < parent->rowCount(); ++j) {
            if (parent->child(j)->text() == part) {
                child = parent->child(j);
                break;
            }
        }
        if (!child) {
            // Stop when a key segment cannot be found.
            return;
        }
        parent = child;
    }

    // Find and remove the requested item.
    for (int i = 0; i < parent->rowCount(); ++i) {
        if (parent->child(i)->text() == parts.last()) {
            parent->removeRow(i);
            break;
        }
    }
}

void MainWindow::SetLoadingIconRun(bool isRun)
{
//    QMovie* movie = ui->lbLoadingIcon->movie();

//    if (movie == NULL)
//    {
//        movie = new QMovie(":/icon/deltax-loading.gif");
//        ui->lbLoadingIcon->setMovie(movie);
//    }

//    if (isRun == false)
//    {
//        ui->lbLoadingIcon->hide();
//        movie->stop();
//    }
//    else
//    {
//        ui->lbLoadingIcon->show();
//        movie->start();
//    }

}

void MainWindow::onTreeViewItemClicked(const QModelIndex &index)
{
    if (!index.isValid()) {
        return;
    }

    QStandardItem *item = VariableTreeModel.itemFromIndex(index);
    if (!item) {
        return;
    }

    QStandardItem *parentItem = item->parent();
    if (!parentItem) {
        return;
    }

    if (index.row() < 0 || index.row() >= parentItem->rowCount() || parentItem->columnCount() < 2) {
        return;
    }

    QStandardItem *keyItem = parentItem->child(index.row(), 0);
    if (!keyItem) {
        return;
    }

    QString key = keyItem->text();
    if (key.isEmpty()) {
        return;
    }

    // Build the current item's path from parent names: "item1.item2.item3".
    for (QStandardItem *parent = parentItem; parent != nullptr; parent = parent->parent()) {
        key = parent->text() + "." + key;
    }

    QStandardItem *valueItem = parentItem->child(index.row(), 1);
    if (!valueItem) {
        return;
    }

    QString value = valueItem->text();
    if (value.isEmpty()) {
        return;
    }

    ui->leUpdateKey->setText(key);
    ui->leUpdateValue->setText(value);
}


MainWindow::~MainWindow()
{
    qDebug() << "MainWindow::~MainWindow";
    // Auto-save settings before destroying
    if (m_settingsPanel) {
        m_settingsPanel->autoSaveSettings();
    }
    
    delete ui;
}

void MainWindow::on_pbApplyOperator_clicked()
{
    SoftwareAuthority->SetPassword(ui->leAuthorityPassword->text());
    SoftwareAuthority->ApplyOperatorSettings();

    Dashboard->Pass = ui->leAuthorityPassword->text();

    SaveOperatorSettings();

    ui->tbHome->click();

    Dashboard->Lock = true;

    SoftwareAuthority->Name = ui->leOperatorTitle->text();
    ui->lbOperatorTitile->setText(SoftwareAuthority->Name);

}


void MainWindow::on_pbSwitchProgramer_clicked()
{
    bool ok;
    QString text = QInputDialog::getText(this, tr("Permission"),
                                         tr("Password (default \"1234\"):"), QLineEdit::Password, "1234", &ok);
    if (ok && !text.isEmpty())
    {
        if (SoftwareAuthority->IsPassword(text) == true)
        {
            SoftwareAuthority->ReturnProgramer();
            Dashboard->Lock = false;
            ui->tbAuthority->click();
        }
        else
        {
            QMessageBox::information(this, "Wrong", "You have entered the wrong password!");
            return;
        }
    }


}


void MainWindow::on_pbAddVarToOperatorDisplay_clicked()
{
    QString projectName = ui->cbOperatorProject->currentText().replace(" ", "");
    QString robotName = ui->cbOperatorRobotDisplay->currentText().replace(" ", "");
    QString var = ui->leOperatorVar->text().replace("#", "");
    QString fullVarName = projectName + "." + robotName + "." + var + ":" + ui->leOperatorVarName->text();
    ui->lwOperatorDisplayVariable->addItem(fullVarName);
}


void MainWindow::on_pbAddOperatorDisplayWidget_clicked()
{
    QString projectName = ui->cbOperatorProject->currentText();
    QString robotName = ui->cbOperatorRobotDisplay->currentText();
    QString fullVarName = projectName + "/" + robotName + "/" + ui->cbOperatorDisplayWidget->currentText();
    ui->lwOperatorDisplayWidget->addItem(fullVarName);
}


void MainWindow::on_pbDeleteOperatorDisplayWidget_clicked()
{
    ui->lwOperatorDisplayWidget->takeItem(ui->lwOperatorDisplayWidget->currentRow());
}


void MainWindow::on_pbDeleteOperatorVar_clicked()
{
    QList<QListWidgetItem*> items = ui->lwOperatorDisplayVariable->selectedItems();

    foreach(QListWidgetItem* item, items)
    {
        ui->lwOperatorDisplayVariable->takeItem(ui->lwOperatorDisplayVariable->currentRow());
    }
}


void MainWindow::on_cbOperatorProject_currentIndexChanged(int index)
{
    if (index == -1)
        return;

    ui->cbOperatorRobotDisplay->clear();
    ui->cbOperatorRobot->clear();

    ui->cbOperatorGcodeProgram->clear();

//    ui->cbOperatorGcodeProgram->addItems("");
}

void MainWindow::on_pbStartSystem_clicked()
{
//    if (SoftwareAuthority->robotManager == NULL)
//        return;

    for(int i = 0; i < SoftwareAuthority->RobotEnableList.count(); i++)
    {
        QCheckBox* robotEnable = SoftwareAuthority->RobotEnableList.at(i);
        if (robotEnable->isChecked() == false)
            continue;

//        RobotWindow* robotWindow = SoftwareAuthority->robotManager->GetRobot(robotEnable->text());

//        foreach(QString robotGcode, SoftwareAuthority->operatorGcodeProgram)
//        {
//            QStringList paras = robotGcode.split(':');
//            if (robotWindow->Name == paras[0])
//            {
//                robotWindow->ClickExecuteButton(true);
//            }
//        }

    }
}

void MainWindow::on_pbStopSystem_clicked()
{
//    if (SoftwareAuthority->robotManager == NULL)
//        return;

//    SoftwareAuthority->robotManager->Stop();
}

void MainWindow::on_pbAddOperatorGcodeProgram_clicked()
{
    QString projectName = ui->cbOperatorProject->currentText().replace(" ", "");
    QString robotName = ui->cbOperatorRobot->currentText().replace(" ", "");
    QString programName = ui->cbOperatorGcodeProgram->currentText();
    QString fullVarName = robotName + ":\"" + programName + "\"";

    bool isNew = true;

    for (int i = 0; i < ui->lwOperatorRobotGcodeProgram->count(); i++)
    {
        QString row = ui->lwOperatorRobotGcodeProgram->item(i)->text();
        QStringList paras = row.split(':');

        if (paras[0] == robotName)
        {
            isNew = false;
            ui->lwOperatorRobotGcodeProgram->takeItem(i);
            break;
        }
    }

    ui->lwOperatorRobotGcodeProgram->addItem(fullVarName);
}


void MainWindow::on_pbDeleteOperatorGcodeProgram_clicked()
{
    QList<QListWidgetItem*> items = ui->lwOperatorRobotGcodeProgram->selectedItems();

    ui->lwOperatorRobotGcodeProgram->takeItem(ui->lwOperatorRobotGcodeProgram->currentRow());

}


void MainWindow::on_tbExpandLoggingBox_clicked()
{
    const bool expanded = ui->teLoggingBox->maximumHeight() > 100;
    if (expanded) {
        ui->teLoggingBox->setMinimumHeight(0);
        ui->teLoggingBox->setMaximumHeight(34);
        ui->tbExpandLoggingBox->setToolTip(tr("Show logs"));
    } else {
        ui->teLoggingBox->setMinimumHeight(300);
        ui->teLoggingBox->setMaximumHeight(300);
        ui->tbExpandLoggingBox->setToolTip(tr("Hide logs"));
    }
}

void MainWindow::on_pbUpdateVarDisplay_clicked()
{
    VariableManager::instance().updateVar(ui->leUpdateKey->text(), ui->leUpdateValue->text());
}


void MainWindow::on_pbDeleteSelectedVar_clicked()
{
    QModelIndexList selectedIndexes = ui->tvVariables->selectionModel()->selectedIndexes();
    if(!selectedIndexes.isEmpty())
    {
        // Assuming you are using QStandardItemModel
        QStandardItemModel* model = qobject_cast<QStandardItemModel*>(ui->tvVariables->model());
        if(model)
        {
            // Get the index of the selected item
            QModelIndex index = selectedIndexes.first();
            // Get the item of the model
            QStandardItem* item = model->itemFromIndex(index);
            // Remove the item
            model->removeRow(item->row(), index.parent());

            VariableManager::instance().removeVar(ui->leUpdateKey->text());
        }
    }
}

void MainWindow::SetDefaultPage(PageType pageType)
{
    QWidget* targetPage = nullptr;
    QAbstractButton* targetButton = nullptr;
    
    switch (pageType) {
        case PAGE_VARIABLE:
            targetPage = ui->pVariable;
            targetButton = ui->tbVariable;
            break;
        case PAGE_OPERATOR:
            targetPage = ui->pOperator;
            targetButton = ui->tbHome; // Note: tbHome shows Operator page
            break;
        case PAGE_HOME:
            // PAGE_HOME is not implemented in current UI
            break;
        case PAGE_MARKET:
            targetPage = ui->pMarket;
            targetButton = ui->tbMarket;
            break;
        case PAGE_DOCUMENT:
            targetPage = ui->pDocument;
            targetButton = ui->tbDocument;
            break;
        case PAGE_AUTHORITY:
            targetPage = ui->pAuthority;
            targetButton = ui->tbAuthority;
            break;
        case PAGE_COMMUNITY:
            targetPage = ui->pCommunity;
            targetButton = ui->tbCommunity;
            break;
        case PAGE_SETTING:
            targetPage = ui->pSetting;
            targetButton = ui->tbSetting;
            break;
        case PAGE_PROJECT:
            targetPage = ui->pProject;
            targetButton = ui->tbProject;
            break;
        default:
            targetPage = ui->pProject; // Default fallback
            targetButton = ui->tbProject;
            break;
    }
    
    if (targetPage) {
        ui->swPageStack->setCurrentWidget(targetPage);
    }
    
    if (targetButton) {
        const QList<QToolButton*> navigationButtons = {
            ui->tbHome, ui->tbProject, ui->tbVariable, ui->tbSetting,
            ui->tbMarket, ui->tbDocument, ui->tbCommunity, ui->tbAuthority
        };
        for (QToolButton* button : navigationButtons) {
            button->setProperty("navigationSelected", button == targetButton);
            button->style()->unpolish(button);
            button->style()->polish(button);
        }
    }
}

void MainWindow::InitVariableTreeView()
{
    // Set up headers for the tree view
    QStringList headers;
    headers << "Variable Key" << "Value";
    VariableTreeModel.setHorizontalHeaderLabels(headers);
    
    // Configure visual properties
    ui->tvVariables->setAlternatingRowColors(true);
    ui->tvVariables->setSelectionBehavior(QAbstractItemView::SelectRows);
    ui->tvVariables->setSelectionMode(QAbstractItemView::SingleSelection);
    ui->tvVariables->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ui->tvVariables->setUniformRowHeights(true);
    ui->tvVariables->setSortingEnabled(false);
    
    // Set header properties
    ui->tvVariables->header()->setStretchLastSection(false);
    ui->tvVariables->header()->setSectionResizeMode(0, QHeaderView::Interactive);
    ui->tvVariables->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    ui->tvVariables->header()->setDefaultSectionSize(200);
    ui->tvVariables->header()->setMinimumSectionSize(100);
    
    // Colors and interaction states come from UiTheme. Keep the data-oriented
    // monospace font local to this tree only.
    QFont variableFont(QStringLiteral("Consolas"), 10);
    variableFont.setStyleHint(QFont::Monospace);
    ui->tvVariables->setFont(variableFont);
    
    // Set default column widths
    ui->tvVariables->setColumnWidth(0, 300);  // Key column
    ui->tvVariables->setColumnWidth(1, 200);  // Value column
    
    // Enable grid lines for better visibility
    ui->tvVariables->setRootIsDecorated(true);
    ui->tvVariables->setIndentation(20);
    
    // Add tooltips to headers
    VariableTreeModel.setHeaderData(0, Qt::Horizontal, "Variable keys in hierarchical structure", Qt::ToolTipRole);
    VariableTreeModel.setHeaderData(1, Qt::Horizontal, "Current values of the variables", Qt::ToolTipRole);
}
