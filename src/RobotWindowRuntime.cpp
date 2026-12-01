// Desktop composition of worker lifetimes, G-Script and tracking services.
// Domain policy belongs to the QtCore libraries, not this UI adapter.
#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include "CellSupervisor.h"
#include "CellRecovery.h"
#include "AutomationCalibration.h"
#include "ConveyorFrame.h"
#include "WorkcellScene.h"
#include "DeviceCommandBroker.h"
#include "PluginManager.h"
#include "MultiCameraVisionWorkspace.h"
#include "VisionScriptBridge.h"
#include "RunJournal.h"
#include <QSettings>
#include <QSignalBlocker>
#include <QScopeGuard>
#include <QStatusBar>
#include <utility>

RobotWindow::~RobotWindow()
{
    qDebug() << "RobotWindow::~RobotWindow" << ProjectName;

    prepareShutdown(true);
    CameraTimer.stop();
    // Stop script producers while their device, vision and tracking services
    // are still alive. Stop is cooperative and runs on the script's own loop.
    for (auto* script : std::as_const(GcodeScripts))
        QMetaObject::invokeMethod(script, &GcodeScript::Stop, Qt::BlockingQueuedConnection);
    m_workerThreads.stop(WorkerThreadGroup::Stage::Scripts);
    GcodeScripts.clear();
    m_workerThreads.stop(WorkerThreadGroup::Stage::Input);
    m_workerThreads.stop(WorkerThreadGroup::Stage::Camera);
    CameraInstance = nullptr;
    delete m_multiCameraVision;
    m_multiCameraVision = nullptr;
    m_workerThreads.stop(WorkerThreadGroup::Stage::Processing);
    ImageProcessingInstance = nullptr;
    // The coordinator can make blocking calls into Tracking. Stop it first.
    m_workerThreads.stop(WorkerThreadGroup::Stage::Coordinator);
    TrackingManagerInstance = nullptr;
    m_workerThreads.stop(WorkerThreadGroup::Stage::Tracking);
    m_workerThreads.stop(WorkerThreadGroup::Stage::Devices);
    DeviceManagerInstance = nullptr;
    ConnectionManager = nullptr;

    // Clean up Python process
    if (process != nullptr && process->state() == QProcess::Running) {
        qDebug() << "Terminating Python process on application close...";
        process->terminate();

        // �?i process terminate, n?u kh�ng th�nh c�ng th� kill
        if (!process->waitForFinished(2000)) { // �?i 2 gi�y
            process->kill();
            process->waitForFinished(1000); // �?i th�m 1 gi�y cho kill
        }

        qDebug() << "Python process terminated";
    }

    // Clean up Point Tool Controller
    delete m_pointToolController;

    if (m_pluginManager) {
        QSettings settings;
        m_pluginManager->saveSettings(settings, ProjectName);
        SoftwareLog(QStringLiteral("Plugin System: unloading %1 plugins")
                        .arg(m_pluginManager->loadedPluginIds().size()));
        m_pluginManager->shutdown();
    }

    // Reset plugin pointers
    industrialCameraPlugin = nullptr;

    delete ui;
}

void RobotWindow::prepareShutdown(bool final)
{
    if (m_cellSupervisor) {
        if (final) m_cellSupervisor->SetOffline(tr("Application closing"));
        else m_cellSupervisor->RequestStop(tr("Preparing to close"));
    }
    // A rejected close (for example a failed save) leaves a stopped cell that
    // the operator can acknowledge. Offline is entered only for destruction.

}

bool RobotWindow::prepareForDestruction(QString* error, int timeoutMs)
{
    if (m_quiescing) { if (error) *error = tr("Cell shutdown is already in progress"); return false; }
    m_quiescing = true;
    const auto guard = qScopeGuard([this] { m_quiescing = false; });
    if (!m_shutdownStarted) {
        // Do not query workers before the bounded preflight.
        m_closingStatus = {{"scope", ProjectName}, {"state", cellStateName()}};
        m_shutdownStarted = true;
        setEnabled(false);
        prepareShutdown(true);
        CameraTimer.stop();
        for (auto* timer : findChildren<QTimer*>())
            if (timer->thread() == thread()) timer->stop();
    }
    QDeadlineTimer deadline(qMax(0, timeoutMs));
    auto wait = [&](const QList<WorkerQuiescence::Task>& tasks) {
        return m_quiescence.wait(tasks, int(qMax<qint64>(0, deadline.remainingTime())), error);
    };
    using Stage = WorkerThreadGroup::Stage;
    for (auto stage : {Stage::Scripts, Stage::Input, Stage::Camera})
        if (!wait(m_workerThreads.tasks(stage))) return false;
    if (m_multiCameraVision && !wait(m_multiCameraVision->shutdownTasks())) return false;
    for (auto stage : {Stage::Processing, Stage::Coordinator, Stage::Tracking, Stage::Devices})
        if (!wait(m_workerThreads.tasks(stage))) return false;
    return true;
}

void RobotWindow::performControlledCellStop(const QString& reason)
{
    SoftwareLog(tr("Controlled cell stop: %1").arg(reason));
    CameraTimer.stop();
    if(m_multiCameraVision)m_multiCameraVision->scriptBridge()->stopPockets();

}

void RobotWindow::InitScriptThread()
{
    AddScriptThread();
    QSignalBlocker blocker(ui->cbProgramThreadID);
    ui->cbProgramThreadID->clear();
    ui->cbProgramThreadID->addItems({"program0","+"});
}

void RobotWindow::ConnectDetectorEncoder(Tracking* tracking)
{
    if (!m_multiCameraVision) return;
    auto* bridge = m_multiCameraVision->scriptBridge();
    bridge->registerEncoder(tracking->ID);
    connect(tracking, &Tracking::VisionEncoderInvalidated, bridge, &VisionScriptBridge::invalidateEncoder, Qt::QueuedConnection);
    connect(tracking, &Tracking::VisionEncoderSource, bridge, &VisionScriptBridge::setEncoderEstimated, Qt::QueuedConnection);
    connect(tracking, &Tracking::VisionEncoderSample, bridge,
            &VisionScriptBridge::encoderSample, Qt::QueuedConnection);
    connect(bridge, &VisionScriptBridge::encoderRequested, tracking,
            [tracking](int id) { if (tracking->ID == id) tracking->SampleEncoderForVision(); }, Qt::QueuedConnection);
}

QVariantMap RobotWindow::upstreamPickProfile(const QString& camera,const QString& robot,QString& error) const
{
    Automation::Recipe r;
    auto& vars=VariableManager::instance();
    if(!Automation::Recipe::fromJson(vars.automationDraft(ProjectName),&r,&error)) return {};
    auto sim=DeviceManagerInstance->simulation();
    const auto layout = sim ? sim->snapshot()["layout"].toObject() : QJsonObject{};
    const bool oriented = r.id == "upstream-demo" && layout == WorkcellScene::orientedStarter() && r.orientParts;
    const bool continuous = oriented || (r.id == "upstream-demo" && layout == WorkcellScene::diagonalStarter());
    const bool demo = continuous || (r.id == "upstream-demo" &&
                      (layout == WorkcellScene::upstreamStarter() || layout == WorkcellScene::inclinedStarter()));
    if(!r.sharedConveyor || r.kind!=Automation::Kind::MultiRobot || r.camera!=camera ||
       !QRegularExpression("^robot[0-9]+$").match(robot).hasMatch()){
        error="Save an upstream-camera recipe for this camera and robot";return {};
    }
    if(!demo){
        const auto live = automationCalibrationContext();
        if (r.calibrationContext["simulation"].toBool() != bool(sim) ||
            (!sim && live["cameras"].toObject()[camera].toObject()["source"] == "Simulation")) {
            error = "Calibrate this setup on the active cell"; return {};
        }
        r.calibrationContext=live;
        const auto pending=Automation::Calibration::pending(r);
        if(!pending.isEmpty()){error="Calibration required: "+pending.first();return {};}
    }
    const auto validated=Automation::compile(r);
    if(!validated.errors.isEmpty()){error=validated.errors.first();return {};}
    for(const auto& worker:r.workers){
        if(robot!="robot"+QString::number(worker.robot))continue;
        if(worker.axes>4 || (r.orientParts && !oriented) || r.movingPockets){error="This fixed-W pick profile supports XYZ/W and a fixed destination";return {};}
        auto offset=QJsonArray{0,0,0},placeOffset=offset;
        if(!demo){
            const auto tip=r.calibration[QString("tool/%1/0").arg(worker.robot)].toObject()["values"].toObject()["tip"].toArray();
            if(tip.size()!=3){error="Measure the tool centre before running";return {};}
            offset=Automation::Calibration::toolOffset(r,worker.robot,{r.source.w,0,0},tip);
            placeOffset=Automation::Calibration::toolOffset(r,worker.robot,{worker.destination.w,0,0},tip);
        }
        if(!ConveyorFrame::valid(worker.conveyorFrame)){error="Calibrate the robot frame";return {};}
        const auto angleCalibration = r.calibration.value("angle/"+QString::number(worker.robot)).toObject()["values"].toObject();
        return {{"DirectedW",oriented},{"AngleScale",angleCalibration["scale"].toDouble(1)},
            {"AngleOffset",angleCalibration["offset"].toDouble()},{"frame",worker.conveyorFrame},{"tracking",r.inputBelt.tracking},{"dx",r.inputBelt.dx},{"dy",r.inputBelt.dy},
            {"lag",r.inputBelt.latencyMs},{"travelMm",r.queueTravelMm},{"maxAgeMs",r.queueMaxAgeMs},{"mergeMm",r.queueMergeMm},
            {"Hover",r.approachMm},{"TravelFeed",r.travelFeed},{"ContactFeed",r.processFeed},{"W",r.source.w},{"Rotate",int(worker.axes>=4)},
            {"offsetX",offset[0].toDouble()},{"offsetY",offset[1].toDouble()},{"offsetZ",offset[2].toDouble()},
            {"MinX",worker.zone.minX},{"MaxX",worker.zone.maxX},{"MinY",worker.zone.minY},{"MaxY",worker.zone.maxY},
            {"SafeZ",r.safeZ},{"PlaceX",worker.destination.x-placeOffset[0].toDouble()},
            {"PlaceY",worker.destination.y-placeOffset[1].toDouble()},{"PlaceZ",worker.destination.z-placeOffset[2].toDouble()},
            {"PlaceW",worker.destination.w},{"On",worker.on.isEmpty()?r.tools.value(0).on:worker.on},{"Off",worker.off.isEmpty()?r.tools.value(0).off:worker.off},{"Feedback",worker.feedback},
            {"HasFeedback",int(!worker.feedback.isEmpty())},{"SettleMs",r.settleMs},{"TimeoutMs",r.timeoutMs},{"SearchFrames",qBound(1,r.attempts*r.timeoutMs/50,2400)},
            {"Evidence",sim?"simulation":worker.feedback.isEmpty()?"timed":"sensor"},{"DemoBelt",int(demo)},{"Continuous",int(continuous)},
            {"RunMotion",int(demo || !r.dryRun)},{"Algorithm",r.algorithm},{"Class",r.classId},{"Confidence",r.confidence}};
    }
    error="Robot missing from the upstream pick setup";return {};
}

void RobotWindow::ConnectDetectorScript(GcodeScript* GcodeScriptThread)
{
    if (!m_multiCameraVision)
        return;
    m_multiCameraVision->scriptBridge()->setPickProviders(
        [this](const QString& robot){
            if(auto sim=DeviceManagerInstance->simulation()) return sim->motionState(robot);
            const int i=getIDfromName(robot);
            if(i<0 || i>=DeviceManagerInstance->Robots.size()) return FirmwareMotion::State{};
            auto* device=DeviceManagerInstance->Robots[i];
            return device->IsOpen()?device->motionState():FirmwareMotion::State{};
        },
        [this](const QString& camera,const QString& robot,QString& error){
            return upstreamPickProfile(camera,robot,error);
        });
    connect(GcodeScriptThread, &GcodeScript::CheckpointSaved, this, [this](const QJsonObject& record) { RunJournal::append(ProjectName,"automation.checkpoint",record); });
    connect(GcodeScriptThread, &GcodeScript::CycleEvent, this,
            [this](const QJsonObject& record) {
                if (!RunJournal::append(ProjectName, "automation.cycle", record))
                    qWarning("Could not write automation cycle journal");
            });
    connect(GcodeScriptThread, &GcodeScript::DetectorRequest, m_multiCameraVision->scriptBridge(),
            &VisionScriptBridge::request, Qt::QueuedConnection);
    connect(GcodeScriptThread, &GcodeScript::PocketAbort, m_multiCameraVision->scriptBridge(), &VisionScriptBridge::abortPocketOwner, Qt::QueuedConnection);
    connect(GcodeScriptThread, &GcodeScript::DetectorCancel, m_multiCameraVision->scriptBridge(),
            &VisionScriptBridge::cancelOwner, Qt::QueuedConnection);
    connect(m_multiCameraVision->scriptBridge(), &VisionScriptBridge::replied, GcodeScriptThread,
            &GcodeScript::DetectorReply, Qt::QueuedConnection);
}

void RobotWindow::AddScriptThread()
{
    GcodeScript* GcodeScriptThread = new GcodeScript();
    GcodeScriptThread->ProjectName = ProjectName;
    GcodeScriptThread->setRecoveryStore(m_recovery);
    connect(GcodeScriptThread, &GcodeScript::beltControlsChanged, this, &RobotWindow::refreshBeltControls);
    const int programIndex = GcodeScripts.count();
    GcodeScriptThread->ID = QString("thread%1").arg(programIndex);
    m_cellController->registerProgram(programIndex, GcodeScriptThread);
    const QString commandOwner = QStringLiteral("gscript/") + GcodeScriptThread->ID;
    auto* scriptThread = new QThread(this);
    scriptThread->setObjectName("GScript " + GcodeScriptThread->ID);
    GcodeScriptThread->moveToThread(scriptThread);
    m_workerThreads.add(scriptThread, WorkerThreadGroup::Stage::Scripts, GcodeScriptThread,
        [worker = GcodeScriptThread] { worker->Stop(); });

    connect(GcodeScriptThread->thread(), SIGNAL(finished()), GcodeScriptThread, SLOT(deleteLater()));

    connect(GcodeScriptThread, SIGNAL(Moved(int)), this, SLOT(HighLineCurrentLine(int)));
    connect(GcodeScriptThread, &GcodeScript::SendGcodeToDevice,
            m_deviceCommandBroker,
            [this, commandOwner](const QString& device, const QString& command) {
        if (m_deviceCommandBroker) {
            m_deviceCommandBroker->Submit(commandOwner, device, command,
                                          DeviceCommandBroker::Origin::GScript,
                                          true, 120000);
        }
    });
    connect(GcodeScriptThread, &GcodeScript::SendPlannedMove, m_deviceCommandBroker,
            [this, commandOwner](const QString& device, const QString& move, qint64 deadline) {
        m_deviceCommandBroker->Submit(commandOwner,device,move,DeviceCommandBroker::Origin::GScript,true,120000,deadline);
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::ResponseForOwner,
            GcodeScriptThread,
            [GcodeScriptThread, commandOwner](const QString& owner,
                                               const QString& device,
                                               const QString& response,
                                               quint64) {
        if (owner == commandOwner)
            GcodeScriptThread->GetResponse(device, response);
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::CommandRejected,
            GcodeScriptThread,
            [GcodeScriptThread, commandOwner](const QString& owner,
                                               const QString& device,
                                               const QString&,
                                               const QString& reason) {
        if (owner == commandOwner)
            GcodeScriptThread->GetResponse(device, QStringLiteral("error: ") + reason);
    });
    connect(GcodeScriptThread, &GcodeScript::Finished,
            this, [this, GcodeScriptThread, programIndex]() {
        m_cellController->programFinished(programIndex);
        if (m_cellSupervisor) {
            if (m_recovery && m_recovery->required())
                m_cellSupervisor->ReportFault(tr("Interrupted operation. Choose Review recovery."));
        }
        const int selected = ui->cbProgramThreadID->currentIndex();
        if (selected >= 0 && selected < GcodeScripts.size() &&
            GcodeScripts.at(selected) == GcodeScriptThread)
            ui->pbExecuteGcodes->setChecked(false);
    });
    connect(GcodeScriptThread, &GcodeScript::DiagnosticsReady,
            this, [this, GcodeScriptThread](const QList<GScriptDiagnostic>& diagnostics) {
        const int threadId = ui->cbProgramThreadID->currentIndex();
        if (threadId >= 0 && threadId < GcodeScripts.size() &&
            GcodeScripts.at(threadId) == GcodeScriptThread)
            ShowGScriptDiagnostics(diagnostics);
    });
    connect(GcodeScriptThread, &GcodeScript::ExecutionStateChanged,
            this, [this, GcodeScriptThread, programIndex](GcodeScript::ExecutionState state,
                                                          const QString& message) {
        RunJournal::append(ProjectName, "program.state", {{"worker", GcodeScriptThread->ID}, {"state", int(state)}, {"message", message.left(2000)}});
        const bool active = state == GcodeScript::ExecutionState::Running ||
                            state == GcodeScript::ExecutionState::WaitingForDevice ||
                            state == GcodeScript::ExecutionState::WaitingForTimer ||
                            state == GcodeScript::ExecutionState::WaitingForCondition ||
                            state == GcodeScript::ExecutionState::Stopping;
        m_cellController->programState(programIndex, active,
            state == GcodeScript::ExecutionState::Validating,
            state == GcodeScript::ExecutionState::Faulted, message);
        const int threadId = ui->cbProgramThreadID->currentIndex();
        if (threadId >= 0 && threadId < GcodeScripts.size() &&
            GcodeScripts.at(threadId) == GcodeScriptThread)
            UpdateGScriptExecutionState(state, message);
    });
    connect(GcodeScriptThread, SIGNAL(SendGcodeToDevice(QString, QString)), this, SLOT(UpdateGcodeValueToDeviceUI(QString, QString)));


    // Connect log message
    connect(GcodeScriptThread, &GcodeScript::LogMessage, this, &RobotWindow::handleLogMessage);
//    connect(GcodeScriptThread, SIGNAL(SaveVariable(QString, QString)), this, SLOT(UpdateVariable(QString, QString)));

//    connect(GcodeScriptThread, SIGNAL(DeleteAllObjects()), this, SLOT(ClearObjectsToVariableTable()));
//    connect(GcodeScriptThread, SIGNAL(DeleteObject1()), this, SLOT(DeleteFirstVariable()));
//    connect(GcodeScriptThread, SIGNAL(DeleteAllObjects()), ImageProcessingInstance->GetNode("TrackingObjectsNode"), SLOT(ClearOutput()));
//    connect(GcodeScriptThread, SIGNAL(DeleteObject(int)), ImageProcessingInstance->GetNode("TrackingObjectsNode"), SLOT(DeleteOutput(int)));

    connect(GcodeScriptThread, &GcodeScript::PauseCamera, this, [this](){ CameraTimer.stop();});
    connect(GcodeScriptThread, &GcodeScript::ResumeCamera, this, [this](){ CameraTimer.start(ui->leCaptureInterval->text().toInt());});
    connect(GcodeScriptThread, &GcodeScript::CaptureCamera, CameraInstance, &Camera::GeneralCapture);
    connect(GcodeScriptThread, &GcodeScript::CaptureAndDetectRequest, CameraInstance, &Camera::CaptureAndDetect);
    ConnectDetectorScript(GcodeScriptThread);

    connect(GcodeScriptThread, &GcodeScript::GetObjectsRequest, TrackingManagerInstance, &TrackingManager::GetObjectsInArea);
    connect(GcodeScriptThread, &GcodeScript::UpdateTrackingRequest, TrackingManagerInstance, &TrackingManager::UpdateTracking);
    connect(GcodeScriptThread, &GcodeScript::TrackingCancel, TrackingManagerInstance, &TrackingManager::CancelClaims, Qt::QueuedConnection);
    connect(GcodeScriptThread, &GcodeScript::ClaimObjectRequest, TrackingManagerInstance, &TrackingManager::ClaimObject);
    connect(GcodeScriptThread, &GcodeScript::ReleaseObjectRequest, TrackingManagerInstance, &TrackingManager::ReleaseObject);
    connect(GcodeScriptThread, &GcodeScript::CompleteObjectRequest, TrackingManagerInstance, &TrackingManager::CompleteObject);
    connect(GcodeScriptThread, &GcodeScript::ChangeExternalVariable, TrackingManagerInstance, &TrackingManager::UpdateVariable);
    connect(GcodeScriptThread, &GcodeScript::AddObject, TrackingManagerInstance, &TrackingManager::AddObject);
    connect(GcodeScriptThread, SIGNAL(DeleteAllObjects(QString)), TrackingManagerInstance, SLOT(ClearObjects(QString)));


    connect(TrackingManagerInstance, &TrackingManager::GotResponse, GcodeScriptThread, &GcodeScript::GetResponse);

    GcodeScriptThread->thread()->start();

    GcodeScripts.append(GcodeScriptThread);

    connect(GcodeScriptThread, &GcodeScript::CatchVariable2, this, &RobotWindow::UpdateVarToView);
}

void RobotWindow::LoadScriptThread()
{
    int threadId = ui->cbProgramThreadID->currentIndex();
    if (threadId < 0 || threadId >= GcodeScripts.size())
        return;
    m_editorThreadIndex = threadId;
    m_cleanGcodeText = GcodeScripts.at(threadId)->GetGcodeScript();
    {
        const QSignalBlocker loading(ui->pteGcodeArea);
        ui->pteGcodeArea->setPlainText(m_cleanGcodeText);
    }
    markGcodeEditorClean();
    OnEditorTextChanged();
    if (gscriptCompletionRefreshTimer) gscriptCompletionRefreshTimer->start();
    if (gscriptCursorLabel) gscriptCursorLabel->setText(tr("Ln 1, Col 1"));
    if (gscriptSignatureLabel) gscriptSignatureLabel->clear();
    ui->pbExecuteGcodes->setChecked(GcodeScripts.at(threadId)->IsRunning());
    UpdateGScriptExecutionState(GcodeScripts.at(threadId)->State(), QString());
    refreshBeltControls();
    ValidateGScriptNow();
}

void RobotWindow::LoadGscriptFromRemote(QString gcode)
{
    if (!ui || !ui->pteGcodeArea)
        return;

    ui->pteGcodeArea->setPlainText(gcode);
    ui->pteGcodeArea->moveCursor(QTextCursor::Start);
    SoftwareLog(QString("Received a Blockly script from the web server (%1 characters).").arg(gcode.length()));
}

void RobotWindow::DispatchRemoteGScript(QString gcode)
{
    const int threadId = ui ? ui->cbProgramThreadID->currentIndex() : -1;
    if (threadId < 0 || threadId >= GcodeScripts.size()) {
        SoftwareLog(QStringLiteral("Remote G-Script rejected: no selected worker"));
        return;
    }
    if (m_cellSupervisor && !m_cellSupervisor->automationAllowed()) {
        SoftwareLog(tr("Remote G-Script rejected while cell is %1")
                        .arg(m_cellSupervisor->stateName()));
        return;
    }

    GcodeScript* target = GcodeScripts.at(threadId);
    QMetaObject::invokeMethod(target, "ReceivedGcode", Qt::QueuedConnection,
                              Q_ARG(QString, gcode));
    SoftwareLog(tr("Remote G-Script routed to %1 only").arg(target->ID));
}

void RobotWindow::InitTrackingThread()
{
    TrackingManagerInstance = new TrackingManager();
    TrackingManagerInstance->ProjectName = ProjectName;
    QThread* thread = new QThread(this);
    TrackingManagerInstance->moveToThread(thread);
    thread->setObjectName("Cell tracking coordinator");
    m_workerThreads.add(thread, WorkerThreadGroup::Stage::Coordinator, TrackingManagerInstance);
    connect(thread, &QThread::finished, TrackingManagerInstance, &QObject::deleteLater);
    thread->start();

    AddTrackingThread();

    ObjectModel->setObjectInfoList({});

    // Frame creation must complete before the camera publishes the image. This
    // prevents a fast detector from arriving before its encoder capture slot.
    connect(CameraInstance, &Camera::StartedCapture,
            TrackingManagerInstance, &TrackingManager::SaveCapturePosition,
            Qt::BlockingQueuedConnection);
    connect(CameraInstance, &Camera::CaptureFailed,
            TrackingManagerInstance, &TrackingManager::OnCaptureFailed);
    connect(m_imagePipelineController, &ImagePipelineController::detectionsReady,
            TrackingManagerInstance, &TrackingManager::SubmitDetections);
    connect(m_imagePipelineController, &ImagePipelineController::frameRejected,
            TrackingManagerInstance, &TrackingManager::RejectVisionFrame);
    connect(DeviceManagerInstance, &DeviceManager::GotEncoderPosition, TrackingManagerInstance, &TrackingManager::SetEncoderPosition);
    connect(DeviceManagerInstance, &DeviceManager::GotEncoderPosition,
            this, &RobotWindow::OnEncoderPositionReceived, Qt::QueuedConnection);
    connect(ConnectionManager, &SocketConnectionManager::objectUpdated,
            TrackingManagerInstance, &TrackingManager::AddObject,
            Qt::UniqueConnection);
    connect(ConnectionManager, SIGNAL(blobUpdated(QStringList)),
            ImageProcessingInstance->GetNode("GetObjectsNode"), SLOT(Input(QStringList)),
            Qt::UniqueConnection);
}

void RobotWindow::AddTrackingThread()
{
    Tracking* tracking = new Tracking();
    tracking->ProjectName = ProjectName;
    tracking->ID = TrackingManagerInstance->Trackings.count();
    if (tracking->ID > 0)
        tracking->ListName = QString("#Objects%1").arg(tracking->ID + 1);

    const QString realtimePrefix = QString("tracking%1.Realtime.").arg(tracking->ID);
    tracking->publishIntervalMs = qBound(0, VariableManager::instance()
        .getVarScoped(ProjectName, realtimePrefix + "PublishIntervalMs", 50).toInt(), 5000);
    tracking->detectionStaleTimeoutMs = qBound(50, VariableManager::instance()
        .getVarScoped(ProjectName, realtimePrefix + "VisionStaleMs", 2000).toInt(), 120000);
    tracking->encoderStaleTimeoutMs = qBound(50, VariableManager::instance()
        .getVarScoped(ProjectName, realtimePrefix + "EncoderStaleMs", 2000).toInt(), 120000);
    tracking->frameTimeoutMs = qBound(100, VariableManager::instance()
        .getVarScoped(ProjectName, realtimePrefix + "FrameTimeoutMs", 3000).toInt(), 120000);
    tracking->maxPendingFrames = qBound(1, VariableManager::instance()
        .getVarScoped(ProjectName, realtimePrefix + "MaxPendingFrames", 8).toInt(), 1024);
    tracking->maxPendingEncoderReads = qBound(2, VariableManager::instance()
        .getVarScoped(ProjectName, realtimePrefix + "MaxPendingEncoderReads", 24).toInt(), 4096);

    QThread* trackingThread = new QThread(this);
    tracking->MoveToThread(trackingThread);
    trackingThread->setObjectName(QString("Tracking %1").arg(tracking->ID));
    m_workerThreads.add(trackingThread, WorkerThreadGroup::Stage::Tracking, tracking);
    connect(tracking->thread(), &QThread::finished, tracking, &QObject::deleteLater);
    connect(trackingThread, &QThread::started,
            tracking, &Tracking::StartRealtimeMonitor);


    connect(ui->pbSaveTrackingManager, &QPushButton::clicked, this, &RobotWindow::SaveTrackingManager);
    connect(ui->cbReverseEncoderValue, SIGNAL(clicked(bool)), tracking, SLOT(SetEncoderReverse(bool)));

    const QString trackingOwner = QString("tracking/%1").arg(tracking->ID);
    connect(tracking, &Tracking::SendGcodeRequest, m_deviceCommandBroker,
            [this, trackingOwner](const QString& device, const QString& command) {
        if (m_deviceCommandBroker) {
            m_deviceCommandBroker->Submit(trackingOwner, device, command,
                                          DeviceCommandBroker::Origin::Tracking,
                                          false, 5000);
        }
    });
    connect(m_deviceCommandBroker, &DeviceCommandBroker::CommandRejected, tracking,
            [tracking, trackingOwner](const QString& owner, const QString&, const QString&, const QString&) {
        if (owner == trackingOwner) tracking->EncoderReadFailed();
    }, Qt::QueuedConnection);
    connect(m_deviceCommandBroker, &DeviceCommandBroker::ResponseForOwner, tracking,
            [tracking, trackingOwner](const QString& owner, const QString&, const QString& response, quint64) {
        if (owner == trackingOwner && response.startsWith("error", Qt::CaseInsensitive)) tracking->EncoderReadFailed();
    }, Qt::QueuedConnection);
    connect(tracking, SIGNAL(UpdateTrackingDone()), TrackingManagerInstance, SLOT(OnDoneUpdateTracking()));
    connect(tracking, &Tracking::DetectionFrameCommitted,
            TrackingManagerInstance, &TrackingManager::OnDetectionFrameCommitted);
    connect(tracking, &Tracking::DetectionFrameRejected,
            TrackingManagerInstance, &TrackingManager::OnDetectionFrameRejected);
    connect(tracking, &Tracking::SnapshotPublished, this,
            [this](int id, const QVector<ObjectInfo>& objects) {
        if (!ui || ui->cbSelectedTracking->currentIndex() != id)
            return;

        if (ui->cbAutoUpdateObjectsDisplay->currentIndex() == 1)
            ObjectModel->setObjectInfoList(objects);

        const QString prefix = QString("Tracking.%1.").arg(id);
        const VariableManager& variables = VariableManager::instance();
        const QString state = variables.getVarScoped(ProjectName, prefix + "State", "-").toString();
        const qint64 encoderAge = variables.getVarScoped(ProjectName, prefix + "EncoderAgeMs", -1).toLongLong();
        const qint64 visionAge = variables.getVarScoped(ProjectName, prefix + "VisionAgeMs", -1).toLongLong();
        const int pendingFrames = variables.getVarScoped(ProjectName, prefix + "PendingFrames", 0).toInt();
        const int pendingEncoder = variables.getVarScoped(ProjectName, prefix + "PendingEncoderReads", 0).toInt();
        const qint64 latency = variables.getVarScoped(ProjectName, prefix + "LastCommitLatencyMs", 0).toLongLong();
        const QString lastFault = variables.getVarScoped(ProjectName, prefix + "LastFault").toString();
        ui->lbTrackingRealtimeState->setText(
            tr("Tracking status: %1 | encoder age %2 ms | camera age %3 ms | "
               "queued frames %4 | queued encoder samples %5 | commit latency %6 ms%7")
                .arg(state).arg(encoderAge).arg(visionAge).arg(pendingFrames)
                .arg(pendingEncoder).arg(latency)
                .arg(lastFault.isEmpty() ? QString() : tr(" | last fault: %1").arg(lastFault)));
    }, Qt::QueuedConnection);
    connect(tracking, &Tracking::VirtualEncoderPositionUpdated,
            this, &RobotWindow::OnEncoderPositionReceived, Qt::QueuedConnection);

    connect(tracking, SIGNAL(TestPointUpdated(QVector3D)), this, SLOT(UpdateTestPoint(QVector3D)));

    // Initialize thresholds from current UI values
    tracking->IoUThreshold = ui->leIoUThreshold->text().toFloat();
    tracking->DistanceThreshold = ui->leDistanceThreshold->text().toFloat();
    TrackingManagerInstance->Trackings.append(tracking);
    ConnectDetectorEncoder(tracking);
    trackingThread->start();
    auto& vars=VariableManager::instance();
    const auto encoderPrefix=QString("encoder%1.").arg(tracking->ID);
    if(vars.getVarScoped(ProjectName,encoderPrefix+"EncoderType").toInt()==2) {
        const auto speed=vars.getVarScoped(ProjectName,encoderPrefix+"EstimatedSpeed",vars.getVarScoped(ProjectName,encoderPrefix+"Velocity")).toFloat();
        QMetaObject::invokeMethod(tracking,[tracking,speed]{tracking->SetVirtualEncoderVelocity(speed);
            tracking->SetEncoderSourceType("Virtual Encoder");},Qt::QueuedConnection);
    }

    // Keep detection list name in sync with the currently created tracking
    if (ui && ui->leDetectingObjectListName)
    {
        ui->leDetectingObjectListName->setText(tracking->GetListName());
    }
    if (ImageProcessingInstance)
    {
        QMetaObject::invokeMethod(
            ImageProcessingInstance, "SetObjectsName", Qt::QueuedConnection,
            Q_ARG(QString, tracking->GetListName()));
    }
}

void RobotWindow::LoadTrackingThread()
{
    int id = ui->cbSelectedTracking->currentIndex();
    if (!TrackingManagerInstance || id < 0 || id >= TrackingManagerInstance->Trackings.count())
        return;
    Tracking* tracking = TrackingManagerInstance->Trackings.at(id);
    ui->leSelectedTrackingObjectList->setText(tracking->GetListName());
    ui->cbTrackingEncoderSource->setCurrentText(tracking->GetEncoderName());
    ui->leVectorName->setText(tracking->GetVectorName());

    const QString prefix = QString("tracking%1.Realtime.").arg(id);
    VariableManager& variables = VariableManager::instance();
    ui->sbTrackingPublishInterval->setValue(
        variables.getVarScoped(ProjectName, prefix + "PublishIntervalMs", 50).toInt());
    ui->sbTrackingVisionStale->setValue(
        variables.getVarScoped(ProjectName, prefix + "VisionStaleMs", 2000).toInt());
    ui->sbTrackingEncoderStale->setValue(
        variables.getVarScoped(ProjectName, prefix + "EncoderStaleMs", 2000).toInt());
    ui->sbTrackingFrameTimeout->setValue(
        variables.getVarScoped(ProjectName, prefix + "FrameTimeoutMs", 3000).toInt());
    ui->sbTrackingMaxFrames->setValue(
        variables.getVarScoped(ProjectName, prefix + "MaxPendingFrames", 8).toInt());
    ui->sbTrackingMaxEncoderReads->setValue(
        variables.getVarScoped(ProjectName, prefix + "MaxPendingEncoderReads", 24).toInt());

}
