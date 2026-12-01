#include "SettingsManager.h"
#include "VisionCameraSession.h"
#include "UiTheme.h"
// Program UI adapter. Worker and domain ownership stays in dedicated services.
#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include <QtWidgets>
#include "SoftwareManager.h"
#include "GScriptEditorSupport.h"
#include "AutomationSetupDialog.h"
#include "AutomationWorkflowDialog.h"
#include "FeederTrayDialog.h"
#include "AutomationCalibration.h"
#include "RunJournal.h"
#include "MultiCameraVisionWorkspace.h"
#include "VisionScriptBridge.h"
#include "PluginExtensionRegistry.h"
#include "UnityTool.h"
#include <QDesktopServices>

void RobotWindow::InitGcodeEditorModule()
{
    // ------- Script ---------
    InitScriptThread();
    connect(ConnectionManager, &SocketConnectionManager::gcodeReceived,
            this, &RobotWindow::DispatchRemoteGScript, Qt::UniqueConnection);
    connect(ConnectionManager, &SocketConnectionManager::gscriptEditorReceived,
            this, &RobotWindow::LoadGscriptFromRemote, Qt::UniqueConnection);
    connect(ui->cbProgramThreadID, SIGNAL(currentIndexChanged(int)), this, SLOT(ChangeSelectedEditorThread(int)));

    //----- Gcode Editor -----


    // Thi?t l?p m�u cho van b?n

    // �p d?ng QPalette m?i cho textEdit

    highlighter = new GCodeHighlighter(ui->pteGcodeArea->document());

    auto applyEditorSettings = [this] {
        const auto settings = SettingsManager::instance().getEditorSettings();
        ui->pteGcodeArea->setFont(settings.font);
        ui->pteGcodeArea->document()->setDefaultFont(settings.font);
        ui->pteGcodeArea->setTabWidth(settings.tabSize);
        ui->pteGcodeArea->setLineWrapMode(settings.wordWrap ? QTextEdit::WidgetWidth : QTextEdit::NoWrap);
    };
    applyEditorSettings();
    connect(&SettingsManager::instance(), &SettingsManager::settingsChanged, this,
            [this, applyEditorSettings](const QString& category, const QString&) {
                if (category == "Editor") applyEditorSettings();
                if (category == "General" && externalVisionPythonEdit)
                    externalVisionPythonEdit->setText(SettingsManager::instance().getGeneralSettings().pythonPath);
            });
    InitGScriptWorkspace();

    // ------- Gcode Explorer -----

    QString openPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/programs/" + ProjectName;

    QDir dir(openPath);
    if (!dir.exists())
        dir.mkpath(openPath);

    ui->leGcodeExplorer->setText(openPath);

    explorerModel.setRootPath(QDir::currentPath());
    ui->tvGcodeExplorer->setModel(&explorerModel);
    ui->tvGcodeExplorer->setRootIndex(explorerModel.index(openPath));

    ui->tvGcodeExplorer->setHeaderHidden(true); // Hi?n th? header
    ui->tvGcodeExplorer->header()->setSectionResizeMode(0, QHeaderView::Stretch); // Ch?nh d? r?ng c?t
    ui->tvGcodeExplorer->header()->setSectionHidden(1, true); // ?n c?t Size
    ui->tvGcodeExplorer->header()->setSectionHidden(2, true); // ?n c?t Type
    ui->tvGcodeExplorer->header()->setSectionHidden(3, true); // ?n c?t Type

    QObject::connect(ui->tvGcodeExplorer, &QTreeView::clicked, this, &RobotWindow::LoadGcodeFromFileToEditor);

    QObject::connect(ui->tbBackGcodeFolder, &QPushButton::clicked, this, &RobotWindow::BackParentExplorer);

    QObject::connect(ui->tbNewGcodeFile, &QPushButton::clicked, this, &RobotWindow::CreateNewGcodeFile);

    QObject::connect(ui->tbOpenGcodePath, &QPushButton::clicked, this, &RobotWindow::SelectGcodeExplorer);

    QObject::connect(ui->tbRefreshExplorer, &QPushButton::clicked, this, &RobotWindow::RefreshExplorer);

    QObject::connect(ui->tbDeleteGcodeFile, &QPushButton::clicked, this, &RobotWindow::DeleteGcodeFile);

    // Initialize GScript Help documentation
    InitGScriptHelp();
}

void RobotWindow::initBeltControls(QVBoxLayout* layout)
{
    beltControlsRow = new QWidget(this);
    beltControlsRow->setObjectName("beltControls");
    auto* row = new QHBoxLayout(beltControlsRow);
    row->setContentsMargins(0, 0, 0, 0);
    auto addFeed = [&](const QString& label, const QString& name) {
        auto* spin = new QDoubleSpinBox(beltControlsRow);
        spin->setObjectName(name);
        spin->setAccessibleName(label);
        spin->setRange(0.01, 1000000);
        spin->setDecimals(2);
        spin->setSingleStep(0.5);
        spin->setSuffix(tr(" mm/s"));
        spin->setToolTip(tr("Edit both feeds, then apply them to the next cycle."));
        auto* caption = new QLabel(label, beltControlsRow);
        caption->setBuddy(spin);
        row->addWidget(caption);
        row->addWidget(spin);
        return spin;
    };
    beltOutbound = addFeed(tr("A → B"), "beltOutbound");
    beltReturn = addFeed(tr("B → A"), "beltReturn");
    beltApply = new QPushButton(tr("Apply"), beltControlsRow);
    beltApply->setObjectName("beltApply");
    beltStop = new QPushButton(tr("Stop at A"), beltControlsRow);
    beltStop->setObjectName("beltStopAtA");
    beltStop->setToolTip(tr("Finish the current return to A and verify the robot position."));
    row->addWidget(beltApply);
    row->addWidget(beltStop);
    row->addStretch();
    layout->addWidget(beltControlsRow);
    beltControlsRow->hide();
    connect(beltApply, &QPushButton::clicked, this, [this] {
        if (beltWorker) beltWorker->queueBeltSpeeds(beltRun, beltOutbound->value(), beltReturn->value());
    });
    connect(beltStop, &QPushButton::clicked, this, [this] {
        if (beltWorker) beltWorker->requestBeltStopAtA(beltRun);
    });
    for (auto* spin : {beltOutbound, beltReturn})
        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this] { refreshBeltControls(); });
}

void RobotWindow::refreshBeltControls()
{
    if (!beltControlsRow) return;
    auto* worker = GcodeScripts.value(ui->cbProgramThreadID->currentIndex(), nullptr);
    const auto state = worker ? worker->beltControls() : GcodeScript::BeltControls{};
    if (!state.run) {
        beltControlsRow->hide();
        beltWorker.clear();
        beltRun = 0;
        return;
    }
    if (beltWorker != worker || beltRun != state.run) {
        beltWorker = worker;
        beltRun = state.run;
        const QSignalBlocker blockOut(beltOutbound), blockBack(beltReturn);
        beltOutbound->setValue(state.nextOutbound);
        beltReturn->setValue(state.nextReturn);
    }
    const bool edited = beltOutbound->value() != state.nextOutbound || beltReturn->value() != state.nextReturn;
    const bool pending = state.outbound != state.nextOutbound || state.returning != state.nextReturn;
    const bool valid = beltReturn->value() > beltOutbound->value();
    beltApply->setText(pending && !edited ? tr("Queued") : tr("Apply"));
    beltApply->setToolTip(valid ? tr("Apply both speeds at the next departure from A.")
                                : tr("Return speed must exceed outbound speed."));
    beltApply->setEnabled(!state.stopAtA && valid && edited);
    beltOutbound->setEnabled(!state.stopAtA);
    beltReturn->setEnabled(!state.stopAtA);
    beltStop->setText(state.stopAtA ? tr("Stopping at A…") : tr("Stop at A"));
    beltStop->setEnabled(!state.stopAtA);
    beltControlsRow->show();
}

void RobotWindow::InitGScriptWorkspace()
{
    gscriptValidationTimer = new QTimer(this);
    gscriptValidationTimer->setSingleShot(true);
    gscriptValidationTimer->setInterval(350);
    connect(gscriptValidationTimer, &QTimer::timeout,
            this, &RobotWindow::ValidateGScriptNow);

    gscriptCompletionRefreshTimer = new QTimer(this);
    gscriptCompletionRefreshTimer->setSingleShot(true);
    gscriptCompletionRefreshTimer->setInterval(750);
    connect(gscriptCompletionRefreshTimer, &QTimer::timeout,
            this, &RobotWindow::RefreshGScriptAssistant);

    QWidget* programTab = ui->twGcodeEditor->widget(0);
    if (!programTab)
        return;
    QVBoxLayout* programLayout = qobject_cast<QVBoxLayout*>(programTab->layout());
    if (!programLayout)
        return;

    QFrame* statusBar = new QFrame(programTab);
    statusBar->setObjectName("gscriptStatusBar");
    statusBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    QVBoxLayout* statusLayout = new QVBoxLayout(statusBar);
    statusLayout->setContentsMargins(6, 3, 6, 3);
    statusLayout->setSpacing(4);

    gscriptStatusLabel = new QLabel(tr("Ready"), statusBar);
    gscriptStatusLabel->setObjectName("gscriptStatusLabel");
    cellStateLabel = new QLabel(statusBar);
    cellStateLabel->setObjectName("cellStateLabel");
    gscriptSignatureLabel = new QLabel(statusBar);
    gscriptSignatureLabel->setObjectName("gscriptSignatureLabel");
    gscriptSignatureLabel->setMinimumWidth(0);
    gscriptSignatureLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    gscriptCursorLabel = new QLabel(tr("Ln 1, Col 1"), statusBar);
    gscriptTemplateButton = new QPushButton(tr("New from template"), statusBar);
    gscriptTemplateButton->setToolTip(
        tr("Generate a validated vision or robot worker skeleton"));
    gscriptValidateButton = new QPushButton(tr("Validate"), statusBar);
    gscriptValidateButton->setObjectName("gscriptValidateButton");
    gscriptValidateButton->setToolTip(tr("Analyze the program without moving any device"));
    gscriptDetailsButton = new QToolButton(statusBar);
    gscriptDetailsButton->setObjectName("gscriptDetailsButton");
    gscriptDetailsButton->setText(tr("Details"));
    gscriptDetailsButton->setCheckable(true);
    gscriptDetailsButton->setToolTip(tr("Show problems, watched variables, threads and the device console"));
    gscriptStatusLabel->setWordWrap(true);
    cellStateLabel->setWordWrap(true);
    auto* diagnostics = new QPushButton(tr("Diagnostics"), statusBar);
    diagnostics->setObjectName("cellDiagnosticsButton");
    diagnostics->setToolTip(tr("Inspect workers, queued commands and the persistent run journal"));
    connect(diagnostics, &QPushButton::clicked, this, [this] {
        auto* dialog = new QDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowTitle(tr("Cell diagnostics")); dialog->resize(650, 360);
        auto* layout = new QVBoxLayout(dialog);
        auto* state = new QLabel(dialog); layout->addWidget(state);
        auto* table = new QTableWidget(0, 3, dialog);
        table->setHorizontalHeaderLabels({tr("Worker"), tr("State"), tr("Program")});
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch); layout->addWidget(table);
        auto* journal = new QPushButton(tr("Open journal"), dialog); layout->addWidget(journal);
        journal->setToolTip(RunJournal::path(ProjectName));
        connect(journal, &QPushButton::clicked, dialog, [this] {
            RunJournal::append(ProjectName, "diagnostics.opened");
            QDesktopServices::openUrl(QUrl::fromLocalFile(RunJournal::path(ProjectName)));
        });
        auto update = [this, state, table] {
            state->setText(tr("%1 · %2 workers · %3 queued").arg(m_cellSupervisor->stateName())
                .arg(m_cellSupervisor->activeOwners().size()).arg(m_deviceCommandBroker->pendingCommandCount()));
            state->setToolTip(m_cellSupervisor->faultReason());
            table->setRowCount(GcodeScripts.size());
            for (int i = 0; i < GcodeScripts.size(); ++i) {
                auto* worker = GcodeScripts.at(i);
                const QStringList cells = {worker->ID, QString::fromLatin1(QMetaEnum::fromType<GcodeScript::ExecutionState>().valueToKey(int(worker->State()))), worker->GetProgramName()};
                for (int column = 0; column < cells.size(); ++column)
                    table->setItem(i, column, new QTableWidgetItem(cells.at(column)));
            }
        };
        auto* timer = new QTimer(dialog); timer->setInterval(500);
        connect(timer, &QTimer::timeout, dialog, update); update(); timer->start(); dialog->show();
    });
    auto* healthRow = new QHBoxLayout;
    healthRow->addWidget(diagnostics);
    healthRow->addWidget(cellStateLabel, 1);
    statusLayout->addLayout(healthRow);
    initBeltControls(statusLayout);
    auto* validationRow = new QHBoxLayout;
    validationRow->addWidget(gscriptStatusLabel, 1);
    validationRow->addWidget(gscriptCursorLabel);
    statusLayout->addLayout(validationRow);
    auto* actionsRow = new QHBoxLayout;
    actionsRow->addWidget(gscriptSignatureLabel, 1);
    actionsRow->addWidget(gscriptDetailsButton);
    auto* automationSetup = new QPushButton(tr("Automation Setup"), statusBar);
    automationSetup->setObjectName("automationSetupButton");
    automationSetup->setToolTip(tr("Start from a calibrated operation template, or compose a custom workflow"));
    connect(automationSetup, &QPushButton::clicked, this, &RobotWindow::ShowAutomationSetup);
    auto* feederSetup=new QPushButton(tr("Guided setup…"),statusBar);
    feederSetup->setObjectName("feederTraySetupButton");feederSetup->setToolTip(tr("Guided feeder-to-tray or conveyor-to-box setup, calibration and simulation."));
    connect(feederSetup,&QPushButton::clicked,this,&RobotWindow::ShowFeederTraySetup);
    auto* createMenu = new QToolButton(statusBar);
    createMenu->setObjectName("gscriptCreateMenu");
    createMenu->setText(tr("Create…"));
    createMenu->setPopupMode(QToolButton::InstantPopup);
    createMenu->setToolTip(tr("Create a worker from a template, automation recipe or guided workflow"));
    auto* menu = new QMenu(createMenu);
    auto* conveyor = menu->addAction(tr("Conveyor pick and place…"));
    conveyor->setObjectName("createConveyorPick");
    connect(conveyor, &QAction::triggered, this, &RobotWindow::showConveyorPickSetup);
    auto* beltSpeedTest = menu->addAction(tr("Belt speed test"));
    beltSpeedTest->setObjectName("createBeltSpeedTest");
    beltSpeedTest->setToolTip(tr("Create a preview program for visually matching the robot to a moving belt"));
    connect(beltSpeedTest, &QAction::triggered, this, [this] {
        QFile source(":/script-example/object-detector-pick-place/belt-speed-tune.gcode");
        if (!source.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(this, tr("Belt speed test"), tr("Could not load the test program."));
            return;
        }
        Automation::Build build;
        build.programs.append({tr("Belt speed test"), QString::fromUtf8(source.readAll()), 0});
        QString error;
        if (installAutomationPrograms(build, &error) < 0)
            QMessageBox::warning(this, tr("Belt speed test"), error);
    });
    menu->addSeparator();
    auto* workflowSetup=new QPushButton(tr("Workflow Composer…"),statusBar);
    workflowSetup->setObjectName("workflowComposerButton");
    workflowSetup->setToolTip(tr("Compose operations, branches, waits, loops, resources and procedures into custom workers"));
    connect(workflowSetup,&QPushButton::clicked,this,&RobotWindow::ShowWorkflowComposer);
    for (auto* button : {gscriptTemplateButton, automationSetup, workflowSetup, feederSetup}) {
        auto* action = menu->addAction(button->text());
        action->setToolTip(button->toolTip());
        connect(action, &QAction::triggered, button, &QPushButton::click);
        button->hide();
    }
    createMenu->setMenu(menu);
    actionsRow->addWidget(createMenu);
    actionsRow->addWidget(gscriptValidateButton);
    statusLayout->addLayout(actionsRow);

    gscriptInspectionTabs = new QTabWidget(programTab);
    gscriptInspectionTabs->setObjectName("gscriptInspectionTabs");
    gscriptInspectionTabs->setMaximumHeight(220);
    gscriptInspectionTabs->setDocumentMode(true);

    QWidget* problemsPage = new QWidget(gscriptInspectionTabs);
    QVBoxLayout* problemsLayout = new QVBoxLayout(problemsPage);
    problemsLayout->setContentsMargins(0, 0, 0, 0);
    gscriptProblemsTable = new QTableWidget(0, 4, problemsPage);
    gscriptProblemsTable->setObjectName("gscriptProblemsTable");
    gscriptProblemsTable->setHorizontalHeaderLabels(
        {tr("Severity"), tr("Line"), tr("Code"), tr("Message")});
    gscriptProblemsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    gscriptProblemsTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    gscriptProblemsTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    gscriptProblemsTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    gscriptProblemsTable->verticalHeader()->setVisible(false);
    gscriptProblemsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    gscriptProblemsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    gscriptProblemsTable->setAlternatingRowColors(true);
    problemsLayout->addWidget(gscriptProblemsTable);
    gscriptInspectionTabs->addTab(problemsPage, tr("Problems (0)"));

    QWidget* watchPage = new QWidget(gscriptInspectionTabs);
    QVBoxLayout* watchLayout = new QVBoxLayout(watchPage);
    watchLayout->setContentsMargins(0, 0, 0, 0);
    QHBoxLayout* watchControls = new QHBoxLayout;
    gscriptWatchEdit = new QLineEdit(watchPage);
    gscriptWatchEdit->setPlaceholderText(tr("Pin variable, e.g. Tracking.0.State"));
    QPushButton* addWatchButton = new QPushButton(tr("Add"), watchPage);
    QPushButton* removeWatchButton = new QPushButton(tr("Remove"), watchPage);
    watchControls->addWidget(gscriptWatchEdit, 1);
    watchControls->addWidget(addWatchButton);
    watchControls->addWidget(removeWatchButton);
    gscriptWatchTable = new QTableWidget(0, 3, watchPage);
    gscriptWatchTable->setObjectName("gscriptWatchTable");
    gscriptWatchTable->setHorizontalHeaderLabels({tr("Variable"), tr("Value"), tr("Type")});
    gscriptWatchTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    gscriptWatchTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    gscriptWatchTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    gscriptWatchTable->verticalHeader()->setVisible(false);
    gscriptWatchTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    gscriptWatchTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    watchLayout->addLayout(watchControls);
    watchLayout->addWidget(gscriptWatchTable);
    gscriptInspectionTabs->addTab(watchPage, tr("Watch"));

    QWidget* threadsPage = new QWidget(gscriptInspectionTabs);
    QVBoxLayout* threadsLayout = new QVBoxLayout(threadsPage);
    threadsLayout->setContentsMargins(0, 0, 0, 0);
    gscriptThreadTable = new QTableWidget(0, 5, threadsPage);
    gscriptThreadTable->setObjectName("gscriptThreadTable");
    gscriptThreadTable->setHorizontalHeaderLabels(
        {tr("Thread"), tr("State"), tr("Line"), tr("Device"), tr("Detail")});
    for (int column = 0; column < 4; ++column)
        gscriptThreadTable->horizontalHeader()->setSectionResizeMode(
            column, QHeaderView::ResizeToContents);
    gscriptThreadTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    gscriptThreadTable->verticalHeader()->setVisible(false);
    gscriptThreadTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    gscriptThreadTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    threadsLayout->addWidget(gscriptThreadTable);
    gscriptInspectionTabs->addTab(threadsPage, tr("Threads"));
    connect(gscriptThreadTable, &QTableWidget::cellDoubleClicked,
            this, [this](int row, int) {
        if (row >= 0 && row < GcodeScripts.size())
            ui->cbProgramThreadID->setCurrentIndex(row);
    });

    // Keep inspection tools together instead of permanently compressing the editor.
    ui->saTermite->takeWidget();
    ui->label_5->hide();
    ui->gridLayout_4->setRowStretch(1, 1);
    gscriptInspectionTabs->addTab(ui->wgTermite, tr("Console"));
    ui->verticalLayout_3->removeWidget(ui->fTermite);
    ui->fTermite->hide();
    ui->verticalLayout_3->setStretch(1, 1);
    programLayout->setStretch(programLayout->indexOf(ui->pteGcodeArea), 1);
    programLayout->addWidget(gscriptInspectionTabs);
    programLayout->addWidget(statusBar);
    gscriptInspectionTabs->hide();
    connect(gscriptDetailsButton, &QToolButton::toggled,
            gscriptInspectionTabs, &QWidget::setVisible);

    // Source selection fits on the thread toolbar; it does not need a title row.
    ui->horizontalLayout_120->removeWidget(ui->cbProgramSource);
    ui->horizontalLayout_114->insertWidget(2, ui->cbProgramSource);
    ui->cbProgramSource->setToolTip(tr("Program file source"));
    ui->cbProgramSource->setAccessibleName(tr("Program file source"));
    ui->label_28->setText(tr("Program"));
    ui->cbProgramThreadID->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    ui->cbProgramThreadID->setMinimumContentsLength(5);
    ui->cbProgramThreadID->setMinimumWidth(90);
    ui->cbProgramThreadID->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    ui->cbProgramSource->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    ui->cbProgramSource->setMinimumContentsLength(4);
    ui->cbProgramSource->setMinimumWidth(0);
    ui->cbProgramSource->setMaximumWidth(110);
    ui->horizontalSpacer_118->changeSize(0, 0, QSizePolicy::Expanding, QSizePolicy::Minimum);
    ui->horizontalLayout_2->removeItem(ui->verticalLayout_2);
    ui->verticalLayout_2->setParent(nullptr);
    auto* files = new QWidget(programTab);
    files->setObjectName("gscriptExplorerPanel");
    files->setLayout(ui->verticalLayout_2);
    files->setMaximumWidth(220);
    ui->horizontalLayout_2->insertWidget(0, files, 1);
    auto* filesToggle = new QToolButton(statusBar);
    filesToggle->setObjectName("gscriptFilesToggle");
    filesToggle->setText(tr("Files"));
    filesToggle->setCheckable(true);
    filesToggle->setToolTip(tr("Show program files and variable explorer"));
    actionsRow->insertWidget(1, filesToggle);
    connect(filesToggle, &QToolButton::toggled, this, [this, files, filesToggle](bool shown) {
        files->setProperty("userVisibilityOverride", true);
        if (shown && ui->twModule->width() < 1000)
            setDeviceDockVisible(false, true);
        files->setVisible(shown);
        filesToggle->setChecked(shown);
    });
    files->setVisible(ui->twModule->width() >= 1000);
    { const QSignalBlocker syncing(filesToggle); filesToggle->setChecked(!files->isHidden()); }
    ui->robotTitile_18->hide();
    ui->horizontalLayout_2->setStretch(0, 1);
    ui->horizontalLayout_2->setStretch(1, 4);

    connect(gscriptValidateButton, &QPushButton::clicked,
            this, &RobotWindow::ValidateGScriptNow);
    connect(gscriptTemplateButton, &QPushButton::clicked,
            this, &RobotWindow::ShowGScriptTemplateWizard);
    connect(gscriptProblemsTable, &QTableWidget::cellDoubleClicked,
            this, [this](int row, int) {
        if (row >= 0 && row < gscriptDiagnostics.size())
            ui->pteGcodeArea->goToLine(gscriptDiagnostics.at(row).line);
    });
    connect(ui->pteGcodeArea, &QTextEdit::cursorPositionChanged, this, [this]() {
        const QTextCursor cursor = ui->pteGcodeArea->textCursor();
        if (gscriptCursorLabel)
            gscriptCursorLabel->setText(tr("Ln %1, Col %2")
                .arg(cursor.blockNumber() + 1).arg(cursor.positionInBlock() + 1));
        if (gscriptSignatureLabel) {
            const QString signature = GScriptEditorSupport::signatureHelp(
                cursor.block().text(), cursor.positionInBlock());
            gscriptSignatureLabel->setText(signature);
            gscriptSignatureLabel->setToolTip(signature);
        }
    });
    connect(ui->pteGcodeArea, &QTextEdit::textChanged, this, [this]() {
        if (hasUnsavedGcodeText()) VariableManager::instance().markDirty();
        if (gscriptCompletionRefreshTimer && !gscriptCompletionRefreshTimer->isActive())
            gscriptCompletionRefreshTimer->start();
    });

    auto pinWatch = [this]() {
        if (!gscriptWatchEdit)
            return;
        const QString name = GScriptEditorSupport::normalizeWatchName(gscriptWatchEdit->text());
        if (name.isEmpty()) {
            gscriptWatchEdit->setProperty("validationState", "error");
            gscriptWatchEdit->style()->unpolish(gscriptWatchEdit);
            gscriptWatchEdit->style()->polish(gscriptWatchEdit);
            return;
        }
        gscriptWatchEdit->setProperty("validationState", QVariant());
        gscriptWatchEdit->style()->unpolish(gscriptWatchEdit);
        gscriptWatchEdit->style()->polish(gscriptWatchEdit);
        gscriptPinnedWatch.insert(name);
        gscriptWatchEdit->clear();
        RefreshGScriptRuntimePanels();
    };
    connect(addWatchButton, &QPushButton::clicked, this, pinWatch);
    connect(gscriptWatchEdit, &QLineEdit::returnPressed, this, pinWatch);
    connect(removeWatchButton, &QPushButton::clicked, this, [this]() {
        if (!gscriptWatchTable)
            return;
        const auto rows = gscriptWatchTable->selectionModel()->selectedRows();
        for (const QModelIndex& row : rows) {
            if (QTableWidgetItem* item = gscriptWatchTable->item(row.row(), 0))
                gscriptPinnedWatch.remove(item->data(Qt::UserRole).toString());
        }
        RefreshGScriptRuntimePanels();
    });

    VariableManager& variables = VariableManager::instance();
    auto scheduleCompletionRefresh = [this]() {
        if (gscriptCompletionRefreshTimer && !gscriptCompletionRefreshTimer->isActive())
            gscriptCompletionRefreshTimer->start();
    };
    connect(&variables, &VariableManager::varAdded, this,
            [this, scheduleCompletionRefresh](const QString& key, const QVariant&) {
        if (!gscriptKnownCompletionKeys.contains(key))
            scheduleCompletionRefresh();
    });
    connect(&variables, &VariableManager::varsUpdated, this,
            [this, scheduleCompletionRefresh](const QHash<QString, QVariant>& values) {
        for (auto it = values.cbegin(); it != values.cend(); ++it) {
            if (!gscriptKnownCompletionKeys.contains(it.key())) {
                scheduleCompletionRefresh();
                break;
            }
        }
    });
    connect(&variables, &VariableManager::varsRemoved, this,
            [scheduleCompletionRefresh](const QStringList&) {
        scheduleCompletionRefresh();
    });

    gscriptRuntimeUiTimer = new QTimer(this);
    gscriptRuntimeUiTimer->setTimerType(Qt::CoarseTimer);
    gscriptRuntimeUiTimer->setInterval(200);
    connect(gscriptRuntimeUiTimer, &QTimer::timeout,
            this, &RobotWindow::RefreshGScriptRuntimePanels);
    gscriptRuntimeUiTimer->start();

    ui->pbExecuteGcodes->setText(tr("Run"));
    ui->pbExecuteGcodes->setToolTip(tr("Validate and run the complete program"));
    ui->cbEditGcodeLock->setText(tr("Safe line run"));
    ui->cbEditGcodeLock->setToolTip(
        tr("When enabled, clicking a source line can execute only that line"));
    if (m_cellSupervisor)
        updateCellStateUi(m_cellSupervisor->state(), m_cellSupervisor->stateName(),
                          m_cellSupervisor->faultReason());
    RefreshGScriptAssistant();
    RefreshGScriptRuntimePanels();
    ValidateGScriptNow();
}

void RobotWindow::RefreshGScriptAssistant()
{
    if (!ui || !ui->pteGcodeArea)
        return;

    QStringList completions = GScriptEditorSupport::builtInCompletions();
    const QString root = VariableManager::normalizeKey(ProjectName);
    const QString prefix = root.isEmpty() ? QString() : root + '.';
    const QStringList variableKeys = VariableManager::instance().keys(ProjectName, true);
    gscriptKnownCompletionKeys.clear();
    for (const QString& key : variableKeys)
        gscriptKnownCompletionKeys.insert(key);
    int addedVariables = 0;
    for (const QString& absoluteKey : variableKeys) {
        QString relative = absoluteKey;
        if (!prefix.isEmpty() && relative.startsWith(prefix))
            relative.remove(0, prefix.size());
        if (relative.isEmpty() || relative.size() > 160)
            continue;
        completions.append('#' + relative);
        if (++addedVariables >= 6000)
            break;
    }
    const QStringList referenced = GScriptEditorSupport::referencedVariables(
        ui->pteGcodeArea->toPlainText());
    for (const QString& name : referenced)
        completions.append('#' + name);

    ui->pteGcodeArea->setCompletionWords(completions);
}

void RobotWindow::RefreshGScriptRuntimePanels()
{
    if (!ui)
        return;
    refreshCellRestartAction();

    VariableManager& variables = VariableManager::instance();
    if (gscriptWatchTable && ui->pteGcodeArea) {
        const int documentRevision = ui->pteGcodeArea->document()->revision();
        if (documentRevision != gscriptWatchDocumentRevision) {
            gscriptAutomaticWatch = GScriptEditorSupport::referencedVariables(
                ui->pteGcodeArea->toPlainText());
            gscriptWatchDocumentRevision = documentRevision;
        }
        QSet<QString> watched = gscriptPinnedWatch;
        for (const QString& name : gscriptAutomaticWatch)
            watched.insert(name);
        QStringList names(watched.cbegin(), watched.cend());
        names.sort(Qt::CaseInsensitive);

        QSet<QString> selectedNames;
        const auto selectedRows = gscriptWatchTable->selectionModel()->selectedRows();
        for (const QModelIndex& selectedRow : selectedRows) {
            if (QTableWidgetItem* item = gscriptWatchTable->item(selectedRow.row(), 0))
                selectedNames.insert(item->data(Qt::UserRole).toString());
        }

        gscriptWatchTable->setUpdatesEnabled(false);
        gscriptWatchTable->setRowCount(names.size());
        for (int row = 0; row < names.size(); ++row) {
            const QString& name = names.at(row);
            const QVariant value = variables.getVarScoped(ProjectName, name);
            QTableWidgetItem* nameItem = new QTableWidgetItem('#' + name);
            nameItem->setData(Qt::UserRole, name);
            if (!gscriptPinnedWatch.contains(name)) {
                QFont automaticFont = nameItem->font();
                automaticFont.setItalic(true);
                nameItem->setFont(automaticFont);
                nameItem->setToolTip(tr("Automatically watched because the variable appears in the editor"));
            }

            QString displayValue;
            QString typeName;
            if (!value.isValid()) {
                displayValue = tr("<not published>");
                typeName = tr("unknown/local");
            } else {
                displayValue = value.toString();
                if (displayValue.isEmpty() && value.userType() != QMetaType::QString) {
                    QDebug debug(&displayValue);
                    debug.noquote().nospace() << value;
                }
                typeName = QString::fromLatin1(value.typeName() ? value.typeName() : "QVariant");
            }
            QTableWidgetItem* valueItem = new QTableWidgetItem(displayValue);
            valueItem->setToolTip(displayValue);
            if (!value.isValid())
                valueItem->setForeground(QColor("#888888"));
            gscriptWatchTable->setItem(row, 0, nameItem);
            gscriptWatchTable->setItem(row, 1, valueItem);
            gscriptWatchTable->setItem(row, 2, new QTableWidgetItem(typeName));
            if (selectedNames.contains(name))
                gscriptWatchTable->selectRow(row);
        }
        gscriptWatchTable->setUpdatesEnabled(true);
    }

    if (gscriptThreadTable) {
        gscriptThreadTable->setUpdatesEnabled(false);
        gscriptThreadTable->setRowCount(GcodeScripts.size());
        for (int row = 0; row < GcodeScripts.size(); ++row) {
            GcodeScript* script = GcodeScripts.at(row);
            const QString id = script ? script->ID : QString("thread%1").arg(row);
            const QString runtimePrefix = QString("GScript.%1.").arg(id);
            QString state = variables.getVarScoped(
                ProjectName, runtimePrefix + "State").toString();
            if (state.isEmpty() && script) {
                const QMetaEnum stateMeta = QMetaEnum::fromType<GcodeScript::ExecutionState>();
                state = QString::fromLatin1(
                    stateMeta.valueToKey(static_cast<int>(script->State())));
            }
            const QVariant line = variables.getVarScoped(
                ProjectName, runtimePrefix + "CurrentLine");
            const QString device = variables.getVarScoped(
                ProjectName, runtimePrefix + "ActiveDevice").toString();
            QString detail = variables.getVarScoped(
                ProjectName, runtimePrefix + "StateMessage").toString();
            const QString command = variables.getVarScoped(
                ProjectName, runtimePrefix + "ActiveCommand").toString();
            const QString error = variables.getVarScoped(
                ProjectName, runtimePrefix + "LastError").toString();
            if (state.compare("Faulted", Qt::CaseInsensitive) == 0 && !error.isEmpty())
                detail = error;

            QTableWidgetItem* stateItem = new QTableWidgetItem(state);
            if (state == "Running" || state == "Completed")
                stateItem->setForeground(QColor("#69d18b"));
            else if (state.startsWith("Waiting"))
                stateItem->setForeground(QColor("#73b7ff"));
            else if (state == "Faulted")
                stateItem->setForeground(QColor("#ff6b6b"));
            else if (state == "Stopping")
                stateItem->setForeground(QColor("#f0b24a"));

            QTableWidgetItem* deviceItem = new QTableWidgetItem(device);
            deviceItem->setToolTip(command);
            gscriptThreadTable->setItem(row, 0, new QTableWidgetItem(id));
            gscriptThreadTable->setItem(row, 1, stateItem);
            gscriptThreadTable->setItem(row, 2,
                new QTableWidgetItem(line.isValid() ? line.toString() : QStringLiteral("—")));
            gscriptThreadTable->setItem(row, 3, deviceItem);
            gscriptThreadTable->setItem(row, 4, new QTableWidgetItem(detail));
        }
        gscriptThreadTable->setUpdatesEnabled(true);
    }
}

AutomationSetupDialog* RobotWindow::createAutomationOperationEditor(QWidget* parent)
{
    QJsonArray cameras;
    if (m_multiCameraVision)
        for (auto* session : m_multiCameraVision->findChildren<VisionCameraSession*>()) {
            const auto config = session->config();
            const auto mapping = config.geometry.value("mapping").toObject();
            QJsonArray algorithms;
            if (config.blobs) algorithms.append("Blob");
            if (config.circles) algorithms.append("Circle");
            if (config.templates) algorithms.append("Template");
            if (config.yolo) algorithms.append("YOLO");
            if (config.qr) algorithms.append("QR");
            if (config.external.value("enabled").toBool()) algorithms={"External"};
            cameras.append(QJsonObject{{"algorithms", algorithms},
                                       {"inspection", config.inspection.value("enabled").toBool()},
                                       {"id", config.id}, {"name", config.name},
                                       {"target", mapping.value("target")},
                                       {"mapped", mapping.value("matrix").toArray().size() == 9
                                                      && mapping.value("width").toInt() > 0
                                                      && mapping.value("height").toInt() > 0},
                                       {"tracking", config.tracking}});
        }
    QStringList variables = VariableManager::instance().keys(ProjectName, true);
    const QString prefix = ProjectName + ".";
    for (auto& variable : variables)
        if (variable.startsWith(prefix))
            variable.remove(0, prefix.size());
    auto* dialog=new AutomationSetupDialog(ProjectName,cameras,variables,parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setCalibrationServices([this]{return automationCalibrationContext();},[this]{
        QJsonObject robots;
        for(int i=0;i<DeviceManagerInstance->Robots.size();++i) {
            QJsonArray pose;bool complete=true;
            for(auto axis:{"X","Y","Z","W","U","V"}) {
                auto value=VariableManager::instance().getVarScoped(ProjectName,QString("robot%1.%2").arg(i).arg(axis));
                bool ok;double n=value.toDouble(&ok);if(!ok&&QString(axis)<="Z"&&QString(axis)>="X")complete=false;pose.append(ok?QJsonValue(n):QJsonValue());
            }
            if(complete)robots[QString::number(i)]=pose;
        }
        QJsonObject encoders,variables;
        for(auto it=m_encoderLastRawPositions.begin();it!=m_encoderLastRawPositions.end();++it)encoders[QString("encoder%1").arg(it.key())]=it.value();
        for(auto key:VariableManager::instance().keys(ProjectName,true)){auto local=key;if(local.startsWith(ProjectName+"."))local.remove(0,ProjectName.size()+1);variables[local]=QJsonValue::fromVariant(VariableManager::instance().getVar(key));}
        return QJsonObject{{"robots",robots},{"encoders",encoders},{"variables",variables}};
    },[this](const QJsonObject& effect,QString* error){
        for(auto* script:GcodeScripts)if(script->IsRunning()){if(error)*error=tr("Stop programs before applying calibration");return false;}
        if(effect.contains("camera")) {
            auto change=effect["camera"].toObject();
            return m_multiCameraVision&&m_multiCameraVision->applyCalibrationGeometry(change["id"].toString(),change["geometry"].toObject(),error);
        }
        if (effect.contains("estimatedSpeed")) {
            const auto change = effect["estimatedSpeed"].toObject();
            const int id = change["id"].toInt(-1);
            const float speed = change["speed"].toDouble();
            auto* tracking = TrackingManagerInstance->Trackings.value(id, nullptr);
            if (!tracking) { if (error) *error = "Tracking source is unavailable"; return false; }
            QMetaObject::invokeMethod(tracking, [tracking,speed] { tracking->SetVirtualEncoderVelocity(speed); },
                                      Qt::BlockingQueuedConnection);
            VariableManager::instance().updateVarScoped(ProjectName,QString("encoder%1.EstimatedSpeed").arg(id),speed);
        }
        if(effect.contains("encoder")) {
            auto change=effect["encoder"].toObject();const auto id=change["id"].toString();
            if(!QRegularExpression("^encoder[0-9]+$").match(id).hasMatch()){if(error)*error="Select a physical encoder";return false;}
            QHash<QString,QVariant> values;auto profile=change["profile"].toObject();
            for(auto it=profile.begin();it!=profile.end();++it)values[id+".Calibration."+it.key()]=it.value().toVariant();
            VariableManager::instance().updateBatchScoped(ProjectName,values);
            QMetaObject::invokeMethod(TrackingManagerInstance,"ReloadEncoderCalibration",Qt::QueuedConnection,Q_ARG(int,id.mid(7).toInt()));
        }
        return true;
    }, [this](const QString& camera) {
        return m_multiCameraVision ? m_multiCameraVision->calibrationFrame(camera) : QImage{};
    });
    return dialog;
}

void RobotWindow::showConveyorPickSetup()
{
    ShowAutomationSetup();
    if (auto* setup = findChild<AutomationSetupDialog*>()) setup->openConveyorPick();
}

void RobotWindow::ShowAutomationSetup()
{
    if (!ui || !ui->pteGcodeArea)
        return;
    if(auto* existing=findChild<AutomationSetupDialog*>()) {existing->show();existing->raise();existing->activateWindow();return;}
    auto* dialog=createAutomationOperationEditor(this);
    connect(dialog,&QDialog::accepted,this,[this,dialog]{
        const auto build=dialog->result();QString error;
        if(installAutomationPrograms(build,&error)<0){QMessageBox::warning(this,tr("Create programs"),error);return;}
        openCustomerSetup("programs");
        SoftwareLog(tr("Automation Setup saved %1 program(s). Review the programs before Run.").arg(build.programs.size()));
    });
    connect(dialog,&AutomationSetupDialog::composeRequested,this,[this,dialog](const Automation::Recipe& recipe){
        auto* composer=createAutomationWorkflowEditor();
        composer->importRecipe(recipe);composer->show();composer->raise();composer->activateWindow();
        dialog->reject();
    });
    dialog->show();
}

void RobotWindow::ShowWorkflowComposer()
{
    auto* dialog=createAutomationWorkflowEditor();dialog->show();dialog->raise();dialog->activateWindow();
}
AutomationWorkflowDialog* RobotWindow::createAutomationWorkflowEditor()
{
    if(auto* existing=findChild<AutomationWorkflowDialog*>())return existing;
    auto* dialog=new AutomationWorkflowDialog(ProjectName,[this](QWidget* parent){return createAutomationOperationEditor(parent);},this);
    dialog->setCalibrationContextProvider([this]{return automationCalibrationContext();});
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog,&QDialog::accepted,this,[this,dialog]{QString error;const auto build=dialog->result();
        if(installAutomationPrograms(build,&error)<0)QMessageBox::warning(this,tr("Create programs"),error);
        else SoftwareLog(tr("Workflow saved %1 program(s). Review the programs before Run.").arg(build.programs.size()));
    });
    return dialog;
}

QJsonObject RobotWindow::automationCalibrationContext() const
{
    QJsonObject trackings;
    for(auto* tracking:TrackingManagerInstance->Trackings) {
        QJsonObject item;int id=0;
        auto read=[&]{id=tracking->ID;item={{"encoder",tracking->EncoderName},{"reverse",tracking->IsReverse},{"type",tracking->EncoderType}};
            if (tracking->EncoderType == "Virtual Encoder") item["speed"] = tracking->VirEncoder.readVelocity();};
        if(tracking->thread()==QThread::currentThread())read();
        else QMetaObject::invokeMethod(tracking,read,Qt::BlockingQueuedConnection);
        QJsonObject profile;const auto prefix=item["encoder"].toString()+".Calibration.";
        for(auto key:{"IsValid","Scale","RawReference","WorldReference"}) {
            const auto value=VariableManager::instance().getVarScoped(ProjectName,prefix+key);
            if (!value.isValid()) profile[key]=QJsonValue();
            else if (QString(key)=="IsValid") profile[key]=value.toBool();
            else { bool ok=false; const auto number=value.toDouble(&ok); profile[key]=ok ? QJsonValue(number) : QJsonValue(); }
        }
        item["profile"]=profile;trackings[QString::number(id)]=item;
    }
    QJsonObject robots;
    for(int i=0;i<DeviceManagerInstance->Robots.size();++i){QJsonObject hardware;for(auto key:{"Model","HOME_X","HOME_Y","HOME_Z","HOME_W","HOME_U","HOME_V","MotionLimits"})hardware[key]=QJsonValue::fromVariant(VariableManager::instance().getVarScoped(ProjectName,QString("robot%1.%2").arg(i).arg(key)));robots[QString::number(i)]=hardware;}
    if (m_multiCameraVision) {
        const auto webcamBindings = m_multiCameraVision->scriptBridge()->webcamTrackingBindings();
        for (auto it = webcamBindings.constBegin(); it != webcamBindings.constEnd(); ++it)
            trackings[it.key()] = QJsonObject{{"type", "Webcam markers"}, {"camera", it.value()}};
    }
    QJsonObject context{{"cell",ProjectName},{"simulation",bool(DeviceManagerInstance->simulation())},{"cameras",m_multiCameraVision?m_multiCameraVision->calibrationContext():QJsonObject{}},{"trackings",trackings},{"robots",robots}};
    if(auto sim=DeviceManagerInstance->simulation(); sim && sim->customScene())
        context["layout"]=sim->snapshot()["layout"];
    return context;
}
void RobotWindow::ShowFeederTraySetup()
{
    if(auto* existing=findChild<FeederTrayDialog*>()){existing->resumeSetup();return;}
    auto* dialog=new FeederTrayDialog(this);dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->show();
}
int RobotWindow::installAutomationPrograms(const Automation::Build& build,QString* error)
{
    if(!build.valid()||customerStatus()["runningPrograms"].toInt()>0){if(error)*error=tr("Stop the job and validate the recipe before creating programs");return -1;}
    const int previous=ui->cbProgramThreadID->currentIndex();
    if(previous>=0&&previous<GcodeScripts.size())GcodeScripts[previous]->SetGcodeScript(ui->pteGcodeArea->toPlainText());
    QList<int> targets;
    for(const auto& program:build.programs) {
        const auto marker=program.source.split('\n').filter(QRegularExpression("^; Automation (?:recipe|workflow) ")).value(0);
        int target=-1;
        for(int i=0;i<GcodeScripts.size();++i) {
            const auto old=GcodeScripts[i]->GetGcodeScript();const QString seal="; @calibration-source ";const auto at=old.lastIndexOf(seal);
            if(!marker.isEmpty()&&old.split('\n').contains(marker)&&at>=0&&
               old.mid(at+seal.size()).trimmed()==Automation::Calibration::digest(old.left(at))&&
               ui->cbProgramThreadID->itemText(i)==program.name&&!targets.contains(i)){target=i;break;}
        }
        targets.append(target);
    }
    if(GcodeScripts.size()+targets.count(-1)>64){if(error)*error=tr("This cell already has 64 programs");return -1;}
    {QSignalBlocker block(ui->cbProgramThreadID);
        for(int i=0;i<build.programs.size();++i) {
            const auto& program=build.programs[i];
            if(targets[i]<0){targets[i]=GcodeScripts.size();AddScriptThread();ui->cbProgramThreadID->insertItem(ui->cbProgramThreadID->count()-1,program.name);}
            GcodeScripts[targets[i]]->SetGcodeScript(program.source);
        }
        ui->cbProgramThreadID->setCurrentIndex(targets.first());
    }
    LoadScriptThread();saveWorkspace();if(!VariableManager::instance().saveNow(error))return -1;return targets.first();
}

void RobotWindow::ShowGScriptTemplateWizard()
{
    if (!ui || !ui->pteGcodeArea)
        return;

    QDialog dialog(this);
    dialog.setWindowTitle(tr("New G-Script from template"));
    dialog.setMinimumWidth(520);
    QVBoxLayout* root = new QVBoxLayout(&dialog);
    QLabel* explanation = new QLabel(
        tr("Generate a safe starting point. Calibration variables, zones, poses and limits must still be verified on the real cell."),
        &dialog);
    explanation->setWordWrap(true);
    root->addWidget(explanation);

    QFormLayout* form = new QFormLayout;
    QComboBox* role = new QComboBox(&dialog);
    role->addItems({tr("Legacy vision / tracking worker"), tr("Legacy robot pick worker"),
                    tr("Object Detector — tray pick & place"), tr("Object Detector — conveyor pick & place")});
    QComboBox* camera = new QComboBox(&dialog);
    if (m_multiCameraVision)
        for (auto* session : m_multiCameraVision->findChildren<VisionCameraSession*>()) {
            const auto config = session->config();
            camera->addItem(config.name + " · " + config.id, config.id);
        }
    QComboBox* detector = new QComboBox(&dialog);
    detector->addItems({"Blob", "Circle", "Template", "YOLO", "QR", "External"});
    QDoubleSpinBox* beltX = new QDoubleSpinBox(&dialog);
    QDoubleSpinBox* beltY = new QDoubleSpinBox(&dialog);
    for (auto* spin : {beltX, beltY}) { spin->setRange(-1, 1); spin->setDecimals(3); spin->setSingleStep(.1); }
    beltY->setValue(1);
    beltX->setToolTip(tr("Direction of positive encoder displacement in the robot XY coordinate frame"));
    beltY->setToolTip(beltX->toolTip());
    QSpinBox* trackingId = new QSpinBox(&dialog);
    trackingId->setRange(0, 999);
    QSpinBox* loopDelay = new QSpinBox(&dialog);
    loopDelay->setRange(0, 60000);
    loopDelay->setValue(10);
    loopDelay->setSuffix(tr(" ms"));
    QSpinBox* robotId = new QSpinBox(&dialog);
    robotId->setRange(0, 999);
    QSpinBox* typeFilter = new QSpinBox(&dialog);
    typeFilter->setRange(-1, 999999);
    typeFilter->setSpecialValueText(tr("Any type"));
    typeFilter->setValue(-1);
    QDoubleSpinBox* minX = new QDoubleSpinBox(&dialog);
    QDoubleSpinBox* maxX = new QDoubleSpinBox(&dialog);
    QDoubleSpinBox* minY = new QDoubleSpinBox(&dialog);
    QDoubleSpinBox* maxY = new QDoubleSpinBox(&dialog);
    for (QDoubleSpinBox* spin : {minX, maxX, minY, maxY}) {
        spin->setRange(-1000000.0, 1000000.0);
        spin->setDecimals(3);
        spin->setSuffix(tr(" mm"));
    }
    minX->setValue(-180.0);
    maxX->setValue(180.0);
    minY->setValue(300.0);
    maxY->setValue(450.0);
    QCheckBox* vacuumFeedback = new QCheckBox(tr("Require vacuum confirmation"), &dialog);
    QLineEdit* vacuumVariable = new QLineEdit(QStringLiteral("Vacuum.R0.OK"), &dialog);

    form->addRow(tr("Template"), role);
    form->addRow(tr("Camera"), camera);
    form->addRow(tr("Detector"), detector);
    form->addRow(tr("Belt direction X"), beltX);
    form->addRow(tr("Belt direction Y"), beltY);
    form->addRow(tr("Tracking ID"), trackingId);
    form->addRow(tr("Vision loop delay"), loopDelay);
    form->addRow(tr("Robot ID"), robotId);
    form->addRow(tr("Object type"), typeFilter);
    form->addRow(tr("Claim min X"), minX);
    form->addRow(tr("Claim max X"), maxX);
    form->addRow(tr("Claim min Y"), minY);
    form->addRow(tr("Claim max Y"), maxY);
    form->addRow(QString(), vacuumFeedback);
    form->addRow(tr("Vacuum variable"), vacuumVariable);
    root->addLayout(form);

    const QList<QWidget*> robotFields = {
        robotId, typeFilter, minX, maxX, minY, maxY, vacuumFeedback, vacuumVariable
    };
    auto updateRole = [role, loopDelay, robotFields, vacuumFeedback, vacuumVariable, camera, detector, beltX, beltY, trackingId, form]() {
        const bool nativeDetector = role->currentIndex() >= 2;
        const bool belt = role->currentIndex() == 3;
        form->setRowVisible(camera, nativeDetector); form->setRowVisible(detector, nativeDetector);
        form->setRowVisible(beltX, belt); form->setRowVisible(beltY, belt);
        form->setRowVisible(trackingId, !nativeDetector || belt);
        const bool robotWorker = role->currentIndex() != 0;
        loopDelay->setEnabled(!robotWorker);
        for (QWidget* field : robotFields)
            field->setEnabled(robotWorker);
        vacuumVariable->setEnabled(robotWorker && vacuumFeedback->isChecked());
    };
    connect(role, QOverload<int>::of(&QComboBox::currentIndexChanged),
            &dialog, [updateRole](int) { updateRole(); });
    connect(vacuumFeedback, &QCheckBox::toggled,
            &dialog, [updateRole](bool) { updateRole(); });
    connect(robotId, QOverload<int>::of(&QSpinBox::valueChanged),
            &dialog, [vacuumVariable](int id) {
        vacuumVariable->setText(QString("Vacuum.R%1.OK").arg(id));
    });
    minY->setValue(-180); maxY->setValue(180);
    role->setCurrentIndex(2);
    updateRole();

    QDialogButtonBox* buttons = new QDialogButtonBox(
        QDialogButtonBox::Cancel | QDialogButtonBox::Ok, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Generate"));
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    root->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;

    QString generated;
    if (role->currentIndex() >= 2) {
        GScriptDetectorPickOptions options;
        options.cameraId = camera->currentData().toString();
        options.algorithm = detector->currentText(); options.conveyor = role->currentIndex() == 3;
        options.trackingId = trackingId->value(); options.robotId = robotId->value();
        options.typeFilter = typeFilter->value();
        options.minX = minX->value(); options.maxX = maxX->value();
        options.minY = minY->value(); options.maxY = maxY->value();
        options.directionX = beltX->value(); options.directionY = beltY->value();
        options.useVacuumFeedback = vacuumFeedback->isChecked(); options.vacuumVariable = vacuumVariable->text();
        generated = GScriptEditorSupport::detectorPickTemplate(options);
        if (generated.isEmpty()) { QMessageBox::information(this, tr("Object Detector"), tr("Add a camera in Object Detector first.")); return; }
    } else if (role->currentIndex() == 0) {
        generated = GScriptEditorSupport::visionTemplate(
            trackingId->value(), loopDelay->value());
    } else {
        GScriptRobotTemplateOptions options;
        options.trackingId = trackingId->value();
        options.robotId = robotId->value();
        options.typeFilter = typeFilter->value();
        options.minX = minX->value();
        options.maxX = maxX->value();
        options.minY = minY->value();
        options.maxY = maxY->value();
        options.useVacuumFeedback = vacuumFeedback->isChecked();
        options.vacuumVariable = vacuumVariable->text();
        generated = GScriptEditorSupport::robotTemplate(options);
    }

    const QString current = ui->pteGcodeArea->toPlainText();
    if (!current.trimmed().isEmpty()) {
        QMessageBox choice(this);
        choice.setIcon(QMessageBox::Question);
        choice.setWindowTitle(tr("Insert generated G-Script"));
        choice.setText(tr("The current editor is not empty."));
        QPushButton* replaceButton = choice.addButton(tr("Replace editor"), QMessageBox::AcceptRole);
        QPushButton* appendButton = choice.addButton(tr("Append"), QMessageBox::ActionRole);
        choice.addButton(QMessageBox::Cancel);
        choice.setDefaultButton(replaceButton);
        choice.exec();
        if (choice.clickedButton() == replaceButton)
            ui->pteGcodeArea->setPlainText(generated);
        else if (choice.clickedButton() == appendButton)
            ui->pteGcodeArea->setPlainText(current.trimmed() + "\n\n" + generated);
        else
            return;
    } else {
        ui->pteGcodeArea->setPlainText(generated);
    }
    ui->pteGcodeArea->moveCursor(QTextCursor::Start);
    ValidateGScriptNow();
    RefreshGScriptAssistant();
    RefreshGScriptRuntimePanels();
}

void RobotWindow::InitGScriptHelp()
{
    const QStringList docCandidates = {
        QStringLiteral(":/docs/gscript-runtime.md"),
        QCoreApplication::applicationDirPath() + "/docs/gscript-runtime.md",
        QDir::current().absoluteFilePath("docs/gscript-runtime.md"),
        QStringLiteral(":/GScript_Documentation.html"),
        QCoreApplication::applicationDirPath() + "/GScript_Documentation.html",
        QDir::current().absoluteFilePath("GScript_Documentation.html")
    };

    QString documentContent;
    QString loadedFrom;

    for (const QString &path : docCandidates)
    {
        QFile htmlFile(path);
        if (htmlFile.exists() && htmlFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
            documentContent = QString::fromUtf8(htmlFile.readAll());
            if (!documentContent.isEmpty() && documentContent.at(0) == QChar(0xFEFF)) {
                documentContent.remove(0, 1);
            }
            htmlFile.close();
            loadedFrom = path;
            break;
        }
    }

    if (!documentContent.isEmpty()) {
        if (loadedFrom.endsWith(QStringLiteral(".md"), Qt::CaseInsensitive))
            ui->tbGcodeScriptHelp->setMarkdown(documentContent);
        else
            ui->tbGcodeScriptHelp->setHtml(documentContent);
        SoftwareLog("GScript Help documentation loaded from: " + loadedFrom);
    } else {
        QString errorMessage = QString(
            "<html><body style='font-family: Arial; color: #ff6b6b; text-align: center; padding: 50px;'>"
            "<h2>GScript Documentation Not Found</h2>"
            "<p>Could not load: <strong>%1</strong></p>"
            "<p>Please ensure GScript_Documentation.html is available in the application folder or resources.</p>"
            "</body></html>"
        ).arg(docCandidates.at(1));

        ui->tbGcodeScriptHelp->setHtml(errorMessage);
        SoftwareLog("GScript Help: HTML file not found in resources or file system.");
    }

    ui->tbGcodeScriptHelp->setOpenExternalLinks(false);
    ui->tbGcodeScriptHelp->setSearchPaths(QStringList()
                                          << ":/docs"
                                          << QCoreApplication::applicationDirPath() + "/docs"
                                          << ":/"
                                          << QCoreApplication::applicationDirPath()
                                          << QDir::currentPath());
}

void RobotWindow::ExportBlocklyToGcode()
{
	/*QWebEnginePage* clone = new QWebEnginePage();

	ui->wevBlockly->page()->runJavaScript("document.getElementsByTagName(\"body\")[0].innerHTML = document.getElementById(\"content_javascript\").innerText");

	ui->wevBlockly->page()->toPlainText([this](const QString &result)
	{
		ui->pteGcodeArea->setText(result);
	});*/
}

void RobotWindow::OpenBlocklyEditor()
{
    if (m_programModes && m_programPage && m_programModes->count() > 1) {
        ui->twModule->setCurrentWidget(m_programPage);
        m_programModes->setCurrentIndex(1);
        return;
    }
    QMessageBox::information(
        this, tr("Block Programming"),
        tr("Block Programming is experimental and disabled. Enable it in the Plugin Manager, then restart Delta X Software."));
}

void RobotWindow::AddGcodeLine(QString gcode)
{
    if (!gcode.endsWith(QLatin1Char('\n')))
        gcode += QLatin1Char('\n');

    ui->pteGcodeArea->moveCursor (QTextCursor::End);
    ui->pteGcodeArea->insertPlainText(gcode);
    ui->pteGcodeArea->moveCursor(QTextCursor::End);
}

void RobotWindow::LoadGcodeFromFileToEditor(const QModelIndex &index)
{
    const QString filePath = explorerModel.filePath(index);
    if (!QFileInfo(filePath).isFile())
        return;

    if (ui->pbExecuteGcodes->isChecked() == true)
    {
        ui->pbExecuteGcodes->click();
    }

    if (hasUnsavedGcodeText())
    {
        SaveProgram();
        if (hasUnsavedGcodeText())
            return;
    }

    LoadGcode(filePath);
}

void RobotWindow::LoadGcode(QString filePath)
{
    QFile file(filePath);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        QTextStream stream(&file);
        QString content = stream.readAll();
        ui->pteGcodeArea->setPlainText(content);

        int threadId = ui->cbProgramThreadID->currentIndex();
        GcodeScripts.at(threadId)->SetGcodeScript(content);
        GcodeScripts.at(threadId)->SetProgramPath(filePath);

        file.close();

        QFileInfo fileInfo(filePath);
        QString fileName = fileInfo.fileName();
        ui->twGcodeEditor->setTabText(0, fileName);


    }
    StandardFormatEditor();
    markGcodeEditorClean();
}

void RobotWindow::SelectGcodeExplorer()
{
    QString path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/programs/" + ProjectName;

    QString dir = QFileDialog::getExistingDirectory(this, tr("Open G-code program directory"),
                                                 path,
                                                 QFileDialog::ShowDirsOnly
                                                 | QFileDialog::DontResolveSymlinks);

    if (dir != "")
    {
        ui->leGcodeExplorer->setText(dir);
        ui->tvGcodeExplorer->setRootIndex(explorerModel.index(dir));
    }
}

void RobotWindow::BackParentExplorer()
{
    QModelIndex rootIndex = ui->tvGcodeExplorer->rootIndex();
    QModelIndex parentIndex = rootIndex.parent();
    if (parentIndex.isValid())
    {
        ui->tvGcodeExplorer->setRootIndex(parentIndex);
    }
}

void RobotWindow::CreateNewGcodeFile()
{
    const QString fileName = QInputDialog::getText(nullptr,
                                                   tr("Enter the file name you want to create"),
                                                   tr("Gcode file name:"),
                                                   QLineEdit::Normal,
                                                   QString(),
                                                   nullptr,
                                                   Qt::Dialog | Qt::MSWindowsFixedSizeDialogHint);

    // L?y du?ng d?n d?n thu m?c dang ch?n tr�n dir view

    if (fileName == "")
        return;

    QString content = "G28\n";

    SaveGcodeFile(fileName, content);
}

QString RobotWindow::SaveGcodeFile(QString fileName, QString content)
{
    fileName = fileName.trimmed();
    if (fileName.isEmpty() || QFileInfo(fileName).fileName() != fileName || fileName == "." || fileName == "..")
        return QString();

    QModelIndex index = ui->tvGcodeExplorer->currentIndex();
    QString path = explorerModel.filePath(index);

    if (path == "")
    {
        path = ui->leGcodeExplorer->text();
    }
    else
    {
        QFileInfo fileInfo(path);
        if (fileInfo.isFile())
            path = fileInfo.absolutePath();
    }

    // T?o d?i tu?ng QFile d? t?o file m?i v� m? file d? vi?t d? li?u v�o
    if (!QDir().mkpath(path)) return QString();
    const QString target = QDir(path).filePath(fileName);
    QSaveFile file(target);
    const auto bytes = content.toUtf8();
    if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit())
        return QFileInfo(target).absoluteFilePath();
    SoftwareLog(tr("Could not save program: %1").arg(file.errorString()));
    return QString();
}

void RobotWindow::RefreshExplorer()
{
    ui->tvGcodeExplorer->setRootIndex(explorerModel.index(ui->leGcodeExplorer->text()));
}

void RobotWindow::DeleteGcodeFile()
{
    int ret = QMessageBox::warning(this, tr("Delete file"), tr("Are you sure you want to delete this file?"), QMessageBox::Yes | QMessageBox::No);
    if (ret == QMessageBox::Yes)
    {
        QString filePath = explorerModel.filePath(ui->tvGcodeExplorer->currentIndex());
        QFile file(filePath);
        if (file.remove())
        {

        } else
        {

        }
    } else
    {

    }

}

void RobotWindow::ChangeSelectedEditorThread(int id)
{
    // Retain the previous program's in-memory draft before the combo selects
    // another worker. Workspace Save captures every draft without a file prompt.
    if (m_editorThreadIndex >= 0 && m_editorThreadIndex < GcodeScripts.size() &&
        m_editorThreadIndex != id)
        GcodeScripts.at(m_editorThreadIndex)->SetGcodeScript(ui->pteGcodeArea->toPlainText());
    if (ui->cbProgramThreadID->currentText() == "+")
    {
        QStandardItemModel *model = qobject_cast<QStandardItemModel*>(ui->cbProgramThreadID->model());
        QStandardItem *item = model->item(id);
        item->setText(QString("program") + QString::number(id));

        AddScriptThread();

        ui->cbProgramThreadID->addItem("+");
    }

    LoadScriptThread();
}


void RobotWindow::StandardFormatEditor()
{
    // Safety check for UI widget
    if (!ui || !ui->pteGcodeArea) {
        QMessageBox::warning(this, "Error", "G-code editor is not available.");
        return;
    }

    auto captureCurrentFont = [this]() {
        QTextCharFormat fmt = ui->pteGcodeArea->currentCharFormat();
        QFont font = fmt.font();
        if (font.pointSizeF() <= 0) {
            font = ui->pteGcodeArea->font();
        }
        if (font.pointSizeF() <= 0) {
            font = ui->pteGcodeArea->document()->defaultFont();
        }
        if (font.pointSizeF() <= 0) {
            font.setPointSizeF(baseFontSize);
        }
        return font;
    };

    const QFont preservedFont = captureCurrentFont();
    QTextCharFormat preservedFormat;
    preservedFormat.setFont(preservedFont);

    // ---- Clean Rich Text First -----
    // Get plain text to ensure no rich formatting remains
    QString editorText = ui->pteGcodeArea->toPlainText();

    // Clear the editor completely and set plain text to ensure clean state
    ui->pteGcodeArea->clear();
    ui->pteGcodeArea->setPlainText(editorText);
    ui->pteGcodeArea->setFont(preservedFont);
    ui->pteGcodeArea->document()->setDefaultFont(preservedFont);

    // Reset text formatting to ensure clean state
    QTextCursor cursor = ui->pteGcodeArea->textCursor();
    cursor.select(QTextCursor::Document);
    QTextCharFormat format = preservedFormat;
    format.setForeground(QColor("#DBDBDC")); // Set default text color
    cursor.setCharFormat(format);
    cursor.clearSelection();
    ui->pteGcodeArea->setTextCursor(cursor);

    // ---- Number -----
    editorText = ui->pteGcodeArea->toPlainText();

    // X�a c�c d�ng tr?ng kh�ng c� k� t?
    editorText.replace(QRegularExpression("(\\n[ \\t]*){3,}"), "\n\n");

    // G?p c�c k� t? tr?ng li�n ti?p th�nh m?t k� t? tr?ng
    editorText.replace(QRegularExpression("[\\t ]+"), " ");

    QList<QString> lines = editorText.split('\n');
    QList<QString> oldGcodes;
    QMap<int,int> lineRemap;  // old N -> new N

    QString oldNumber = "";

    if (lines.size() > 4000)
    {
        QMessageBox::information(this, "Warning", "Too many g-code lines ( > 4000 ) will take time to format. You should divide the program into multiple files and use M98 F[filename] to execute each files.");
        return;
    }

    // Additional safety check for extremely large content
    if (editorText.length() > 1000000) { // 1MB limit
        QMessageBox::warning(this, "Error", "G-code content is too large to format safely. Please reduce file size.");
        return;
    }

    editorText = "";

    int i = 0;
    const int lineIncrement = 5;  // Make increment configurable
    int actualGcodeLines = 0;     // Track actual G-code lines
    int controlStructureLines = 0; // Track control structure lines (FOR, IF, WHILE, etc.)

    foreach(QString line, lines)
    {
        line = line.trimmed();

        // Safety check for empty lines
        if (line.isEmpty()) {
            editorText += "\n";
            continue;
        }
//        line = line.replace("  ", " ");
//        oldNumber = "";
//        while (1)
//        {
//            if (line[0] == ' ')
//            {
//                line.replace(" ", "");
//            }
//            else
//            {
//                break;
//            }
//        }

        // Safe bounds checking before accessing line[0]
        if (!line.isEmpty() && line[0] == 'N')
        {
            int spacePos = line.indexOf(' ');
            if (spacePos > 0 && spacePos < line.length()) {
                // Pattern: N<number> <rest>
                QString mS = line.mid(0, spacePos + 1);
                oldNumber = line.mid(1, spacePos - 1);
                line.replace(mS, "");
                line = line.trimmed();
            } else {
                // Pattern: label-only line like "N123"
                // Extract digits after 'N' and clear content so we re-number cleanly
                bool ok = false;
                int lbl = line.mid(1).toInt(&ok);
                if (ok) {
                    oldNumber = QString::number(lbl);
                    line = ""; // no content after label
                } else {
                    oldNumber.clear();
                }
            }
        }

//        while (1)
//        {
//            if (line[0] == ' ')
//            {
//                line.replace(" ", "");
//            }
//            else
//            {
//                break;
//            }
//        }

        if (!line.isEmpty())
        {
            // Safe bounds checking before accessing line[0]
            if (!line.isEmpty() && line[0] != ';')
            {
                // Skip lines that are only whitespace or special characters
                QString trimmedCheck = line.trimmed().toUpper();
                // Detect subprogram declaration like O2000
                bool isSubprogramLine = QRegularExpression("^O\\d+\\b").match(trimmedCheck).hasMatch();
                if (!trimmedCheck.isEmpty() &&
                    !trimmedCheck.startsWith("(") &&    // Skip parentheses comments
                    !trimmedCheck.startsWith("%") &&    // Skip program markers
                    !trimmedCheck.startsWith("FOR") &&    // Skip FOR loops
                    !trimmedCheck.startsWith("ENDFOR") && // Skip ENDFOR statements
                    !trimmedCheck.startsWith("IF") &&     // Skip IF statements
                    !trimmedCheck.startsWith("ELSE") &&   // Skip ELSE statements
                    !trimmedCheck.startsWith("ENDIF") &&  // Skip ENDIF statements
                    !trimmedCheck.startsWith("WHILE") &&  // Skip WHILE loops
                    !trimmedCheck.startsWith("ENDWHILE") && // Skip ENDWHILE statements
                    !trimmedCheck.startsWith("FUNCTION") && // Skip FUNCTION declarations
                    !trimmedCheck.startsWith("ENDFUNCTION") &&
                    !trimmedCheck.startsWith("RETURN") &&   // Skip RETURN statements
                    !trimmedCheck.startsWith("LABEL") &&    // Skip LABEL lines from numbering
                    !isSubprogramLine)
                {
                    QString numberS = QString("N") + QString::number(i);
                    // Record mapping only if original had a number
                    if (!oldNumber.isEmpty()) {
                        bool ok = false;
                        int oldN = oldNumber.toInt(&ok);
                        if (ok) lineRemap.insert(oldN, i);
                    }
                    line = numberS + " " + line;

                    // Only increment counter for actual G-code lines (not comments)
                    i += lineIncrement;
                    actualGcodeLines++;
                }
                else
                {
                    // Check if this is a control structure line that we're intentionally skipping
                    if (trimmedCheck.startsWith("FOR") || trimmedCheck.startsWith("ENDFOR") ||
                        trimmedCheck.startsWith("IF") || trimmedCheck.startsWith("ELSE") ||
                        trimmedCheck.startsWith("ENDIF") || trimmedCheck.startsWith("WHILE") ||
                        trimmedCheck.startsWith("ENDWHILE") || trimmedCheck.startsWith("FUNCTION") ||
                        trimmedCheck.startsWith("ENDFUNCTION") || trimmedCheck.startsWith("RETURN") ||
                        isSubprogramLine)
                    {
                        controlStructureLines++;
                    }
                }
            }
        }
        else
        {
            // Handle empty lines - don't increment counter
        }

        editorText += line + "\n";
    }

    // Replace GOTO targets using boundary-aware regex
    QRegularExpression gotoRe("\\bGOTO\\s+(\\d+)");
    QRegularExpressionMatchIterator it = gotoRe.globalMatch(editorText);
    QString rebuilt;
    int lastPos = 0;
    int gotoReplacements = 0;
    while (it.hasNext()) {
        QRegularExpressionMatch m = it.next();
        int start = m.capturedStart();
        int end = m.capturedEnd();
        rebuilt += editorText.mid(lastPos, start - lastPos);
        QString numStr = m.captured(1);
        bool ok = false;
        int oldN = numStr.toInt(&ok);
        if (ok && lineRemap.contains(oldN)) {
            rebuilt += QString("GOTO %1").arg(lineRemap.value(oldN));
            gotoReplacements++;
        } else {
            rebuilt += m.captured(0);
        }
        lastPos = end;
    }
    rebuilt += editorText.mid(lastPos);
    editorText = rebuilt;

    // Provide user feedback about formatting results
    QString formatSummary = QString("G-code formatting completed:\n")
                          + QString("� Total lines processed: %1\n").arg(lines.size())
                          + QString("� G-code lines numbered: %1\n").arg(actualGcodeLines)
                          + QString("� Control structures skipped: %1\n").arg(controlStructureLines)
                          + QString("� Line increment: %1\n").arg(lineIncrement)
                          + QString("� GOTO targets updated: %1").arg(gotoReplacements);

    // Show summary in status bar or as tooltip (non-blocking)
    if (this->statusBar()) {
        this->statusBar()->showMessage(
            QString("Formatted %1 G-code lines (skipped %2 control structures) with increment %3")
            .arg(actualGcodeLines)
            .arg(controlStructureLines)
            .arg(lineIncrement),
            3000); // Show for 3 seconds
    }

    // Set the formatted text as plain text to ensure clean state
    ui->pteGcodeArea->clear();
    ui->pteGcodeArea->setPlainText(editorText);
    ui->pteGcodeArea->setFont(preservedFont);
    ui->pteGcodeArea->document()->setDefaultFont(preservedFont);

    // Reset document formatting completely to ensure syntax highlighter works properly
    QTextDocument* doc = ui->pteGcodeArea->document();
    QTextCursor docCursor(doc);
    docCursor.select(QTextCursor::Document);
    QTextCharFormat defaultFormat;
    defaultFormat.setFont(preservedFont);
    docCursor.setCharFormat(defaultFormat);
    docCursor.clearSelection();

    // Force syntax highlighter to re-highlight the entire document
    if (highlighter) {
        highlighter->rehighlight();
    }

    // Move cursor to beginning
    QTextCursor finalCursor = ui->pteGcodeArea->textCursor();
    finalCursor.movePosition(QTextCursor::Start);
    ui->pteGcodeArea->setTextCursor(finalCursor);
}

void RobotWindow::CleanTextFormatting()
{
    // Get current text as plain text
    QString plainText = ui->pteGcodeArea->toPlainText();

    // Clear the editor completely and set plain text to ensure clean state
    ui->pteGcodeArea->clear();
    ui->pteGcodeArea->setPlainText(plainText);

    // Reset document formatting completely
    QTextDocument* doc = ui->pteGcodeArea->document();
    QTextCursor docCursor(doc);
    docCursor.select(QTextCursor::Document);
    QTextCharFormat defaultFormat;
    docCursor.setCharFormat(defaultFormat);
    docCursor.clearSelection();

    // Force syntax highlighter to re-highlight the entire document
    if (highlighter) {
        highlighter->rehighlight();
    }

    // Move cursor to beginning
    QTextCursor finalCursor = ui->pteGcodeArea->textCursor();
    finalCursor.movePosition(QTextCursor::Start);
    ui->pteGcodeArea->setTextCursor(finalCursor);
}

void RobotWindow::OpenGcodeReference()
{
//	GcodeReference* gcodeReferenceWindow = new GcodeReference();
//	gcodeReferenceWindow->show();
    QUrl myUrl("https://docs.deltaxrobot.com/");
    QDesktopServices::openUrl(myUrl);
}

void RobotWindow::SaveProgram()
{
    const int threadId = ui->cbProgramThreadID->currentIndex();
    if (threadId < 0 || threadId >= GcodeScripts.size())
        return;

    GcodeScript* script = GcodeScripts.at(threadId);
    const QString content = ui->pteGcodeArea->toPlainText();
    QString name = script->GetProgramName();
    script->SetGcodeScript(content);

    if (name == "")
    {
        QInputDialog inputDialog(this);
        inputDialog.setWindowTitle(tr("Save G-code Program"));

        inputDialog.setInputMode(QInputDialog::TextInput);
        inputDialog.setLabelText(tr("G-code file name:"));
        QLineEdit *lineEdit = inputDialog.findChild<QLineEdit *>();
        if (lineEdit) {
            lineEdit->setFixedWidth(500);
        }

        if (inputDialog.exec() != QDialog::Accepted)
            return;
        name = inputDialog.textValue().trimmed();
        if (name.isEmpty())
            return;

    }

    QString savedPath = script->GetProgramPath();
    if (!savedPath.isEmpty()) {
        QSaveFile file(savedPath);
        const auto bytes = content.toUtf8();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            savedPath.clear();
    } else {
        savedPath = SaveGcodeFile(name, content);
    }

    if (savedPath.isEmpty()) {
        SoftwareLog(tr("Could not save G-code program '%1'.").arg(name));
        return;
    }

    script->SetProgramPath(savedPath);
    ui->twGcodeEditor->setTabText(0, QFileInfo(savedPath).fileName());
    markGcodeEditorClean();
}

void RobotWindow::ExecuteProgram()
{
//    SaveProgram();

    int threadId = ui->cbProgramThreadID->currentIndex();
    if (threadId < 0 || threadId >= GcodeScripts.size()) {
        ui->pbExecuteGcodes->setChecked(false);
        if (gscriptStatusLabel) {
            UiTheme::setStatusRole(gscriptStatusLabel, QStringLiteral("danger"));
            gscriptStatusLabel->setText(tr("No GScript thread is available"));
        }
        return;
    }
    GcodeScript* currentScript = GcodeScripts.at(threadId);

    if (ui->pbExecuteGcodes->isChecked() == false)
    {
        QMetaObject::invokeMethod(currentScript, "Stop", Qt::QueuedConnection);

        return;
    }

    if (m_cellSupervisor && !m_cellSupervisor->automationAllowed()) {
        ui->pbExecuteGcodes->setChecked(false);
        if (gscriptStatusLabel) {
            UiTheme::setStatusRole(gscriptStatusLabel, QStringLiteral("danger"));
            refreshCellRestartAction();
            gscriptStatusLabel->setText(!cellResetButton->isHidden()
                ? cellResetButton->isEnabled()
                    ? tr("Choose %1 in the top bar.").arg(cellResetButton->text())
                    : tr("Wait for the cell to finish stopping.")
                : tr("Cannot run while cell is %1").arg(m_cellSupervisor->stateName()));
        }
        return;
    }

    const GScriptAnalysisResult analysis = GScriptAnalyzer::analyze(
        ui->pteGcodeArea->toPlainText());
    ShowGScriptDiagnostics(analysis.diagnostics);
    if (analysis.hasErrors())
    {
        ui->pbExecuteGcodes->setChecked(false);
        if (gscriptStatusLabel)
            gscriptStatusLabel->setText(
                tr("Cannot run: %1 error(s)").arg(analysis.errorCount()));
        if (!analysis.diagnostics.isEmpty())
            ui->pteGcodeArea->goToLine(analysis.diagnostics.first().line);
        return;
    }

    QString error;
    if (!startGScript(threadId, ui->pteGcodeArea->toPlainText(), &error)) {
        ui->pbExecuteGcodes->setChecked(false);
        if (gscriptStatusLabel) gscriptStatusLabel->setText(error);
    }

}

void RobotWindow::ClickExecuteButton(bool val)
{
    //ui->pbExecuteGcodes->setChecked(val);
    if (ui->pbExecuteGcodes->isChecked() == false && val == true)
        ui->pbExecuteGcodes->click();

    if (ui->pbExecuteGcodes->isChecked() == true && val == false)
        ui->pbExecuteGcodes->click();
    //ui->pbExecuteGcodes->setChecked(val);
}

void RobotWindow::ImportGcodeFilesFromComputer()
{
	QStringList fileNames = QFileDialog::getOpenFileNames(this, tr("Open G-code Files"), "",	tr("G-code file (*.dtgc);;All Files (*)"));

    foreach (QString fileName, fileNames)
	{
		QFileInfo fileInfo(fileName);
		QString newFullName = QDir::currentPath() + "/" + fileInfo.fileName();

        if (QFile::exists(newFullName) && fileName != newFullName)
		{
			QFile::remove(newFullName);
		}


		if (QFile::copy(fileName, newFullName) == false)
		{
            SoftwareLog(QString("Can't import ") + fileName);
		}
    }

}


void RobotWindow::ExecuteCurrentLine(int linNumber, QString lineText)
{
    int threadId = ui->cbProgramThreadID->currentIndex();
    if (threadId < 0 || threadId >= GcodeScripts.size())
        return;
    GcodeScript* currentScript = GcodeScripts.at(threadId);
    if (currentScript->IsRunning() || m_cellController->startPending(threadId))
        return;

    if (m_cellSupervisor && !m_cellSupervisor->automationAllowed())
        return;

    if (ui->cbEditGcodeLock->isChecked() == false)
	{
		return;
	}

    const GScriptAnalysisResult analysis = GScriptAnalyzer::analyze(lineText);
    if (analysis.hasErrors()) {
        ShowGScriptDiagnostics(analysis.diagnostics);
        return;
    }

    if (!m_cellController->reserveStart(threadId)) return;
    if (!QMetaObject::invokeMethod(currentScript, "ExecuteGcode", Qt::QueuedConnection, Q_ARG(QString, lineText), Q_ARG(int, GcodeScript::BEGIN)))
        m_cellController->releaseStart(threadId);

}

void RobotWindow::HighLineCurrentLine(int pos)
{
    int threadId = ui->cbProgramThreadID->currentIndex();
    if (threadId < 0 || threadId >= GcodeScripts.size())
        return;
    GcodeScript* scriptThread = qobject_cast<GcodeScript*>(sender());
    if (scriptThread != GcodeScripts.at(threadId))
        return;

    ui->pteGcodeArea->setExecutionLine(pos + 1);
    ui->pteGcodeArea->goToLine(pos + 1);
}

void RobotWindow::OnEditorTextChanged()
{
    if (gscriptValidationTimer)
        gscriptValidationTimer->start();

    if (ConnectionManager)
    {
        QMetaObject::invokeMethod(ConnectionManager, "updateLatestGscript", Qt::QueuedConnection, Q_ARG(QString, ui->pteGcodeArea->toPlainText()));
    }
}

bool RobotWindow::hasUnsavedGcodeText() const
{
    // QTextDocument::isModified() also becomes true for presentation-only
    // changes such as editor zoom and character formatting. Compare plain
    // text at the decision point so a stale signal cannot trigger a prompt.
    return ui->pteGcodeArea->toPlainText() != m_cleanGcodeText;
}

void RobotWindow::markGcodeEditorClean()
{
    m_cleanGcodeText = ui->pteGcodeArea->toPlainText();
    ui->pteGcodeArea->document()->setModified(false);
}

void RobotWindow::ValidateGScriptNow()
{
    const GScriptAnalysisResult analysis = GScriptAnalyzer::analyze(
        ui->pteGcodeArea->toPlainText());
    ShowGScriptDiagnostics(analysis.diagnostics);
    if (!gscriptStatusLabel)
        return;

    if (analysis.hasErrors()) {
        UiTheme::setStatusRole(gscriptStatusLabel, QStringLiteral("danger"));
        gscriptStatusLabel->setText(
            tr("%1 error(s), %2 warning(s)")
                .arg(analysis.errorCount()).arg(analysis.warningCount()));
    } else if (analysis.warningCount() > 0) {
        UiTheme::setStatusRole(gscriptStatusLabel, QStringLiteral("warning"));
        gscriptStatusLabel->setText(
            tr("Valid with %1 warning(s)").arg(analysis.warningCount()));
    } else {
        UiTheme::setStatusRole(gscriptStatusLabel, QStringLiteral("success"));
        gscriptStatusLabel->setText(
            tr("Valid · %1 executable line(s)").arg(analysis.executableLineCount));
    }
}

void RobotWindow::ShowGScriptDiagnostics(QList<GScriptDiagnostic> diagnostics)
{
    gscriptDiagnostics = diagnostics;
    if (!gscriptProblemsTable)
        return;

    gscriptProblemsTable->setRowCount(diagnostics.size());
    QHash<int, int> diagnosticLines;
    for (int row = 0; row < diagnostics.size(); ++row) {
        const GScriptDiagnostic& diagnostic = diagnostics.at(row);
        diagnosticLines[diagnostic.line] = qMax(
            diagnosticLines.value(diagnostic.line, 0), int(diagnostic.severity));
        const QColor color = diagnostic.severity == GScriptDiagnostic::Error
            ? QColor("#ff6b6b")
            : diagnostic.severity == GScriptDiagnostic::Warning
                ? QColor("#f0b24a") : QColor("#73b7ff");
        QTableWidgetItem* severityItem = new QTableWidgetItem(diagnostic.severityName());
        severityItem->setForeground(color);
        QTableWidgetItem* messageItem = new QTableWidgetItem(diagnostic.message);
        messageItem->setToolTip(diagnostic.hint.isEmpty()
                                    ? diagnostic.message
                                    : diagnostic.message + "\n" + diagnostic.hint);
        gscriptProblemsTable->setItem(row, 0, severityItem);
        gscriptProblemsTable->setItem(row, 1,
            new QTableWidgetItem(QString::number(diagnostic.line)));
        gscriptProblemsTable->setItem(row, 2,
            new QTableWidgetItem(diagnostic.code));
        gscriptProblemsTable->setItem(row, 3, messageItem);
    }
    ui->pteGcodeArea->setDiagnosticLines(diagnosticLines);
    gscriptProblemsTable->setVisible(true);
    if (gscriptInspectionTabs) {
        const int problemTab = gscriptInspectionTabs->indexOf(
            gscriptProblemsTable->parentWidget());
        if (problemTab >= 0) {
            gscriptInspectionTabs->setTabText(
                problemTab, tr("Problems (%1)").arg(diagnostics.size()));
            const bool hasErrors = std::any_of(diagnostics.cbegin(), diagnostics.cend(),
                [](const GScriptDiagnostic& diagnostic) {
                    return diagnostic.severity == GScriptDiagnostic::Error;
                });
            if (hasErrors) {
                gscriptInspectionTabs->setCurrentIndex(problemTab);
                if (gscriptDetailsButton)
                    gscriptDetailsButton->setChecked(true);
            }
        }
    }
}

void RobotWindow::UpdateGScriptExecutionState(GcodeScript::ExecutionState state,
                                               QString message)
{
    if (!gscriptStatusLabel)
        return;
    QString stateName;
    QString statusRole;
    switch (state) {
    case GcodeScript::ExecutionState::Validating: stateName = tr("Validating"); break;
    case GcodeScript::ExecutionState::Running: stateName = tr("Running"); statusRole = QStringLiteral("success"); break;
    case GcodeScript::ExecutionState::WaitingForDevice: stateName = tr("Waiting"); statusRole = QStringLiteral("info"); break;
    case GcodeScript::ExecutionState::WaitingForTimer: stateName = tr("Delay"); statusRole = QStringLiteral("info"); break;
    case GcodeScript::ExecutionState::WaitingForCondition: stateName = tr("Waiting condition"); statusRole = QStringLiteral("info"); break;
    case GcodeScript::ExecutionState::Stopping: stateName = tr("Stopping"); statusRole = QStringLiteral("warning"); break;
    case GcodeScript::ExecutionState::Completed: stateName = tr("Completed"); statusRole = QStringLiteral("success"); break;
    case GcodeScript::ExecutionState::Faulted: stateName = tr("Faulted"); statusRole = QStringLiteral("danger"); break;
    default: stateName = tr("Ready"); break;
    }
    UiTheme::setStatusRole(gscriptStatusLabel, statusRole);
    gscriptStatusLabel->setText(message.isEmpty() ? stateName
                                                  : stateName + " · " + message);
    const bool active = state == GcodeScript::ExecutionState::Running ||
                        state == GcodeScript::ExecutionState::WaitingForDevice ||
                        state == GcodeScript::ExecutionState::WaitingForTimer ||
                        state == GcodeScript::ExecutionState::WaitingForCondition ||
                        state == GcodeScript::ExecutionState::Stopping;
    if (active)
        ui->pteGcodeArea->setReadOnly(true);
    else
        ui->pteGcodeArea->setLockState(ui->cbEditGcodeLock->checkState());
    ui->pbExecuteGcodes->setText(active ? tr("Stop") : tr("Run"));
    if (!active)
        ui->pteGcodeArea->setExecutionLine(-1);
}

void RobotWindow::changeFontSize(int index)
{
    // L?y n?i dung text t? QComboBox
    QString text = ui->cbGScriptEditorZoom->currentText();

    // Lo?i b? d?u % v� chuy?n th�nh s? nguy�n
    text.chop(1);  // X�a k� t? '%' cu?i c�ng
    bool ok;
    int percentage = text.toInt(&ok);

    // N?u chuy?n d?i th�nh c�ng, t�nh to�n t? l? ph?n tram
    if (ok) {
        qreal scaleFactor = percentage / 100.0;
        QTextCursor cursor = ui->pteGcodeArea->textCursor();
        ui->pteGcodeArea->selectAll(); // Ch?n to�n b? van b?n
        ui->pteGcodeArea->setFontPointSize(baseFontSize * scaleFactor); // Thay d?i k�ch thu?c ch?
        ui->pteGcodeArea->setTextCursor(cursor); // �?t l?i con tr? van b?n
    }
}

void RobotWindow::openPositionVariableDialog()
{
    if (!ui) {
        return;
    }

    QDialog dialog;
    dialog.setWindowTitle(tr("Position Variable"));
    dialog.setModal(true);
    dialog.setWindowModality(Qt::ApplicationModal);

    QVBoxLayout* mainLayout = new QVBoxLayout(&dialog);

    QLineEdit* nameEdit = new QLineEdit(&dialog);
    nameEdit->setPlaceholderText("#PickPoint");
    if (!m_lastPositionVariableName.isEmpty()) {
        nameEdit->setText(m_lastPositionVariableName);
    }
    mainLayout->addWidget(nameEdit);

    auto createSpinBox = [&dialog]() {
        QDoubleSpinBox* sb = new QDoubleSpinBox(&dialog);
        sb->setDecimals(3);
        sb->setRange(-10000.0, 10000.0);
        sb->setSingleStep(1.0);
        return sb;
    };

    QDoubleSpinBox* xSpin = createSpinBox();
    QDoubleSpinBox* ySpin = createSpinBox();
    QDoubleSpinBox* zSpin = createSpinBox();

    QGridLayout* coordsLayout = new QGridLayout();
    coordsLayout->addWidget(new QLabel("X", &dialog), 0, 0);
    coordsLayout->addWidget(xSpin, 0, 1);
    coordsLayout->addWidget(new QLabel("Y", &dialog), 1, 0);
    coordsLayout->addWidget(ySpin, 1, 1);
    coordsLayout->addWidget(new QLabel("Z", &dialog), 2, 0);
    coordsLayout->addWidget(zSpin, 2, 1);
    mainLayout->addLayout(coordsLayout);

    QHBoxLayout* buttonLayout = new QHBoxLayout();
    QPushButton* useCurrentButton = new QPushButton(tr("Use Current"), &dialog);
    QPushButton* loadButton = new QPushButton(tr("Load"), &dialog);
    QPushButton* saveButton = new QPushButton(tr("Save"), &dialog);
    QPushButton* cancelButton = new QPushButton(tr("Cancel"), &dialog);
    buttonLayout->addWidget(useCurrentButton);
    buttonLayout->addWidget(loadButton);
    buttonLayout->addStretch();
    buttonLayout->addWidget(saveButton);
    buttonLayout->addWidget(cancelButton);
    mainLayout->addLayout(buttonLayout);

    auto captureRobotPosition = [this, xSpin, ySpin, zSpin]() {
        if (!isRobotParametersValid()) {
            QMessageBox::warning(this, tr("Robot Position"),
                                 tr("Robot position is not available yet."));
            return;
        }
        RobotPara params = getSafeRobotParameters();
        xSpin->setValue(params.X);
        ySpin->setValue(params.Y);
        zSpin->setValue(params.Z);
    };

    auto loadVariable = [this, nameEdit, xSpin, ySpin, zSpin]() {
        const QString varName = normalizePositionVariableName(nameEdit->text());
        if (varName.isEmpty()) {
            QMessageBox::warning(this, tr("Position Variable"),
                                 tr("Please enter a variable name."));
            return;
        }
        QVariant value = VariableManager::instance().getVarScoped(ProjectName, varName, QVariant());
        QVector3D vector;
        if (!tryConvertVariantToVector3D(value, vector)) {
            QMessageBox::warning(this, tr("Position Variable"),
                                 tr("Variable \"%1\" is missing or is not a 3D position.").arg(varName));
            return;
        }
        xSpin->setValue(vector.x());
        ySpin->setValue(vector.y());
        zSpin->setValue(vector.z());
    };

    auto saveVariable = [this, &dialog, nameEdit, xSpin, ySpin, zSpin]() {
        const QString varName = normalizePositionVariableName(nameEdit->text());
        if (varName.isEmpty()) {
            QMessageBox::warning(&dialog, tr("Position Variable"),
                                 tr("Please enter a variable name."));
            return;
        }
        QVector3D vector(xSpin->value(), ySpin->value(), zSpin->value());
        VariableManager::instance().updateVarScoped(ProjectName, varName, QVariant::fromValue(vector));
        VariableManager::instance().scheduleSave();
        insertOrUpdatePositionDeclaration(varName, vector);
        m_lastPositionVariableName = varName;
        SoftwareLog(QString("Saved %1 = (%2, %3, %4)")
                        .arg(varName)
                        .arg(vector.x(), 0, 'f', 3)
                        .arg(vector.y(), 0, 'f', 3)
                        .arg(vector.z(), 0, 'f', 3));
        dialog.accept();
    };

    connect(useCurrentButton, &QPushButton::clicked, this, captureRobotPosition);
    connect(loadButton, &QPushButton::clicked, this, loadVariable);
    connect(saveButton, &QPushButton::clicked, this, saveVariable);
    connect(cancelButton, &QPushButton::clicked, &dialog, &QDialog::reject);

    dialog.exec();
}

QString RobotWindow::normalizePositionVariableName(const QString &rawName) const
{
    QString name = rawName;
    name.replace(" ", "");
    return name.trimmed();
}

bool RobotWindow::tryConvertVariantToVector3D(const QVariant &value, QVector3D &out) const
{
    if (!value.isValid()) {
        return false;
    }

    if (value.canConvert<QVector3D>()) {
        out = value.value<QVector3D>();
        return true;
    }

    if (value.canConvert<QString>()) {
        QString text = value.toString().trimmed();
        if (text.isEmpty()) {
            return false;
        }
        const QStringList parts = text.split(QRegularExpression("[,\\s]+"), Qt::SkipEmptyParts);
        if (parts.size() < 3) {
            return false;
        }

        bool okX = false, okY = false, okZ = false;
        double x = parts[0].toDouble(&okX);
        double y = parts[1].toDouble(&okY);
        double z = parts[2].toDouble(&okZ);
        if (okX && okY && okZ) {
            out = QVector3D(x, y, z);
            return true;
        }
    }

    return false;
}

void RobotWindow::insertOrUpdatePositionDeclaration(const QString &varName, const QVector3D &vector)
{
    if (!ui || varName.isEmpty()) {
        return;
    }

    QString text = ui->pteGcodeArea->toPlainText();
    QStringList lines = text.split('\n');
    QString declaration = QString("%1 = (%2, %3, %4)")
        .arg(varName)
        .arg(vector.x(), 0, 'f', 3)
        .arg(vector.y(), 0, 'f', 3)
        .arg(vector.z(), 0, 'f', 3);

    bool found = false;
    int insertIndex = 0;

    static const QRegularExpression lineNumberRegex("^N\\d+\\s*",
                                                    QRegularExpression::CaseInsensitiveOption);

    for (int i = 0; i < lines.size(); ++i) {
        QString trimmed = lines[i].trimmed();
        if (trimmed.isEmpty()) {
            if (insertIndex == i) {
                insertIndex = i + 1;
            }
            continue;
        }
        QString numberPrefix;
        QString content = trimmed;
        QRegularExpressionMatch match = lineNumberRegex.match(content);
        if (match.hasMatch()) {
            int prefixLen = match.capturedLength();
            numberPrefix = content.left(prefixLen).trimmed();
            content.remove(0, prefixLen);
            content = content.trimmed();
        }
        if (content.startsWith("#")) {
            insertIndex = i + 1;
            if (content.startsWith(varName)) {
                QString linePrefix = numberPrefix.isEmpty() ? QString() : numberPrefix + " ";
                lines[i] = linePrefix + declaration;
                found = true;
                break;
            }
            continue;
        }
        break;
    }

    if (!found) {
        lines.insert(insertIndex, declaration);
    }

    QString newText = lines.join("\n");
    if (newText == text) {
        return;
    }

    QScrollBar* vBar = ui->pteGcodeArea->verticalScrollBar();
    int oldValue = vBar ? vBar->value() : 0;

    ui->pteGcodeArea->setPlainText(newText);

    if (vBar) {
        vBar->setValue(qMin(oldValue, vBar->maximum()));
    }
}
