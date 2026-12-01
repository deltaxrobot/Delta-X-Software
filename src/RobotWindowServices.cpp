#include "AutomationCalibration.h"
#include "AutomationWorkflow.h"
#include "UiTheme.h"
// Services UI adapter. Worker and domain ownership stays in dedicated services.
#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include <QtWidgets>
#include "SoftwareManager.h"
#include "PluginManager.h"
#include "PluginManagerWidget.h"
#include "PluginExtensionRegistry.h"
#include "MultiCameraVisionWorkspace.h"
#include "CameraSetupPanel.h"
#include "FeederTrayDialog.h"
#include "VisionScriptBridge.h"
#include "VisionCameraSession.h"
#include "CellRecovery.h"
#include "RunJournal.h"
#include "SettingsManager.h"
#include "UnityTool.h"
#include "sdk/DeltaXPanelProvider.h"
#include "sdk/DeltaXVersion.h"
#include <cmath>

void RobotWindow::InitCameraPositionRead()
{
    auto* panel = qobject_cast<CameraSetupPanel*>(m_multiCameraVision->setupWidget());
    if (!panel)
        return;
    panel->enableRobotPositionRead();
    connect(panel, &CameraSetupPanel::robotPositionRequested, this,
            [this, panel](quint64 request, const QString& target) {
        const QString robot = selectedDeviceName(DeviceManager::ROBOT);
        const auto finish = [panel, request, robot](QPointF xy, const QString& error) {
            panel->completeRobotPositionRead(request, robot, xy, error);
        };
        if (!target.isEmpty() && target != robot) {
            finish({}, tr("Select %1 in Devices or enter XY manually.").arg(target));
            return;
        }
        const int index = getIDfromName(robot);
        const bool connected = DeviceManagerInstance->simulation() ? (DeviceManagerInstance->simulation()->customScene() ? robotConnected() : index == 0) :
            index >= 0 && index < DeviceManagerInstance->Robots.size() &&
            DeviceManagerInstance->Robots.at(index)->IsOpen();
        if (robot.isEmpty() || !connected) {
            finish({}, tr("Connect the selected robot in Devices or enter XY manually."));
            return;
        }
        if (cellStateName() != "Ready" || customerStatus()["runningPrograms"].toInt() > 0 ||
            m_deviceCommandBroker->pendingCommandCount(robot) > 0) {
            finish({}, tr("Wait for the robot to stop before reading XY."));
            return;
        }
        const QString owner = QStringLiteral("manual/camera-xy/%1").arg(request);
        auto* broker = m_deviceCommandBroker;
        auto* reply = new QObject(panel);
        const auto complete = [broker, reply, finish](QPointF xy, const QString& error) {
            broker->disconnect(reply);
            reply->deleteLater();
            finish(xy, error);
        };
        connect(broker, &DeviceCommandBroker::ResponseForOwner, reply,
                [owner, complete](const QString& who, const QString&, const QString& response, quint64) {
            if (who != owner)
                return;
            const auto words = response.trimmed().split(',');
            if (words.size() < 3 || words.size() > 6) {
                complete({}, QObject::tr("The robot did not return a valid position."));
                return;
            }
            QVector<double> coordinates;
            for (const auto& word : words) {
                bool ok = false;
                const double value = word.toDouble(&ok);
                if (!ok || !std::isfinite(value)) {
                    complete({}, QObject::tr("The robot did not return a valid position."));
                    return;
                }
                coordinates.append(value);
            }
            complete({coordinates[0], coordinates[1]}, {});
        });
        connect(broker, &DeviceCommandBroker::CommandRejected, reply,
                [owner, complete](const QString& who, const QString&, const QString&, const QString& reason) {
            if (who == owner)
                complete({}, reason);
        });
        connect(broker, &DeviceCommandBroker::CommandTimedOut, reply,
                [owner, complete](quint64, const QString& who, const QString&, const QString&) {
            if (who == owner)
                complete({}, QObject::tr("Position read timed out. Check the robot connection."));
        });
        broker->Submit(owner, robot, QStringLiteral("Position"), DeviceCommandBroker::Origin::Manual, true, 3000);
    });
}

QVariantList RobotWindow::pluginGScriptWorkers(QString* error) const
{
    if (QThread::currentThread() != thread()) {
        QVariantList result;
        QString nestedError;
        const bool invoked = QMetaObject::invokeMethod(
            const_cast<RobotWindow*>(this),
            [this, &result, &nestedError]() {
                result = pluginGScriptWorkers(&nestedError);
            },
            Qt::BlockingQueuedConnection);
        if (!invoked && nestedError.isEmpty())
            nestedError = QStringLiteral("could not query G-Script workers");
        if (error)
            *error = nestedError;
        return result;
    }

    auto stateName = [](GcodeScript::ExecutionState state) {
        switch (state) {
        case GcodeScript::ExecutionState::Idle: return QStringLiteral("Idle");
        case GcodeScript::ExecutionState::Validating: return QStringLiteral("Validating");
        case GcodeScript::ExecutionState::Running: return QStringLiteral("Running");
        case GcodeScript::ExecutionState::WaitingForDevice: return QStringLiteral("WaitingForDevice");
        case GcodeScript::ExecutionState::WaitingForTimer: return QStringLiteral("WaitingForTimer");
        case GcodeScript::ExecutionState::WaitingForCondition: return QStringLiteral("WaitingForCondition");
        case GcodeScript::ExecutionState::Stopping: return QStringLiteral("Stopping");
        case GcodeScript::ExecutionState::Completed: return QStringLiteral("Completed");
        case GcodeScript::ExecutionState::Faulted: return QStringLiteral("Faulted");
        }
        return QStringLiteral("Unknown");
    };

    QVariantList result;
    for (int index = 0; index < GcodeScripts.size(); ++index) {
        GcodeScript* worker = GcodeScripts.at(index);
        if (!worker)
            continue;
        const QString source = worker->GetGcodeScript();
        result.append(QVariantMap{
            {QStringLiteral("index"), index},
            {QStringLiteral("id"), worker->ID},
            {QStringLiteral("state"), stateName(worker->State())},
            {QStringLiteral("running"), worker->IsRunning()},
            {QStringLiteral("sourceLength"), source.size()},
        });
    }
    return result;
}

QVariantList RobotWindow::pluginValidateGScript(const QString& source,
                                                QString*) const
{
    const GScriptAnalysisResult analysis = GScriptAnalyzer::analyze(source);
    QVariantList result;
    for (const GScriptDiagnostic& diagnostic : analysis.diagnostics) {
        result.append(QVariantMap{
            {QStringLiteral("severity"), diagnostic.severityName()},
            {QStringLiteral("code"), diagnostic.code},
            {QStringLiteral("line"), diagnostic.line},
            {QStringLiteral("column"), diagnostic.column},
            {QStringLiteral("message"), diagnostic.message},
            {QStringLiteral("hint"), diagnostic.hint},
        });
    }
    return result;
}

bool RobotWindow::pluginLoadGScript(int workerIndex, const QString& source,
                                    QString* error)
{
    if (QThread::currentThread() != thread()) {
        bool result = false;
        QString nestedError;
        const bool invoked = QMetaObject::invokeMethod(
            this,
            [this, workerIndex, source, &result, &nestedError]() {
                result = pluginLoadGScript(workerIndex, source, &nestedError);
            },
            Qt::BlockingQueuedConnection);
        if (!invoked && nestedError.isEmpty())
            nestedError = QStringLiteral("could not access the G-Script editor");
        if (error)
            *error = nestedError;
        return invoked && result;
    }

    const int selected = ui && ui->cbProgramThreadID
        ? ui->cbProgramThreadID->currentIndex() : -1;
    const int index = workerIndex < 0 ? selected : workerIndex;
    if (index < 0 || index >= GcodeScripts.size()) {
        if (error)
            *error = QStringLiteral("G-Script worker index is out of range");
        return false;
    }
    GcodeScript* worker = GcodeScripts.at(index);
    if (!worker || worker->IsRunning()) {
        if (error)
            *error = QStringLiteral("cannot replace a running G-Script worker");
        return false;
    }
    worker->SetGcodeScript(source);
    if (index == selected && ui && ui->pteGcodeArea) {
        ui->pteGcodeArea->setPlainText(source);
        ui->pteGcodeArea->moveCursor(QTextCursor::Start);
        ValidateGScriptNow();
    }
    return true;
}

bool RobotWindow::pluginRunGScript(int workerIndex, const QString& source,
                                   QString* error)
{
    return startGScript(workerIndex, source, error);
}

bool RobotWindow::requestRobotAutoConnect(QString* error)
{
    if (QThread::currentThread() != thread()) {
        bool result = false;
        QString nestedError;
        const bool invoked = QMetaObject::invokeMethod(
            this, [this, &result, &nestedError]() {
                result = requestRobotAutoConnect(&nestedError);
            }, Qt::BlockingQueuedConnection);
        if (error)
            *error = invoked ? nestedError : QStringLiteral("could not access the robot connection UI");
        return invoked && result;
    }
    if (!ui || !ui->pbConnectRobot || !ui->cbSelectedRobot) {
        if (error)
            *error = QStringLiteral("robot connection controls are unavailable");
        return false;
    }
    if (robotConnected())
        return true;
    const QString robotId = ui->cbSelectedRobot->currentText().trimmed();
    if (robotId.isEmpty()) {
        if (error)
            *error = QStringLiteral("no robot is selected");
        return false;
    }
    emit ChangeDeviceState(robotId, true, QStringLiteral("auto"));
    return true;
}

bool RobotWindow::resetCellFault(bool operatorConfirmedSafe, QString* error)
{
    if (QThread::currentThread() != thread()) {
        bool result = false;
        QString nestedError;
        const bool invoked = QMetaObject::invokeMethod(
            this, [this, operatorConfirmedSafe, &result, &nestedError]() {
                result = resetCellFault(operatorConfirmedSafe, &nestedError);
            }, Qt::BlockingQueuedConnection);
        if (error)
            *error = invoked ? nestedError : QStringLiteral("could not access the cell supervisor");
        return invoked && result;
    }
    if (!operatorConfirmedSafe) {
        if (error)
            *error = QStringLiteral("reset requires explicit operator safety confirmation");
        return false;
    }
    if (!m_cellSupervisor) {
        if (error)
            *error = QStringLiteral("cell supervisor is unavailable");
        return false;
    }
    if (m_recovery && m_recovery->required()) {
        if (error) *error = tr("Choose Review recovery to check the interrupted operation.");
        return false;
    }
    if (m_cellSupervisor->state() != CellSupervisor::State::Faulted &&
        m_cellSupervisor->state() != CellSupervisor::State::Paused &&
        m_cellSupervisor->state() != CellSupervisor::State::Recovering)
        return true;
    if (cellStopSettling()) {
        if (error)
            *error = tr("Wait for the programs to finish stopping.");
        return false;
    }
    if (m_cellSupervisor->state() == CellSupervisor::State::Recovering)
        m_cellSupervisor->CompleteRecovery();
    else if (m_cellSupervisor->state() == CellSupervisor::State::Paused)
        m_cellSupervisor->SetReady();
    else m_cellSupervisor->ResetFault();
    return m_cellSupervisor->state() == CellSupervisor::State::Recovering ||
           m_cellSupervisor->state() == CellSupervisor::State::Ready;
}

bool RobotWindow::cellStopSettling() const
{
    if (m_cellController->hasPendingStarts() || !m_cellSupervisor->activeOwners().isEmpty())
        return true;
    for (auto* worker : GcodeScripts)
        if (worker->IsRunning())
            return true;
    return false;
}

QString RobotWindow::confirmClearCellStop(QWidget* parent)
{
    const auto state = cellStateName();
    if (m_shutdownStarted || (state != "Paused" && state != "Faulted"))
        return {};
    if (m_recovery && m_recovery->required())
        return tr("Choose Review recovery to check the interrupted operation.");
    if (cellStopSettling())
        return tr("Wait for the programs to finish stopping.");

    const QPointer<RobotWindow> cell(this);
    const auto fault = cellFaultReason();
    const auto title = state == "Paused" ? tr("Clear stop") : tr("Clear fault");
    QMessageBox dialog(QMessageBox::Question, title,
        tr("Confirm the machine, gripper and objects are safe. The next run starts from the beginning."),
        QMessageBox::Cancel, parent);
    dialog.setObjectName("clearCellStopDialog");
    dialog.setTextFormat(Qt::PlainText);
    if (state == "Faulted")
        dialog.setDetailedText(fault);
    auto* confirm = dialog.addButton(title, QMessageBox::AcceptRole);
    confirm->setObjectName("clearCellStopConfirm");
    dialog.setDefaultButton(QMessageBox::Cancel);
    dialog.exec();
    if (!cell || dialog.clickedButton() != confirm)
        return {};
    if (cell->m_shutdownStarted || cell->cellStateName() != state || cell->cellFaultReason() != fault)
        return tr("The cell state changed. Check its current status.");
    QString error;
    if (!cell->resetCellFault(true, &error) && error.isEmpty())
        return tr("The cell is still stopped. Check its current status.");
    return error;
}

QString RobotWindow::cellStateName() const
{
    return m_cellSupervisor ? m_cellSupervisor->stateName() : QStringLiteral("Unavailable");
}

QString RobotWindow::cellFaultReason() const
{
    return m_cellSupervisor ? m_cellSupervisor->faultReason() : QString();
}

QJsonObject RobotWindow::customerStatus() const
{
    if (m_shutdownStarted) {
        auto status = m_closingStatus;
        status["state"] = "Offline";
        status["runningPrograms"] = 0;
        status["closing"] = true;
        return status;
    }

    int connected = 0, running = 0, cameraCount = 0, cameraRunning = 0;
    for (auto* robot : DeviceManagerInstance->Robots) connected += robot->IsOpen();
    for (auto* device : DeviceManagerInstance->Conveyors) connected += device->IsOpen();
    for (auto* device : DeviceManagerInstance->Encoders) connected += device->IsOpen();
    for (auto* device : DeviceManagerInstance->Sliders) connected += device->IsOpen();
    for (auto* device : DeviceManagerInstance->Devices) connected += device->IsOpen();
    if(auto sim=DeviceManagerInstance->simulation())
        connected+=sim->customScene()?sim->snapshot()["connected"].toArray().size():1;
    if (m_multiCameraVision) for (auto* session : m_multiCameraVision->findChildren<VisionCameraSession*>()) {
        ++cameraCount; cameraRunning += session->running();
    }
    const auto cameraHealth = m_multiCameraVision
        ? m_multiCameraVision->scriptBridge()->readiness() : QJsonArray();
    int readyCameras = 0;
    for (const auto& camera : cameraHealth) readyCameras += camera.toObject()["ready"].toBool();
    QJsonArray programs;
    const auto snapshots = programSnapshot();
    for (int i = 0; i < GcodeScripts.size(); ++i) {
        auto* worker = GcodeScripts.at(i);
        const bool busy = worker->IsRunning() || m_cellController->startPending(i);
        running += busy;
        const auto snapshot = snapshots.at(i).toObject();
        programs.append(QJsonObject{{"index", i}, {"name", snapshot["name"]},
            {"state", busy && !worker->IsRunning() ? "Starting" :
                QString::fromLatin1(QMetaEnum::fromType<GcodeScript::ExecutionState>().valueToKey(int(worker->State())))},
            {"busy", busy}, {"empty", snapshot["source"].toString().trimmed().isEmpty()}});
    }
    return {{"scope", ProjectName}, {"simulation",bool(DeviceManagerInstance->simulation())}, {"state", cellStateName()}, {"fault", cellFaultReason()},
            {"connectedDevices", connected}, {"cameras", cameraCount}, {"runningCameras", cameraRunning},
            {"readyCameras", readyCameras}, {"cameraHealth", cameraHealth},
            {"pocketHealth",m_multiCameraVision?m_multiCameraVision->scriptBridge()->pocketReadiness():QJsonArray{}},
            {"runningPrograms", running}, {"programs", programs},
            {"selectedDevices", QJsonObject{{"robot", ui->cbSelectedRobot->currentText()},
                {"conveyor", ui->cbSelectedConveyor->currentText()}, {"encoder", ui->cbSelectedEncoder->currentText()},
                {"slider", ui->cbSelectedSlider->currentText()}, {"device", ui->cbSelectedDevice->currentText()}}},
            {"recoveryRequired", m_recovery && m_recovery->required()},
            {"stopSettling", running > 0 || !m_cellSupervisor->activeOwners().isEmpty()},
            {"production", m_recovery ? m_recovery->snapshot()["totals"] : QJsonValue()},
            {"queueDepth", m_deviceCommandBroker ? m_deviceCommandBroker->pendingCommandCount() : 0}};
}

QString RobotWindow::customerStartIssue(const QList<int>& workers,
                                       bool* simulationResetRequired) const
{
    if (simulationResetRequired)
        *simulationResetRequired = false;
    if (m_recovery && m_recovery->required()) return tr("Reconcile the interrupted operation in Recovery before starting.");
    if (workers.isEmpty()) return tr("Select at least one program.");
    if (m_deviceCommandBroker->pendingCommandCount() || m_webManualRequests)
        return tr("Wait for device commands to finish before starting a job.");
    if (cellStateName() != "Ready" || m_cellController->hasPendingStarts())
        return tr("The cell must be Ready before starting a job.");
    for (auto* worker : GcodeScripts) if (worker->IsRunning())
        return tr("Stop the current job before starting another.");
    const auto snapshots=programSnapshot();
    if (snapshots.toVariantList()!=VariableManager::instance().savedVarScoped(ProjectName,"Programs.Sources").toList())
        return tr("Save the workspace before starting this job.");
    const auto context = automationCalibrationContext();
    QStringList sources;
    QSet<int> unique;
    for (int index : workers) {
        if (index < 0 || index >= GcodeScripts.size() || unique.contains(index))
            return tr("The program selection changed. Select the job again.");
        unique.insert(index);
        sources << snapshots.at(index).toObject()["source"].toString();
    }
    if (sources.size()>1) {
        const QRegularExpression preparation("^; Automation recipe [A-Za-z0-9_-]+ / (?:box phase|belt controls)$",QRegularExpression::MultilineOption);
        const QRegularExpression workflowPreparation("^; Automation workflow [A-Za-z0-9_]+ / [A-Za-z0-9_]+ / (?:prepare|shutdown)$",QRegularExpression::MultilineOption);
        for(const auto& source:sources)if(preparation.match(source).hasMatch()||workflowPreparation.match(source).hasMatch())
            return tr("Run box registration and belt controls separately. Select only robot workers for the production job.");
    }
    if(auto simulation=DeviceManagerInstance->simulation())
        if(simulation->snapshot()["totalPlaced"].toInt()>0)
            for (const auto& source : sources) {
                if (!source.contains("; @calibration "))
                    continue;
                if (simulationResetRequired)
                    *simulationResetRequired = true;
                return tr("Reset the scene in Guided setup to load an empty tray or box batch before restarting.");
            }
    // The dashboard refreshes frequently. Reanalyse only after sources, selection
    // or calibration bindings change; state/editor/Home checks remain live.
    if (!m_customerValidationCached || m_customerCheckedSources != sources ||
        m_customerCheckedWorkers != workers || m_customerCheckedContext != context) {
        m_customerValidationIssue.clear();
        for (int i = 0; i < sources.size(); ++i) {
            const auto& source = sources[i];
            QString issue;
            if (source.trimmed().isEmpty()) issue = tr("Program is empty.");
            else {
                const auto analysis = GScriptAnalyzer::analyze(source);
                if (analysis.hasErrors()) {
                    for (const auto& diagnostic : analysis.diagnostics)
                        if (diagnostic.severity == GScriptDiagnostic::Error) {
                            issue = diagnostic.message; break;
                        }
                } else Automation::Calibration::checkProgram(source, context, &issue);
            }
            if (!issue.isEmpty()) {
                m_customerValidationIssue = tr("Program %1: %2").arg(workers[i] + 1).arg(issue);
                break;
            }
        }
        m_customerCheckedSources = sources; m_customerCheckedWorkers = workers;
        m_customerCheckedContext = context; m_customerValidationCached = true;
    }
    if (!m_customerValidationIssue.isEmpty()) return m_customerValidationIssue;
    if (ui->leZ->text().toFloat() > -200 && robotConnected())
        return tr("Home the selected robot in Setup before starting this job.");
    return {};
}

bool RobotWindow::startCustomerPrograms(const QList<int>& workers, QString* error)
{
    const auto issue = customerStartIssue(workers);
    if (!issue.isEmpty()) { if (error) *error = issue; return false; }
    auto fail = [error](const QString& message) { if (error) *error = message; return false; };
    const auto snapshots=programSnapshot();
    for (int index : workers) {
        QString nested;
        if (!startGScript(index, snapshots.at(index).toObject()["source"].toString(), &nested, false, false, true)) {
            stopCustomerCell();
            return fail(nested);
        }
    }
    return true;
}

void RobotWindow::stopCustomerCell()
{
    if (m_cellSupervisor) m_cellSupervisor->RequestStop(tr("Operator stopped the cell"));
}

void RobotWindow::openCustomerSetup(const QString& section)
{
    if(section=="layout"){if(auto* tab=ui->twModule->findChild<QWidget*>("workcellLayoutTab"))ui->twModule->setCurrentWidget(tab);return;}
    if(section=="feeder"){ShowFeederTraySetup();return;}
    if (section == "simulation-run" && DeviceManagerInstance->simulation()) {
        ShowFeederTraySetup();
        if (auto* dialog = findChild<FeederTrayDialog*>())
            dialog->showRunStep();
        return;
    }
    if (section == "workflow") { if(DeviceManagerInstance->simulation() && !DeviceManagerInstance->simulation()->customScene())ShowFeederTraySetup();else ShowAutomationSetup(); return; }
    if (section == "cameras" || section == "camera-devices") {
        ui->twModule->setCurrentWidget(ui->tObjectDetecting);
        if (auto* stack = findChild<QStackedWidget*>("visionWorkspaceStack"))
            stack->setCurrentWidget(m_multiCameraVision);
        if (section == "camera-devices") {
            ui->twDevices->setCurrentWidget(m_multiCameraVision->deviceWidget());
            setDeviceDockVisible(true, true);
            ui->twDevices->setFocus();
        }
    } else if (section == "devices") {
        setDeviceDockVisible(true, true);
        ui->twDevices->setCurrentWidget(ui->tRobot);
        if (auto* controls = ui->tRobot->findChild<QTabWidget*>("robotControlTabs"))
            controls->setCurrentIndex(0);
        ui->twDevices->setFocus();
    } else {
        ui->twModule->setCurrentWidget(m_programPage ? m_programPage : ui->tGcodeEditor);
        if (section.startsWith("program:")) {
            bool ok = false; const int index = section.mid(8).toInt(&ok);
            if (ok && index >= 0 && index < GcodeScripts.size()) ui->cbProgramThreadID->setCurrentIndex(index);
        }
    }
}

bool RobotWindow::robotConnected() const
{
    return m_selectedRobotConnected;
}

bool RobotWindow::startGScript(int workerIndex, const QString& source,
                              QString* error, bool interactive, bool allowUnhomed, bool preserveProgram)
{
    if (QThread::currentThread() != thread()) {
        bool result = false;
        QString nestedError;
        const bool invoked = QMetaObject::invokeMethod(
            this,
            [this, workerIndex, source, interactive, allowUnhomed, preserveProgram, &result, &nestedError]() {
                result = startGScript(workerIndex, source, &nestedError, interactive, allowUnhomed, preserveProgram);
            },
            Qt::BlockingQueuedConnection);
        if (!invoked && nestedError.isEmpty())
            nestedError = QStringLiteral("could not start the G-Script worker");
        if (error)
            *error = nestedError;
        return invoked && result;
    }

    if (m_recovery && m_recovery->required()) {
        if (error) *error = tr("Reconcile the interrupted operation in Recovery before starting.");
        return false;
    }
    if(!Automation::Calibration::checkProgram(source,automationCalibrationContext(),error))
        return false;
    if(auto simulation=DeviceManagerInstance->simulation())
        if(simulation->snapshot()["totalPlaced"].toInt()>0&&source.contains("; @calibration ")) {
            if(error)*error=tr("Reset the scene in Guided setup to load an empty tray or box batch before restarting.");return false;
        }
    const GScriptAnalysisResult analysis = GScriptAnalyzer::analyze(source);
    if (analysis.hasErrors()) {
        if (error) {
            *error = QStringLiteral("G-Script validation failed with %1 error(s)")
                         .arg(analysis.errorCount());
            if (!analysis.diagnostics.isEmpty())
                *error += QStringLiteral(": ") + analysis.diagnostics.first().message;
        }
        return false;
    }
    if (m_cellSupervisor && !m_cellSupervisor->automationAllowed()) {
        if (error)
            *error = tr("cannot run while cell is %1")
                         .arg(m_cellSupervisor->stateName());
        return false;
    }

    const int selected = ui && ui->cbProgramThreadID
        ? ui->cbProgramThreadID->currentIndex() : -1;
    const int index = workerIndex < 0 ? selected : workerIndex;
    if (index < 0 || index >= GcodeScripts.size()) {
        if (error)
            *error = QStringLiteral("G-Script worker index is out of range");
        return false;
    }
    GcodeScript* worker = GcodeScripts.at(index);
    if (!worker || worker->IsRunning() || m_cellController->startPending(index)) {
        if (error)
            *error = QStringLiteral("the selected G-Script worker is already running");
        return false;
    }

    if (!interactive && index == selected && hasUnsavedGcodeText() &&
        !(preserveProgram && programSnapshot().toVariantList()==VariableManager::instance().savedVarScoped(ProjectName,"Programs.Sources").toList())) {
        if (error) *error = QStringLiteral("The editor has unsaved changes. Save them or use another thread.");
        return false;
    }
    if (!m_cellController->reserveStart(index, error)) return false;
    bool queued = false;
    const auto releaseReservation = qScopeGuard([this, index, &queued]() {
        if (!queued) m_cellController->releaseStart(index);
    });

    if (!allowUnhomed && ui && ui->leZ && ui->pbConnectRobot &&
        ui->leZ->text().toFloat() > -200 &&
        robotConnected()) {
        if (!interactive) {
            if (error) *error = QStringLiteral(
                "The GUI Home check requires confirmation. Home the robot first, or use --allow-unhomed (Run Anyway).");
            return false;
        }
        QMessageBox confirmDialog(this);
        confirmDialog.setIcon(QMessageBox::Warning);
        confirmDialog.setWindowTitle(tr("Confirm Program Run"));
        confirmDialog.setText(tr("The robot has not returned to Home."));
        confirmDialog.setInformativeText(
            tr("Cancel and return the robot to Home, or explicitly continue the program."));
        QPushButton* cancelButton = confirmDialog.addButton(
            tr("Cancel Run"), QMessageBox::RejectRole);
        QPushButton* continueButton = confirmDialog.addButton(
            tr("Run Anyway"), QMessageBox::AcceptRole);
        confirmDialog.setDefaultButton(cancelButton);
        confirmDialog.exec();
        if (confirmDialog.clickedButton() != continueButton) {
            if (error)
                *error = QStringLiteral("operator cancelled the program run");
            return false;
        }
    }

    if (!m_cellController->canCommitStart(index, error)) return false;
    worker->SetGcodeScript(source);
    // Configure only auxiliary outputs. A controlled stop retains gripper state.
    QHash<QString,QStringList> auxiliary;
    for(int workerId=0;workerId<GcodeScripts.size();++workerId) {
        if(workerId!=index&&!GcodeScripts[workerId]->IsRunning()&&!m_cellController->startPending(workerId))continue;
        const auto stops=Automation::Workflow::stopCommands(GcodeScripts[workerId]->GetGcodeScript());
        for(auto it=stops.begin();it!=stops.end();++it)if(it.key().startsWith("robot")||it.key().startsWith("device"))auxiliary[it.key()].append(it.value());
        for(const auto& line:GcodeScripts[workerId]->GetGcodeScript().split('\n')) if(line.startsWith("; @calibration ")) {
            const auto json=QJsonDocument::fromJson(QByteArray::fromBase64(line.mid(15).toLatin1())).object();
            Automation::Recipe recipe;QString problem;
            if(Automation::Recipe::fromJson(json,&recipe,&problem)) {
                if(recipe.feederEnabled)auxiliary[QString("robot%1").arg(recipe.robot)].append(recipe.feederOff);
                if(recipe.controlBelts) {
                    if(recipe.inputDriveDevice.startsWith("robot"))auxiliary[recipe.inputDriveDevice].append(recipe.inputDriveOff);
                    if(recipe.outputDriveDevice.startsWith("robot"))auxiliary[recipe.outputDriveDevice].append(recipe.outputDriveOff);
                }
            }
        }
    }
    for(int i=0;i<DeviceManagerInstance->Robots.size();++i)
        m_deviceCommandBroker->setAuxiliaryStopCommands(QString("robot%1").arg(i),auxiliary.value(QString("robot%1").arg(i)));
    for(int i=0;i<DeviceManagerInstance->Devices.size();++i)
        m_deviceCommandBroker->setAuxiliaryStopCommands(QString("device%1").arg(i),auxiliary.value(QString("device%1").arg(i)));
    if (!interactive && !preserveProgram)
        worker->SetProgramPath(QString());
    if (ui) {
        worker->DefaultRobot = ui->cbSelectedRobot->currentText();
        worker->DefaultConveyor = ui->cbSelectedConveyor->currentText();
        worker->DefaultEncoder = ui->cbSelectedEncoder->currentText();
        worker->DefaultSlider = ui->cbSelectedSlider->currentText();
        worker->DefaultDevice = ui->cbSelectedDevice->currentText();
        if (index == selected && ui->pteGcodeArea) {
            if (ui->pteGcodeArea->toPlainText() != source) {
                ui->pteGcodeArea->setPlainText(source);
                ui->pteGcodeArea->moveCursor(QTextCursor::Start);
            }
            if (!interactive && !preserveProgram) {
                ui->twGcodeEditor->setTabText(0, tr("CLI program"));
                markGcodeEditorClean();
            }
            if (ui->pbExecuteGcodes)
                ui->pbExecuteGcodes->setChecked(true);
        }
    }
    queued = QMetaObject::invokeMethod(
        worker, "ExecuteGcode", Qt::QueuedConnection,
        Q_ARG(QString, source), Q_ARG(int, int(GcodeScript::BEGIN)));
    if (!queued && error) *error = QStringLiteral("Could not queue G-Script execution");
    return queued;
}

bool RobotWindow::pluginStopGScript(int workerIndex, QString* error)
{
    if (QThread::currentThread() != thread()) {
        bool result = false;
        QString nestedError;
        const bool invoked = QMetaObject::invokeMethod(
            this,
            [this, workerIndex, &result, &nestedError]() {
                result = pluginStopGScript(workerIndex, &nestedError);
            },
            Qt::BlockingQueuedConnection);
        if (!invoked && nestedError.isEmpty())
            nestedError = QStringLiteral("could not stop the G-Script worker");
        if (error)
            *error = nestedError;
        return invoked && result;
    }

    const int selected = ui && ui->cbProgramThreadID
        ? ui->cbProgramThreadID->currentIndex() : -1;
    const int index = workerIndex < 0 ? selected : workerIndex;
    if (index < 0 || index >= GcodeScripts.size()) {
        if (error)
            *error = QStringLiteral("G-Script worker index is out of range");
        return false;
    }
    GcodeScript* worker = GcodeScripts.at(index);
    if (!worker) {
        if (error)
            *error = QStringLiteral("G-Script worker is unavailable");
        return false;
    }
    QMetaObject::invokeMethod(worker, "Stop", Qt::QueuedConnection);
    return true;
}

void RobotWindow::LoadPlugin()
{
    if (m_pluginManager)
        return;

    m_pluginManager = new PluginManager(this);
    connect(m_pluginManager, &PluginManager::diagnostic, this,
            [](const QString& message) {
                qInfo().noquote() << "Plugin System:" << message;
                SoftwareLog(QStringLiteral("Plugin System: ") + message);
            });

    QSettings settings;
    QSet<QString> disabledIds;
    const QStringList configuredDisabledIds =
        settings.value(QStringLiteral("PluginSystem/DisabledPluginIds"))
            .toStringList();
    for (const QString& id : configuredDisabledIds)
        disabledIds.insert(id);
    m_pluginManager->setDisabledPluginIds(disabledIds);
    QSet<QString> enabledIds;
    const QStringList configuredEnabledIds =
        settings.value(QStringLiteral("PluginSystem/EnabledPluginIds"))
            .toStringList();
    for (const QString& id : configuredEnabledIds)
        enabledIds.insert(id);
    m_pluginManager->setEnabledPluginIds(enabledIds);

    QHash<QString, QSet<QString>> grantedPermissions;
    settings.beginGroup(QStringLiteral("PluginSystem/GrantedPermissions"));
    for (const QString& pluginId : settings.childKeys()) {
        QSet<QString> permissions;
        for (const QString& permission : settings.value(pluginId).toStringList())
            permissions.insert(permission.trimmed().toLower());
        grantedPermissions.insert(pluginId.trimmed().toLower(), permissions);
    }
    settings.endGroup();
    m_pluginManager->setGrantedPermissions(grantedPermissions);

    PluginHostServices hostServices;
    hostServices.projectScope = ProjectName;
    hostServices.readVariable = [this](const QString& key,
                                       const QVariant& fallback) {
        return VariableManager::instance().getVarScoped(ProjectName, key, fallback);
    };
    hostServices.writeVariable = [this](const QString& key, const QVariant& value,
                                        bool persistent, QString* error) {
        const QString normalized = VariableManager::normalizeKey(key);
        if (normalized.isEmpty()) {
            if (error)
                *error = QStringLiteral("variable key is invalid");
            return false;
        }
        VariableManager::instance().updateVarScoped(
            ProjectName, normalized, value,
            persistent ? VariableManager::Persistence::Persistent
                       : VariableManager::Persistence::Runtime);
        if (persistent)
            VariableManager::instance().scheduleSave();
        return true;
    };
    hostServices.removeVariable = [this](const QString& key, QString* error) {
        const QString normalized = VariableManager::normalizeKey(key);
        if (normalized.isEmpty()) {
            if (error)
                *error = QStringLiteral("variable key is invalid");
            return false;
        }
        VariableManager::instance().removeVarScoped(ProjectName, normalized);
        return true;
    };
    hostServices.submitDeviceCommand =
        [this](const QString& owner, const QString& deviceId,
               const QString& command, bool waitForResponse, int timeoutMs,
               QString* error) {
        quint64 requestId = 0;
        auto submit = [this, &requestId, owner, deviceId, command,
                       waitForResponse, timeoutMs]() {
            requestId = m_deviceCommandBroker->Submit(
                owner, deviceId, command, DeviceCommandBroker::Origin::Plugin,
                waitForResponse, timeoutMs);
        };
        if (QThread::currentThread() == m_deviceCommandBroker->thread())
            submit();
        else
            QMetaObject::invokeMethod(m_deviceCommandBroker, submit,
                                      Qt::BlockingQueuedConnection);
        if (!requestId && error)
            *error = QStringLiteral("device command was rejected by the control plane");
        return requestId;
    };
    hostServices.completeDeviceCommand =
        [this](const QString& deviceId, const QString& response, QString* error) {
        if (deviceId.trimmed().isEmpty()) {
            if (error)
                *error = QStringLiteral("device id is required");
            return false;
        }
        QMetaObject::invokeMethod(
            m_deviceCommandBroker,
            [this, deviceId, response]() {
                m_deviceCommandBroker->HandleDeviceResponse(deviceId, response);
            },
            Qt::QueuedConnection);
        return true;
    };
    hostServices.registerDevice = [this](const QString& deviceId) {
        QMetaObject::invokeMethod(
            m_deviceCommandBroker,
            [this, deviceId]() {
                m_deviceCommandBroker->RegisterDevice(deviceId);
            },
            Qt::QueuedConnection);
    };
    hostServices.submitDetections = [this](const QVariantMap& frame,
                                           QString* error) {
        const int trackingId = frame.value(QStringLiteral("trackingId"), 0).toInt();
        if (!TrackingManagerInstance || trackingId < 0 ||
            trackingId >= TrackingManagerInstance->Trackings.size()) {
            if (error)
                *error = QStringLiteral("trackingId is out of range");
            return false;
        }
        VisionDetections detections;
        detections.frameId = frame.value(QStringLiteral("frameId")).toULongLong();
        detections.requestId = frame.value(QStringLiteral("requestId")).toULongLong();
        detections.trackingId = trackingId;
        detections.coordinateSpace =
            frame.value(QStringLiteral("coordinateSpace"),
                        QStringLiteral("conveyor")).toString().trimmed().toLower();
        if (!detections.frameId || detections.coordinateSpace !=
                QStringLiteral("conveyor")) {
            if (error)
                *error = QStringLiteral(
                    "frameId is required and coordinateSpace must be 'conveyor'");
            return false;
        }
        const QVariantList objects = frame.value(QStringLiteral("objects")).toList();
        for (const QVariant& value : objects) {
            const QVariantMap item = value.toMap();
            bool xOk = false;
            bool yOk = false;
            const float x = item.value(QStringLiteral("x")).toFloat(&xOk);
            const float y = item.value(QStringLiteral("y")).toFloat(&yOk);
            if (!xOk || !yOk) {
                if (error)
                    *error = QStringLiteral("every detection requires numeric x and y");
                return false;
            }
            ObjectInfo object(
                item.value(QStringLiteral("uid"), 0).toInt(),
                item.value(QStringLiteral("type"), 0).toInt(),
                QVector3D(x, y, item.value(QStringLiteral("z"), 0.0).toFloat()),
                item.value(QStringLiteral("width"), 0.0).toDouble(),
                item.value(QStringLiteral("height"), 0.0).toDouble(),
                item.value(QStringLiteral("angle"), 0.0).toDouble(), false,
                QVector3D(), QString(), 0,
                qBound(0.0, item.value(QStringLiteral("confidence"), 1.0).toDouble(),
                       1.0),
                item.value(QStringLiteral("label")).toString(),
                item.value(QStringLiteral("externalId")).toString());
            detections.objects.append(object);
        }
        QMetaObject::invokeMethod(
            TrackingManagerInstance, "SubmitDetections", Qt::QueuedConnection,
            Q_ARG(VisionDetections, detections));
        return true;
    };
    hostServices.trackingSnapshot = [this](int trackingId, QString* error) {
        QVariantList result;
        if (!TrackingManagerInstance || trackingId < 0 ||
            trackingId >= TrackingManagerInstance->Trackings.size()) {
            if (error)
                *error = QStringLiteral("trackingId is out of range");
            return result;
        }
        Tracking* tracking = TrackingManagerInstance->Trackings.at(trackingId);
        QVector<ObjectInfo> snapshot;
        auto read = [tracking, &snapshot]() {
            snapshot = tracking->getTrackedObjectsCopy();
        };
        if (QThread::currentThread() == tracking->thread())
            read();
        else
            QMetaObject::invokeMethod(tracking, read, Qt::BlockingQueuedConnection);
        for (const ObjectInfo& object : snapshot) {
            result.append(QVariantMap{
                {QStringLiteral("uid"), object.uid},
                {QStringLiteral("type"), object.type},
                {QStringLiteral("x"), object.center.x()},
                {QStringLiteral("y"), object.center.y()},
                {QStringLiteral("z"), object.center.z()},
                {QStringLiteral("width"), object.width},
                {QStringLiteral("height"), object.height},
                {QStringLiteral("angle"), object.angle},
                {QStringLiteral("confidence"), object.confidence},
                {QStringLiteral("label"), object.label},
                {QStringLiteral("confirmed"), object.confirmed},
                {QStringLiteral("claimOwner"), object.claimOwner},
            });
        }
        return result;
    };
    hostServices.claimObject = [this](int trackingId, const QVariantMap& request,
                                      QString* error) {
        QVariantMap result;
        if (!TrackingManagerInstance || trackingId < 0 ||
            trackingId >= TrackingManagerInstance->Trackings.size()) {
            if (error)
                *error = QStringLiteral("trackingId is out of range");
            return result;
        }
        const QString owner = request.value(QStringLiteral("owner")).toString().trimmed();
        if (owner.isEmpty()) {
            if (error)
                *error = QStringLiteral("claim owner is required");
            return result;
        }
        Tracking* tracking = TrackingManagerInstance->Trackings.at(trackingId);
        auto claim = [tracking, request, owner, &result]() {
            result = tracking->ClaimObject(
                owner,
                request.value(QStringLiteral("minX"), -1.0e9).toFloat(),
                request.value(QStringLiteral("maxX"), 1.0e9).toFloat(),
                request.value(QStringLiteral("minY"), -1.0e9).toFloat(),
                request.value(QStringLiteral("maxY"), 1.0e9).toFloat(),
                request.value(QStringLiteral("type"), -1).toInt(),
                request.value(QStringLiteral("leaseMs"), 30000).toInt());
        };
        if (QThread::currentThread() == tracking->thread())
            claim();
        else
            QMetaObject::invokeMethod(tracking, claim, Qt::BlockingQueuedConnection);
        return result;
    };
    hostServices.releaseObject = [this](int trackingId, int uid,
                                        const QString& owner, QString* error) {
        if (!TrackingManagerInstance || trackingId < 0 ||
            trackingId >= TrackingManagerInstance->Trackings.size()) {
            if (error)
                *error = QStringLiteral("trackingId is out of range");
            return false;
        }
        Tracking* tracking = TrackingManagerInstance->Trackings.at(trackingId);
        bool result = false;
        auto release = [tracking, uid, owner, &result]() {
            result = tracking->ReleaseObject(uid, owner);
        };
        if (QThread::currentThread() == tracking->thread())
            release();
        else
            QMetaObject::invokeMethod(tracking, release, Qt::BlockingQueuedConnection);
        return result;
    };
    hostServices.completeObject = [this](int trackingId, int uid,
                                         const QString& owner, QString* error) {
        if (!TrackingManagerInstance || trackingId < 0 ||
            trackingId >= TrackingManagerInstance->Trackings.size()) {
            if (error)
                *error = QStringLiteral("trackingId is out of range");
            return false;
        }
        Tracking* tracking = TrackingManagerInstance->Trackings.at(trackingId);
        bool result = false;
        auto complete = [tracking, uid, owner, &result]() {
            result = tracking->CompleteObject(uid, owner);
        };
        if (QThread::currentThread() == tracking->thread())
            complete();
        else
            QMetaObject::invokeMethod(tracking, complete, Qt::BlockingQueuedConnection);
        return result;
    };
    hostServices.gscriptWorkers = [this](QString* error) {
        return pluginGScriptWorkers(error);
    };
    hostServices.validateGScript = [this](const QString& source,
                                          QString* error) {
        return pluginValidateGScript(source, error);
    };
    hostServices.loadGScript = [this](int workerIndex, const QString& source,
                                      QString* error) {
        return pluginLoadGScript(workerIndex, source, error);
    };
    hostServices.runGScript = [this](int workerIndex, const QString& source,
                                     QString* error) {
        return pluginRunGScript(workerIndex, source, error);
    };
    hostServices.stopGScript = [this](int workerIndex, QString* error) {
        return pluginStopGScript(workerIndex, error);
    };
    hostServices.reportHealth = [this](const QString& pluginId,
                                       const QString& state,
                                       const QString& message,
                                       const QVariantMap& details,
                                       QString*) {
        VariableManager::instance().updateBatchScoped(
            ProjectName,
            {{QStringLiteral("PluginSystem.%1.Health.State").arg(pluginId), state},
             {QStringLiteral("PluginSystem.%1.Health.Message").arg(pluginId), message},
             {QStringLiteral("PluginSystem.%1.Health.Details").arg(pluginId), details},
             {QStringLiteral("PluginSystem.%1.Health.UpdatedAt").arg(pluginId),
              QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}},
            VariableManager::Persistence::Runtime);
        return true;
    };
    hostServices.publishTelemetry = [this](const QString& pluginId,
                                           const QString& metric,
                                           const QVariant& value,
                                           const QVariantMap& attributes,
                                           QString* error) {
        const QString normalized = VariableManager::normalizeKey(metric);
        if (normalized.isEmpty()) {
            if (error)
                *error = QStringLiteral("telemetry metric is invalid");
            return false;
        }
        VariableManager::instance().updateBatchScoped(
            ProjectName,
            {{QStringLiteral("PluginSystem.%1.Telemetry.%2.Value")
                  .arg(pluginId, normalized), value},
             {QStringLiteral("PluginSystem.%1.Telemetry.%2.Attributes")
                  .arg(pluginId, normalized), attributes}},
            VariableManager::Persistence::Runtime);
        return true;
    };
    hostServices.requestControlledStop = [this](const QString& reason,
                                                QString* error) {
        if (!m_cellSupervisor) {
            if (error)
                *error = QStringLiteral("cell supervisor is unavailable");
            return false;
        }
        QMetaObject::invokeMethod(
            m_cellSupervisor,
            [this, reason]() { m_cellSupervisor->ReportFault(reason); },
            Qt::QueuedConnection);
        return true;
    };
    hostServices.log = [](const QString& pluginId, const QString& level,
                          const QString& message) {
        SoftwareLog(QStringLiteral("Plugin [%1] %2: %3")
                        .arg(pluginId, level.trimmed().toUpper(), message));
    };
    m_pluginManager->setHostServices(hostServices);

    QStringList searchDirectories;
    searchDirectories.append(
        QDir(QApplication::applicationDirPath()).filePath(QStringLiteral("plugin")));
#ifdef Q_OS_MACOS
    searchDirectories.append(QDir(QApplication::applicationDirPath())
                                 .filePath(QStringLiteral("../PlugIns/deltax")));
#endif
    if (settings.value(QStringLiteral("PluginSystem/EnableUserPluginDirectory"),
                       false)
            .toBool()) {
        searchDirectories.append(
            QDir(QStandardPaths::writableLocation(
                     QStandardPaths::AppLocalDataLocation))
                .filePath(QStringLiteral("plugins")));
    }
    searchDirectories.append(
        settings.value(QStringLiteral("PluginSystem/AdditionalDirectories"))
            .toStringList());

    m_pluginManager->loadFromDirectories(searchDirectories);

    // V3 settings are loaded before initialize/start so plugins never begin
    // work with stale project configuration.
    m_pluginManager->loadSettings(settings, ProjectName);

    auto* pluginManagerPanel = new PluginManagerWidget(
        m_pluginManager, searchDirectories.constFirst(), ui->twModule);
    ui->twModule->addTab(pluginManagerPanel, tr("Plugins"));

    int loadedCount = 0;
    int disabledCount = 0;
    int rejectedCount = 0;
    QStringList diagnostics;
    const QVector<PluginDescriptor> descriptors = m_pluginManager->descriptors();
    for (const PluginDescriptor& descriptor : descriptors) {
        if (descriptor.state == PluginDescriptor::State::Rejected) {
            ++rejectedCount;
            diagnostics.append(QStringLiteral("%1: %2")
                                   .arg(descriptor.id, descriptor.error));
            continue;
        }
        if (descriptor.state == PluginDescriptor::State::Disabled) {
            ++disabledCount;
            continue;
        }
        if (descriptor.state != PluginDescriptor::State::Loaded)
            continue;

        ++loadedCount;
        QWidget* pluginUi = nullptr;
        try {
            if (DeltaXPanelProvider* provider =
                    m_pluginManager->panelProvider(descriptor.id)) {
                pluginUi = provider->panel();
            } else if (DeltaXPlugin* legacy =
                           m_pluginManager->legacyPlugin(descriptor.id)) {
                pluginUi = legacy->GetUI();
            }
        } catch (const std::exception& exception) {
            diagnostics.append(QStringLiteral("%1 panel: %2")
                                   .arg(descriptor.id,
                                        QString::fromUtf8(exception.what())));
        } catch (...) {
            diagnostics.append(
                QStringLiteral("%1 panel: unknown exception").arg(descriptor.id));
        }

        if (pluginUi) {
            UiTheme::polishWidgetTree(pluginUi);
            if (descriptor.id == QStringLiteral("deltax.block-programming"))
                integrateBlockProgrammingPanel(pluginUi);
            else
                ui->twModule->addTab(pluginUi, descriptor.displayName);
        } else if (descriptor.hasCapability(QStringLiteral("panel"))) {
            diagnostics.append(
                QStringLiteral("%1: panel provider returned no widget")
                    .arg(descriptor.id));
        }

        if (DeltaXPlugin* legacy =
                m_pluginManager->legacyPlugin(descriptor.id)) {
            connectPluginSignals(legacy);
        }
    }
    updateModuleTabLabels();

    QHash<QString, QVariant> pluginState;
    pluginState.insert(QStringLiteral("PluginSystem.LoadedCount"), loadedCount);
    pluginState.insert(QStringLiteral("PluginSystem.DisabledCount"), disabledCount);
    pluginState.insert(QStringLiteral("PluginSystem.RejectedCount"), rejectedCount);
    pluginState.insert(QStringLiteral("PluginSystem.LoadedIds"),
                       m_pluginManager->loadedPluginIds());
    pluginState.insert(QStringLiteral("PluginSystem.Diagnostics"), diagnostics);
    pluginState.insert(QStringLiteral("PluginSystem.GScriptPrimitives"),
                       [&]() {
        QStringList names;
        for (const PluginGScriptPrimitive& primitive :
             PluginExtensionRegistry::instance().gscriptPrimitives())
            names.append(primitive.name);
        return names;
    }());
    pluginState.insert(QStringLiteral("PluginSystem.DeviceIds"),
                       PluginExtensionRegistry::instance().deviceIds());
    pluginState.insert(QStringLiteral("PluginSystem.ServiceIds"),
                       PluginExtensionRegistry::instance().serviceIds());
    VariableManager::instance().updateBatchScoped(
        ProjectName, pluginState, VariableManager::Persistence::Runtime);

    SoftwareLog(QStringLiteral("Plugin System: %1 loaded, %2 rejected")
                    .arg(loadedCount)
                    .arg(rejectedCount));
    updateIndustrialCameraAvailability();
}

void RobotWindow::connectPluginSignals(DeltaXPlugin* plugin)
{
    if (!plugin) {
        qWarning() << "Cannot connect signals for null plugin";
        return;
    }

    QString pluginName = plugin->GetName();
    qDebug() << "Connecting signals for plugin:" << pluginName;

    bool providesCameraCapture = false;
    if (m_pluginManager) {
        const QVector<PluginDescriptor> descriptors =
            m_pluginManager->descriptors();
        for (const PluginDescriptor& descriptor : descriptors) {
            if (m_pluginManager->legacyPlugin(descriptor.id) == plugin &&
                descriptor.hasCapability(QStringLiteral("camera.capture"))) {
                providesCameraCapture = true;
                break;
            }
        }
    }

    try {
        // The capability drives v2 integration. The name fallback preserves
        // API v1 industrial-camera binaries that predate capabilities.
        if (providesCameraCapture || pluginName == "industrialcamera") {
            industrialCameraPlugin = plugin;

            // Connect plugin to camera system
            connect(plugin, &DeltaXPlugin::CapturedImage,
                    CameraInstance, &Camera::GetImageFromExternal);
            connect(plugin, &DeltaXPlugin::CaptureError,
                    CameraInstance, &Camera::OnExternalCaptureFailed);
            connect(CameraInstance, &Camera::RequestCapture,
                    plugin, &DeltaXPlugin::RequestCapture);

            qDebug() << "Connected IndustrialCamera plugin signals";
            SoftwareLog("Plugin System: Connected IndustrialCamera plugin signals");
        }
        // Add other plugin connections here as needed

    } catch (const std::exception& e) {
        qWarning() << "Exception connecting signals for plugin" << pluginName << ":" << e.what();
    } catch (...) {
        qWarning() << "Unknown exception connecting signals for plugin" << pluginName;
    }
}

// ? Find plugin by name safely
DeltaXPlugin* RobotWindow::findPluginByName(const QString& name)
{
    if (!m_pluginManager || name.isEmpty())
        return nullptr;
    if (DeltaXPlugin* exact = m_pluginManager->legacyPlugin(name))
        return exact;
    for (const QString& id : m_pluginManager->loadedPluginIds()) {
        DeltaXPlugin* plugin = m_pluginManager->legacyPlugin(id);
        if (plugin &&
            plugin->GetName().compare(name, Qt::CaseInsensitive) == 0) {
            return plugin;
        }
    }
    return nullptr;
}

// ===========================================
// OPTIMIZED VARIABLE MANAGEMENT METHODS
// ===========================================
