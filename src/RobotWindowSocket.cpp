// Socket API UI/controller adapter; network and replay state stay in SocketControlApi.
#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include "SocketControlApi.h"
#include "MultiCameraVisionWorkspace.h"
#include "VisionScriptBridge.h"
#include "GScriptAnalyzer.h"
#include "UiTheme.h"
#include <QtWidgets>
#include <cmath>
#include <functional>
#include <QCryptographicHash>
#include <QNetworkInterface>

namespace {
QJsonValue jsonValue(const QVariant& value)
{
    const int type=value.metaType().id();
    if(type==qMetaTypeId<QVector3D>()) {const auto p=value.value<QVector3D>();return QJsonArray{p.x(),p.y(),p.z()};}
    if(type==qMetaTypeId<QPointF>()) {const auto p=value.toPointF();return QJsonArray{p.x(),p.y()};}
    if(type==qMetaTypeId<QRectF>()) {const auto r=value.toRectF();return QJsonArray{r.x(),r.y(),r.width(),r.height()};}
    if(type==qMetaTypeId<QPolygonF>()) {QJsonArray points;for(const auto& p:value.value<QPolygonF>())points.append(QJsonArray{p.x(),p.y()});return points;}
    if(type==qMetaTypeId<QMatrix>()) {const auto m=value.value<QMatrix>();return QJsonArray{m.m11(),m.m12(),m.m21(),m.m22(),m.dx(),m.dy()};}
    if(type==qMetaTypeId<QTransform>()) {const auto m=value.value<QTransform>();return QJsonArray{m.m11(),m.m12(),m.m13(),m.m21(),m.m22(),m.m23(),m.m31(),m.m32(),m.m33()};}
    if(type==QMetaType::LongLong && (value.toLongLong()>9007199254740991LL || value.toLongLong()<-9007199254740991LL))return value.toString();
    if(type==QMetaType::ULongLong && value.toULongLong()>9007199254740991ULL)return value.toString();
    if(type==QMetaType::QByteArray)return QJsonObject{{"encoding","base64"},{"data",QString::fromLatin1(value.toByteArray().toBase64())}};
    if(type==QMetaType::QVariantMap || type==QMetaType::QVariantHash) {QJsonObject object;const auto map=value.toMap();for(auto it=map.begin();it!=map.end();++it)object[it.key()]=jsonValue(it.value());return object;}
    if(type==QMetaType::QVariantList) {QJsonArray list;for(const auto& item:value.toList())list.append(jsonValue(item));return list;}
    return QJsonValue::fromVariant(value);
}
QString revision(const QJsonArray& programs)
{
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(programs).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
}
bool integer(const QJsonValue& value, int minimum, int maximum, int* output)
{
    const double number = value.toDouble(-1);
    if (!value.isDouble() || !std::isfinite(number) || number < minimum || number > maximum || std::floor(number) != number) return false;
    *output = int(number); return true;
}
bool externalKey(const QString& key)
{
    return QRegularExpression("^External\\.[A-Za-z_][A-Za-z0-9_]*(\\.[A-Za-z_][A-Za-z0-9_]*)*$").match(key).hasMatch() && key.size() <= 128;
}
class SocketCommand final : public QObject {
public:
    SocketCommand(QObject* parent, DeviceCommandBroker* broker, SocketControlApi* api,
                  QString ticket, QString session, QString device, QString command, int timeout,
                  std::function<void(QJsonObject,QString,QString)> completion, std::function<void()> stop)
        : QObject(parent), m_broker(broker), m_owner(session + "/" + ticket), m_device(device), m_complete(std::move(completion))
    {
        connect(broker, &DeviceCommandBroker::ResponseForOwner, this,
            [this](QString owner, QString device, QString response, quint64 request) {
                if (owner != m_owner) return;
                const bool error = response.contains("error", Qt::CaseInsensitive) || response.startsWith("Unknown:", Qt::CaseInsensitive) || response.startsWith("Delta:Stop", Qt::CaseInsensitive) || response.startsWith("Delta:EStop", Qt::CaseInsensitive);
                finish({{"device", device}, {"response", response}, {"request", QString::number(request)}}, error ? "device_error" : QString(), error ? response : QString());
            });
        connect(broker, &DeviceCommandBroker::CommandRejected, this,
            [this](QString owner, QString, QString, QString reason) { if (owner == m_owner) finish({}, "rejected", reason); });
        connect(broker, &DeviceCommandBroker::CommandTimedOut, this,
            [this](quint64, QString owner, QString, QString) { if (owner == m_owner) finish({}, "device_timeout", "Device timed out. Check state before retrying."); });
        connect(api, &SocketControlApi::cancelled, this, [this,session,stop](QString owner) {
            if (owner != session || m_done) return;
            m_done = true; m_broker->CancelOwner(m_owner, "Socket disconnected");
            m_broker->releaseManualControl(m_owner,m_device); stop(); deleteLater();
        });
        if (!broker->acquireManualControl(m_owner,device)) { finish({}, "busy", "Device is busy or the cell is not Ready."); return; }
        if (!broker->Submit(m_owner, device, command, DeviceCommandBroker::Origin::Remote, true, timeout))
            finish({}, "rejected", "Command rejected by the cell controller.");
    }
private:
    void finish(QJsonObject result, QString code, QString message) {
        if (m_done) return;
        m_done = true; m_broker->releaseManualControl(m_owner,m_device);
        m_complete(result,code,message); deleteLater();
    }
    DeviceCommandBroker* m_broker;
    QString m_owner,m_device;
    bool m_done = false;
    std::function<void(QJsonObject,QString,QString)> m_complete;
};
}

void RobotWindow::InitSocketApi()
{
    auto* api = ConnectionManager->socketApi();
    const QPointer<SocketControlApi> guard(api);
    connect(api, &SocketControlApi::requested, this, &RobotWindow::handleSocketRequest);
    connect(ui->label_161, &QToolButton::clicked, this, &RobotWindow::showSocketAccess);
    connect(ConnectionManager, &SocketConnectionManager::socketAccessChanged, this, [this](QString error) {
        if (m_shutdownStarted) return;
        if (!error.isEmpty()) QMessageBox::warning(this,tr("Socket"),error);
        const auto endpoint = ConnectionManager->endpoint();
        const auto host = endpoint.host.contains(':') ? "["+endpoint.host+"]" : endpoint.host;
        ui->lbVisionEndpoint->setText(endpoint.visionPort ? host+":"+QString::number(endpoint.visionPort) : tr("Unavailable"));
        ui->tbCopyVisionEndpoint->setEnabled(endpoint.visionPort != 0);
        ui->lbVisionEndpoint->setToolTip(tr("External TCP socket: %1").arg(ui->lbVisionEndpoint->text()));
        showSocketAccess();
    });
    auto publish = [this,guard](QString topic,QJsonObject data) {
        if (!guard || m_shutdownStarted) return;
        QMetaObject::invokeMethod(guard,[guard,topic,data] { if(guard) guard->publish(topic,data); },Qt::QueuedConnection);
    };
    auto* timer = new QTimer(this); timer->setInterval(500);
    connect(timer,&QTimer::timeout,this,[this,guard,publish] { if(!m_shutdownStarted && guard && guard->hasStateSubscribers())publish("state",webControlState()); }); timer->start();
    connect(&VariableManager::instance(), &VariableManager::varUpdated, this, [this,publish](QString key,QVariant value) {
        const auto prefix = VariableManager::scopedKey(ProjectName,QString()) + ".";
        if(key.startsWith(prefix))publish("variables",{{"key",key.mid(prefix.size())},{"value",jsonValue(value)}});
    });
    connect(&VariableManager::instance(), &VariableManager::varsUpdated, this, [this,publish](QHash<QString,QVariant> values) {
        const auto prefix = VariableManager::scopedKey(ProjectName,QString()) + ".";
        QJsonObject changed;
        for(auto it=values.cbegin();it!=values.cend();++it)if(it.key().startsWith(prefix))changed[it.key().mid(prefix.size())]=jsonValue(it.value());
        if(!changed.isEmpty())publish("variables",{{"values",changed}});
    });
    connect(&VariableManager::instance(),&VariableManager::varsRemoved,this,[this,publish](QStringList keys) {
        const auto prefix=VariableManager::scopedKey(ProjectName,QString())+".";QJsonArray removed;
        for(const auto& key:keys)if(key.startsWith(prefix))removed.append(key.mid(prefix.size()));
        if(!removed.isEmpty())publish("variables",{{"removed",removed}});
    });
    connect(m_deviceCommandBroker,&DeviceCommandBroker::CommandDispatched,this,[publish](quint64 id,QString owner,QString device,QString command,DeviceCommandBroker::Origin) {
        publish("device",{{"phase","dispatched"},{"request",QString::number(id)},{"owner",owner},{"device",device},{"command",command}});
    });
    connect(m_deviceCommandBroker,&DeviceCommandBroker::ResponseForOwner,this,[publish](QString owner,QString device,QString response,quint64 id) {
        publish("device",{{"phase","response"},{"request",QString::number(id)},{"owner",owner},{"device",device},{"response",response}});
    });
    connect(m_cellSupervisor,&CellSupervisor::StateChanged,this,[publish](CellSupervisor::State,QString state,QString reason) { publish("program",{{"state",state},{"reason",reason}}); });
    if (m_multiCameraVision) {
        auto refresh=[this,guard]{if(!guard || m_shutdownStarted)return;auto access=guard->access();auto endpoint=ConnectionManager->endpoint();access["host"]=endpoint.host;access["port"]=endpoint.visionPort;m_multiCameraVision->setExternalAccess(access);};
        refresh();connect(api,&SocketControlApi::accessChanged,this,refresh);
        connect(api,&SocketControlApi::cancelled,m_multiCameraVision,&MultiCameraVisionWorkspace::cancelExternalOwner);
        auto* bridge = m_multiCameraVision->scriptBridge();
        connect(api,&SocketControlApi::cancelled,bridge,&VisionScriptBridge::cancelOwner);
        connect(bridge,&VisionScriptBridge::cycleEvent,this,[publish](QJsonObject record) { publish("vision",record); });
    }
}

void RobotWindow::handleSocketRequest(QString ticket,QString owner,QString method,QJsonObject params,qint64 deadline,quint64 generation)
{
    if(m_shutdownStarted)return;
    const QPointer<SocketControlApi> api(ConnectionManager->socketApi());
    auto reply = [api,ticket](QJsonObject result,QString code={},QString message={}) {
        if(api)QMetaObject::invokeMethod(api,[api,ticket,result,code,message] {if(api)api->finish(ticket,result,code,message);},Qt::QueuedConnection);
    };
    auto reject = [reply](QString message,QString code="invalid_params") {reply({},code,message);};
    if(!api || !api->active(ticket) || generation!=api->generation() || WebControlServer::monotonicMs()>deadline) {reject("Access changed or dispatch expired. Check state before retrying.","expired");return;}
    auto& variables = VariableManager::instance();
    if(method=="cell.state") {reply(webControlState());return;}
    if(method=="cell.stop") {stopCustomerCell();reply({{"requested",true}});return;}
    if(method=="cell.acknowledge") {
        if(!params["confirmed"].isBool() || !params["confirmed"].toBool()) {reject("Confirm the machine, gripper and objects are safe.");return;}
        QString error; if(!resetCellFault(true,&error))reject(error,"rejected");else reply({{"state",cellStateName()}});return;
    }
    if(method=="devices.list" || method=="devices.command") {
        QJsonArray devices;
        auto append = [&devices](const auto& list,QString type) { for(int i=0;i<list.size();++i)devices.append(QJsonObject{{"id",type+QString::number(i)},{"type",type},{"connected",list[i]->IsOpen()}}); };
        append(DeviceManagerInstance->Robots,"robot");append(DeviceManagerInstance->Conveyors,"conveyor");append(DeviceManagerInstance->Encoders,"encoder");append(DeviceManagerInstance->Sliders,"slider");append(DeviceManagerInstance->Devices,"device");
        if(auto sim=DeviceManagerInstance->simulation()){
            const auto connected=sim->snapshot()["connected"].toArray();
            for(auto value=devices.begin();value!=devices.end();++value){
                auto d=value->toObject();
                if(sim->customScene())d["connected"]=connected.contains(d["id"]);
                else if(d["id"]=="robot0")d["connected"]=true;
                *value=d;
            }
        }
        if(method=="devices.list") {reply({{"devices",devices}});return;}
        const auto device=params["device"].toString(), command=params["command"].toString().trimmed();
        bool connected=false;for(const auto& value:devices)if(value.toObject()["id"]==device)connected=value.toObject()["connected"].toBool();
        int timeout=3000;
        if(m_cellController->hasPendingStarts() || customerStatus()["runningPrograms"].toInt()>0){reject("Automation owns the cell.","busy");return;}
        if(!connected){reject("Device is unknown or disconnected.","unavailable");return;}
        if(command.isEmpty() || command.size()>DeviceCommandBroker::MaxCommandLength || command.contains('\n') || command.contains('\r') || command.contains(QChar(0)) || (params.contains("timeoutMs") && !integer(params["timeoutMs"],100,120000,&timeout))) {reject("Supply one command line and timeoutMs between 100 and 120000.");return;}
        new SocketCommand(this,m_deviceCommandBroker,api,ticket,owner,device,command,timeout,reply,[this] {if(!m_shutdownStarted)stopCustomerCell();});return;
    }
    const auto readRevision = [](const QJsonValue& value, quint64& revision) {
        const auto token = value.toString();
        bool valid;
        revision = token.toULongLong(&valid);
        return valid && QString::number(revision) == token;
    };
    if(method=="variables.setBatch") {
        const auto values=params["values"].toObject();
        if(!params["values"].isObject() || values.isEmpty() || values.size()>100 || (params.contains("persistent") && !params["persistent"].isBool())) {reject("Supply 1–100 External values and a boolean persistent flag.");return;}
        QHash<QString,QVariant> batch;
        for(auto it=values.begin();it!=values.end();++it) {
            if(!externalKey(it.key()) || it.value().isNull()) {reject("Batch keys must use External. and contain non-null values.","protected_key");return;}
            batch[it.key()]=it.value().toVariant();
        }
        const auto lifetime = params["persistent"].toBool() ? VariableManager::Persistence::Persistent
                                                            : VariableManager::Persistence::Runtime;
        if (params.contains("revisions")) {
            const auto revisions = params["revisions"].toObject();
            if (revisions.size() != batch.size()) { reject("Supply one revision per value."); return; }
            QHash<QString, quint64> expected;
            for (auto it = batch.cbegin(); it != batch.cend(); ++it) {
                quint64 revision;
                if (!readRevision(revisions[it.key()], revision)) { reject("Use revisions returned by variables.get."); return; }
                expected.insert(it.key(), revision);
            }
            if (!variables.writeBatchIfRevisions(ProjectName, batch, expected, lifetime)) {
                reject("A variable changed. Read the values again before writing.", "conflict"); return;
            }
        } else {
            variables.updateTypedBatchScoped(ProjectName, batch, lifetime);
        }
        reply({{"updated",batch.size()}});return;
    }
    if(method.startsWith("variables.")) {
        const auto key=params["key"].toString();
        if(method=="variables.list") {
            const auto prefix=params["prefix"].toString();int offset=0,limit=100;
            if(prefix.size()>128 || (params.contains("offset") && !integer(params["offset"],0,1000000,&offset)) || (params.contains("limit") && !integer(params["limit"],1,1000,&limit))) {reject("Use a prefix, nonnegative offset and limit 1–1000.");return;}
            auto keys=variables.keys(ProjectName);keys.sort();QJsonArray output;int count=0;
            const auto scopePrefix=VariableManager::scopedKey(ProjectName,QString())+".";
            for(const auto& full:keys) {
                const auto relative=full.startsWith(scopePrefix)?full.mid(scopePrefix.size()):full;
                if(!relative.startsWith(prefix))continue;
                if(count>=offset && output.size()<limit)output.append(relative);++count;
            }
            reply({{"keys",output},{"total",count},{"offset",offset}});return;
        }
        if(key.isEmpty() || key.size()>128 || key.contains('#') || key.startsWith('.') || key.contains("..")) {reject("Use a cell-relative variable key without #.");return;}
        if(method=="variables.get") {
            const auto entry = variables.readVersioned(ProjectName, key);
            const auto value = entry.revision ? entry.value : variables.getVarScoped(ProjectName, key);
            reply({{"key",key},{"exists",entry.revision != 0},
                {"type",QString::fromLatin1(value.typeName()?value.typeName():"null")},{"value",jsonValue(value)},
                {"revision",QString::number(entry.revision)}});return;
        }
        if(!externalKey(key)) {reject("Remote writes use the External. namespace. Configure devices and calibration on the desktop.","protected_key");return;}
        if (method == "variables.remove") {
            if (params.contains("revision")) {
                quint64 revision;
                if (!readRevision(params["revision"], revision) || !revision) {
                    reject("Use the revision of an existing variable."); return;
                }
                if (!variables.removeIfRevision(VariableManager::scopedKey(ProjectName, key), revision)) {
                    reject("Variable changed. Read it again before removing.", "conflict"); return;
                }
            } else {
                variables.removeVarScoped(ProjectName, key);
            }
            reply({{"removed", true}}); return;
        }
        if (method == "variables.add") {
            if (!params["delta"].isDouble()) { reject("Supply a numeric delta."); return; }
            if (!variables.addNumberScoped(ProjectName, key, params["delta"].toDouble())) {
                reject("Initialize a numeric variable and keep its value within the supported range."); return;
            }
            reply({{"key", key}}); return;
        }
        if(!params.contains("value") || params["value"].isNull()) {reject("Supply a non-null JSON value.");return;}
        if(method=="variables.compareExchange") {
            if(!params.contains("expected")){reject("Supply expected and value.");return;}
            const bool changed=variables.compareExchangeScoped(ProjectName,key,params["expected"].toVariant(),params["value"].toVariant());
            reply({{"changed",changed},{"value",jsonValue(variables.getVarScoped(ProjectName,key))}});return;
        }
        if(method=="variables.set") {
            if(params.contains("persistent") && !params["persistent"].isBool()){reject("persistent must be a boolean.");return;}
            const auto lifetime = params["persistent"].toBool() ? VariableManager::Persistence::Persistent
                                                                : VariableManager::Persistence::Runtime;
            if (params.contains("revision")) {
                quint64 expected;
                if (!readRevision(params["revision"], expected)) { reject("Use the revision returned by variables.get."); return; }
                if (!variables.writeIfRevision(ProjectName, key, expected, params["value"].toVariant(), lifetime)) {
                    reject("Variable changed. Read it again before writing.", "conflict"); return;
                }
            } else {
                variables.updateTypedVarScoped(ProjectName, key, params["value"].toVariant(), lifetime);
            }
            reply({{"key",key},{"value",params["value"]}});return;
        }
    }
    if(method.startsWith("programs.")) {
        auto programs=programSnapshot();const auto currentRevision=revision(programs);
        if(method=="programs.list") {reply({{"programs",customerStatus()["programs"]},{"revision",currentRevision},{"saved",webControlState()["programsSaved"]}});return;}
        if(method=="programs.start") {
            if(params["revision"].toString()!=currentRevision){reject("Program revision changed. Read programs.list again.","conflict");return;}
            const auto selected=params["indices"].toArray();QList<int> indices;
            if(selected.isEmpty() || selected.size()>64){reject("Supply program indices.");return;}
            for(const auto& value:selected) {int i;if(!integer(value,0,programs.size()-1,&i) || indices.contains(i)){reject("Invalid or duplicate program index.");return;}indices.append(i);}
            QString error;if(!startCustomerPrograms(indices,&error))reject(error,"rejected");else reply({{"requested",true},{"revision",currentRevision}});return;
        }
        if(method=="programs.validate") {
            QString source;
            if(params["source"].isString())source=params["source"].toString();
            else {int index;if(!integer(params["index"],0,programs.size()-1,&index)){reject("Supply source or an existing index.");return;}source=programs[index].toObject()["source"].toString();}
            if(source.size()>262144){reject("Source exceeds 256 KiB.");return;}
            const auto analysis=GScriptAnalyzer::analyze(source);QJsonArray diagnostics;
            for(const auto& d:analysis.diagnostics)diagnostics.append(QJsonObject{{"severity",d.severityName()},{"line",d.line},{"column",d.column},{"code",d.code},{"message",d.message},{"hint",d.hint}});
            reply({{"valid",!analysis.hasErrors()},{"diagnostics",diagnostics},{"executableLines",analysis.executableLineCount}});return;
        }
        int index=programs.size();
        if(method=="programs.create") {
            if(programs.size()>=64){reject("Program limit reached (64).");return;}
        } else if(!integer(params["index"],0,programs.size()-1,&index)){reject("Select an existing program index.");return;}
        if(method=="programs.get") {auto program=programs[index].toObject();program["index"]=index;program["revision"]=currentRevision;reply(program);return;}
        if(method=="programs.set" || method=="programs.create") {
            if(m_cellController->hasPendingStarts() || customerStatus()["runningPrograms"].toInt()>0 || m_deviceCommandBroker->pendingCommandCount()>0 || m_webManualRequests){reject("Stop programs and wait for pending commands before editing.","busy");return;}
            if(params["revision"].toString()!=currentRevision){reject("Program revision changed. Read programs.list again.","conflict");return;}
            const auto source=params["source"].toString();
            if(!params["source"].isString() || source.size()>262144){reject("Supply source up to 256 KiB.");return;}
            auto program=method=="programs.create" ? QJsonObject{{"name","program"+QString::number(index)}} : programs[index].toObject();program["source"]=source;program["path"]="";
            if(params.contains("name")) {const auto name=params["name"].toString().trimmed();if(name.isEmpty() || name.size()>96){reject("Use a program name of 1–96 characters.");return;}program["name"]=name;}
            if(method=="programs.create")programs.append(program);else programs[index]=program;restorePrograms(programs);
            variables.updateVarScoped(ProjectName,"Programs.Sources",programs.toVariantList());
            QString error;if(!variables.saveNow(&error)){reject("Program updated in memory; saving failed: "+error,"storage_error");return;}
            reply({{"index",index},{"revision",revision(programSnapshot())},{"saved",true}});return;
        }
    }
    if(method.startsWith("vision.external.")) {
        if(!m_multiCameraVision){reject("Object Detector is unavailable.","unavailable");return;}
        QString error;auto result=m_multiCameraVision->externalRequest(owner,method.mid(QString("vision.external.").size()),params,&error);
        if(!error.isEmpty())reject(error,"vision_error");else reply(result);return;
    }
    if(method=="vision.status" || method=="vision.request") {
        if(!m_multiCameraVision){reject("Object Detector is unavailable.","unavailable");return;}
        auto* bridge=m_multiCameraVision->scriptBridge();
        if(method=="vision.status") {reply({{"cameras",bridge->readiness()},{"pockets",bridge->pocketReadiness()}});return;}
        const auto action=params["action"].toString().toLower(),camera=params["camera"].toString();
        const QStringList actions={"visionread","visionobject","visionwait","visionstart","visionstop","visionclaim","visionpick","visionrefresh","visioncomplete","visionrelease","visionconveyor","visionqueue","visionqueuereset","visionrobotframe","pocketsetup","pocketarm","pocketframe","pocketclaim","pocketrefresh","pocketcomplete","pocketrelease","pocketclear","pocketstatus"};
        if(!actions.contains(action) || camera.isEmpty() || camera.size()>128 || (params.contains("arguments") && !params["arguments"].isObject())) {reject("Supply a supported vision/pocket action, camera ID and object arguments.");return;}
        auto args=params["arguments"].toObject().toVariantMap();
        if(action=="visionwait") {int timeout=1000;if(args.contains("timeoutMs") && !integer(QJsonValue::fromVariant(args["timeoutMs"]),1,60000,&timeout)){reject("timeoutMs must be 1–60000.");return;}args["timeoutMs"]=timeout;}
        const quint64 id=++m_socketVisionSequence;
        auto* pending=new QObject(this);
        connect(bridge,&VisionScriptBridge::replied,pending,[pending,id,owner,reply](quint64 request,QString requester,QVariantMap result,QString error) {
            if(request!=id || requester!=owner)return;reply(QJsonObject::fromVariantMap(result),error.isEmpty()?QString():"vision_error",error);pending->deleteLater();
        });
        connect(api,&SocketControlApi::cancelled,pending,[pending,owner](QString requester){if(requester==owner)pending->deleteLater();});
        bridge->request(id,owner,action,camera,args);return;
    }
    reject("Unknown method.","unknown_method");
}

void RobotWindow::showSocketAccess()
{
    if(m_shutdownStarted)return;
    if(!m_socketAccessDialog) {
        auto* dialog=new QDialog(this);m_socketAccessDialog=dialog;dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setObjectName("socketAccessDialog");dialog->setWindowTitle(tr("Socket"));dialog->resize(470,280);
        auto* layout=new QVBoxLayout(dialog);auto* form=new QFormLayout;layout->addLayout(form);
        auto* address=new QLineEdit(dialog);address->setObjectName("socketAddress");address->setReadOnly(true);form->addRow(tr("Address"),address);
        auto* lan=new QCheckBox(tr("LAN access"),dialog);lan->setObjectName("socketLan");lan->setToolTip(tr("Listen on this computer's active network address. Use a trusted private network. DXS1 requires the access key; legacy vision clients use DXV1."));form->addRow(lan);
        auto* network=new QComboBox(dialog);network->setObjectName("socketNetwork");network->setAccessibleName(tr("Computer network address"));network->setToolTip(tr("Choose the interface reachable from the external application."));
        for(const auto& interface:QNetworkInterface::allInterfaces()) {
            if(!interface.flags().testFlag(QNetworkInterface::IsUp) || interface.flags().testFlag(QNetworkInterface::IsLoopBack))continue;
            for(const auto& entry:interface.addressEntries())if(entry.ip().protocol()==QAbstractSocket::IPv4Protocol)network->addItem(interface.humanReadableName()+" · "+entry.ip().toString(),entry.ip().toString());
        }
        form->addRow(tr("Network"),network);network->setEnabled(lan->isChecked());connect(lan,&QCheckBox::toggled,network,&QComboBox::setEnabled);
        auto* mode=new QComboBox(dialog);mode->setObjectName("socketMode");mode->addItem(tr("Read only"),"read");mode->addItem(tr("Read / Write"),"write");mode->addItem(tr("Full control"),"control");mode->setToolTip(tr("Read: status and telemetry. Write: External variables and saved programs. Full control: device commands, job operation, vision claims and conveyor pocket planning. Resets to Read only on restart."));form->addRow(tr("Access"),mode);
        auto* tokenRow=new QHBoxLayout;auto* token=new QLineEdit(dialog);token->setObjectName("socketToken");token->setReadOnly(true);token->setEchoMode(QLineEdit::Password);token->setToolTip(tr("DXS1 access key. Changes when you apply settings or restart. All existing socket sessions disconnect when access changes."));tokenRow->addWidget(token);
        auto* copy=new QPushButton(tr("Copy"),dialog);copy->setToolTip(tr("Copy the DXS1 access key"));tokenRow->addWidget(copy);form->addRow(tr("Key"),tokenRow);
        connect(copy,&QPushButton::clicked,dialog,[token]{QApplication::clipboard()->setText(token->text());});
        auto* buttons=new QDialogButtonBox(dialog);auto* help=buttons->addButton(tr("Guide"),QDialogButtonBox::HelpRole);auto* apply=buttons->addButton(tr("Apply"),QDialogButtonBox::ApplyRole);buttons->addButton(QDialogButtonBox::Close);layout->addWidget(buttons);
        apply->setToolTip(tr("Apply access settings and replace the access key. Existing sessions must reconnect and authenticate again."));
        connect(buttons,&QDialogButtonBox::rejected,dialog,&QDialog::close);
        connect(apply,&QPushButton::clicked,dialog,[this,lan,mode,network]{if(ConnectionManager)QMetaObject::invokeMethod(ConnectionManager,"configureSocketAccess",Qt::QueuedConnection,Q_ARG(bool,lan->isChecked()),Q_ARG(QString,mode->currentData().toString()),Q_ARG(QString,network->currentData().toString()));});
        connect(help,&QPushButton::clicked,dialog,[dialog] {
            auto* guide=new QDialog(dialog);guide->setAttribute(Qt::WA_DeleteOnClose);guide->setWindowTitle(QObject::tr("Socket API guide"));guide->resize(800,650);
            auto* layout=new QVBoxLayout(guide);auto* browser=new QTextBrowser(guide);browser->setSearchPaths({":/docs"});layout->addWidget(browser);QFile file(":/docs/socket-api.md");if(file.open(QIODevice::ReadOnly))browser->setMarkdown(QString::fromUtf8(file.readAll()));guide->show();
        });
        UiTheme::polishWidgetTree(dialog);
    }
    const auto access=ConnectionManager->socketApi()->access();
    const auto endpoint=ConnectionManager->endpoint();
    m_socketAccessDialog->findChild<QLineEdit*>("socketAddress")->setText(ui->lbVisionEndpoint->text());
    m_socketAccessDialog->findChild<QLineEdit*>("socketToken")->setText(access["token"].toString());
    auto* lan=m_socketAccessDialog->findChild<QCheckBox*>("socketLan");lan->setChecked(endpoint.host!="127.0.0.1" && endpoint.host!="::1");
    auto* network=m_socketAccessDialog->findChild<QComboBox*>("socketNetwork");const int index=network->findData(endpoint.host);if(index>=0)network->setCurrentIndex(index);
    auto* mode=m_socketAccessDialog->findChild<QComboBox*>("socketMode");mode->setCurrentIndex(mode->findData(access["mode"].toString()));
    m_socketAccessDialog->show();m_socketAccessDialog->raise();m_socketAccessDialog->activateWindow();
}
