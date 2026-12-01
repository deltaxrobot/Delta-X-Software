#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include "WebControlServer.h"
#include <QtWidgets>
#include <QDesktopServices>
#include <opencv2/objdetect.hpp>
#include <cmath>
#include <functional>
#include <QCryptographicHash>

namespace {
QJsonObject position(const QString& response)
{
    const auto words = response.trimmed().split(',');
    if (words.size()<3 || words.size()>6) return {};
    QJsonObject result;
    const QString axes="XYZWUV";
    for (int i=0;i<words.size();++i) {
        bool ok=false; const double value=words[i].trimmed().toDouble(&ok);
        if (!ok || !std::isfinite(value)) return {};
        result[QString(axes[i])]=value;
    }
    return result;
}

class WebCommand final : public QObject {
public:
    DeviceCommandBroker* broker;
    QString owner,device,lastResponse,currentCommand;
    QStringList commands;
    QString axis;
    double delta=0,feed=0;
    int timeout=3000;
    bool finished=false;
    std::function<void(bool,QString)> completion;
    WebCommand(QObject* parent,DeviceCommandBroker* b,QString request,QString d)
        : QObject(parent),broker(b),owner("web/"+request),device(d) {}
    void complete(bool ok,const QString& message) {
        if(finished)return;
        finished=true;
        broker->releaseManualControl(owner,device);
        completion(ok,message);deleteLater();
    }
    void next() {
        if(finished)return;
        if(commands.isEmpty()){complete(true,"Done");return;}
        const auto command=commands.takeFirst();currentCommand=command;
        if(!broker->Submit(owner,device,command,DeviceCommandBroker::Origin::Remote,true,timeout))
            complete(false,"Command rejected. Check the cell.");
    }
    void start() {
        if(!broker->acquireManualControl(owner,device)){complete(false,"Robot is busy. Wait for completion.");return;}
        connect(broker,&DeviceCommandBroker::ResponseForOwner,this,[this](const QString& o,const QString&,const QString& response,quint64) {
            if(o!=owner || finished)return;
            lastResponse=response;
            if(response.contains("error",Qt::CaseInsensitive) || response.startsWith("Unknown:",Qt::CaseInsensitive) || response.startsWith("Delta:Stop",Qt::CaseInsensitive) || response.startsWith("Delta:Pause",Qt::CaseInsensitive) || response.startsWith("Delta:EStop",Qt::CaseInsensitive)){complete(false,response);return;}
            if(currentCommand.startsWith("M07 ") && (response.trimmed().isEmpty() || response.trimmed().compare("Ok",Qt::CaseInsensitive)==0)) {complete(false,"No input value returned. Check the robot.");return;}
            if((currentCommand=="Position" || currentCommand=="G28") && position(response).isEmpty()) {complete(false,"No valid position returned. Check the robot.");return;}
            if(currentCommand=="G90" && response.trimmed().compare("Ok",Qt::CaseInsensitive)!=0) {complete(false,"Absolute mode was not acknowledged. Check the robot.");return;}
            if((currentCommand.startsWith("G01 ") || currentCommand.startsWith("M03 ") || currentCommand.startsWith("M05 ")) && response.trimmed().compare("Ok",Qt::CaseInsensitive)!=0) {complete(false,"Command was not acknowledged. Check the robot.");return;}
            if(!axis.isEmpty()) {
                const auto p=position(response);
                if(!p.contains(axis)){complete(false,"No valid position returned. Refresh on the desktop.");return;}
                const double target=p[axis].toDouble()+delta;
                if(!std::isfinite(target)){complete(false,"Invalid target.");return;}
                commands={"G90",QString("G01 %1%2 F%3").arg(axis).arg(target,0,'g',12).arg(feed,0,'g',12),"Position"};
                axis.clear();
            }
            next();
        });
        connect(broker,&DeviceCommandBroker::CommandRejected,this,[this](const QString& o,const QString&,const QString&,const QString& reason){if(o==owner)complete(false,reason);});
        connect(broker,&DeviceCommandBroker::CommandTimedOut,this,[this](quint64,const QString& o,const QString&,const QString&){if(o==owner)complete(false,"Device timed out. Check the cell before retrying.");});
        next();
    }
};
}

void RobotWindow::InitWebControl()
{
    auto* api=ConnectionManager->webControl();
    const QPointer<WebControlServer> guard(api);
    connect(api,&WebControlServer::stateRequested,this,[this,guard](const QString& id){
        if(!guard || m_shutdownStarted)return;
        const auto state=webControlState();
        QMetaObject::invokeMethod(guard.data(),[guard,id,state]{if(guard)guard->finish(id,200,state);},Qt::QueuedConnection);
    });
    connect(api,&WebControlServer::actionRequested,this,[this,guard](QString id,QJsonObject action,qint64 deadline){
        if(guard && !m_shutdownStarted)handleWebControlAction(id,action,deadline);
    });
    connect(DeviceManagerInstance,&DeviceManager::DeviceNotAvailable,this,[this](QString device,QString){
        m_webRobotPositions.remove(device);m_webPositionTimes.remove(device);m_webOutputStates.remove(device);
    });
    // Track reported coordinates and acknowledged output commands from every owner.
    auto outputs=std::make_shared<QHash<quint64,QPair<QString,QJsonObject>>>();
    connect(m_deviceCommandBroker,&DeviceCommandBroker::CommandDispatched,this,
        [outputs](quint64 id,const QString&,const QString& device,const QString& command,DeviceCommandBroker::Origin){
            const auto match=QRegularExpression("^M0?(3|5|6)\\s+(D[0-7])$",QRegularExpression::CaseInsensitiveOption).match(command.trimmed());
            if(match.hasMatch())(*outputs)[id]={device,{{"channel",match.captured(2).toUpper()},{"value",match.captured(1)=="3"}}};
            if(outputs->size()>1024)outputs->clear();
        });
    connect(m_deviceCommandBroker,&DeviceCommandBroker::ResponseForOwner,this,
        [this,outputs](const QString&,const QString& device,const QString& response,quint64 id){
            const auto p=position(response);
            if(!p.isEmpty()){m_webRobotPositions[device]=p;m_webPositionTimes[device]=WebControlServer::monotonicMs();}
            if(outputs->contains(id)) {
                const auto out=outputs->take(id);
                if(response.trimmed().compare("Ok",Qt::CaseInsensitive)==0)
                    m_webOutputStates[out.first][out.second["channel"].toString()]=out.second["value"];
            }
        });
    connect(m_deviceCommandBroker,&DeviceCommandBroker::CommandTimedOut,this,[outputs](quint64 id,const QString&,const QString&,const QString&){outputs->remove(id);});
}

QJsonObject RobotWindow::webControlState() const
{
    auto state=customerStatus();
    if(m_shutdownStarted)return state;
    state["name"]=VariableManager::instance().getVarScoped(ProjectName,"DisplayName",ProjectName).toString();
    state["ok"]=true;state["manualBusy"]=m_webManualRequests>0;
    QJsonArray robots;
    auto& variables=VariableManager::instance();
    const auto sim=DeviceManagerInstance->simulation();
    for(int i=0;i<ui->cbSelectedRobot->count();++i) {
        const auto name=ui->cbSelectedRobot->itemText(i);
        if(name=="+")continue;
        const int model=sim && !sim->customScene()?3:variables.getVarScoped(ProjectName,name+".Model",0).toInt();
        const int axes=sim?3:qBound(3,variables.getVarScoped(ProjectName,name+".DOF",0).toInt()+3,6);
        const bool connected=sim?(sim->customScene()?sim->snapshot()["connected"].toArray().contains(QString("robot%1").arg(i)):i==0):(i<DeviceManagerInstance->Robots.size() && DeviceManagerInstance->Robots[i]->IsOpen());
        auto p=m_webRobotPositions.value(name);
        qint64 age=m_webPositionTimes.contains(name)?WebControlServer::monotonicMs()-m_webPositionTimes.value(name):-1;
        if(sim && i==0) {
            const auto scene=sim->snapshot();
            p={{"X",scene["x"]},{"Y",scene["y"]},{"Z",scene["z"]}};age=0;
        }
        const int outputs=sim?(sim->customScene()?1:2):model==3?8:model==2?4:0;
        const int inputs=sim?(sim->snapshot()["conveyorPacking"].toBool()?1:0):model==3?5:model==2?4:0;
        robots.append(QJsonObject{{"id",i},{"name",name},{"axes",axes},{"connected",connected},
            {"position",p},{"positionAgeMs",double(age)},{"outputs",outputs},{"inputs",inputs},
            {"outputState",m_webOutputStates.value(name)},{"busy",m_deviceCommandBroker->pendingCommandCount(name)>0}});
    }
    state["robots"]=robots;
    const auto programs=programSnapshot();
    state["programsSaved"]=programs.toVariantList()==variables.savedVarScoped(ProjectName,"Programs.Sources").toList();
    state["programRevision"]=QString::fromLatin1(QCryptographicHash::hash(
        QJsonDocument(programs).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
    return state;
}

void RobotWindow::handleWebControlAction(QString id,QJsonObject action,qint64 deadline)
{
    if(m_shutdownStarted || !ConnectionManager)return;
    const QPointer<WebControlServer> api(ConnectionManager->webControl());
    auto reply=[this,api,id](bool ok,const QString& message,int status=409,QJsonObject extra={}){
        if(!api || m_shutdownStarted)return;
        extra["ok"]=ok;extra["message"]=message;extra["state"]=webControlState();
        QMetaObject::invokeMethod(api.data(),[api,id,extra,status,ok]{if(api)api->finish(id,ok?200:status,extra);},Qt::QueuedConnection);
    };
    if(m_shutdownStarted || WebControlServer::monotonicMs()>deadline){reply(false,"Action expired. Check status first.");return;}
    if(action["_generation"].toString()!=QString::number(api->generation())) { reply(false,"Access changed. Open the new desktop link.",401);return; }
    const auto type=action["action"].toString();
    if(type=="stop"){stopCustomerCell();reply(true,"Stop requested");return;}
    if(type=="acknowledge") {
        if(!action["confirmed"].isBool() || !action["confirmed"].toBool()){reply(false,"Confirm the machine, gripper and objects are safe.",400);return;}
        QString error;const bool ok=resetCellFault(true,&error);reply(ok,ok?"Ready":error);return;
    }
    if(type=="start") {
        if(m_webManualRequests){reply(false,"Wait for manual control to finish.");return;}
        if(action["revision"]!=webControlState()["programRevision"]) {reply(false,"Programs changed. Select the job again.");return;}
        QList<int> workers;const auto selection=action["programs"].toArray();
        if(selection.isEmpty() || selection.size()>64){reply(false,"Select programs.",400);return;}
        for(const auto& value:selection) {
            const double number=value.toDouble(-1);
            if(!value.isDouble() || number<0 || number>=GcodeScripts.size() || number!=std::floor(number)){reply(false,"Program selection changed.",400);return;}
            workers.append(int(number));
        }
        // Names bind the phone selection to the current program list, preventing index reuse.
        const auto names=action["names"].toArray(),snapshot=programSnapshot();
        if(names.size()!=workers.size()){reply(false,"Refresh the program list.",400);return;}
        for(int i=0;i<workers.size();++i)if(names[i]!=snapshot[workers[i]].toObject()["name"]){reply(false,"Programs changed. Select again.");return;}
        QString error;const bool ok=startCustomerPrograms(workers,&error);reply(ok,ok?"Job starting":error);return;
    }
    const double selected=action["robot"].toDouble(-1);
    const auto robots=webControlState()["robots"].toArray();
    QJsonObject robot;
    for(const auto& value:robots)if(value.toObject()["id"].toInt()==selected)robot=value.toObject();
    if(!action["robot"].isDouble() || robot.isEmpty()){reply(false,"Select a robot.",400);return;}
    if(!robot["connected"].toBool()){reply(false,"Connect the robot on the desktop.");return;}
    if (cellStateName() != "Ready" || customerStatus()["runningPrograms"].toInt() > 0) {
        reply(false, "Follow the cell status to make it Ready for manual control.");
        return;
    }
    if(m_webManualRequests){reply(false,"Another manual action is pending.");return;}
    const auto device=robot["name"].toString();
    auto* command=new WebCommand(this,m_deviceCommandBroker,id,device);
    command->completion=[this,reply](bool ok,QString message){--m_webManualRequests;reply(ok,message);};
    if(type=="jog") {
        const auto axis=action["axis"].toString();
        const double delta=action["delta"].toDouble(0),feed=action["feed"].toDouble(0);
        if(axis.size()!=1 || !QString("XYZWUV").left(robot["axes"].toInt()).contains(axis) || !action["delta"].isDouble() || !std::isfinite(delta) || delta==0 || std::abs(delta)>10 || !action["feed"].isDouble() || !std::isfinite(feed) || feed<1 || feed>200) {
            command->deleteLater();reply(false,"Use a valid axis, step up to 10 and speed 1–200.",400);return;
        }
        command->axis=axis;command->delta=delta;command->feed=feed;command->commands={"Position"};
    } else if(type=="home") {
        if(!action["confirmed"].toBool()){command->deleteLater();reply(false,"Confirm the robot can home safely.",400);return;}
        command->commands={"G28"};command->timeout=60000;
    } else if(type=="refresh")command->commands={"Position"};
    else if(type=="output") {
        const int channel=action["channel"].toInt(-1);
        if(!action["channel"].isDouble() || action["channel"].toDouble()!=channel || channel<0 || channel>=robot["outputs"].toInt() || !action["value"].isBool()) {
            command->deleteLater();reply(false,"Unsupported output channel.",400);return;
        }
        command->commands={QString("%1 D%2").arg(action["value"].toBool()?"M03":"M05").arg(channel)};
    } else if(type=="input") {
        const int channel=action["channel"].toInt(-1);
        if(!action["channel"].isDouble() || action["channel"].toDouble()!=channel || channel<0 || channel>=robot["inputs"].toInt()) {
            command->deleteLater();reply(false,"Unsupported input channel.",400);return;
        }
        command->commands={QString("M07 I%1").arg(channel)};
        command->completion=[this,reply,command,channel](bool ok,QString message){
            --m_webManualRequests;reply(ok,message,409,{{"inputChannel",channel},{"inputResponse",command->lastResponse}});
        };
    } else {command->deleteLater();reply(false,"Unsupported action.",400);return;}
    ++m_webManualRequests;command->start();
}

void RobotWindow::showWebControlAccess(const QUrl& url, const QString& error)
{
    if (m_shutdownStarted)
        return;
    if (!m_webControlDialog) {
        auto* dialog = new QDialog(this);
        m_webControlDialog = dialog;
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setObjectName("webControlAccessDialog");
        dialog->setMinimumWidth(390);
        auto* layout = new QVBoxLayout(dialog);
        layout->setContentsMargins(20, 18, 20, 18);
        layout->setSpacing(10);

        auto* heading = new QLabel("Scan to connect", dialog);
        heading->setObjectName("webControlHeading");
        auto font = heading->font();
        font.setPointSizeF(font.pointSizeF() + 5);
        font.setBold(true);
        heading->setFont(font);
        heading->setAlignment(Qt::AlignCenter);
        layout->addWidget(heading);
        auto* qr = new QLabel(dialog);
        qr->setObjectName("webControlQr");
        qr->setAccessibleName("Phone access QR code");
        qr->setFixedSize(288, 288);
        qr->setAlignment(Qt::AlignCenter);
        layout->addWidget(qr, 0, Qt::AlignHCenter);
        auto* hint = new QLabel(dialog);
        hint->setObjectName("webControlHint");
        hint->setTextFormat(Qt::PlainText);
        hint->setAlignment(Qt::AlignCenter);
        hint->setWordWrap(true);
        layout->addWidget(hint);

        auto* lan = new QCheckBox("Phone access", dialog);
        lan->setObjectName("webControlLan");
        lan->setToolTip("Allow paired phones on the local network. Access is off at startup. Use trusted Wi-Fi and keep this service off the public Internet.");
        layout->addWidget(lan);
        auto* network = new QComboBox(dialog);
        network->setObjectName("webControlNetwork");
        network->setAccessibleName("Computer address");
        network->setToolTip("Select the network your phone can reach. Scan the new QR code after changing the address.");
        layout->addWidget(network);
        auto* address = new QLineEdit(dialog);
        address->setObjectName("webControlUrl");
        address->setAccessibleName("Access link");
        address->setReadOnly(true);
        layout->addWidget(address);
        auto* buttons = new QHBoxLayout;
        auto* copy = new QPushButton("Copy link", dialog);
        auto* open = new QPushButton("Open here", dialog);
        auto* reset = new QPushButton("Reset access", dialog);
        reset->setToolTip("Revoke all phone links for this cell. Any running job continues.");
        for (auto* button : {copy, open, reset}) {
            button->setAutoDefault(false);
            buttons->addWidget(button);
        }
        layout->addLayout(buttons);
        const QPointer<SocketConnectionManager> manager(ConnectionManager);
        connect(network, &QComboBox::currentIndexChanged, dialog, [manager, network](int index) {
            if (!manager)
                return;
            const auto host = network->itemData(index).toString();
            QMetaObject::invokeMethod(manager.data(), [manager, host] {
                if (manager)
                    manager->setWebControlHost(host);
            },
                                      Qt::QueuedConnection);
        });
        connect(lan, &QCheckBox::toggled, ConnectionManager, &SocketConnectionManager::configureWebControl, Qt::QueuedConnection);
        connect(copy, &QPushButton::clicked, dialog, [address] { QApplication::clipboard()->setText(address->text()); });
        connect(open, &QPushButton::clicked, dialog, [address] { QDesktopServices::openUrl(QUrl(address->text())); });
        connect(reset, &QPushButton::clicked, ConnectionManager, &SocketConnectionManager::resetWebAccess, Qt::QueuedConnection);
    }

    auto* dialog = m_webControlDialog.data();
    const bool linkAvailable = url.isValid() && !url.host().isEmpty();
    const bool phoneAvailable = linkAvailable && url.host() != "127.0.0.1";
    auto* lan = dialog->findChild<QCheckBox*>("webControlLan");
    const QSignalBlocker lanBlock(lan);
    lan->setChecked(phoneAvailable);
    auto* address = dialog->findChild<QLineEdit*>("webControlUrl");
    address->setText(url.toString());
    address->setCursorPosition(0);
    for (auto* button : dialog->findChildren<QPushButton*>())
        button->setEnabled(linkAvailable);
    dialog->setWindowTitle("Web Control · " + VariableManager::instance()
        .getVarScoped(ProjectName, "DisplayName", ProjectName).toString());

    auto* network = dialog->findChild<QComboBox*>("webControlNetwork");
    const QSignalBlocker networkBlock(network);
    network->clear();
    for (const auto& [interface, host] : SocketConnectionManager::webControlAddresses())
        network->addItem(interface + " · " + host, host);
    network->setCurrentIndex(network->findData(url.host()));
    network->setVisible(phoneAvailable && network->count() > 1);

    auto* qr = dialog->findChild<QLabel*>("webControlQr");
    qr->clear();
    QString hint = error;
    if (phoneAvailable) {
        try {
            cv::Mat image;
            cv::QRCodeEncoder::create()->encode(url.toEncoded().toStdString(), image);
            cv::copyMakeBorder(image, image, 4, 4, 4, 4, cv::BORDER_CONSTANT, cv::Scalar(255));
            const QImage modules(image.data, image.cols, image.rows, int(image.step), QImage::Format_Grayscale8);
            const int side = image.cols * qMax(1, qr->width() / image.cols);
            QPixmap tile(qr->size());
            tile.fill(Qt::white);
            QPainter painter(&tile);
            const int offset = (tile.width() - side) / 2;
            painter.drawImage(QRect(offset, offset, side, side), modules);
            painter.end();
            qr->setPixmap(tile);
        } catch (const cv::Exception&) {
            if (hint.isEmpty())
                hint = "Use Copy link to connect from your phone.";
        }
    }
    qr->setVisible(phoneAvailable && !qr->pixmap().isNull());
    dialog->findChild<QLabel*>("webControlHeading")->setVisible(phoneAvailable);
    if (hint.isEmpty())
        hint = phoneAvailable ? "Use your phone camera on the same Wi-Fi." : "Phone access is off.";
    dialog->findChild<QLabel*>("webControlHint")->setText(hint);
    dialog->adjustSize();
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}
