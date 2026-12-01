#include <QMenu>
#include "CustomerWorkspace.h"
#include "ProjectManager.h"
#include "RobotWindow.h"
#include "UiTheme.h"
#include "VariableManager.h"
#include "sdk/DeltaXVersion.h"
#include <QComboBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QPixmap>
#include <QSaveFile>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QSysInfo>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace
{
QString stateLabel(const QString& state)
{
    if (state == "AutoRunning")
        return QObject::tr("Running");
    if (state == "Paused")
        return QObject::tr("Stopped");
    if (state == "Faulted")
        return QObject::tr("Needs attention");
    if (state == "WaitingForDevice")
        return QObject::tr("Waiting for device");
    if (state == "WaitingForTimer")
        return QObject::tr("Waiting for timer");
    if (state == "WaitingForCondition")
        return QObject::tr("Waiting for condition");
    return state;
}
QLabel* addMetric(QHBoxLayout* row, QWidget* parent, const QString& tooltip)
{
    auto* label = new QLabel(parent);
    label->setToolTip(tooltip);
    label->setMinimumHeight(36);
    row->addWidget(label, 1);
    return label;
}
} // namespace
CustomerWorkspace::CustomerWorkspace(ProjectManager* projects, QWidget* parent)
    : QWidget(parent), m_projects(projects)
{
    setObjectName("customerWorkspace");
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(24, 20, 24, 20);
    root->setSpacing(16);
    auto* heading = new QHBoxLayout;
    auto* title = new QLabel(tr("Operate"), this);
    auto font = title->font();
    font.setPointSize(24);
    font.setBold(true);
    title->setFont(font);
    heading->addWidget(title);
    heading->addStretch();
    m_cells = new QComboBox(this);
    m_cells->setObjectName("operateCell");
    m_cells->setMinimumWidth(220);
    m_cells->setAccessibleName(tr("Cell to operate"));
    heading->addWidget(m_cells);
    auto* create = new QPushButton(tr("New cell"), this);
    create->setObjectName("operateNewCell");
    auto* import = new QPushButton(tr("Import"), this);
    import->setToolTip(
        tr("Import a .dxcell package. Review connections and calibration before running."));
    heading->addWidget(create);
    heading->addWidget(import);
    heading->addSpacing(8);
    auto* builder = new QPushButton(tr("Build simulation"), this);
    builder->setObjectName("operateBuildCell");
    builder->setToolTip(tr("Place devices on a layout and test them in the normal workspace"));
    heading->addWidget(builder);
    connect(builder,&QPushButton::clicked,this,&CustomerWorkspace::buildCellRequested);
    auto* examples = new QPushButton(tr("Examples"),this);
    auto* examplesMenu = new QMenu(examples);
    examplesMenu->addAction(tr("Run 3D simulation"),this,&CustomerWorkspace::runDemoRequested);
    examplesMenu->addSeparator();
    examplesMenu->addAction(tr("Feeder → Tray"),this,&CustomerWorkspace::simulationRequested);
    examplesMenu->addAction(tr("Random orientation · Align and place"),this,&CustomerWorkspace::orientedPickRequested);
    examplesMenu->addAction(tr("Diagonal conveyor · Continuous pick"),this,&CustomerWorkspace::diagonalPickRequested);
    examplesMenu->addAction(tr("Inclined conveyor · Delta X 2"),this,&CustomerWorkspace::inclinedPickRequested);
    examplesMenu->addAction(tr("Upstream pick · No encoder"),this,&CustomerWorkspace::upstreamPickRequested);
    examplesMenu->addAction(tr("Moving pick · W"),this,&CustomerWorkspace::rotatingPickRequested);
    examplesMenu->addAction(tr("Conveyor → Box"),this,&CustomerWorkspace::conveyorSimulationRequested);
    examples->setMenu(examplesMenu);heading->addWidget(examples);
    m_stopAll = new QPushButton(tr("Stop all"), this);
    m_stopAll->setObjectName("operateStopAll");
    m_stopAll->setToolTip(tr("Controlled stop of every open cell. Clear each stop before running again."));
    UiTheme::setControlRole(m_stopAll, "danger");
    heading->addWidget(m_stopAll);
    root->addLayout(heading);
    m_pages = new QStackedWidget(this);
    root->addWidget(m_pages, 1);
    auto* empty = new QWidget(m_pages);
    auto* blank = new QVBoxLayout(empty);
    blank->addStretch();
    auto* preview = new QLabel(empty);
    preview->setPixmap(QPixmap(":/resources/simulation/conveyor-preview.png")
                           .scaledToHeight(160, Qt::SmoothTransformation));
    preview->setAlignment(Qt::AlignCenter);
    preview->setAccessibleName(tr("Delta X 2 above a conveyor with an upstream camera"));
    blank->addWidget(preview);
    auto* welcome = new QLabel(tr("Pick and place"), empty);
    auto welcomeFont = welcome->font();
    welcomeFont.setPointSize(22);
    welcomeFont.setBold(true);
    welcome->setFont(welcomeFont);
    welcome->setAlignment(Qt::AlignCenter);
    blank->addWidget(welcome);
    auto* hint = new QLabel(tr("Watch a Delta X 2 sort parts on a moving belt."), empty);
    hint->setAlignment(Qt::AlignCenter);
    blank->addWidget(hint);
    auto* demo = new QPushButton(tr("Run 3D simulation"), empty);
    demo->setObjectName("operateRunDemo");
    demo->setMinimumHeight(42);
    UiTheme::setControlRole(demo, "primary");
    auto* begin = new QPushButton(tr("Set up my robot"), empty);
    begin->setObjectName("operateBegin");
    begin->setMinimumHeight(42);
    auto* beginRow = new QHBoxLayout;
    beginRow->addStretch();
    beginRow->addWidget(demo);
    beginRow->addWidget(begin);
    beginRow->addStretch();
    blank->addLayout(beginRow);
    connect(demo, &QPushButton::clicked, this, &CustomerWorkspace::runDemoRequested);
    connect(m_pages, &QStackedWidget::currentChanged, this, [create, this](int page) {
        create->setVisible(page != 0);
        m_stopAll->setVisible(page != 0);
    });
    blank->addStretch();
    m_pages->addWidget(empty);
    auto* operation = new QWidget(m_pages);
    auto* layout = new QVBoxLayout(operation);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(16);
    auto* metrics = new QHBoxLayout;
    m_state = addMetric(
        metrics, operation,
        tr("Software cell state. Ready does not certify hardware safety or calibration."));
    m_state->setObjectName("operateState");
    m_devices = addMetric(
        metrics, operation,
        tr("Currently connected robots, conveyors, encoders, sliders and generic devices."));
    m_cameras = addMetric(metrics, operation,
                          tr("Camera sessions currently started. Check the detector preview for "
                             "valid frames and detections."));
    m_queue = addMetric(metrics, operation, tr("Commands pending in the cell broker."));
    layout->addLayout(metrics);
    auto* steps = new QHBoxLayout;
    const QStringList names = {tr("Robot / devices"), tr("Cameras"), tr("Workflow / calibration"),
                               tr("Programs")};
    const QStringList sections = {"devices", "cameras", "workflow", "programs"};
    const QStringList tips = {
        tr("Connect the robot, read its position or home it. Other devices are available in the same panel."),
        tr("Open camera devices to connect webcams, view feeds or calibrate."),
        tr("Choose a workflow, measure and verify calibration, then create programs."),
        tr("Review and save each program before starting a job.")};
    for (int i = 0; i < names.size(); ++i)
    {
        auto* button = new QPushButton(names[i], operation);
        button->setMinimumHeight(42);
        button->setToolTip(tips[i]);
        button->setObjectName("operateSetup_" + sections[i]);
        steps->addWidget(button, 1);
        connect(button, &QPushButton::clicked, this,
                [this, section = i == 1 ? QStringLiteral("camera-devices") : sections[i]] {
                    emit setupRequested(selectedScope(), section);
                });
    }
    auto* phone = new QPushButton(tr("Web Control"), operation);
    phone->setObjectName("operateWebControl");
    phone->setToolTip(tr("Show the QR code for the selected cell. Use a trusted local network."));
    steps->addWidget(phone, 1);
    connect(phone, &QPushButton::clicked, this, [this] {
        if (auto* cell = selectedCell())
            QMetaObject::invokeMethod(cell->ConnectionManager, &SocketConnectionManager::openWebControlPairing,
                                      Qt::QueuedConnection);
    });
    layout->addLayout(steps);
    auto* jobRow = new QHBoxLayout;
    jobRow->addWidget(new QLabel(tr("Job"), operation));
    m_jobs = new QComboBox(operation);
    m_jobs->setObjectName("operateJob");
    m_jobs->setAccessibleName(tr("Saved job"));
    jobRow->addWidget(m_jobs, 1);
    auto* saveJobButton = new QPushButton(tr("Save job"), operation);
    saveJobButton->setToolTip(tr("Remember this worker selection as a named job. Changed programs "
                                 "require reviewing and saving the job again."));
    jobRow->addWidget(saveJobButton);
    auto* removeJobButton = new QPushButton(tr("Remove"), operation);
    removeJobButton->setObjectName("operateRemoveJob");
    removeJobButton->setToolTip(tr("Remove the selected job preset; its programs are retained."));
    jobRow->addWidget(removeJobButton);
    layout->addLayout(jobRow);
    connect(m_jobs, &QComboBox::currentIndexChanged, this,
            [this]
            {
                m_actionError.clear();
                m_finished = false;
                const auto name = m_jobs->currentData().toString();
                if (!name.isEmpty())
                    loadJob(name, &m_actionError);
                refresh();
            });
    connect(saveJobButton, &QPushButton::clicked, this,
            [this]
            {
                bool accepted = false;
                const auto name =
                    QInputDialog::getText(this, tr("Save job"), tr("Job name"), QLineEdit::Normal,
                                          m_jobs->currentData().toString(), &accepted);
                if (accepted)
                {
                    m_actionError.clear();
                    saveJob(name, &m_actionError);
                    refresh();
                }
            });
    connect(
        removeJobButton, &QPushButton::clicked, this,
        [this]
        {
            const auto name = m_jobs->currentData().toString();
            if (name.isEmpty() || !selectedCell() ||
                selectedCell()->customerStatus()["runningPrograms"].toInt() > 0)
                return;
            if (QMessageBox::question(this, tr("Remove job"),
                                      tr("Remove '%1' from the saved jobs?").arg(name),
                                      QMessageBox::Yes | QMessageBox::Cancel,
                                      QMessageBox::Cancel) != QMessageBox::Yes)
                return;
            auto jobs =
                VariableManager::instance().getVarScoped(selectedScope(), "Operate.Jobs").toList();
            for (int i = jobs.size() - 1; i >= 0; --i)
                if (jobs[i].toMap()["name"].toString() == name)
                    jobs.removeAt(i);
            VariableManager::instance().updateVarScoped(selectedScope(), "Operate.Jobs", jobs);
            VariableManager::instance().scheduleSave();
            m_actionError.clear();
            refresh();
        });
    m_programs = new QTableWidget(0, 3, operation);
    m_programs->setObjectName("operatePrograms");
    m_programs->setHorizontalHeaderLabels({tr("Run"), tr("Program"), tr("Status")});
    m_programs->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_programs->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_programs->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_programs->verticalHeader()->hide();
    m_programs->verticalHeader()->setDefaultSectionSize(42);
    m_programs->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_programs->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_programs->setToolTip(
        tr("Select the workers that form one job. Double-click a program to review it in Setup."));
    layout->addWidget(m_programs, 1);
    m_message = new QLabel(operation);
    m_message->setObjectName("operateMessage");
    m_message->setTextFormat(Qt::PlainText);
    m_message->setWordWrap(true);
    m_message->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_message);
    auto* actions = new QHBoxLayout;
    m_reset = new QPushButton(tr("Clear stop…"), operation);
    m_reset->setObjectName("operateReset");
    m_reset->setToolTip(tr("Check the machine and clear the stop so you can start a new job."));
    UiTheme::setControlRole(m_reset, "warning");
    m_recover = new QPushButton(tr("Review recovery…"), operation);
    m_recover->setObjectName("operateRecovery");
    m_recover->setToolTip(tr("Review interrupted objects and tools, then record their physical outcome before a new run."));
    auto* production = new QPushButton(tr("Production"), operation);
    production->setObjectName("operateProduction");
    production->setToolTip(tr("Cycle outcomes, interrupted runs and CSV/JSON production reports."));
    actions->addWidget(production);
    connect(production,&QPushButton::clicked,this,[this]{if(auto* cell=selectedCell())cell->showProductionDialog();});
    connect(m_recover, &QPushButton::clicked, this, [this] {
        if (auto* cell = selectedCell()) {
            cell->showRecoveryDialog();
            if (cell->cellStateName() == "Recovering") emit setupRequested(selectedScope(), "devices");
        }
        refresh();
    });
    m_setupAction = new QPushButton(operation);
    m_setupAction->setObjectName("operateSetupAction");
    actions->addWidget(m_setupAction);
    connect(m_setupAction, &QPushButton::clicked, this, [this] {
        if (m_setupAction->property("setupSection").toString() == "selection") {
            const bool single = m_setupAction->property("singleProgram").toBool();
            m_programs->setFocus();
            for (int row = 0; row < m_programs->rowCount(); ++row)
                if (m_programs->item(row, 0)->flags().testFlag(Qt::ItemIsEnabled)) {
                    m_programs->setCurrentCell(row, 0);
                    if (single) m_programs->item(row, 0)->setCheckState(Qt::Checked);
                    break;
                }
        } else emit setupRequested(selectedScope(), m_setupAction->property("setupSection").toString());
    });
    actions->addStretch();
    m_stop = new QPushButton(tr("Stop cell"), operation);
    m_stop->setObjectName("operateStop");
    m_stop->setToolTip(tr("Controlled stop of the whole selected cell (F8). This is not the "
                          "hardware emergency stop."));
    m_start = new QPushButton(tr("Start job"), operation);
    m_start->setObjectName("operateStart");
    m_start->setToolTip(tr("Validate every selected program before starting its workers. Uses each "
                           "program's current live or simulation configuration."));
    for (auto* button : {m_stop, m_reset, m_recover, m_start})
    {
        button->setMinimumSize(140, 44);
        actions->addWidget(button);
    }
    UiTheme::setControlRole(m_start, "success");
    UiTheme::setControlRole(m_stop, "danger");
    layout->addLayout(actions);
    m_pages->addWidget(operation);
    connect(create, &QPushButton::clicked, this, &CustomerWorkspace::newCellRequested);
    connect(begin, &QPushButton::clicked, this, &CustomerWorkspace::newCellRequested);
    connect(import, &QPushButton::clicked, this, &CustomerWorkspace::importCellRequested);
    connect(m_cells, &QComboBox::currentIndexChanged, this,
            [this]
            {
                m_tableIdentity.clear();
                m_message->clear();
                refresh();
                emit cellSelected(selectedScope());
            });
    connect(m_programs, &QTableWidget::itemChanged, this,
            [this](QTableWidgetItem* item)
            {
                if (item->column() == 0)
                {
                    saveSelection();
                    refresh();
                }
            });
    connect(m_programs, &QTableWidget::cellDoubleClicked, this,
            [this](int row, int column)
            {
                if (column > 0)
                    emit setupRequested(selectedScope(), "program:" + QString::number(row));
            });
    connect(m_start, &QPushButton::clicked, this, &CustomerWorkspace::startJob);
    connect(m_stop, &QPushButton::clicked, this,
            [this]
            {
                m_actionError.clear();
                m_finished = false;
                if (auto* cell = selectedCell())
                    cell->stopCustomerCell();
                refresh();
            });
    connect(m_stopAll, &QPushButton::clicked, this,
            [this]
            {
                m_actionError.clear();
                m_finished = false;
                for (auto* cell : m_projects->RobotWindows)
                    cell->stopCustomerCell();
                refresh();
            });
    connect(m_reset, &QPushButton::clicked, this, &CustomerWorkspace::resetCell);
    auto* timer = new QTimer(this);
    timer->setInterval(500);
    connect(timer, &QTimer::timeout, this,
            [this]
            {
                if (isVisible())
                    refresh();
            });
    timer->start();
    UiTheme::polishWidgetTree(this);
    refresh();
}
QString CustomerWorkspace::selectedScope() const
{
    return m_cells->currentData().toString();
}
RobotWindow* CustomerWorkspace::selectedCell() const
{
    return m_projects->GetProject(selectedScope());
}
void CustomerWorkspace::selectCell(const QString& scope)
{
    refresh();
    m_cells->setCurrentIndex(m_cells->findData(scope));
    emit cellSelected(selectedScope());
}
QList<int> CustomerWorkspace::selectedWorkers() const
{
    QList<int> result;
    for (int row = 0; row < m_programs->rowCount(); ++row)
        if (m_programs->item(row, 0)->checkState() == Qt::Checked)
            result.append(row);
    return result;
}
void CustomerWorkspace::saveSelection()
{
    if (selectedScope().isEmpty())
        return;
    m_actionError.clear();
    m_finished = false;
    {
        QSignalBlocker block(m_jobs);
        m_jobs->setCurrentIndex(0);
    }
    QStringList workers;
    for (int index : selectedWorkers())
        workers.append(QString::number(index));
    VariableManager::instance().updateVarScoped(selectedScope(), "Operate.Workers", workers);
    VariableManager::instance().scheduleSave();
}
void CustomerWorkspace::refresh()
{
    const auto previous = selectedScope();
    QSignalBlocker cellsBlock(m_cells);
    QStringList scopes, names;
    for (auto* cell : m_projects->RobotWindows)
    {
        scopes.append(cell->ProjectName);
        names.append(VariableManager::instance()
                         .getVarScoped(cell->ProjectName, "DisplayName", cell->ProjectName)
                         .toString());
    }
    bool changed = m_cells->count() != scopes.size();
    for (int i = 0; !changed && i < scopes.size(); ++i)
        changed = m_cells->itemData(i).toString() != scopes[i] || m_cells->itemText(i) != names[i];
    if (changed)
    {
        m_cells->clear();
        for (int i = 0; i < scopes.size(); ++i)
            m_cells->addItem(names[i], scopes[i]);
        m_cells->setCurrentIndex(qMax(0, scopes.indexOf(previous)));
    }
    auto* cell = selectedCell();
    m_pages->setCurrentIndex(cell ? 1 : 0);
    m_cells->setVisible(cell);
    m_stopAll->setEnabled(cell);
    if (!cell)
        return;
    if (m_lastScope != selectedScope())
    {
        m_lastScope = selectedScope();
        m_wasBusy = false;
        m_finished = false;
        m_actionError.clear();
        m_message->clear();
        QSignalBlocker jobsBlock(m_jobs);
        m_jobs->clear();
    }
    {
        QSignalBlocker jobsBlock(m_jobs);
        const auto current = m_jobs->currentData().toString();
        QStringList names;
        for (auto job :
             VariableManager::instance().getVarScoped(selectedScope(), "Operate.Jobs").toList())
            names.append(job.toMap()["name"].toString());
        bool changed = m_jobs->count() != names.size() + 1;
        for (int i = 0; !changed && i < names.size(); ++i)
            changed = m_jobs->itemData(i + 1).toString() != names[i];
        if (changed)
        {
            m_jobs->clear();
            m_jobs->addItem(tr("Custom selection"), QString());
            for (auto name : names)
                m_jobs->addItem(name, name);
            m_jobs->setCurrentIndex(qMax(0, m_jobs->findData(current)));
        }
    }
    const auto status = cell->customerStatus();
    const auto state = status["state"].toString();
    const bool recovery = status["recoveryRequired"].toBool();
    const bool stopped = state == "Paused" || state == "Faulted";
    const bool settling = status["stopSettling"].toBool() ||
                         (recovery && status["queueDepth"].toInt() > 0);
    m_state->setText(stateLabel(state));
    UiTheme::setStatusRole(m_state, state == "Faulted"       ? "danger"
                                    : state == "AutoRunning" ? "info"
                                    : state == "Ready"       ? "success"
                                                             : "warning");
    const int connected = status["connectedDevices"].toInt();
    const QString deviceCount = connected == 1 ? tr("1 device connected") : tr("%1 devices connected").arg(connected);
    m_devices->setText(status["simulation"].toBool() ? tr("%1 virtual devices connected").arg(connected) : deviceCount);
    m_cameras->setText(tr("%1 / %2 cameras ready")
                           .arg(status["readyCameras"].toInt())
                           .arg(status["cameras"].toInt()));
    QStringList cameraDetails;
    for (const auto& value : status["cameraHealth"].toArray()) {
        const auto health = value.toObject();
        cameraDetails << QString("%1 · %2%3").arg(health["name"].toString(),
            health["ready"].toBool() ? tr("Ready") : health["state"].toString(),
            health["reason"].toString().isEmpty() ? QString() : " · " + health["reason"].toString());
    }
    m_cameras->setToolTip(cameraDetails.join('\n'));
    m_queue->setText(tr("%1 commands queued").arg(status["queueDepth"].toInt()));
    QStringList pocketDetails;int placedBoxes=0;
    for(const auto& value:status["pocketHealth"].toArray()) {
        const auto p=value.toObject();placedBoxes+=p["Placed"].toInt();
        pocketDetails<<tr("%1 · %2 placed · %3 reserved · %4 missed · %5 uncertain\n%6")
            .arg(p["name"].toString()).arg(p["Placed"].toInt()).arg(p["Reserved"].toInt()).arg(p["Missed"].toInt()).arg(p["Uncertain"].toInt()).arg(p["Reason"].toString());
    }
    if(!pocketDetails.isEmpty())m_queue->setText(tr("%1 boxes filled").arg(placedBoxes));
    m_queue->setToolTip(pocketDetails.isEmpty()?tr("Pending device commands"):pocketDetails.join('\n'));
    const auto programs = status["programs"].toArray();
    QString identity = selectedScope();
    for (auto value : programs)
        identity += '\n' + value.toObject()["name"].toString();
    QSignalBlocker tableBlock(m_programs);
    if (identity != m_tableIdentity)
    {
        m_tableIdentity = identity;
        m_programs->setRowCount(programs.size());
        const auto selected = VariableManager::instance()
                                  .getVarScoped(selectedScope(), "Operate.Workers")
                                  .toStringList();
        for (int i = 0; i < programs.size(); ++i)
        {
            auto* choice = new QTableWidgetItem;
            choice->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
            choice->setCheckState(selected.contains(QString::number(i)) ? Qt::Checked
                                                                        : Qt::Unchecked);
            m_programs->setItem(i, 0, choice);
            m_programs->setItem(i, 1, new QTableWidgetItem);
            m_programs->setItem(i, 2, new QTableWidgetItem);
        }
    }
    const bool busy = status["runningPrograms"].toInt() > 0;
    for (int i = 0; i < programs.size(); ++i)
    {
        const auto program = programs[i].toObject();
        auto* choice = m_programs->item(i, 0);
        choice->setFlags(Qt::ItemIsSelectable |
                         ((busy || program["empty"].toBool())
                              ? Qt::NoItemFlags
                              : (Qt::ItemIsEnabled | Qt::ItemIsUserCheckable)));
        auto name = program["name"].toString();
        if (name.isEmpty())
            name = tr("Program %1").arg(i + 1);
        m_programs->item(i, 1)->setText(name);
        m_programs->item(i, 2)->setText(
            program["empty"].toBool() ? tr("Empty") : stateLabel(program["state"].toString()));
    }
    m_jobs->setEnabled(!busy);
    findChild<QPushButton*>("operateRemoveJob")->setEnabled(!busy && !m_jobs->currentData().toString().isEmpty());
    bool simulationResetRequired = false;
    const auto startIssue = busy ? QString() : cell->customerStartIssue(selectedWorkers(), &simulationResetRequired);
    m_start->setVisible(!recovery && !stopped);
    m_start->setEnabled(!busy && !recovery && !stopped && startIssue.isEmpty());
    m_start->setToolTip(startIssue.isEmpty() ? tr("Start the selected programs.") : startIssue);
    int availablePrograms = 0;
    for (const auto& value : programs)
        if (!value.toObject()["empty"].toBool()) ++availablePrograms;
    const bool hasProgram = availablePrograms > 0;
    const bool needsSelection = hasProgram && selectedWorkers().isEmpty();
    if (state == "Ready" && !startIssue.isEmpty() && !needsSelection) {
        m_state->setText(simulationResetRequired ? tr("Reset scene") : tr("Needs setup"));
        UiTheme::setStatusRole(m_state, "warning");
    }
    m_state->setToolTip(startIssue.isEmpty() ? tr("Program checks passed. Hardware readiness is "
        "checked when commands execute.") : startIssue);
    m_stop->setEnabled(state != "Offline");
    m_setupAction->setVisible(!busy && !recovery && state == "Ready" && !startIssue.isEmpty());
    m_setupAction->setProperty("singleProgram", availablePrograms == 1);
    m_setupAction->setText(simulationResetRequired ? tr("Open simulation…") : !hasProgram ? tr("Create program…") : needsSelection ? (availablePrograms == 1 ? tr("Select program") : tr("Go to program list")) : tr("Review programs…"));
    m_setupAction->setProperty("setupSection", simulationResetRequired ? "simulation-run" : !hasProgram ? "workflow" : needsSelection ? "selection" : "programs");
    m_setupAction->setToolTip(!hasProgram ? tr("Configure an automation workflow and generate its program") :
                            needsSelection && availablePrograms == 1 ? tr("Select the available program for this job") :
                            needsSelection ? tr("Select the programs to run together in this job; Space toggles the selected row") : startIssue);
    m_recover->setVisible(recovery);
    m_recover->setEnabled(!settling);
    m_reset->setVisible(!recovery && stopped);
    m_reset->setEnabled(!settling);
    m_reset->setText(state == "Faulted" ? tr("Clear fault…") : tr("Clear stop…"));
    if (recovery) { m_state->setText(tr("Recovery required")); UiTheme::setStatusRole(m_state,"warning"); }
    if (busy)
        m_finished = false;
    else if (m_wasBusy)
        m_finished = state == "Ready";
    if ((recovery || stopped) && settling) {
        m_message->setText(tr("Wait for the cell to finish stopping."));
        UiTheme::setStatusRole(m_message,"warning");
    }
    else if (recovery)
    {
        m_message->setText(tr("Choose Review recovery to check the interrupted operation."));
        UiTheme::setStatusRole(m_message, "warning");
    }
    else if (!m_actionError.isEmpty())
    {
        m_message->setText(m_actionError);
        UiTheme::setStatusRole(m_message, "danger");
    }
    else if (state == "Paused")
    {
        m_message->setText(tr("Choose Clear stop, then Start job to run again."));
        UiTheme::setStatusRole(m_message, "warning");
    }
    else if (state == "Faulted")
    {
        const auto fault = status["fault"].toString();
        m_message->setText(fault.isEmpty() ? tr("Check the machine, then choose Clear fault.") :
            fault + '\n' + tr("Check the machine, then choose Clear fault."));
        UiTheme::setStatusRole(m_message, "danger");
    }
    else if (state == "Recovering")
    {
        m_message->setText(tr("Getting ready…"));
        UiTheme::setStatusRole(m_message, "info");
    }
    else if (busy)
    {
        m_message->setText(tr("%1 programs active").arg(status["runningPrograms"].toInt()));
        UiTheme::setStatusRole(m_message, "info");
    }
    else if (!startIssue.isEmpty())
    {
        m_message->setText(!hasProgram ? tr("Create a program for this cell.") : startIssue);
        UiTheme::setStatusRole(m_message, needsSelection ? "info" : "warning");
    }
    else if (m_finished)
    {
        m_message->setText(tr("Job finished"));
        UiTheme::setStatusRole(m_message, "success");
    }
    else if (!busy && selectedWorkers().isEmpty())
    {
        m_message->setText(tr("Select programs for this job."));
        UiTheme::setStatusRole(m_message, "info");
    }
    else
    {
        m_message->setText(tr("%1 programs selected").arg(selectedWorkers().size()));
        UiTheme::setStatusRole(m_message, "info");
    }
    m_wasBusy = busy;
}
void CustomerWorkspace::startJob()
{
    refresh();
    m_actionError.clear();
    m_finished = false;
    const auto job = m_jobs->currentData().toString();
    if (!job.isEmpty() && !loadJob(job, &m_actionError))
    {
        refresh();
        return;
    }
    if (auto* cell = selectedCell())
        cell->startCustomerPrograms(selectedWorkers(), &m_actionError);
    refresh();
}
void CustomerWorkspace::resetCell()
{
    auto* cell = selectedCell();
    if (!cell)
        return;
    m_finished = false;
    m_actionError = cell->confirmClearCellStop(this);
    refresh();
}
QJsonObject CustomerWorkspace::diagnostics() const
{
    QJsonArray cells;
    for (auto* cell : m_projects->RobotWindows)
    {
        auto status = cell->customerStatus();
        status.remove("fault");
        auto health = status["cameraHealth"].toArray();
        for (int i = 0; i < health.size(); ++i) {
            auto item = health[i].toObject(); item.remove("reason"); item.remove("name");
            health[i] = item;
        }
        status["cameraHealth"] = health;
        cells.append(status);
    }
    return {{"format", "DeltaX.CustomerDiagnostics"},
            {"schema", 1},
            {"version", QString::fromLatin1(DeltaXVersion::Application)},
            {"qt", QString::fromLatin1(qVersion())},
            {"os", QSysInfo::prettyProductName()},
            {"architecture", QSysInfo::currentCpuArchitecture()},
            {"createdAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
            {"cells", cells}};
}
bool CustomerWorkspace::exportDiagnostics(const QString& path, QString* error) const
{
    QSaveFile file(path);
    const auto bytes = QJsonDocument(diagnostics()).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

bool CustomerWorkspace::prepareGeneratedJob(const QString& scope,int worker,const QString& name,QString* error)
{
    selectCell(scope);refresh();
    if(!selectedCell()||selectedScope()!=scope||worker<0||worker>=m_programs->rowCount()) {
        if(error)*error=tr("Generated program is unavailable in Operate");return false;
    }
    {QSignalBlocker block(m_programs);for(int row=0;row<m_programs->rowCount();++row)m_programs->item(row,0)->setCheckState(row==worker?Qt::Checked:Qt::Unchecked);}
    saveSelection();return saveJob(name,error);
}

bool CustomerWorkspace::saveJob(const QString& input, QString* error)
{
    const auto name = input.trimmed();
    auto* cell = selectedCell();
    auto fail = [error](const QString& message)
    {
        if (error)
            *error = message;
        return false;
    };
    if (!cell || cell->customerStatus()["runningPrograms"].toInt() > 0)
        return fail(tr("Stop the job before changing its setup."));
    if (name.isEmpty() || name.size() > 80)
        return fail(tr("Use a job name of 1-80 characters."));
    const auto workers = selectedWorkers();
    if (workers.isEmpty())
        return fail(tr("Select programs before saving a job."));
    const auto snapshots = cell->programSnapshot();
    QVariantList records;
    for (int index : workers)
    {
        const auto source = snapshots.at(index).toObject()["source"].toString();
        if (source.trimmed().isEmpty())
            return fail(tr("Remove empty programs from the job."));
        records.append(QVariantMap{
            {"index", index},
            {"sha256",
             QString::fromLatin1(
                 QCryptographicHash::hash(source.toUtf8(), QCryptographicHash::Sha256).toHex())}});
    }
    auto& vm = VariableManager::instance();
    auto jobs = vm.getVarScoped(selectedScope(), "Operate.Jobs").toList();
    int existing = -1;
    for (int i = 0; i < jobs.size(); ++i)
        if (jobs[i].toMap()["name"].toString() == name)
            existing = i;
    const QVariantMap job{{"name", name}, {"workers", records},
                         {"devices", cell->customerStatus()["selectedDevices"].toObject().toVariantMap()}};
    if (existing >= 0)
        jobs[existing] = job;
    else
    {
        if (jobs.size() >= 64)
            return fail(tr("Remove an unused job first (64 jobs per cell)."));
        jobs.append(job);
    }
    vm.updateVarScoped(selectedScope(), "Operate.Jobs", jobs);
    cell->saveWorkspace();
    if(!vm.saveNow(error))return false;
    refresh();
    QSignalBlocker block(m_jobs);
    m_jobs->setCurrentIndex(m_jobs->findData(name));
    return true;
}
bool CustomerWorkspace::loadJob(const QString& name, QString* error)
{
    auto* cell = selectedCell();
    auto fail = [error](const QString& message)
    {
        if (error)
            *error = message;
        return false;
    };
    if (!cell || cell->customerStatus()["runningPrograms"].toInt() > 0)
        return fail(tr("Stop the current job before selecting another."));
    QVariantMap job;
    for (auto item :
         VariableManager::instance().getVarScoped(selectedScope(), "Operate.Jobs").toList())
        if (item.toMap()["name"].toString() == name)
        {
            job = item.toMap();
            break;
        }
    if (job.isEmpty())
        return fail(tr("This saved job is unavailable."));
    if (QJsonObject::fromVariantMap(job["devices"].toMap()) != cell->customerStatus()["selectedDevices"].toObject())
        return fail(tr("Device selection changed. Review and save this job again."));
    const auto snapshots = cell->programSnapshot();
    QSet<int> selected;
    for (auto record : job["workers"].toList())
    {
        const auto fields = record.toMap();
        bool ok = false;
        const int index = fields["index"].toInt(&ok);
        if (!ok || index < 0 || index >= snapshots.size() || selected.contains(index))
            return fail(tr("Job programs changed. Review and save this job again."));
        const auto source = snapshots[index].toObject()["source"].toString();
        if (fields["sha256"].toString() !=
            QString::fromLatin1(
                QCryptographicHash::hash(source.toUtf8(), QCryptographicHash::Sha256).toHex()))
            return fail(tr("Job programs changed. Review and save this job again."));
        selected.insert(index);
    }
    if (selected.isEmpty())
        return fail(tr("This saved job has no programs."));
    QSignalBlocker block(m_programs);
    QStringList workers;
    for (int i = 0; i < m_programs->rowCount(); ++i)
    {
        m_programs->item(i, 0)->setCheckState(selected.contains(i) ? Qt::Checked : Qt::Unchecked);
        if (selected.contains(i))
            workers.append(QString::number(i));
    }
    VariableManager::instance().updateVarScoped(selectedScope(), "Operate.Workers", workers);
    VariableManager::instance().scheduleSave();
    QSignalBlocker jobsBlock(m_jobs);
    m_jobs->setCurrentIndex(m_jobs->findData(name));
    return true;
}
