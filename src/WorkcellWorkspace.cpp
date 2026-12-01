#include "CustomerWorkspace.h"
#include "MainWindow.h"
#include "MultiCameraVisionWorkspace.h"
#include "VisionCameraSession.h"
#include "WorkcellLayoutWidget.h"
#include "WorkcellProjection.h"
#include "VisionScriptBridge.h"
#include "ui_RobotWindow.h"
#include <algorithm>
#include <QDialogButtonBox>
#include <QFile>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QPainter>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>

namespace {
void showHeadingPreview(WorkcellCanvas* canvas, VisionCameraSession* camera)
{
    auto* overlay = new QVBoxLayout(canvas);
    auto* preview = new QLabel(canvas);
    preview->setAttribute(Qt::WA_TransparentForMouseEvents);
    preview->setAccessibleName(QObject::tr("Camera heading preview"));
    overlay->addWidget(preview, 0, Qt::AlignTop | Qt::AlignRight);
    overlay->addStretch();
    QObject::connect(camera, &VisionCameraSession::resultReady, preview,
                     [canvas, preview](const MultiVision::Result& result) {
        if (!canvas->isVisible() || result.rawImage.isNull()) return;
        const int width = qBound(120, canvas->width() / 4, 260);
        auto frame = QPixmap::fromImage(result.rawImage.scaledToWidth(width, Qt::SmoothTransformation));
        QPainter painter(&frame);
        painter.setRenderHint(QPainter::Antialiasing);
        const double scale = double(width) / result.rawImage.width();
        for (const auto& obj : result.tracks) {
            if (!obj.confirmed || obj.missed || obj.angleAxial || !obj.worldAngleValid) continue;
            const auto center = obj.box.center() * scale;
            const double radians = qDegreesToRadians(obj.pixelAngle);
            const QPointF direction(std::cos(radians), std::sin(radians));
            const QPointF normal(-direction.y(), direction.x());
            const auto tip = center + direction * 23;
            painter.setPen(QPen(QColor("#33e2cb"), 2));
            painter.drawLine(center - direction * 14, tip);
            painter.drawLine(tip, tip - direction * 6 + normal * 4);
            painter.drawLine(tip, tip - direction * 6 - normal * 4);
        }
        painter.fillRect(0,0,width,22,QColor(21,33,43,220));
        painter.setPen(Qt::white);
        painter.drawText(7,16,QObject::tr("Camera 1"));
        painter.end();
        preview->setPixmap(frame);
    });
    QObject::connect(camera,&VisionCameraSession::stateChanged,preview,[preview]{ preview->clear(); });
}
}

RobotWindow* MainWindow::createLayoutCell(const QJsonObject& layout, RobotWindow* copyFrom,
                                          bool movingPick, bool upstreamPick)
{
    if (!WorkcellScene::validate(layout).isEmpty())
        return nullptr;
    if (copyFrom && qApp->property("deltaTraining").toBool())
        return nullptr;
    const bool oriented = layout == WorkcellScene::orientedStarter();
    const QString scope = "cell_" + QUuid::createUuid().toString(QUuid::Id128);
    auto& vars = VariableManager::instance();
    const QString model = layout["robot0"].toObject()["model"].toString("Delta X 2");
    const auto base = model + (copyFrom ? tr(" · Hardware") : tr(" · Simulation"));
    QString display = base;
    QStringList names;
    for (const auto& key : vars.getVar("Workspace.Projects").toStringList())
        names.append(vars.getVarScoped(key, "DisplayName").toString());
    for (int i = 2; names.contains(display); ++i)
        display = base + QString(" %1").arg(i);
    QHash<QString, QVariant> data{
        {"DisplayName", display},
        {"Simulation.Layout", layout.toVariantMap()},
        {"Simulation.Enabled", !copyFrom},
        {"robot0.Model", QStringList{"Delta X 1", "Delta X 2", "Delta X 3", "Delta X S", "Custom",
                                     "Delta X S V6", "Delta X S V4"}
                             .indexOf(model)},
        {"robot0.DOF", 1}};
    QJsonArray cameras;
    if (copyFrom)
    {
        copyFrom->saveWorkspace();
        const auto source = copyFrom->ProjectName;
        cameras =
            QJsonDocument::fromJson(vars.getVarScoped(source, "Vision.Cameras").toString().toUtf8())
                .array();
        for (int i = 0; i < cameras.size(); ++i)
        {
            auto c = MultiVision::Config::fromJson(cameras[i].toObject());
            if (c.source == "Simulation")
            {
                c.source = "USB camera";
                c.address.clear();
                c.cameraDeviceId.clear();
            }
            c.geometry.remove("mapping");
            c.geometry.remove("lens");
            cameras[i] = c.toJson();
        }
        auto programs = copyFrom->programSnapshot();
        for (int i = 0; i < programs.size(); ++i)
        {
            auto program = programs[i].toObject();
            program["path"] = "";
            programs[i] = program;
        }
        data["Programs.Sources"] = programs.toVariantList();
        for (const auto& key : {"Workflow.Draft", "Operate.Jobs"})
            if (vars.containsFullKeyScoped(source, key))
                data[key] = vars.getVarScoped(source, key);
        auto recipe = vars.automationDraft(source);
        recipe.remove("calibration");
        recipe["commissioned"] = false;
        recipe["dryRun"] = true;
        vars.setAutomationDraft(scope, recipe);
    }
    else
    {
        data["Simulation.Scenario"] = "layout";
        MultiVision::Config c;
        c.id = "camera0";
        c.name = "Camera 1";
        c.source = "Simulation";
        c.address = scope;
        c.blobs = true;
        c.minArea = 20;
        c.maxArea = 12000;
        c.fps = 20;
        c.tracking = true;
        if (layout["conveyor0"].toObject()["orientedParts"].toBool()) {
            c.orientation = true;
            c.segmentation["angleDirection"] = "Wide end";
        }
        if (!layout.contains("encoder0")) {
            data["encoder0.EncoderType"] = 2;
            data["encoder0.EstimatedSpeed"] = 0;
            data["encoder0.Interval"] = 100;
        }
        QString program = "; Cell program\n";
        if(upstreamPick){
            QFile file(":/script-example/object-detector-pick-place/upstream-speed-only.gcode");
            if(!file.open(QIODevice::ReadOnly))return nullptr;
            program=QString::fromUtf8(file.readAll());
            const WorkcellProjection projection(layout);
            QJsonArray mapping;
            const auto inverse=projection.imageToBelt();
            for (const auto value:inverse.val) mapping.append(value);
            c.geometry["mapping"]=QJsonObject{{"matrix",mapping},{"width",640},{"height",480},{"plane",QJsonArray{0,0,0}},{"target","conveyor0"}};
            auto r=Automation::defaults(Automation::Kind::MultiRobot);
            r.axes=4;r.id="upstream-demo";r.camera="camera0";r.sharedConveyor=true;r.source.w=45;
            r.inputBelt={0,1,0,0,0};r.workers.resize(1);
            auto& w=r.workers[0];w.axes=4;w.zone={-35,65,-80,-10};w.destination={15,65,-275,90};
            if (oriented || layout == WorkcellScene::diagonalStarter()) w.zone = {-50,80,-95,25};
            if (oriented) {
                r.orientParts = true;
                r.directedAngle = true;
                const double offset = layout["conveyor0"].toObject()["angle"].toDouble()
                                    - layout["robot0"].toObject()["angle"].toDouble();
                r.calibration["angle/0"] = QJsonObject{{"values", QJsonObject{{"scale",1.}, {"offset",offset}}}};
            }
            w.feedback="Sim.Grip";w.on="M03 D0";w.off="M05 D0";
            const auto robot=layout["robot0"].toObject();
            w.conveyorFrame={{"origin",QJsonArray{-robot["x"].toDouble(),-robot["y"].toDouble(),layout["conveyor0"].toObject()["contactZ"]}},
                {"rotation",QJsonArray{projection.along.x(),projection.across.x(),QVector3D::crossProduct(projection.along,projection.across).x(),projection.along.y(),projection.across.y(),QVector3D::crossProduct(projection.along,projection.across).y(),projection.along.z(),projection.across.z(),QVector3D::crossProduct(projection.along,projection.across).z()}}};
            r.timeoutMs=3000;r.travelFeed=170;r.processFeed=100;r.safeZ=-238;r.approachMm=12;r.queueTravelMm=400;r.queueMaxAgeMs=14000;
            vars.setAutomationDraft(scope,r.toJson());
            data["encoder0.EncoderType"]=2;data["encoder0.EstimatedSpeed"]=35;data["encoder0.Interval"]=100;
        }
        if (movingPick)
        {
            QFile sample(":/script-example/conveyor-w-pick.gcode");
            if (!sample.open(QIODevice::ReadOnly))
                return nullptr;
            program = QString::fromUtf8(sample.readAll());
            c.geometry["mapping"] =
                QJsonObject{{"matrix", QJsonArray{.375, 0, -185, 0, -.375, 45, 0, 0, 1}},
                            {"width", 640},
                            {"height", 480},
                            {"target", "robot0"}};
        }
        cameras.append(c.toJson());
        data["Programs.Sources"] = QJsonArray{
            QJsonObject{
                {"name", oriented ? "Orient and place" : layout == WorkcellScene::diagonalStarter() ? "Continuous pick" : upstreamPick ? "Upstream pick" : movingPick ? "Moving pick" : "Main"},
                {"source", program}}}.toVariantList();
    }
    data["Vision.Cameras"] =
        QString::fromUtf8(QJsonDocument(cameras).toJson(QJsonDocument::Compact));
    vars.updateTypedBatchScoped(scope, data);
    auto* cell = addProject(scope);
    m_customerWorkspace->selectCell(scope);
    OpenCustomerSetup(scope, copyFrom ? "devices" : "layout");
    vars.scheduleSave();
    return cell;
}

void RobotWindow::initLayoutTab()
{
    auto& vars = VariableManager::instance();
    const auto layout = vars.getVarScoped(ProjectName, "Simulation.Layout").toJsonObject();
    if (!WorkcellScene::validate(layout).isEmpty())
        return;
    auto sim = DeviceManagerInstance->simulation();
    auto* tab = new QWidget(ui->twModule);
    tab->setObjectName("workcellLayoutTab");
    ui->twModule->addTab(tab, tr("Layout"));
    auto* root = new QVBoxLayout(tab);
    auto* toolbar = new QHBoxLayout;
    root->addLayout(toolbar);
    auto* state = new QLabel(sim ? tr("Simulation") : tr("Hardware layout"));
    toolbar->addStretch();
    auto* canvas = new WorkcellCanvas(tab);
    canvas->layoutData = layout;
    canvas->fit();
    root->addWidget(canvas, 1);
    root->addWidget(state);
    if (sim && sim->customScene())
    {
        const bool oriented = layout == WorkcellScene::orientedStarter();
        const bool continuous = oriented || layout == WorkcellScene::diagonalStarter();
        if (layout["conveyor0"].toObject()["orientedParts"].toBool()) {
            for (auto* camera : m_multiCameraVision->findChildren<VisionCameraSession*>())
                if (camera->config().id == "camera0") showHeadingPreview(canvas, camera);
        }
        const auto sources = vars.getVarScoped(ProjectName, "Programs.Sources").toList();
        const auto lines = sources.value(0).toMap().value("source").toString().split('\n');
        const bool hasPickProgram = std::any_of(lines.cbegin(), lines.cend(), [](const QString& line) {
            const auto command = line.trimmed();
            return !command.isEmpty() && !command.startsWith(';');
        });
        if (hasPickProgram && (continuous || layout == WorkcellScene::inclinedStarter())) {
            auto* run = new QPushButton(continuous ? tr("Start picking") : tr("Run pick"), tab);
            run->setObjectName("runInclinedPick");
            toolbar->addWidget(run);
            auto* ready = new QTimer(run);
            ready->setInterval(50);
            connect(run,&QPushButton::clicked,tab,[this,run,ready,sim,layout] {
                if (sim->snapshot()["layout"].toObject() != layout) return;
                if (run->property("picking").toBool()) {
                    if (!run->property("finishCycle").toBool()) {
                        stopCustomerCell();
                        return;
                    }
                    VariableManager::instance().updateVarScoped(ProjectName, "Demo.StopAfterPick", 1, VariableManager::Persistence::Runtime);
                    run->setText(tr("Finishing pick…"));
                    run->setEnabled(false);
                    return;
                }
                run->setEnabled(false);
                for (const auto& id : {"robot0","conveyor0"})
                    QMetaObject::invokeMethod(DeviceManagerInstance,"SetDeviceState",Qt::QueuedConnection,
                        Q_ARG(QString,QString(id)),Q_ARG(bool,true),Q_ARG(QString,QString()));
                for (auto* camera:m_multiCameraVision->findChildren<VisionCameraSession*>())
                    if(camera->config().id=="camera0" && camera->config().source=="Simulation" &&
                       !m_multiCameraVision->scriptBridge()->cameraStatus("camera0")["Ready"].toBool()) camera->start();
                ready->setProperty("remaining",100);
                ready->start();
            });
            connect(ready,&QTimer::timeout,tab,[this,ready,run,sim,continuous] {
                if (sim->snapshot()["connected"].toArray().size()<2 ||
                    !m_multiCameraVision->scriptBridge()->cameraStatus("camera0")["Ready"].toBool()) {
                    int remaining=ready->property("remaining").toInt()-1;
                    ready->setProperty("remaining",remaining);
                    if(remaining>0) return;
                    ready->stop();run->setEnabled(true);statusBar()->showMessage(tr("Simulation camera or devices unavailable"),8000);return;
                }
                ready->stop();
                QFile program(":/script-example/object-detector-pick-place/upstream-speed-only.gcode");
                QString error;
                if (continuous)
                    VariableManager::instance().updateVarScoped(ProjectName, "Demo.StopAfterPick", 0, VariableManager::Persistence::Runtime);
                const QString source = programSnapshot().at(0).toObject()["source"].toString();
                const bool finishCycle = continuous && program.open(QIODevice::ReadOnly) &&
                                         source.trimmed() == QString::fromUtf8(program.readAll()).trimmed();
                if (!startGScript(0,source,&error,true,true,true)) {
                    statusBar()->showMessage(error,8000);run->setEnabled(true);
                } else {
                    run->setProperty("picking",true);
                    run->setProperty("finishCycle",finishCycle);
                    run->setText(finishCycle ? tr("Stop after pick") : tr("Stop cell"));
                    run->setEnabled(true);
                }
            });
            if (!GcodeScripts.isEmpty())
                connect(GcodeScripts[0],&GcodeScript::ExecutionFinished,run,[this,run,continuous](bool ok,QString why) {
                    run->setProperty("picking", false);
                    run->setText(continuous ? tr("Start picking") : tr("Run pick"));
                    run->setEnabled(true);
                    statusBar()->showMessage(ok ? tr("Pick and place complete") : why,10000);
                });
        }
        auto* edit = new QPushButton(tr("Edit layout"));
        toolbar->addWidget(edit);
        connect(
            edit, &QPushButton::clicked, this,
            [this, canvas, sim, tab, layout]
            {
                auto idle = [this]
                {
                    const auto s = customerStatus();
                    return s["state"] == "Ready" && !s["runningPrograms"].toInt() &&
                           !s["runningCameras"].toInt() && !s["queueDepth"].toInt();
                };
                if (!idle())
                {
                    QMessageBox::information(this, tr("Edit layout"),
                                             tr("Stop the camera and programs before editing."));
                    return;
                }
                WorkcellLayoutDialog editor(canvas->layoutData, this);
                if (editor.exec() != QDialog::Accepted || editor.scene() == canvas->layoutData)
                    return;
                QString error;
                if (!idle() || !sim->configureScene(editor.scene(), &error))
                {
                    QMessageBox::information(this, tr("Edit layout"),
                                             error.isEmpty() ? tr("The cell is busy.") : error);
                    return;
                }
                VariableManager::instance().updateTypedVarScoped(ProjectName, "Simulation.Layout",
                                                                 editor.scene().toVariantMap());
                const bool geometryChanged =
                    editor.scene()["robot0"].toObject()["x"] !=
                        canvas->layoutData["robot0"].toObject()["x"] ||
                    editor.scene()["robot0"].toObject()["y"] !=
                        canvas->layoutData["robot0"].toObject()["y"] ||
                    editor.scene()["robot0"].toObject()["angle"] !=
                        canvas->layoutData["robot0"].toObject()["angle"] ||
                    editor.scene()["camera0"] != canvas->layoutData["camera0"] ||
                    editor.scene()["conveyor0"] != canvas->layoutData["conveyor0"];
                for (auto* session : m_multiCameraVision->findChildren<VisionCameraSession*>())
                {
                    auto c = session->config();
                    if (!geometryChanged || c.source != "Simulation")
                        continue;
                    c.geometry.remove("mapping");
                    m_multiCameraVision->setCameraConfiguration(c);
                }
                const auto model =
                    editor.scene()["robot0"].toObject()["model"].toString("Delta X 2");
                if (ui->cbSelectedRobot->currentIndex() == 0)
                    ui->cbRobotModel->setCurrentText(model);
                VariableManager::instance().updateTypedVarScoped(ProjectName, "robot0.Model",
                                                                 ui->cbRobotModel->findText(model));
                canvas->layoutData = editor.scene();
                if (auto* run = tab->findChild<QPushButton*>("runInclinedPick"))
                    run->setVisible(canvas->layoutData == layout);
                canvas->fit();
                for (int kind :
                     {DeviceManager::ROBOT, DeviceManager::CONVEYOR, DeviceManager::ENCODER})
                    QMetaObject::invokeMethod(DeviceManagerInstance, "RequestDeviceInfo",
                                              Qt::QueuedConnection, Q_ARG(int, kind));
            });
        if (!qApp->property("deltaTraining").toBool())
        {
            auto* copy = new QPushButton(tr("Create hardware copy…"));
            toolbar->addWidget(copy);
            connect(
                copy, &QPushButton::clicked, this,
                [this]
                {
                    if (QMessageBox::question(
                            this, tr("Hardware copy"),
                            tr("Copy this layout, camera settings and programs to a new hardware "
                               "cell? Connect devices and calibrate there before running.")) ==
                        QMessageBox::Yes)
                        emit hardwareCopyRequested();
                });
        }
        auto* timer = new QTimer(tab);
        connect(timer, &QTimer::timeout, tab,
                [=]
                {
                    if (!tab->isVisible())
                        return;
                    const auto next = sim->snapshot();
                    if (next == canvas->state)
                        return;
                    canvas->state = next;
                    canvas->update();
                    const QString placed = canvas->layoutData["robot0"].toObject().contains("placeStand") ? tr("   ·   Placed %1").arg(next["placedCount"].toInteger()) : QString();
                    const QString heading = canvas->layoutData["conveyor0"].toObject()["orientedParts"].toBool() && next["placedCount"].toInt() > 0
                        ? tr("   ·   Part %1°").arg(next["lastPlacedHeading"].toDouble(),0,'f',1) : QString();
                    state->setText(tr("Simulation   ·   Z %1 mm   ·   W %3°   ·   Belt %2 mm/s")
                                       .arg(canvas->state["z"].toDouble(), 0, 'f', 1)
                                       .arg(canvas->state["speed"].toDouble(), 0, 'f', 1)
                                       .arg(canvas->state["w"].toDouble(), 0, 'f', 1) + placed + heading);
                });
        timer->start(80);
    }
    auto* setup = new QPushButton(tr("Set up picking…"), tab);
    setup->setObjectName("layoutSetupPicking");
    setup->setToolTip(tr("Choose the pick area and drop position, then calibrate and create the program."));
    toolbar->insertWidget(0, setup);
    connect(setup, &QPushButton::clicked, this, &RobotWindow::showConveyorPickSetup);
    for (const auto& link : QList<QPair<QString, QString>>{
             {tr("Devices"), "devices"}, {tr("Camera"), "cameras"}, {tr("Program"), "programs"}})
    {
        auto* button = new QPushButton(link.first);
        toolbar->addWidget(button);
        connect(button, &QPushButton::clicked, this,
                [this, link] { openCustomerSetup(link.second); });
    }
}
