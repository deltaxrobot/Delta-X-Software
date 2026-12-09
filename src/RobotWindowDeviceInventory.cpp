#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include "GeometryPage.h"
#include "ui_GeometryPage.h"
#include "ExternalDevicePage.h"
#include "SliderPage.h"
#include "ui_ExternalDevicePage.h"
#include "ui_SliderPage.h"
#include "EncoderPage.h"
#include "ui_EncoderPage.h"
#include "ConveyorPage.h"
#include "ui_ConveyorPage.h"
#include "RobotPage.h"
#include "ui_RobotPage.h"
#include "DevicePillBar.h"
#include "CellScene.h"
#include "SerialPortIdentity.h"

#include <QDateTime>
#include <QInputDialog>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QStatusBar>
#include <QTabBar>

namespace {

const QString rosterKey = QStringLiteral("Devices.Inventory");
const QString removedSerialKey = QStringLiteral("Devices.RemovedSerial");
const QString serialHistoryKey = QStringLiteral("Devices/SerialPortHistory");
constexpr int maxPerType = 20; // Same range as the legacy project loader.
const QStringList prefixes = {"robot", "conveyor", "encoder", "slider", "device"};
QString labelFor(int type)
{
    switch (type) {
    case DeviceManager::ROBOT: return QObject::tr("Robot");
    case DeviceManager::CONVEYOR: return QObject::tr("Conveyor");
    case DeviceManager::ENCODER: return QObject::tr("Encoder");
    case DeviceManager::SLIDER: return QObject::tr("Slider");
    default: return QObject::tr("External device");
    }
}
int typeFor(const QString& id)
{
    for (int t = 0; t < prefixes.size(); ++t) {
        if (!id.startsWith(prefixes[t])) continue;
        bool ok = false;
        int slot = id.mid(prefixes[t].size()).toInt(&ok);
        if (ok && slot >= 0 && slot < maxPerType && id == prefixes[t] + QString::number(slot))
            return t;
    }
    return -1;
}
QString friendly(const QString& id)
{
    const int t = typeFor(id);
    return t < 0 ? id : QStringLiteral("%1 %2").arg(labelFor(t)).arg(id.mid(prefixes[t].size()).toInt() + 1);
}

QList<QLineEdit*> customFields(Ui::ConveyorPage* ui)
{
    return {ui->pbStartCustomConveyor1Command, ui->pbStopCustomConveyor1Command,
            ui->pbStartCustomConveyor2Command, ui->pbStopCustomConveyor2Command,
            ui->pbStartCustomConveyor3Command, ui->pbStopCustomConveyor3Command};
}
}

void RobotWindow::rememberSerialPort(const QString& device, const QString& port, const QString& identity)
{
    if (port.isEmpty() || port == "auto" || Device::IsTcpAddress(port))
        return;
    auto& variables = VariableManager::instance();
    variables.updateBatchScoped(ProjectName, {{device + ".COM.LastSerialPort", port},
                                              {device + ".COM.SerialIdentity", identity}});
    variables.scheduleSave();

    QSettings settings;
    auto history = settings.value(serialHistoryKey).toMap();
    history.insert(SerialPorts::pathKey(port), QVariantMap{
        {"device", device}, {"project", ProjectName}, {"identity", identity},
        {"usedAt", QDateTime::currentMSecsSinceEpoch()}
    });
    settings.setValue(serialHistoryKey, history);
}

QString RobotWindow::promptSerialPortPath(const QString& dialogTitle, const QString& device)
{
    const auto history = QSettings().value(serialHistoryKey).toMap();
    const auto& variables = VariableManager::instance();
    const QString savedPort = variables.getVarScoped(ProjectName, device + ".COM.LastSerialPort",
        variables.getVarScoped(ProjectName, device + ".COM.Name")).toString();
    const QString savedIdentity = variables.getVarScoped(ProjectName, device + ".COM.SerialIdentity").toString();
    QStringList labels;
    QStringList paths;
    int preferred = -1;
    for (const auto& port : SerialPorts::available()) {
        const QString path = SerialPorts::path(port);
        const QString key = SerialPorts::pathKey(path);
        const QString identity = SerialPorts::identity(port);
        auto record = history.value(key).toMap();
        const QString previousIdentity = record.value("identity").toString();
        if (!identity.isEmpty() && !previousIdentity.isEmpty() && previousIdentity != identity)
            record.clear();
        if (record.isEmpty() && !identity.isEmpty()) {
            for (const auto& recordValue : history) {
                const auto candidate = recordValue.toMap();
                if (candidate.value("identity").toString() == identity &&
                    candidate.value("usedAt").toLongLong() > record.value("usedAt").toLongLong())
                    record = candidate;
            }
        }
        QString lastDevice = record.value("device").toString();
        QString lastProject = record.value("project").toString();
        if (lastDevice.isEmpty() && !history.contains(key)) {
            for (const auto& id : m_inventoryIds) {
                const QString previous = variables.getVarScoped(ProjectName, id + ".COM.Name").toString();
                if (variables.getVarScoped(ProjectName, id + ".COM.Baudrate").isValid() &&
                    SerialPorts::pathKey(previous) == key) {
                    lastDevice = id;
                    lastProject = ProjectName;
                    break;
                }
            }
        }

        QString label = port.portName();
        if (!lastDevice.isEmpty()) {
            label += tr("  —  Last used: %1").arg(friendly(lastDevice));
            if (lastProject != ProjectName && !lastProject.isEmpty())
                label += QStringLiteral(" (%1)").arg(lastProject);
        } else if (!port.description().isEmpty()) {
            label += QStringLiteral("  —  %1").arg(port.description());
        }
        if ((identity == savedIdentity && !savedIdentity.isEmpty()) ||
            ((savedIdentity.isEmpty() || savedIdentity == identity) && key == SerialPorts::pathKey(savedPort)))
            preferred = labels.size();
        labels << label;
        paths << path;
    }

    const QString custom = tr("Enter custom device path…");
    labels << custom;
    bool accepted = false;
    const QString selected = QInputDialog::getItem(this, dialogTitle, tr("Serial port"), labels,
                                                   qMax(0, preferred), false, &accepted);
    if (!accepted)
        return {};
    if (selected != custom)
        return paths.value(labels.indexOf(selected));

    const QString initial = Device::IsTcpAddress(savedPort) || savedPort == "NONE" || savedPort == "auto"
        ? QString() : savedPort;
    const QString path = QInputDialog::getText(this, tr("Custom Serial Device"), tr("Device path"),
                                               QLineEdit::Normal, initial, &accepted).trimmed();
    return accepted ? path : QString();
}

QComboBox* RobotWindow::deviceSelector(int type) const
{
    switch (type) {
    case DeviceManager::ROBOT: return m_robotPage->ui->cbSelectedRobot;
    case DeviceManager::CONVEYOR: return m_conveyorPage->ui->cbSelectedConveyor;
    case DeviceManager::ENCODER: return m_encoderPage->ui->cbSelectedEncoder;
    case DeviceManager::SLIDER: return m_sliderPage->ui->cbSelectedSlider;
    default: return m_externalDevicePage->ui->cbSelectedDevice;
    }
}

void RobotWindow::loadDeviceInventory()
{
    auto& vars = VariableManager::instance();
    const auto saved = vars.getVarScoped(ProjectName, rosterKey);
    for (const auto& id : vars.getVarScoped(ProjectName, removedSerialKey).toStringList())
        if (typeFor(id) >= 0 && !m_removedSerialDevices.contains(id))
            m_removedSerialDevices.append(id);
    if (saved.isValid()) {
        for (const auto& id : saved.toStringList())
            if (typeFor(id) >= 0 && !m_inventoryIds.contains(id)) m_inventoryIds.append(id);
    } else {
        // Migrate actual saved devices, not the three preallocated worker slots.
        const QString root = ProjectName + ".";
        for (const auto& key : vars.keys(ProjectName, false)) {
            const QString id = key.mid(root.size()).section('.', 0, 0);
            if (typeFor(id) >= 0 && !m_inventoryIds.contains(id)) m_inventoryIds.append(id);
        }
    }
    for (const auto& id : std::as_const(m_removedSerialDevices))
        m_inventoryIds.removeAll(id);
    if (!saved.isValid() && m_inventoryIds.isEmpty() && !m_removedSerialDevices.contains("robot0"))
        m_inventoryIds.append("robot0");
    if (!saved.isValid()) {
        vars.updateVarScoped(ProjectName, rosterKey, m_inventoryIds);
        vars.scheduleSave();
    }
    for (const auto& id : m_inventoryIds)
        if (typeFor(id) == DeviceManager::CONVEYOR && m_encoderPage->ui->cbConveyorLinkToEncoder->findText(id) < 0)
            m_encoderPage->ui->cbConveyorLinkToEncoder->addItem(id);
}

void RobotWindow::addInventoryDevice(const QString& id)
{
    const int type = typeFor(id);
    if (type < 0 || m_inventoryIds.contains(id)) return;
    m_inventoryIds.append(id);
    if (type == DeviceManager::CONVEYOR && m_encoderPage->ui->cbConveyorLinkToEncoder->findText(id) < 0)
        m_encoderPage->ui->cbConveyorLinkToEncoder->addItem(id);
    auto& vars = VariableManager::instance();
    const bool restored = m_removedSerialDevices.removeAll(id);
    vars.updateBatchScoped(ProjectName, {{rosterKey, m_inventoryIds}, {removedSerialKey, m_removedSerialDevices}});
    vars.scheduleSave();
    const int slot = getIDfromName(id);
    if (restored) {
        QMetaObject::invokeMethod(DeviceManagerInstance, "SetDeviceExcluded", Qt::QueuedConnection,
                                  Q_ARG(QString, id), Q_ARG(bool, false));
        applyRemovedSerialDevicesToSelectors();
    }
    QMetaObject::invokeMethod(DeviceManagerInstance, "EnsureRegistered", Qt::QueuedConnection,
                              Q_ARG(int, type), Q_ARG(int, slot));
    refreshDeviceInventory();
}

QString RobotWindow::inventoryRemovalBlock(const QString& id) const
{
    if (!cameraEditsAllowed() || m_detectorTracking || !m_pendingGScriptStarts.isEmpty())
        return tr("Stop the running program or tracking before removing a device.");
    if (typeFor(id) >= 0) {
        if (!m_inventoryIds.contains(id))
            return tr("This device is no longer in the project.");
        if (m_openingInventoryDevices.contains(id))
            return tr("Wait for the connection attempt to finish.");
        if (m_onlineDevices.contains(id) || m_localJogDevice == id)
            return tr("Disconnect this device before removing it.");
    } else {
        if (CellScene::cameraIdentity(ProjectName, id).isEmpty())
            return tr("This camera is no longer in the project.");
        if (isCameraOpenPending || m_liveVisionCamera == id || m_liveIndustrialCamera == id)
            return tr("Disconnect the camera and wait for any connection attempt to finish.");
    }
    return {};
}

void RobotWindow::applyRemovedSerialDevicesToSelectors()
{
    for (auto* selector : {m_encoderPage->ui->cbConveyorLinkToEncoder, m_geometryPage->ui->cbTrackingEncoderSource}) {
        auto* model = qobject_cast<QStandardItemModel*>(selector->model());
        if (!model)
            continue;
        for (int i = 0; i < selector->count(); ++i) {
            if (auto* item = model->item(i)) {
                const bool removed = m_removedSerialDevices.contains(selector->itemText(i));
                item->setEnabled(!removed);
                item->setToolTip(removed ? tr("Removed from this project") : QString());
            }
        }
    }
}

void RobotWindow::confirmRemoveInventoryDevice(const QString& id, const QString& name)
{
    if (const auto reason = inventoryRemovalBlock(id); !reason.isEmpty()) {
        statusBar()->showMessage(reason, 6000);
        return;
    }
    QMessageBox confirm(QMessageBox::Warning, tr("Remove device"),
        tr("Remove %1 from this project?").arg(name), QMessageBox::NoButton, this);
    confirm.setObjectName("confirmRemoveProjectDevice");
    confirm.setInformativeText(tr("Its settings are kept if you add it again. References will not switch to another device."));
    auto* remove = confirm.addButton(tr("Remove"), QMessageBox::DestructiveRole);
    remove->setObjectName("confirmRemoveDeviceButton");
    confirm.setDefaultButton(confirm.addButton(QMessageBox::Cancel));
    confirm.exec();
    if (confirm.clickedButton() != remove)
        return;
    const auto error = removeInventoryDevice(id);
    statusBar()->showMessage(error.isEmpty() ? tr("Removed %1 from this project.").arg(name) : error, 5000);
}

QString RobotWindow::removeInventoryDevice(const QString& id)
{
    if (const auto reason = inventoryRemovalBlock(id); !reason.isEmpty())
        return reason;
    if (typeFor(id) >= 0) {
        m_inventoryIds.removeAll(id);
        m_removedSerialDevices.append(id);
        auto& vars = VariableManager::instance();
        vars.updateBatchScoped(ProjectName, {{rosterKey, m_inventoryIds},
            {removedSerialKey, m_removedSerialDevices}, {id + ".COM.State", QStringLiteral("close")}});
        vars.scheduleSave();
        QMetaObject::invokeMethod(DeviceManagerInstance, "SetDeviceExcluded", Qt::QueuedConnection,
                                  Q_ARG(QString, id), Q_ARG(bool, true));
        if (id.startsWith("encoder") && TrackingManagerInstance) {
            for (auto* tracking : TrackingManagerInstance->Trackings) {
                QMetaObject::invokeMethod(tracking, [tracking, id] {
                    if (tracking->GetEncoderName() == id) {
                        tracking->SetEncoderSourceType({});
                        tracking->OnEncoderUnavailable();
                    }
                }, Qt::QueuedConnection);
            }
        }
        applyRemovedSerialDevicesToSelectors();
        updateRobotRecoveryControls();
    } else {
        if (!CellScene::removeCamera(ProjectName, id))
            return tr("Could not remove camera.");
        if (m_cameraDeviceId == id)
            m_cameraDeviceId.clear();
    }
    refreshDeviceInventory();
    refreshDetectorCameraRouting();
    return {};
}

void RobotWindow::setupDeviceInventory()
{
    ui->twDevices->tabBar()->hide();
    // Each device owns its scroll range. A wide or tall inactive page must
    // not impose its minimum size on the other pages in the tab stack.
    for (auto* page : {ui->ConveyorTab, ui->EncoderTab, ui->SliderTab, ui->MCUTab}) {
        auto* body = new QWidget;
        body->setLayout(page->layout());
        body->layout()->setSizeConstraint(QLayout::SetMinimumSize);
        auto* scroll = new QScrollArea(page);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setWidget(body);
        auto* layout = new QVBoxLayout(page);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(scroll);
    }
    for (auto* field : customFields(m_conveyorPage->ui.get())) {
        field->setProperty("defaultCommand", field->text());
        connect(field, &QLineEdit::textEdited, this, [this, field](const QString& value) {
            auto& vars = VariableManager::instance();
            vars.updateVarScoped(ProjectName, m_conveyorPage->ui->cbSelectedConveyor->currentText() + ".Commands." + field->objectName(), value);
            vars.scheduleSave();
            refreshDeviceInventory();
        });
    }
    loadConveyorSettings();
    for (int t = 0; t < prefixes.size(); ++t) {
        // Older pages still address their device by combo index. Preserve that
        // mapping (even for sparse projects), without exposing placeholder rows.
        auto* selector = deviceSelector(t);
        const QSignalBlocker block(selector);
        selector->clear();
        for (int slot = 0; slot < maxPerType; ++slot)
            selector->addItem(prefixes[t] + QString::number(slot));
        selector->setCurrentIndex(0);
        selector->hide();
    }
    m_deviceNavigation = new QStackedWidget(ui->DeviceTabManagerWidget);
    auto* bar = new QWidget(ui->DeviceTabManagerWidget);
    bar->setObjectName(QStringLiteral("deviceSelectorBar"));
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(5, 3, 5, 3);
    row->setSpacing(4);
    m_devicePills = new DevicePillBar(bar);
    row->addWidget(m_devicePills, 1);
    auto* add = new QToolButton(bar);
    add->setObjectName(QStringLiteral("addDevicePill"));
    add->setText(QStringLiteral("+"));
    add->setAccessibleName(tr("Add device"));
    add->setToolTip(tr("Add device"));
    add->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(add);
    for (int t = 0; t < prefixes.size(); ++t) {
        auto* action = menu->addAction(labelFor(t));
        connect(menu, &QMenu::aboutToShow, action, [=] {
            int used = 0;
            for (const auto& id : m_inventoryIds) used += typeFor(id) == t;
            for (const auto& id : m_removedSerialDevices) used += typeFor(id) == t;
            action->setEnabled(used < maxPerType);
        });
        connect(action, &QAction::triggered, this, [this, t] {
            for (int i = 0; i < maxPerType; ++i) {
                const QString id = prefixes[t] + QString::number(i);
                if (m_inventoryIds.contains(id) || m_removedSerialDevices.contains(id)) continue;
                addInventoryDevice(id);
                selectInventoryDevice(id);
                break;
            }
        });
    }
    setupCameraDevices(menu);
    auto* restore = menu->addMenu(tr("Restore device"));
    connect(menu, &QMenu::aboutToShow, this, [this, restore] {
        restore->clear();
        restore->setEnabled(!m_removedSerialDevices.isEmpty() && cameraEditsAllowed() && !m_detectorTracking);
        for (const auto& id : std::as_const(m_removedSerialDevices))
            restore->addAction(friendly(id), this, [this, id] {
                if (!cameraEditsAllowed() || m_detectorTracking || !m_removedSerialDevices.contains(id))
                    return;
                addInventoryDevice(id);
                selectInventoryDevice(id);
            });
    });
    add->setMenu(menu);
    row->addWidget(add);

    auto* empty = new QLabel(tr("Add a device to get started."), m_deviceNavigation);
    empty->setAlignment(Qt::AlignCenter);
    empty->setProperty("textRole", "hint");
    m_deviceNavigation->addWidget(empty);
    ui->GeometryTabManagerLayout->removeWidget(ui->twDevices);
    m_deviceNavigation->addWidget(ui->twDevices);
    m_deviceNavigation->addWidget(m_cameraDevicePage);
    ui->GeometryTabManagerLayout->addWidget(bar);
    ui->GeometryTabManagerLayout->addWidget(m_deviceNavigation, 1);

    connect(m_devicePills, &QTabBar::currentChanged, this, [this](int index) {
        if (index >= 0)
            selectInventoryDevice(m_devicePills->tabData(index).toString());
    });
    connect(m_devicePills, &QTabBar::customContextMenuRequested, this, [this](QPoint position) {
        const int index = m_devicePills->tabAt(position);
        if (index < 0) return;
        const QString id = m_devicePills->tabData(index).toString();
        if (id == QStringLiteral("industrialSetup")) return;
        const QString name = m_devicePills->tabToolTip(index).section('\n', 0, 0);
        auto* actions = new QMenu(m_devicePills);
        actions->setObjectName("deviceRowMenu");
        actions->setToolTipsVisible(true);
        actions->addAction(tr("Copy G-Script ID"), this, [id] { QApplication::clipboard()->setText(id); });
        actions->addSeparator();
        auto* remove = actions->addAction(tr("Remove device…"), this, [this, id, name] {
            confirmRemoveInventoryDevice(id, name);
        });
        remove->setObjectName("removeProjectDevice");
        const auto reason = inventoryRemovalBlock(id);
        remove->setEnabled(reason.isEmpty());
        remove->setToolTip(reason);
        connect(actions, &QMenu::aboutToHide, actions, &QObject::deleteLater);
        actions->popup(m_devicePills->mapToGlobal(position));
    });
    applyRemovedSerialDevicesToSelectors();
    for (auto* combo : {m_robotPage->ui->cbRobotModel, m_encoderPage->ui->cbEncoderType, m_encoderPage->ui->cbConveyorLinkToEncoder, m_conveyorPage->ui->cbConveyorType})
        connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { refreshDeviceInventory(); });
    connect(m_encoderPage->ui->cbLinkToConveyorX, &QCheckBox::toggled, this, [this] { refreshDeviceInventory(); });
    refreshDeviceInventory();
}

void RobotWindow::selectInventoryDevice(const QString& id)
{
    if (!m_devicePills || (m_devicePills->indexOfDevice(id) < 0 && id != QStringLiteral("industrialSetup")))
        return;
    m_activeInventoryId = id;
    if (m_scene) { const QSignalBlocker guard(m_scene); m_scene->selectDevice(id); }
    if (id.startsWith("camera") || id==QStringLiteral("industrialSetup")) {
        showCameraDevice(id);
        refreshDeviceInventory();
        return;
    }
    const int t = typeFor(id);
    if (t < 0 || !m_inventoryIds.contains(id)) return;
    deviceSelector(t)->setCurrentIndex(getIDfromName(id));
    ui->twDevices->setCurrentIndex(t);
    const bool online = m_onlineDevices.contains(id);
    const QString action = online ? tr("Disconnect") : tr("Connect");
    const QString port = m_inventoryPorts.value(id, QStringLiteral("NONE"));
    updateConnectionSummary(id, port);
    switch (t) {
    case DeviceManager::ROBOT:
        m_robotPage->ui->pbConnectRobot->setText(action); break;
    case DeviceManager::CONVEYOR:
        updateConveyorConnectionButton(); break;
    case DeviceManager::ENCODER:
        m_encoderPage->ui->pbConnectEncoder->setText(action); break;
    case DeviceManager::SLIDER:
        m_sliderPage->ui->pbSlidingConnect->setText(action); break;
    case DeviceManager::DEVICE:
        m_externalDevicePage->ui->pbExternalControllerConnect->setText(action); break;
    }
    m_deviceNavigation->setCurrentIndex(1);
    refreshDeviceInventory();
}

void RobotWindow::updateConnectionSummary(const QString& id, const QString& port)
{
    const int type = typeFor(id);
    if (type < 0 || deviceSelector(type)->currentText() != id) return;
    QLabel* const labels[] = {m_robotPage->ui->lbComName, m_conveyorPage->ui->lbConveyorCOMName, m_encoderPage->ui->lbEncoderCOMname,
                              m_sliderPage->ui->lbSliderCOMName, m_externalDevicePage->ui->lbExternalCOMName};
    auto* label = labels[type];
    const bool tcp = Device::IsTcpAddress(port);
    const QString address = port.isEmpty() || port == "NONE" ? tr("No port") : port;
    const int baud = savedSerialBaudrate(id);
    const auto caption = tcp ? address : tr("%1 · %2 baud").arg(address.section('/', -1)).arg(baud);
    label->setText(caption);
    label->setToolTip(tcp ? tr("Socket: %1").arg(port) : tr("Port: %1\nBaud rate: %2").arg(address).arg(baud));
}

void RobotWindow::refreshDeviceInventory()
{
    if (!m_devicePills || m_deviceNavigation->count() < 3) return;
    const auto& vars = VariableManager::instance();
    const bool compact = vars.getVarScoped(ProjectName, "Devices.View.Compact", false).toBool();
    QVector<DevicePill> pills;
    QVector<CellDevice> sceneDevices;
    for (int t = 0; t < prefixes.size(); ++t) {
        for (int n = 0; n < maxPerType; ++n) {
            const QString id = prefixes[t] + QString::number(n);
            if (!m_inventoryIds.contains(id)) continue;
            const bool online = m_onlineDevices.contains(id);
            bool reachable = online;
            QString status = online ? tr("Connected") : tr("Offline");
            QString modelName;
            bool virtualDevice = false;
            if (t == DeviceManager::ROBOT) {
                const auto model = vars.getVarScoped(ProjectName, id + ".Model");
                if (model.isValid() && !m_robotPage->ui->cbRobotModel->itemText(model.toInt()).isEmpty())
                    modelName = m_robotPage->ui->cbRobotModel->itemText(model.toInt());
            } else if (t == DeviceManager::CONVEYOR && vars.getVarScoped(ProjectName, id + ".ConveyorType").toInt() == 3) {
                // Custom commands can address different devices. Only claim a
                // single upstream transport when all configured commands agree.
                QSet<QString> targets;
                for (auto* field : customFields(m_conveyorPage->ui.get())) {
                    const QString command = vars.getVarScoped(ProjectName, id + ".Commands." + field->objectName(),
                                                              field->property("defaultCommand")).toString().simplified();
                    if (!command.isEmpty()) targets.insert(command.section(' ', 0, 0).toLower());
                }
                reachable = false;
                status = tr("Custom routing");
                if (targets.size() == 1 && typeFor(*targets.cbegin()) >= 0) {
                    const QString target = *targets.cbegin();
                    reachable = m_onlineDevices.contains(target);
                    status = reachable ? tr("Via %1").arg(friendly(target)) : tr("Via %1 · offline").arg(friendly(target));
                }
            } else if (t == DeviceManager::ENCODER) {
                const int kind = vars.getVarScoped(ProjectName, id + ".EncoderType", 0).toInt();
                if (kind == 2) { status = tr("Virtual"); reachable = false; virtualDevice = true; }
                else if (kind == 1 || vars.getVarScoped(ProjectName, id + ".ConveyorLinkToEncoder").toInt() == Qt::Checked) {
                    const QString via = vars.getVarScoped(ProjectName, id + ".ConveyorSource", "conveyor0").toString();
                    reachable = m_onlineDevices.contains(via);
                    status = reachable ? tr("Via %1").arg(friendly(via)) : tr("Via %1 · offline").arg(friendly(via));
                }
            }
            const QString name = friendly(id) + (modelName.isEmpty() ? QString() : QStringLiteral(" · ") + modelName);
            sceneDevices.append({id,name,status});
            const bool opening = m_openingInventoryDevices.contains(id);
            pills.append({id, friendly(id), name, opening ? tr("Connecting…") : status,
                          opening ? DevicePill::Connecting : reachable ? DevicePill::Online :
                          virtualDevice ? DevicePill::Virtual : DevicePill::Offline});
        }
    }
    const auto cameras = CellScene::cameras(ProjectName, {m_liveVisionCamera, m_liveIndustrialCamera});
    for (const auto& camera : cameras) {
        const bool opening = isCameraOpenPending && camera.id == m_pendingCameraDevice;
        QString status = opening ? tr("Connecting…") : camera.status;
        const auto error = m_cameraConnectionErrors.value(camera.id);
        if (!error.isEmpty()) status += QStringLiteral(" · ") + error;
        const auto parts = camera.name.split(QStringLiteral(" · "));
        QString label = parts.first().trimmed();
        if (!compact && parts.size() > 1)
            label += QStringLiteral(" · ") + parts.at(1).trimmed();
        pills.append({camera.id, label, camera.name, status, opening ? DevicePill::Connecting :
                      camera.status == tr("Connected") ? DevicePill::Online : DevicePill::Offline});
    }
    if (m_activeInventoryId == QStringLiteral("industrialSetup"))
        pills.append({m_activeInventoryId, tr("GigE setup"), tr("Industrial camera setup"),
                      tr("Discovery"), DevicePill::Offline});
    m_devicePills->sync(pills, m_activeInventoryId,
                        vars.getVarScoped(ProjectName, "Devices.View.ShowIds", false).toBool());
    if (pills.isEmpty()) {
        m_activeInventoryId.clear();
        m_deviceNavigation->setCurrentIndex(0);
    } else if (m_devicePills->indexOfDevice(m_activeInventoryId) < 0) {
        selectInventoryDevice(pills.first().id);
        return;
    }
    refreshProgramTargets();
    refreshCameraDevices();
    if (m_scene) {
        m_scene->setDevices(sceneDevices+cameras);
        refreshSceneTrackingSelector();
        refreshSceneTracking();
    }
}
