#include "RobotWindow.h"
#include "CellScene.h"
#include "CliProtocol.h"
#include "ProgramStartPage.h"
#include <QSaveFile>
#include "RemoteControlApi.h"
#include "UsbCameraDiscovery.h"
#include <QSerialPortInfo>
#include "VariableManager.h"
#include "ui_RobotWindow.h"
#include "ProgramCodePage.h"
#include "ui_ProgramCodePage.h"

namespace {
QList<UsbCameraDiscovery::Endpoint> usbInputs()
{
    QList<UsbCameraDiscovery::Endpoint> found;
#ifdef Q_OS_WIN
    QSet<QString> seen;
    for (int backend : {cv::CAP_MSMF, cv::CAP_DSHOW}) {
        for (const auto& endpoint : UsbCameraDiscovery::enumerate(backend)) {
            const auto key = UsbCameraDiscovery::identityKey(endpoint.nativeId);
            if (key.isEmpty() || seen.contains(key)) continue;
            seen.insert(key);
            found.append(endpoint);
        }
    }
#endif
    return found;
}
QJsonObject failure(const QString& message)
{
    return {{"event","error"},{"message",message}};
}

QJsonValue variableJson(const QVariant& value)
{
    if (value.metaType().id() == QMetaType::QVector3D) {
        const auto v = value.value<QVector3D>();
        return QJsonArray{v.x(), v.y(), v.z()};
    }
    if (value.metaType().id() == QMetaType::QPointF) {
        const auto p = value.toPointF();
        return QJsonArray{p.x(), p.y()};
    }
    return QJsonValue::fromVariant(value);
}
}

// Called on the project thread after catalog validation. Never synthesize a
// widget event: admission and dispatch belong to the same services as the UI.
QJsonObject RobotWindow::automationOperation(const QString& name, const QJsonObject& args)
{
    const auto device = args.value("device").toString();
    const auto state = [this] {
        QJsonArray cameras;
        for (const auto& c : CellScene::cameras(ProjectName, {m_liveVisionCamera, m_liveIndustrialCamera}))
            cameras.append(QJsonObject{{"id",c.id},{"name",c.name},{"backend",cameraBackend(c.id)},
                {"connected",c.id == m_liveVisionCamera || c.id == m_liveIndustrialCamera}});
        return QJsonObject{{"event","vision"},{"source",detectorInput()},{"backend",m_detectorBackend},
            {"preview",CameraTimer.isActive() && !m_detectorTracking},{"tracking",m_detectorTracking},
            {"trackingTarget",detectorTrackingTarget()},{"mappingValid",m_imagePipelineController && m_imagePipelineController->hasValidMapping()},
            {"fault",m_detectorFault},{"connecting",m_pendingCameraDevice},{"cameras",cameras}};
    };
    if (name == "get_vision") return state();
    if (name == "get_drawing_settings" || name == "set_drawing_settings" || name == "generate_drawing_program" || name == "import_drawing") {
        if (!DeltaDrawingExporter) return failure("Drawing exporter unavailable.");
        QString error;
        if (name == "set_drawing_settings" &&
            !DeltaDrawingExporter->applyParameters(args.value("changes").toObject().toVariantMap(), &error))
            return failure(error);
        if (name == "get_drawing_settings" || name == "set_drawing_settings")
            return {{"event","drawing-settings"},{"settings",QJsonObject::fromVariantMap(DeltaDrawingExporter->parameters())}};
        if (name == "generate_drawing_program") {
            QString source;
            if (!DeltaDrawingExporter->generateProgram(&source,&error)) return failure(error);
            return {{"event","drawing-program"},{"source",source}};
        }
        const QFileInfo file(args.value("path").toString());
        if (!file.isAbsolute() || !file.isFile()) return failure("Expected an existing absolute drawing file.");
        const auto suffix = file.suffix().toLower();
        QString notice;
        if (suffix == "svg" || suffix == "dxf") {
            if (!DeltaDrawingExporter->importVectorFile(file.absoluteFilePath(),&error,&notice)) return failure(error);
        } else {
            const QStringList formats{"png","jpg","jpeg","bmp"};
            if (!formats.contains(suffix)) return failure("Unsupported drawing file type.");
            if (!DeltaDrawingExporter->loadImage(file.absoluteFilePath(),&error) ||
                !DeltaDrawingExporter->convertImage(&error)) return failure(error);
        }
        return {{"event","drawing-imported"},{"notice",notice}};
    }
    if (name == "get_vision_frame") {
        if (m_calibrationFrame.empty() || !m_cachedVisionFrameAge.isValid())
            return failure("No frame for this source yet. Start preview or load test media.");
        try {
            cv::Mat preview = m_calibrationFrame;
            const QSize original(preview.cols,preview.rows);
            if (qMax(original.width(),original.height()) > 960) {
                const auto size = original.scaled(960,960,Qt::KeepAspectRatio);
                cv::resize(m_calibrationFrame,preview,cv::Size(qMax(1,size.width()),qMax(1,size.height())),0,0,cv::INTER_AREA);
            }
            std::vector<uchar> bytes;
            if (!cv::imencode(".jpg",preview,bytes,{cv::IMWRITE_JPEG_QUALITY,80}))
                return failure("Could not encode the frame.");
            return {{"event","vision-frame"},{"source",detectorInput()},{"ageMs",m_cachedVisionFrameAge.elapsed()},
                {"rawWidth",original.width()},{"rawHeight",original.height()},{"width",preview.cols},{"height",preview.rows},
                {"jpeg",QString::fromLatin1(QByteArray::fromRawData(reinterpret_cast<const char*>(bytes.data()),bytes.size()).toBase64())}};
        } catch (const cv::Exception&) { return failure("Unsupported camera frame."); }
    }
    if (name == "set_scene_pose") {
        const CellPose pose{{args.value("x").toDouble(),args.value("y").toDouble(),args.value("z").toDouble(),
            args.value("roll").toDouble(),args.value("pitch").toDouble(),args.value("yaw").toDouble()}};
        if (!m_scene || !cameraEditsAllowed() || !m_pendingGScriptStarts.isEmpty() || !m_scene->applyDevicePose(device,pose))
            return failure("Unknown device, locked scene, unsaved pose or coordinates outside layout limits.");
        return {{"event","pose-applied"},{"device",device}};
    }
    if (name == "get_tracking") {
        auto* tracking = TrackingManagerInstance ? TrackingManagerInstance->Trackings.value(args.value("tracking").toInt()) : nullptr;
        if (!tracking) return failure("Unknown tracking list.");
        const auto objects = tracking->getTrackedObjectsCopy();
        const int offset = args.value("offset").toInt();
        QJsonArray page;
        for (const auto& o : objects.mid(offset,100)) {
            page.append(QJsonObject{{"uid",o.uid},{"type",o.type},{"label",o.label},{"x",o.center.x()},{"y",o.center.y()},
                {"z",o.center.z()},{"angle",o.angle},{"width",o.width},{"height",o.height},{"picked",o.isPicked},{"owner",o.claimOwner}});
        }
        QJsonObject result{{"event","tracking"},{"list",tracking->GetListName()},
            {"health",QJsonObject::fromVariantMap(tracking->RealtimeSnapshot())},{"total",objects.size()},{"objects",page}};
        if (offset < objects.size() - page.size()) result.insert("nextOffset",offset+page.size());
        return result;
    }
    if (name == "list_ports") {
        QJsonArray ports, cameras;
        for (const auto& p : QSerialPortInfo::availablePorts())
            ports.append(QJsonObject{{"port",p.portName()},{"path",p.systemLocation()},{"description",p.description()}});
        for (const auto& c : usbInputs())
            cameras.append(QJsonObject{{"name",c.name},{"identity",UsbCameraDiscovery::identityKey(c.nativeId)}});
        return {{"event","ports"},{"serial",ports},{"usbCameras",cameras}};
    }
    if (name == "manage_usb_camera") {
        const auto action = args.value("action").toString();
        auto camera = args.value("camera").toString();
        if (!cameraEditsAllowed() || m_detectorTracking || !m_pendingGScriptStarts.isEmpty() || isCameraOpenPending)
            return failure("Camera configuration is busy.");
        if (action == "register") {
            QString id;
            for (const auto& c : usbInputs()) {
                if (UsbCameraDiscovery::identityKey(c.nativeId) != camera) continue;
                id = CellScene::rememberCamera(ProjectName,"webcam:" + camera,c.name,true);
                break;
            }
            if (id.isEmpty()) return failure("No USB camera has this identity. Refresh list_ports.");
            camera = id;
            refreshDeviceInventory();
            selectFirstCameraIfUnset(id);
        } else {
            const auto identity = CellScene::cameraIdentity(ProjectName,camera);
            if (!identity.startsWith("webcam:") && !identity.startsWith("webcam-index:"))
                return failure("Unknown USB camera.");
            if (action == "remove") {
                const auto error = removeInventoryDevice(camera);
                if (!error.isEmpty()) return failure(error);
            } else if (action == "disconnect") {
                if (camera == m_liveVisionCamera) disconnectLocalCamera();
            } else if (action == "connect" && m_liveVisionCamera != camera) {
#ifdef Q_OS_WIN
                if (!m_liveVisionCamera.isEmpty() || !identity.startsWith("webcam:"))
                    return failure("Disconnect the active camera and register a USB identity from list_ports.");
                const auto& vars = VariableManager::instance();
                const int w = vars.getVarScoped(ProjectName,camera + ".Capture.Width",0).toInt();
                const int h = vars.getVarScoped(ProjectName,camera + ".Capture.Height",0).toInt();
                m_pendingCameraDevice = camera;
                isCameraOpenPending = true;
                const int seq = ++cameraOpenRequestId;
                CameraOpenTimeoutTimer.start(8000);
                QMetaObject::invokeMethod(CameraInstance,[cam=CameraInstance, identity, w, h, seq] {
                    cam->OpenVerifiedUsbCamera(-1,cv::CAP_MSMF,identity.mid(7),w,h,seq);
                },Qt::QueuedConnection);
#else
                return failure("Identity-verified USB connection is currently available on Windows.");
#endif
            }
        }
        return {{"event","camera-requested"},{"camera",camera},{"action",action}};
    }
    if (name == "open_vision_media") {
        const QFileInfo file(args.value("path").toString());
        const QStringList types{"png","jpg","jpeg","bmp","avi","mp4"};
        if (!file.isAbsolute() || !file.isFile() || !types.contains(file.suffix().toLower()))
            return failure("Provide an existing absolute image/video file path.");
        if (m_detectorTracking || !m_pendingGScriptStarts.isEmpty() || !loadVisionMedia({file.absoluteFilePath()}))
            return failure("Select source 'media', stop tracking and check the file is readable.");
        return state();
    }
    if (name == "set_vision_mode" || name == "set_vision_source") {
        if (!cameraEditsAllowed() || !m_pendingGScriptStarts.isEmpty())
            return failure("Vision configuration is in use.");
        if (name == "set_vision_source") {
            if (!selectDetectorSource(args.value("source").toString()))
                return failure("Unknown source or tracking is active.");
        } else {
            const auto mode = args.value("mode").toString();
            if (mode == "tracking") {
                if (!m_detectorTracking) startDetectorTracking(true);
                if (!m_detectorTracking) return failure("Tracking needs a live source, valid mapping and a tracking target.");
            } else {
                StartContinuousCapture(mode == "preview");
                if (mode == "preview" && !CameraTimer.isActive()) return failure("No source is ready for preview.");
            }
        }
        return state();
    }
    if (name == "manage_device") {
        const auto action = args.value("action").toString();
        static const QRegularExpression serialId(QStringLiteral("^(robot|conveyor|encoder|slider|device)([0-9]|1[0-9])$"));
        if (!serialId.match(device).hasMatch()) return failure("Expected a serial inventory ID (slot 0-19).");
        if (action != "connect" && (args.contains("address") || args.contains("baudrate")))
            return failure("address and baudrate are only valid for connect.");
        if (!cameraEditsAllowed() || !m_pendingGScriptStarts.isEmpty() || m_detectorTracking ||
            m_localJogDevice == device || (m_remoteControl && m_remoteControl->ownsJog(device)) ||
            (m_deviceCommandBroker && m_deviceCommandBroker->pendingCommandCount(device)))
            return failure("Device configuration is in use.");
        if (action == "add") {
            addInventoryDevice(device);
        } else if (action == "remove") {
            const auto error = removeInventoryDevice(device);
            if (!error.isEmpty()) return failure(error);
        } else {
            if (!m_inventoryIds.contains(device)) return failure("Device is not in the project inventory.");
            if (m_openingInventoryDevices.contains(device)) return failure("A connection attempt is pending.");
            const bool open = action == "connect";
            if (open && !args.contains("address")) return failure("Supply the connection address.");
            if (open && m_onlineDevices.contains(device)) return failure("Already connected. Disconnect before changing address.");
            if (open || m_onlineDevices.contains(device))
                emit ChangeDeviceState(device, open, args.value("address").toString(), args.value("baudrate").toInt(savedSerialBaudrate(device)));
        }
        return {{"event","device-requested"},{"device",device},{"action",action}};
    }
    if (name == "get_devices" || name == "send_device_command" || name == "get_command_status") {
        if (!m_remoteControl) return failure("Project control service is unavailable.");
        QJsonObject request;
        if (name == "get_devices") request = {{"op","status"}};
        else if (name == "get_command_status") request = {{"op","command.status"},{"commandId",args.value("commandId")}};
        else request = {{"op","device.command"},{"device",device},{"command",args.value("gcode")},{"id",args.value("commandId")}};
        const auto reply = m_remoteControl->handle(request);
        if (!reply.value("ok").toBool()) return failure(reply.value("error").toObject().value("message").toString());
        auto out = reply.value("result").toObject();
        out.insert("event",name);
        if (name == "get_devices") {
            out.insert("connecting",QJsonArray::fromStringList(m_openingInventoryDevices.values()));
            out.insert("cameras",state().value("cameras"));
        }
        return out;
    }
    if (name == "get_program" || name == "stop_worker" || name == "edit_program" || name == "save_program") {
        const int worker = args.value("thread").toInt(-1);
        if (worker < 0 || worker >= GcodeScripts.size()) return failure("Unknown worker.");
        if (name == "stop_worker") {
            QString error;
            if (!pluginStopGScript(worker,&error)) return failure(error);
            return {{"event","stop-requested"},{"thread",worker}};
        }
        auto* script = GcodeScripts.at(worker);
        auto source = programTextForWorker(worker);
        auto path = script->GetProgramPath();
        const auto revision = [&] {
            return QString::fromLatin1(QCryptographicHash::hash(path.toUtf8() + '\0' + source.toUtf8(),
                QCryptographicHash::Sha256).toHex());
        };
        if (name != "get_program") {
            if (!canEditProgramWorker(worker) || revision() != args.value("revision").toString())
                return failure("Worker busy or draft changed. Read get_program again.");
            if (name == "edit_program") {
                auto text = args.value("source").toString();
                if (text.toUtf8().size() > CliProtocol::MaxMessageBytes/2) return failure("Draft exceeds 2 MiB.");
                if (worker == m_editorProgramWorker)
                    m_programCodePage->ui->pteGcodeArea->setPlainText(text);
                else {
                    if (!m_programDrafts.contains(worker))
                        m_programDrafts.insert(worker,{source,source,QFileInfo(path).fileName(),0,0});
                    m_programDrafts[worker].text = text;
                }
                source = programTextForWorker(worker);
            } else {
                const bool newFile = args.contains("path");
                const QFileInfo target(newFile ? args.value("path").toString() : path);
                const QStringList formats{"gcode","gscript","dtgc","nc"};
                if (!target.isAbsolute() || !formats.contains(target.suffix().toLower()))
                    return failure("Supply a new absolute G-Script program path.");
                const auto bytes = source.toUtf8();
                if (newFile) {
                    QFile file(target.absoluteFilePath());
                    if (!file.open(QIODevice::NewOnly | QIODevice::WriteOnly)) return failure(file.errorString());
                    if (file.write(bytes) != bytes.size() || !file.flush()) {
                        const auto reason = file.errorString();
                        file.remove();
                        return failure(reason);
                    }
                } else {
                    QSaveFile file(target.absoluteFilePath());
                    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
                        return failure(file.errorString());
                }
                path = target.absoluteFilePath();
                script->SetGcodeScript(source);
                script->SetProgramPath(path);
                ProgramStartPage::rememberFile(ProjectName, path, worker);
                if (worker == m_editorProgramWorker) {
                    m_programCodePage->ui->twGcodeEditor->setTabText(0,target.fileName());
                    markGcodeEditorClean();
                } else {
                    m_programDrafts[worker] = {source,source,target.fileName(),0,0};
                }
            }
        }
        QJsonObject out{{"event","program"},{"thread",worker},{"path",path},{"revision",revision()},
                        {"dirty",unsavedProgramWorkers().contains(worker)}};
        if (name == "get_program") out.insert("source",source);
        return out;
    }
    if (name == "add_worker") {
        if (GcodeScripts.size() >= 32) return failure("Worker limit reached.");
        AddScriptThread();
        return {{"event","worker-added"},{"thread",GcodeScripts.size()-1}};
    }
    auto& vars = VariableManager::instance();
    if (name == "list_variables") {
        const auto keys = vars.keys(VariableManager::scopedKey(ProjectName, args.value("prefix").toString()));
        const int offset = args.value("offset").toInt();
        QJsonArray page;
        for (const auto& key : keys.mid(offset,100))
            page.append(key.mid(ProjectName.size()+1));
        QJsonObject out{{"event","variables"},{"keys",page}};
        if (offset < keys.size() - page.size()) out.insert("nextOffset",offset + page.size());
        return out;
    }
    const auto key = args.value("key").toString();
    if (name == "set_numeric_variable") {
        const auto old = vars.getPersistentVarScoped(ProjectName,key);
        const int type = old.userType();
        bool numeric = false;
        const double current = old.toDouble(&numeric);
        if (!numeric || (type != QMetaType::Double && type != QMetaType::Float && type != QMetaType::Int &&
                         type != QMetaType::QString && type != QMetaType::UInt) ||
            current != args.value("expected").toDouble())
            return failure("Variable is not a persistent numeric value or the expected value is stale.");
        QVariant replacement = args.value("value").toDouble();
        if (!replacement.convert(old.metaType()) || replacement.toDouble() != args.value("value").toDouble())
            return failure("Value cannot be represented by this variable type.");
        if (!vars.compareAndSetPersistentVarScoped(ProjectName,key,old,replacement))
            return failure("Variable changed before update.");
    } else if (name != "get_variable") {
        return failure("Unsupported project operation.");
    }
    const auto value = vars.getVarScoped(ProjectName,key);
    if (!value.isValid()) return failure("Variable does not exist.");
    const auto json = variableJson(value);
    if (json.isNull()) return failure("Variable is not representable as JSON.");
    return {{"event","variable"},{"key",key},{"type",value.typeName()},{"value",json}};
}

bool RobotWindow::hasActiveProjectWork() const
{
    if (!m_openingInventoryDevices.isEmpty() || !m_pendingGScriptStarts.isEmpty() ||
        (m_cellSupervisor && !m_cellSupervisor->activeOwners().isEmpty()) ||
        (m_deviceCommandBroker && m_deviceCommandBroker->pendingCommandCount() != 0))
        return true;
    for (auto* worker : GcodeScripts)
        if (worker && worker->IsRunning()) return true;
    return false;
}

bool RobotWindow::canRestartForUpdate() const
{
    return m_onlineDevices.isEmpty() && !hasActiveProjectWork();
}
