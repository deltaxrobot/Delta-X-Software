#include <QUuid>
#include "WorkcellLayoutWidget.h"
#include "StorageFiles.h"
#include <QDialogButtonBox>
#include <QListWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include "CellPackage.h"
#include <QRegularExpression>
#include "MainWindow.h"
#include "AutomationSetupDialog.h"
#include "AutomationWorkflowDialog.h"
#include "AutomationWorkflow.h"
#include "AutomationRecipe.h"
#include "SoftwareManager.h"
#include "ui_MainWindow.h"
#include "SettingsManager.h"
#include "SettingsPanel.h"
#include "UiTheme.h"
#include "GScriptCliBridge.h"
#include "sdk/DeltaXVersion.h"
#include <QStyle>
#include "CustomerWorkspace.h"
#include <QTextBrowser>
#include <QFileDialog>
#include <QDesktopServices>
#include <QKeyEvent>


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
    setWindowTitle(tr("Delta X Software - Version %1")
                       .arg(QString::fromLatin1(DeltaXVersion::Application)) +
                   (qApp->property("deltaTraining").toBool()?tr(" · Training"):QString()));
    ui->teLoggingBox->setReadOnly(true);
    ui->teLoggingBox->setMinimumHeight(0);
    ui->teLoggingBox->setMaximumHeight(34);
    ui->tbExpandLoggingBox->setToolTip(tr("Show logs"));
    ui->tbExpandLoggingBox->setAccessibleName(tr("Toggle application logs"));

    InitVariables();
    if(!qApp->property("deltaTraining").toBool())new GScriptCliBridge(SoftwareProjectManager, this);

    UiTheme::setControlRole(ui->pbSaveSetting, QStringLiteral("primary"));
    UiTheme::setControlRole(ui->pbApplyOperator, QStringLiteral("primary"));
    UiTheme::setControlRole(ui->pbResetSettings, QStringLiteral("danger"));
    UiTheme::setControlRole(ui->pbRestoreSettings, QStringLiteral("warning"));
    UiTheme::setControlRole(ui->pbDeleteSelectedVar, QStringLiteral("danger"));
    UiTheme::setControlRole(ui->tbExpandLoggingBox, QStringLiteral("quiet"));
    UiTheme::polishWidgetTree(this);
    qApp->installEventFilter(this);
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_F8 && key->modifiers() == Qt::NoModifier) {
            auto* widget = qobject_cast<QWidget*>(watched);
            RobotWindow* owner = nullptr;
            bool ours = false;
            for (auto* ancestor = widget; ancestor; ancestor = ancestor->parentWidget()) {
                if (!owner) owner = qobject_cast<RobotWindow*>(ancestor);
                if (ancestor == this) { ours = true; break; }
            }
            if (ours) {
                key->accept();
                if (event->type() == QEvent::KeyPress && !key->isAutoRepeat()) {
                    if (!owner && SoftwareProjectManager) owner = SoftwareProjectManager->CurrentRobotWindow;
                    if (owner) owner->stopCustomerCell();
                    if (m_customerWorkspace) m_customerWorkspace->refresh();
                }
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::InitVariables()
{
    //-------- Variable -----------

    ui->tvVariables->setModel(&VariableTreeModel);
    VariableManager::instance().addItemModel(&VariableTreeModel);

    // Initialize and style the variable tree view
    InitVariableTreeView();

    m_saveStatus = new QLabel(tr("Saved"),this);
    m_saveStatus->setObjectName("workspaceSaveStatus");
    m_saveStatus->setTextFormat(Qt::PlainText);
    statusBar()->addPermanentWidget(m_saveStatus);
    connect(&VariableManager::instance(),&VariableManager::SaveStateChanged,this,[this](const QString& state,const QString& detail){
        const QMap<QString,QString> labels{{"saved",tr("Saved")},{"unsaved",tr("Unsaved")},{"saving",tr("Saving…")},{"error",tr("Save failed")}};
        m_saveStatus->setText(labels.value(state,state));m_saveStatus->setToolTip(detail);
        UiTheme::setStatusRole(m_saveStatus,state=="error"?"danger":state=="unsaved"?"warning":"muted");
    });
    connect(&VariableManager::instance(), &VariableManager::SaveFailed, this, [this](const QString& reason) {
        statusBar()->showMessage(reason);
        Log(reason + "\n");
    });
    VariableManager::instance().loadFromQSettings();

    connect(ui->tvVariables, &QTreeView::clicked, this, &MainWindow::onTreeViewItemClicked);
    connect(ui->leUpdateKey, &QLineEdit::textEdited, this, [this] {
        // Typing a key is for creation. Select an existing row to edit its captured revision.
        variableEditRevision = 0;
    });
    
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

    connect(&timer1, &QTimer::timeout, this, &MainWindow::SaveProjectToFile);
//    timer1.start(5000);

    SetLoadingIconRun(true);

    // ---- Check software version ----

    DeltaXVersionManager = new VersionManager(this);
    DeltaXVersionManager->CurrentVersion =
        QString::fromLatin1(DeltaXVersion::Application);
    DeltaXVersionManager->SoftwareName = "DeltaXSoftware";
    DeltaXVersionManager->CheckNewVersion(true);

    // ----- Init Pointer -----
    SoftwareManager::GetInstance()->SoftwarePointer = this;
    SoftwareManager::GetInstance()->SoftwarePath = QApplication::applicationDirPath();

    // ----- Init Settings Panel -----
    m_settingsPanel = new SettingsPanel(ui->twSettingsCategories, this);
    connect(&SettingsManager::instance(),&SettingsManager::settingsError,this,[this](const QString& error){
        statusBar()->showMessage(error);m_saveStatus->setText(tr("Save failed"));m_saveStatus->setToolTip(error);UiTheme::setStatusRole(m_saveStatus,"danger");
    });
    
    if(!SettingsManager::instance().storageError().isEmpty()) {
        m_saveStatus->setText(tr("Save failed"));m_saveStatus->setToolTip(SettingsManager::instance().storageError());
        UiTheme::setStatusRole(m_saveStatus,"danger");
    }
    ui->pbBackupSettings->setToolTip(tr("Back up application preferences. Use Export cell for project programs, configuration and assets."));
    ui->pbRestoreSettings->setToolTip(tr("Restore application preferences. Project data and recovery records are unchanged."));
    // Connect settings buttons
    connect(ui->pbSaveSetting, &QPushButton::clicked, m_settingsPanel, &SettingsPanel::onSaveSettings);
    connect(ui->pbResetSettings, &QPushButton::clicked, m_settingsPanel, &SettingsPanel::onResetSettings);
    connect(ui->pbBackupSettings, &QPushButton::clicked, m_settingsPanel, &SettingsPanel::onBackupSettings);
    connect(ui->pbRestoreSettings, &QPushButton::clicked, m_settingsPanel, &SettingsPanel::onRestoreSettings);

    //------- Dasboard --------
    Dashboard = new TabDashboard(this);
    Dashboard->InitPanel(ui->wgLeftPanel, ui->swPageStack);
    Dashboard->InitPage(ui->tbProject, ui->pProject);
    Dashboard->InitPage(ui->tbVariable, ui->pVariable);
    Dashboard->InitPage(ui->tbSetting, ui->pSetting);
    Dashboard->InitPage(ui->tbMarket, ui->pMarket);
    Dashboard->InitPage(ui->tbDocument, ui->pDocument);
    Dashboard->InitPage(ui->tbCommunity, ui->pCommunity);
    Dashboard->InitPage(ui->tbAuthority, ui->pAuthority);
    connect(Dashboard, &TabDashboard::TabChanged, this, &MainWindow::SelectedTab);

    InitVisible();
    

//    ui->tbHome->click();

    //-------- UX --------

    teSoftwareLog = ui->teLoggingBox;




    //------- Project Manager --------
    SoftwareProjectManager = new ProjectManager(this);
    SoftwareProjectManager->InitTabManager(ui->twProjectManager);
    SoftwareProjectManager->InitAddNewTab(ui->tabAddNewButton);
    SoftwareProjectManager->IsNewTabSlotOutside = true;

    SoftwareManager::GetInstance()->SoftwareProjectManager = SoftwareProjectManager;
    connect(&VariableManager::instance(),&VariableManager::WorkspaceAboutToReload,this,[this]{
        timer1.stop();
        SoftwareProjectManager->CurrentRobotWindow=nullptr;
        const auto cells=SoftwareProjectManager->RobotWindows;
        SoftwareProjectManager->RobotWindows.clear();
        QSignalBlocker block(ui->twProjectManager);
        for(auto* cell:cells) {
            cell->prepareShutdown();
            auto* page=ui->twProjectManager->widget(0);
            ui->twProjectManager->removeTab(0);delete page;
        }
    });
    connect(&VariableManager::instance(),&VariableManager::WorkspaceReloaded,this,[this]{
        const auto scopes=VariableManager::instance().getVar("Workspace.Projects").toStringList();
        for(const auto& scope:scopes)
            if(QRegularExpression("^(project[0-9]+|cell_[a-f0-9]{32})$").match(scope).hasMatch()&&!SoftwareProjectManager->GetProject(scope))addProject(scope);
        LoadOperatorSettings();
        if(SettingsManager::instance().getGeneralSettings().autoSaveProject)timer1.start();
        if(m_customerWorkspace)m_customerWorkspace->refresh();
    });

    connect(SoftwareProjectManager, SIGNAL(NewTab_Signal(int)), SLOT(AddNewProjectAndRobot(int)));

    auto& variables = VariableManager::instance();
    QStringList scopes = variables.getVar("Workspace.Projects").toStringList();
    if (!variables.containsFullKey("Workspace.Projects")) {
        // Migrate every legacy scope, including gaps left by older versions.
        for (const auto& key : variables.keys({}, false)) {
            const QString root = key.section('.', 0, 0);
            if (QRegularExpression("^project[0-9]+$").match(root).hasMatch() && !scopes.contains(root))
                scopes.append(root);
        }
        scopes.sort();
    }
    for (const auto& scope : scopes) {
        if (QRegularExpression("^(project[0-9]+|cell_[a-f0-9]{32})$").match(scope).hasMatch() &&
            !SoftwareProjectManager->GetProject(scope)) addProject(scope);
    }
    variables.updateVar("Workspace.Projects", scopes);

    InitProjectUX();
    LoadOperatorSettings();
    auto applyAutosave = [this] {
        const auto general = SettingsManager::instance().getGeneralSettings();
        timer1.setInterval(qBound(1000, general.autoSaveInterval, 60000));
        if (general.autoSaveProject) timer1.start(); else timer1.stop();
    };
    applyAutosave();
    connect(&SettingsManager::instance(), &SettingsManager::settingsChanged, this,
            [applyAutosave](const QString& category, const QString&) { if (category == "General") applyAutosave(); });

    //------------- Init Widgets -----------
    // Expand only top level items for better performance
    ui->tvVariables->expandToDepth(1);

    //--------- Init Dialog -------------
    CloseDialog = new SmartDialog(this);
    CloseDialog->SetType(CloseDialog->CLOSE_DIALOG);

    //--------- Authority ---------
    SoftwareAuthority = new Authority(this);
    SoftwareAuthority->wgOperatorDisplay = ui->wgOperatorDisplay;
    SoftwareAuthority->gvOperatorViewer = ui->gvOperatorViewer;
    SoftwareAuthority->twOperatorParameter = ui->twOperatorParameter;
    SoftwareAuthority->lwOperatorDisplayWidget = ui->lwOperatorDisplayWidget;
    SoftwareAuthority->lwOperatorDisplayVariable = ui->lwOperatorDisplayVariable;
    SoftwareAuthority->lwOperatorGcodeProgram = ui->lwOperatorRobotGcodeProgram;
    SoftwareAuthority->fOperatorRobotOnOffPanel = ui->fOperatorRobotOnOffPanel;
    SoftwareAuthority->layoutOperatorRobotOnOff = ui->layoutOperatorRobotOnOff;


    connect(&VariableManager::instance(), SIGNAL(varUpdated(QString, QVariant)), SoftwareAuthority, SLOT(UpdateVariableToDisplay(QString, QVariant)));
    connect(&VariableManager::instance(), &VariableManager::varsUpdated, SoftwareAuthority,
            [this](const QHash<QString, QVariant>& values) {
        for (auto entry = values.cbegin(); entry != values.cend(); ++entry)
            SoftwareAuthority->UpdateVariableToDisplay(entry.key(), entry.value());
    });

    Dashboard->SoftwareAuthority = SoftwareAuthority;
    InitCustomerExperience();
    QTimer::singleShot(0, this, [this] {
        for (auto* cell : SoftwareProjectManager->RobotWindows)
            cell->restoreStartupConnections();
    });

//    InitProjectToOperator();

//    on_pbApplyOperator_clicked();

    SetLoadingIconRun(false);

//    qDebug() << time.elapsed() - start;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    qDebug() << "MainWindow::closeEvent triggered";
    bool result = CloseDialog->PopUp("Close software", "Do you want to close the software?");
    qDebug() << "MainWindow::closeEvent dialog result =" << result;

    if(result == false)
    {
        qDebug() << "MainWindow::closeEvent ignored";
        event->ignore();
    }
    else
    {
        for (auto* cell : SoftwareProjectManager->RobotWindows) cell->prepareShutdown();
        QString error;
        if(!saveWorkspaceNow(&error) || (m_settingsPanel && !m_settingsPanel->autoSaveSettings())) {
            QMessageBox::warning(this,tr("Not saved"),error.isEmpty()?tr("Could not save preferences. The application remains open."):error);
            event->ignore();return;
        }
        
        for (auto* cell : SoftwareProjectManager->RobotWindows) {
            if (!cell->prepareForDestruction(&error)) {
                QMessageBox::warning(this, tr("Waiting for worker"), error);
                event->ignore(); return;
            }
        }
        qDebug() << "MainWindow::closeEvent accepting and calling qApp->exit()";
        qApp->exit();
        event->accept();
    }
}

void MainWindow::InitProjectUX()
{
    connect(ui->tbOpenProject, &QPushButton::clicked, this, &MainWindow::OpenProjectFromFile);
    ui->tbOpenProject->setToolTip(tr("Import cell · menu: reopen a saved cell"));
    auto* openMenu = new QMenu(ui->tbOpenProject);
    auto* reopen = openMenu->addAction(tr("Reopen cell…"));
    ui->tbOpenProject->setMenu(openMenu);
    ui->tbOpenProject->setPopupMode(QToolButton::MenuButtonPopup);
    connect(reopen, &QAction::triggered, this, [this] {
        QStringList scopes, names;
        for (const auto& key : VariableManager::instance().keys({}, false)) {
            const QString scope = key.section('.', 0, 0);
            if (!QRegularExpression("^(project[0-9]+|cell_[a-f0-9]{32})$").match(scope).hasMatch() ||
                scopes.contains(scope) || SoftwareProjectManager->GetProject(scope)) continue;
            scopes.append(scope);
            names.append(VariableManager::instance().getVarScoped(scope, "DisplayName", scope).toString() + " · " + scope.right(8));
        }
        if (scopes.isEmpty()) { QMessageBox::information(this, tr("Reopen cell"), tr("No closed cells.")); return; }
        bool accepted = false;
        const QString choice = QInputDialog::getItem(this, tr("Reopen cell"), tr("Cell"), names, 0, false, &accepted);
        if (accepted) addProject(scopes.at(names.indexOf(choice)));
    });
    auto* exportCell = new QAction(tr("Export cell…"), this);
    ui->tbSaveProject->setContextMenuPolicy(Qt::ActionsContextMenu);
    ui->tbSaveProject->addAction(exportCell);
    auto* saveMenu = new QMenu(ui->tbSaveProject);
    saveMenu->addAction(exportCell);
    auto* history=saveMenu->addAction(tr("History…"));
    history->setObjectName("workspaceHistory");
    connect(history,&QAction::triggered,this,&MainWindow::showWorkspaceHistory);
    ui->tbSaveProject->setMenu(saveMenu);
    ui->tbSaveProject->setPopupMode(QToolButton::MenuButtonPopup);
    connect(exportCell, &QAction::triggered, this, &MainWindow::ExportCellPackage);
    ui->tbSaveProject->setToolTip(tr("Save workspace · menu: export a portable cell package"));
    connect(ui->tbSaveProject, SIGNAL(clicked()), this, SLOT(SaveProjectToFile()));
}

void MainWindow::InitVisible()
{
    ui->tbSetting->setVisible(true);
    ui->tbHome->setVisible(true);
    ui->tbCommunity->setVisible(false);
    ui->tbDocument->setVisible(true);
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

void MainWindow::InitCustomerExperience()
{
    ui->tbHome->setText(tr("Operate"));
    ui->tbHome->setToolTip(tr("Run configured jobs and monitor each cell"));
    ui->tbProject->setText(tr("Setup"));
    ui->tbProject->setToolTip(tr("Devices, cameras, calibration and programs"));
    ui->tbVariable->setText(tr("Advanced"));
    ui->tbVariable->setToolTip(tr("Advanced: inspect and edit application variables"));
    ui->tbDocument->setText(tr("Help"));
    ui->tbDocument->setToolTip(tr("Offline guides and customer diagnostics"));
    ui->tbSaveProject->setAccessibleName(tr("Save workspace"));
    ui->tbOpenProject->setAccessibleName(tr("Import or reopen a cell"));
    ui->tbSetting->setText(tr("Settings"));
    ui->tbSaveProject->setText(tr("Save"));
    ui->tbOpenProject->setText(tr("Open"));
    ui->tbSaveProject->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    ui->tbOpenProject->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    ui->verticalSpacer_5->changeSize(0,12,QSizePolicy::Minimum,QSizePolicy::Fixed);
    ui->verticalSpacer_3->changeSize(0,16,QSizePolicy::Minimum,QSizePolicy::Fixed);
    m_customerWorkspace = new CustomerWorkspace(SoftwareProjectManager, ui->swPageStack);
    ui->swPageStack->addWidget(m_customerWorkspace);
    Dashboard->InitPage(ui->tbHome, m_customerWorkspace);
    connect(m_customerWorkspace, &CustomerWorkspace::newCellRequested, this, [this] {
        auto* cell = AddNewProjectAndRobot(0);
        m_customerWorkspace->selectCell(cell->ProjectName);
        OpenCustomerSetup(cell->ProjectName, "devices");
    });
    connect(m_customerWorkspace, &CustomerWorkspace::importCellRequested, this, &MainWindow::OpenProjectFromFile);
    connect(m_customerWorkspace,&CustomerWorkspace::buildCellRequested,this,[this]{
        WorkcellLayoutDialog dialog({},this);
        if(dialog.exec()==QDialog::Accepted)createLayoutCell(dialog.scene());
    });
    connect(m_customerWorkspace,&CustomerWorkspace::simulationRequested,this,[this]{auto* cell=createSimulationCell();OpenCustomerSetup(cell->ProjectName,"feeder");});
    connect(m_customerWorkspace,&CustomerWorkspace::orientedPickRequested,this,[this]{
        createLayoutCell(WorkcellScene::orientedStarter(),nullptr,false,true);
    });
    connect(m_customerWorkspace,&CustomerWorkspace::runDemoRequested,this,[this]{
        auto* demo = createLayoutCell(WorkcellScene::orientedStarter(), nullptr, false, true);
        if (demo) {
            if (auto* run = demo->findChild<QPushButton*>("runInclinedPick"))
                run->click();
        }
    });
    connect(m_customerWorkspace,&CustomerWorkspace::diagonalPickRequested,this,[this]{
        createLayoutCell(WorkcellScene::diagonalStarter(),nullptr,false,true);
    });
    connect(m_customerWorkspace,&CustomerWorkspace::inclinedPickRequested,this,[this]{
        createLayoutCell(WorkcellScene::inclinedStarter(),nullptr,false,true);
    });
    connect(m_customerWorkspace,&CustomerWorkspace::upstreamPickRequested,this,[this]{
        createLayoutCell(WorkcellScene::upstreamStarter(),nullptr,false,true);
    });
    connect(m_customerWorkspace,&CustomerWorkspace::rotatingPickRequested,this,[this]{
        auto layout=WorkcellScene::starter();auto robot=layout["robot0"].toObject();
        robot["model"]="Delta X S V6";layout["robot0"]=robot;
        layout["encoder0"]=WorkcellScene::defaults("encoder0");
        createLayoutCell(layout,nullptr,true);
    });
    connect(m_customerWorkspace,&CustomerWorkspace::conveyorSimulationRequested,this,[this]{auto* cell=createSimulationCell(true);OpenCustomerSetup(cell->ProjectName,"feeder");});
    connect(m_customerWorkspace, &CustomerWorkspace::setupRequested, this, &MainWindow::OpenCustomerSetup);
    connect(m_customerWorkspace, &CustomerWorkspace::cellSelected, this, [this](const QString& scope) {
        auto* cell = SoftwareProjectManager->GetProject(scope); if (!cell) return;
        const int index = SoftwareProjectManager->RobotWindows.indexOf(cell);
        ui->twProjectManager->setCurrentIndex(index); SoftwareProjectManager->ChangeProjectTab(index);
    });
    if (auto* cell = SoftwareProjectManager->CurrentRobotWindow) m_customerWorkspace->selectCell(cell->ProjectName);
    auto* layout = new QVBoxLayout(ui->pDocument); layout->setContentsMargins(24,20,24,20);
    auto* row = new QHBoxLayout;
    auto* topic = new QComboBox(ui->pDocument); topic->setObjectName("customerHelpTopic");
    const QList<QPair<QString,QString>> guides = {
        {tr("Getting started"), "customer-guide.md"}, {tr("Automation workflows"), "automation-setup.md"},
        {tr("Delta X 2 · Conveyor tutorial"), "delta-x2-conveyor-tutorial.md"},
        {tr("Delta X 2 · Conveyor tutorial (VI)"), "delta-x2-conveyor-tutorial-vi.md"},
        {tr("Workflow Composer"), "workflow-composer.md"},
        {tr("Spoons → moving boxes"), "spoon-two-belts-operator-guide.md"},
        {tr("Calibration"), "automation-calibration.md"}, {tr("Cameras & detection"), "multi-camera-vision.md"},
        {tr("Vision pick & place"), "object-detector-pick-place.md"}, {tr("G-Script"), "gscript-runtime.md"},
        {tr("Complex automation"), "gscript-complex-automation.md"}, {tr("Socket API"), "socket-api.md"}, {tr("External detectors"), "external-detector.md"}, {tr("Phone control"), "web-control.md"}, {tr("Phone camera"), "phone-camera.md"},
        {tr("Deployment"), "deployment.md"}};
    for (const auto& guide : guides) topic->addItem(guide.first, guide.second);
    topic->setAccessibleName(tr("Help topic")); row->addWidget(topic);
    auto* search = new QLineEdit(ui->pDocument); search->setPlaceholderText(tr("Find in guide"));
    search->setAccessibleName(tr("Find text in the current guide")); row->addWidget(search,1);
    auto* support = new QPushButton(tr("Export diagnostics"),ui->pDocument);
    support->setObjectName("customerExportDiagnostics");
    support->setToolTip(tr("Save version, system and cell/worker status to a JSON file for support. Excludes source code, variables, connection addresses and raw logs."));
    auto* starter=new QPushButton(tr("Use recipe"),ui->pDocument);starter->setObjectName("spoonGuideUseRecipe");
    starter->setToolTip(tr("Open the uncalibrated two-robot, two-encoder spoon recipe in the selected cell. It stays in Logic preview."));
    row->addWidget(starter);
    auto updateStarter=[topic,starter]{starter->setVisible(topic->currentData().toString()=="spoon-two-belts-operator-guide.md");};
    connect(topic,&QComboBox::currentIndexChanged,starter,[updateStarter]{updateStarter();});updateStarter();
    connect(starter,&QPushButton::clicked,this,[this]{
        RobotWindow* cell=nullptr;const auto scope=m_customerWorkspace->selectedScope();
        for(auto* candidate:SoftwareProjectManager->RobotWindows)if(candidate->ProjectName==scope)cell=candidate;
        if(!cell){QMessageBox::information(this,tr("Use recipe"),tr("Create or select a cell first."));return;}
        if(cell->customerStatus()["runningPrograms"].toInt()>0){QMessageBox::information(this,tr("Use recipe"),tr("Stop programs before loading a recipe."));return;}
        QFile file(":/docs/examples/spoon-two-belts.recipe.json");Automation::Recipe recipe;QString error;
        if(!file.open(QIODevice::ReadOnly)||!Automation::Recipe::fromJson(QJsonDocument::fromJson(file.readAll()).object(),&recipe,&error)) {QMessageBox::warning(this,tr("Use recipe"),error.isEmpty()?tr("Recipe unavailable"):error);return;}
        cell->ShowAutomationSetup();
        if(auto* dialog=cell->findChild<AutomationSetupDialog*>())dialog->setRecipe(recipe);
    });
    row->addWidget(support); layout->addLayout(row);
    auto* browser = new QTextBrowser(ui->pDocument); browser->setObjectName("customerHelpBrowser");
    browser->setOpenLinks(false); layout->addWidget(browser,1);
    auto load = [topic,browser] {
        QFile file(":/docs/"+topic->currentData().toString());
        if(file.open(QIODevice::ReadOnly)) {
            browser->document()->setBaseUrl(QUrl("qrc:/docs/"));
            browser->setMarkdown(QString::fromUtf8(file.readAll()));
        }
        else browser->setPlainText(QObject::tr("This guide is unavailable in this build."));
    };
    connect(topic,&QComboBox::currentIndexChanged,browser,[load]{load();}); load();
    connect(search,&QLineEdit::returnPressed,browser,[search,browser] {
        if(!browser->find(search->text())) {browser->moveCursor(QTextCursor::Start);browser->find(search->text());}
    });
    connect(browser,&QTextBrowser::anchorClicked,this,[this,topic,starter](const QUrl& url) {
        if(url.scheme()=="https"||url.scheme()=="http") {QDesktopServices::openUrl(url);return;}
        if (QFileInfo(url.path()).fileName() == "object-detector-parts.png") {
            const auto destination = QFileDialog::getSaveFileName(this, tr("Save practice image"),
                "object-detector-parts.png", tr("PNG image (*.png)"));
            if (destination.isEmpty()) return;
            QFile sample(":/docs/assets/object-detector-parts.png");
            QString error;
            if (!sample.open(QIODevice::ReadOnly) || !StorageFiles::atomic(destination, sample.readAll(), &error))
                QMessageBox::warning(this, tr("Save practice image"),
                    error.isEmpty() ? tr("This practice image is unavailable.") : error);
            return;
        }
        if(QFileInfo(url.path()).fileName()=="inspection-station.workflow.json") {
            auto* cell=SoftwareProjectManager->GetProject(m_customerWorkspace->selectedScope());if(!cell)return;
            QFile file(":/docs/examples/inspection-station.workflow.json");Automation::Workflow::Document doc;QString error;
            if(!file.open(QIODevice::ReadOnly)||!Automation::Workflow::Document::fromJson(QJsonDocument::fromJson(file.readAll()).object(),&doc,&error))return;
            doc.dryRun=true;
            // Populate before exposing the native accessibility tree / first paint.
            auto* composer=cell->createAutomationWorkflowEditor();composer->persistDraft();composer->setDocument(doc);composer->persistDraft();composer->show();composer->raise();composer->activateWindow();return;
        }
        if(QFileInfo(url.path()).fileName()=="spoon-two-belts.recipe.json") {starter->click();return;}
        const int index=topic->findData(QFileInfo(url.path()).fileName());if(index>=0)topic->setCurrentIndex(index);
    });
    connect(support,&QPushButton::clicked,this,[this] {
        const auto path=QFileDialog::getSaveFileName(this,tr("Export diagnostics"),"DeltaX-diagnostics.json",tr("JSON (*.json)"));
        if(path.isEmpty())return;
        QString error;
        if(!m_customerWorkspace->exportDiagnostics(path,&error))QMessageBox::warning(this,tr("Export diagnostics"),error);
        else statusBar()->showMessage(tr("Diagnostics saved"),5000);
    });
    SetDefaultPage(PAGE_OPERATOR);
}

void MainWindow::OpenCustomerSetup(const QString& scope,const QString& section)
{
    auto* cell=SoftwareProjectManager->GetProject(scope);if(!cell)return;
    const int index=SoftwareProjectManager->RobotWindows.indexOf(cell);
    ui->twProjectManager->setCurrentIndex(index);SoftwareProjectManager->ChangeProjectTab(index);
    SetDefaultPage(PAGE_PROJECT);cell->openCustomerSetup(section);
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
    auto& variables=VariableManager::instance();
    auto set=[&](const QString& key,const QVariant& value){variables.updateTypedVarScoped({},"Operator."+key,value);};
    set("AdminPassword", ui->leAuthorityPassword->text());

    QString widgetList = "";
    for (int i = 0; i < ui->lwOperatorDisplayWidget->count(); i++)
    {
        widgetList += ui->lwOperatorDisplayWidget->item(i)->text() + "\n";
    }
    set("OperatorDisplayWidget", widgetList);

    QString variableList = "";
    for (int i = 0; i < ui->lwOperatorDisplayVariable->count(); i++)
    {
        variableList += ui->lwOperatorDisplayVariable->item(i)->text() + "\n";
    }
    set("OperatorDisplayVariable", variableList);

    QString propramList = "";
    for (int i = 0; i < ui->lwOperatorRobotGcodeProgram->count(); i++)
    {
        propramList += ui->lwOperatorRobotGcodeProgram->item(i)->text() + "\n";
    }
    set("OperatorRobotGcodeProgram", propramList);
}

void MainWindow::LoadOperatorSettings()
{
    auto& variables=VariableManager::instance();
    if(!variables.containsFullKey("Operator.AdminPassword")) {
        const QStringList candidates{QCoreApplication::applicationDirPath()+"/customUI.ini",QDir::current().filePath("customUI.ini")};
        for(const auto& file:candidates)if(QFileInfo(file).isFile()) {
            QSettings legacy(file,QSettings::IniFormat);
            for(const auto& key:legacy.allKeys())variables.updateTypedVarScoped({},"Operator."+key,legacy.value(key));
            break;
        }
    }
    auto value=[&](const QString& key,const QVariant& fallback){return variables.getVar("Operator."+key,fallback);};
    ui->lwOperatorDisplayWidget->clear();ui->lwOperatorDisplayVariable->clear();ui->lwOperatorRobotGcodeProgram->clear();

    ui->leAuthorityPassword->setText(value("AdminPassword", "1234").toString());

    QString widgetList = value("OperatorDisplayWidget", "").toString();

    foreach(QString str, widgetList.split('\n'))
    {
        if (str == "")
            continue;

        ui->lwOperatorDisplayWidget->addItem(str);
    }

    QString variableList = value("OperatorDisplayVariable", "").toString();

    foreach(QString str, variableList.split('\n'))
    {
        if (str == "")
            continue;

        ui->lwOperatorDisplayVariable->addItem(str);
    }

    QString propramList = value("OperatorRobotGcodeProgram", "").toString();

    foreach(QString str, propramList.split('\n'))
    {
        if (str == "")
            continue;

        ui->lwOperatorRobotGcodeProgram->addItem(str);
    }
}

QStackedWidget* MainWindow::CreateNewProject(int index)
{
    Q_UNUSED(index);
    auto* stack = new QStackedWidget();
    const QString scope = "cell_" + QUuid::createUuid().toString(QUuid::Id128);
    stack->setProperty("projectScope", scope);
    SoftwareProjectManager->AddNewTab(stack, ui->twProjectManager->count() - 1, tr("Cell"));
    return stack;
}

RobotWindow* MainWindow::AddNewProjectAndRobot(int index)
{
    Q_UNUSED(index);
    return addProject("cell_" + QUuid::createUuid().toString(QUuid::Id128));
}

RobotWindow* MainWindow::createSimulationCell(bool conveyorPacking)
{
    const auto scope="cell_"+QUuid::createUuid().toString(QUuid::Id128);
    auto& variables=VariableManager::instance();
    variables.updateVarScoped(scope,"Simulation.Enabled",true);
    variables.updateVarScoped(scope,"Simulation.Scenario",conveyorPacking ? "conveyor-box" : "feeder-tray");
    const QString base=conveyorPacking ? tr("Conveyor → Box · Simulation") : tr("Feeder → Tray · Simulation");QString display=base;int number=2;
    QStringList names;for(const auto& existing:variables.getVar("Workspace.Projects").toStringList())names.append(variables.getVarScoped(existing,"DisplayName").toString());
    while(names.contains(display))display=base+QString(" %1").arg(number++);
    variables.updateVarScoped(scope,"DisplayName",display);
    auto camera = CellSimulation::cameraConfig(scope); if (conveyorPacking) camera.name = "Cake conveyor camera";
    variables.updateTypedVarScoped(scope,"Vision.Cameras",QString::fromUtf8(QJsonDocument(QJsonArray{camera.toJson()}).toJson(QJsonDocument::Compact)));
    auto* cell=addProject(scope);m_customerWorkspace->selectCell(scope);return cell;
}
RobotWindow* MainWindow::addProject(const QString& scope)
{
    auto& variables = VariableManager::instance();
    auto* stack = new QStackedWidget();
    stack->setProperty("projectScope", scope);
    QStringList usedNames;
    for (const auto& key : variables.keys({}, false))
        if (key.endsWith(".DisplayName")) usedNames.append(variables.getVar(key).toString());
    int number = 1;
    while (usedNames.contains(tr("Cell %1").arg(number))) ++number;
    const QString display = variables.getVarScoped(scope, "DisplayName", tr("Cell %1").arg(number)).toString();
    SoftwareProjectManager->AddNewTab(stack, ui->twProjectManager->count() - 1, display);
    auto* robotWindow = new RobotWindow(this, scope);
    connect(robotWindow, &RobotWindow::objectDetectorGuideRequested, this, [this] {
        auto* topic = ui->pDocument->findChild<QComboBox*>("customerHelpTopic");
        if (topic)
            topic->setCurrentIndex(topic->findData("multi-camera-vision.md"));
        SetDefaultPage(PAGE_DOCUMENT);
    });
    connect(robotWindow,&RobotWindow::hardwareCopyRequested,this,[this,robotWindow]{
        auto sim=robotWindow->DeviceManagerInstance->simulation();
        if(sim && sim->customScene()) createLayoutCell(sim->snapshot()["layout"].toObject(),robotWindow);
    });
    SoftwareProjectManager->RobotWindows.append(robotWindow);
    SoftwareProjectManager->CurrentRobotWindow = robotWindow;
    robotWindow->SetMainStackedWidgetAndPages(ui->stackedWidget, ui->page, ui->pFullTabDisplay, ui->layoutFullTabDisplay);
    robotWindow->SetSubStackedWidget(ui->swPageStack);
    stack->addWidget(robotWindow);
    stack->setCurrentWidget(robotWindow);
    variables.updateVarScoped(scope, "DisplayName", display);
    auto scopes = variables.getVar("Workspace.Projects").toStringList();
    if (!scopes.contains(scope)) scopes.append(scope);
    variables.updateVar("Workspace.Projects", scopes);
    variables.scheduleSave();
    robotWindow->restorePrograms(QJsonArray::fromVariantList(variables.getVarScoped(scope, "Programs.Sources").toList()));
    return robotWindow;
}

void MainWindow::OpenProjectFromFile()
{
    if (SoftwareManager::GetInstance()->RunningScriptCount() > 0) {
        QMessageBox::information(this, tr("Import cell"), tr("Stop programs before importing a cell.")); return;
    }
    const QString path = QFileDialog::getOpenFileName(this, tr("Import cell"), {}, tr("Delta X cell (*.dxcell)"));
    if (path.isEmpty()) return;
    CellPackage::Contents contents; QString error;
    const QString scope = "cell_" + QUuid::createUuid().toString(QUuid::Id128);
    const QString assets = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/cells/" + scope;
    if (!CellPackage::read(path, &contents, &error) || !CellPackage::install(contents, scope, assets, &error)) {
        QMessageBox::warning(this, tr("Import cell"), error); return;
    }
    addProject(scope);
    if (m_customerWorkspace) { m_customerWorkspace->selectCell(scope); OpenCustomerSetup(scope, "programs"); }
    if(!VariableManager::instance().saveNow(&error)) {QMessageBox::warning(this,tr("Cell not saved"),error);return;}
    QMessageBox::information(this, tr("Cell imported"), tr("Review device addresses, program dependencies and calibration before Run. Automation Setup opens in Simulation."));
}

void MainWindow::ExportCellPackage()
{
    if (SoftwareManager::GetInstance()->RunningScriptCount() > 0) {
        QMessageBox::information(this, tr("Export cell"), tr("Stop programs before exporting a cell.")); return;
    }
    const int index = ui->twProjectManager->currentIndex();
    if (index < 0 || index >= SoftwareProjectManager->RobotWindows.size()) return;
    auto* cell = SoftwareProjectManager->RobotWindows.at(index);
    cell->saveWorkspace();
    const QString path = QFileDialog::getSaveFileName(this, tr("Export cell"), "cell.dxcell", tr("Delta X cell (*.dxcell)"));
    if (path.isEmpty()) return;
    const auto recipe=VariableManager::instance().automationDraft(cell->ProjectName);
    QString error;
    if (!CellPackage::save(path, cell->ProjectName, ui->twProjectManager->tabText(index), cell->programSnapshot(), recipe, &error))
        QMessageBox::warning(this, tr("Export cell"), error);
}

bool MainWindow::saveWorkspaceNow(QString* error)
{
    for(auto* cell:SoftwareProjectManager->RobotWindows)cell->saveWorkspace();
    SaveOperatorSettings();
    return VariableManager::instance().saveNow(error);
}
void MainWindow::SaveProjectToFile() { saveWorkspaceNow(); }

bool MainWindow::restoreWorkspaceVersion(const QString& path,QString* error)
{
    if(SoftwareManager::GetInstance()->RunningScriptCount()>0) {if(error)*error=tr("Stop programs before restoring a version.");return false;}
    for(auto* cell:SoftwareProjectManager->RobotWindows) {
        const auto status=cell->customerStatus();
        if(status["runningPrograms"].toInt()||status["queueDepth"].toInt()||status["recoveryRequired"].toBool()||cell->cellStateName()=="Manual") {
            if(error)*error=tr("Stop devices and resolve Recovery before restoring a version.");return false;
        }
    }
    // Reject invalid backups before irreversibly quiescing the current cells.
    if (!VariableManager::validateVersion(path, error)) return false;
    for (auto* cell : SoftwareProjectManager->RobotWindows) cell->saveWorkspace();
    for (auto* cell : SoftwareProjectManager->RobotWindows)
        if (!cell->prepareForDestruction(error)) return false;
    if (VariableManager::instance().restoreVersion(path, error)) return true;
    // A disk conflict/failure can still occur after validation. Rebuild the
    // now-stopped views from the unchanged in-memory workspace, preserving edits.
    emit VariableManager::instance().WorkspaceAboutToReload();
    emit VariableManager::instance().WorkspaceReloaded();
    return false;
}
void MainWindow::showWorkspaceHistory()
{
    auto& variables=VariableManager::instance();
    QDialog dialog(this);dialog.setObjectName("workspaceHistoryDialog");dialog.setWindowTitle(tr("Workspace history"));dialog.resize(610,420);
    auto* layout=new QVBoxLayout(&dialog);
    auto* list=new QListWidget(&dialog);list->setObjectName("workspaceVersions");
    list->setToolTip(tr("Up to 20 previous workspace versions, including programs, cell configuration and automation drafts. External assets retain their paths; use Export cell to transfer assets. Recovery checkpoints are kept separately."));
    const auto directory=StorageFiles::historyDirectory(variables.storagePath());
    for(const auto& name:StorageFiles::versions(variables.storagePath())) {
        auto* item=new QListWidgetItem(QDateTime::fromString(name.section('-',0,0),"yyyyMMddTHHmmsszzz").toString("yyyy-MM-dd HH:mm:ss.zzz")+" UTC",list);
        item->setData(Qt::UserRole,QDir(directory).filePath(name));item->setToolTip(name);
    }
    layout->addWidget(list);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Close,&dialog);
    auto* restore=buttons->addButton(tr("Restore"),QDialogButtonBox::ActionRole);restore->setEnabled(false);
    UiTheme::setControlRole(restore,"warning");
    connect(list,&QListWidget::currentRowChanged,&dialog,[=](int row){restore->setEnabled(row>=0);});
    connect(restore,&QPushButton::clicked,&dialog,[&]{
        if(QMessageBox::question(&dialog,tr("Restore workspace"),tr("Replace the current workspace with this version? Unsaved edits will be discarded."))!=QMessageBox::Yes)return;
        QString error;if(!restoreWorkspaceVersion(list->currentItem()->data(Qt::UserRole).toString(),&error))QMessageBox::warning(&dialog,tr("Restore failed"),error);
        else dialog.accept();
    });
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);layout->addWidget(buttons);dialog.exec();
}

void MainWindow::SelectedTab(QAbstractButton *tabButton)
{
    ui->fFileMenu->setVisible(tabButton != ui->tbHome && tabButton != ui->tbDocument);
    if (tabButton == ui->tbHome && m_customerWorkspace) {
        if (auto* cell = SoftwareProjectManager->CurrentRobotWindow) m_customerWorkspace->selectCell(cell->ProjectName);
        m_customerWorkspace->refresh();
    }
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

    const auto entry = VariableManager::instance().readVersioned({}, key);
    if (!entry.revision) return;
    ui->leUpdateKey->setText(key);
    ui->leUpdateValue->setText(entry.value.canConvert<QString>() ? entry.value.toString() : valueItem->text());
    variableEditRevision = entry.revision;
}


MainWindow::~MainWindow()
{
    qDebug() << "MainWindow::~MainWindow";
    
    for (auto* cell : std::as_const(SoftwareProjectManager->RobotWindows)) delete cell;
    SoftwareProjectManager->RobotWindows.clear();
    teSoftwareLog = nullptr;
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



void MainWindow::openProject(QString fullName)
{
    QSettings* settings = new QSettings(fullName, QSettings::IniFormat);

    SoftwareLog(QString("Load project: ") + fullName);

    int robotNumber = settings->value("Project/RobotNumber").toInt();
    int tabID = ui->twProjectManager->count() - 1; // x
    RobotWindow* robotWindow = AddNewProjectAndRobot(tabID);
//    robotWindow->LoadSettings(settings);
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
    auto& variables = VariableManager::instance();
    const auto key = ui->leUpdateKey->text();
    if (VariableManager::normalizeKey(key).isEmpty()) return;
    if (!variables.writeIfRevision({}, key, variableEditRevision, ui->leUpdateValue->text(),
                                   VariableManager::Persistence::Persistent, true)) {
        statusBar()->showMessage(tr("Variable changed. Select its row again before applying."), 6000);
        return;
    }
    variableEditRevision = 0; // Select again to begin another edit with a fresh value.
}

void MainWindow::on_pbDeleteSelectedVar_clicked()
{
    const auto selected = ui->tvVariables->selectionModel()->selectedRows();
    if (selected.isEmpty() || !variableEditRevision) return;
    const auto index = selected.first();
    auto* item = VariableTreeModel.itemFromIndex(index);
    if (!item) return;
    QString key = item->text();
    for (auto* parent = item->parent(); parent; parent = parent->parent())
        key.prepend(parent->text() + '.');
    if (key != VariableManager::normalizeKey(ui->leUpdateKey->text())) return;
    if (!VariableManager::instance().removeIfRevision(key, variableEditRevision)) {
        statusBar()->showMessage(tr("Variable changed. Select its row again before deleting."), 6000);
        return;
    }
    if (!item->hasChildren())
        VariableTreeModel.removeRow(index.row(), index.parent());
    else if (auto* value = VariableTreeModel.itemFromIndex(index.siblingAtColumn(1)))
        value->setText({});
    variableEditRevision = 0;
    ui->leUpdateKey->clear();
    ui->leUpdateValue->clear();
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
            targetPage = m_customerWorkspace ? static_cast<QWidget*>(m_customerWorkspace) : ui->pOperator;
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
    
    ui->fFileMenu->setVisible(pageType != PAGE_OPERATOR && pageType != PAGE_DOCUMENT);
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
