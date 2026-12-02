#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include "DeviceInventoryRow.h"
#include "CellScene.h"
#include "SerialPortIdentity.h"

#include <QDateTime>
#include <QHeaderView>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QInputDialog>
#include <QSettings>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QTabBar>
#include <functional>

namespace {

class InventoryList final : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;
    std::function<void(QTreeWidgetItem*, QPoint)> openMenu;
protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        const auto point = event->pos();
        if (auto* item = itemAt(point); event->button() == Qt::LeftButton && item &&
            DeviceInventoryRow::menuRect(visualItemRect(item)).contains(point)) {
            setCurrentItem(item);
            event->accept();
            if (openMenu)
                openMenu(item, viewport()->mapToGlobal(point));
            return;
        }
        QTreeWidget::mousePressEvent(event);
    }
    void contextMenuEvent(QContextMenuEvent* event) override
    {
        auto* item = event->reason() == QContextMenuEvent::Keyboard ? currentItem() : itemAt(event->pos());
        if (item && openMenu) {
            setCurrentItem(item);
            openMenu(item, event->globalPos());
            event->accept();
        }
    }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        viewport()->setCursor(itemAt(event->pos()) ? Qt::PointingHandCursor : Qt::ArrowCursor);
        QTreeWidget::mouseMoveEvent(event);
    }
    void keyPressEvent(QKeyEvent* event) override
    {
        if (auto* item = currentItem(); item && openMenu &&
            (event->key() == Qt::Key_Menu ||
             (event->key() == Qt::Key_F10 && event->modifiers() == Qt::ShiftModifier))) {
            const auto anchor = DeviceInventoryRow::menuRect(visualItemRect(item)).bottomRight();
            openMenu(item, viewport()->mapToGlobal(anchor));
            event->accept();
            return;
        }
        if (currentItem() && event->modifiers() == Qt::NoModifier &&
            (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space)) {
            event->accept();
            emit itemActivated(currentItem(), 0);
            return;
        }
        QTreeWidget::keyPressEvent(event);
    }
    bool event(QEvent* event) override
    {
        // Arrow keys and type-to-search belong to the focused list, even
        // when the robot page has window-wide jogging accelerators.
        if (event->type() == QEvent::ShortcutOverride) {
            const auto mods = static_cast<QKeyEvent*>(event)->modifiers();
            if (!(mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
                event->accept();
                return true;
            }
        }
        return QTreeWidget::event(event);
    }
};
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

QList<QLineEdit*> customFields(Ui::RobotWindow* ui)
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
    case DeviceManager::ROBOT: return ui->cbSelectedRobot;
    case DeviceManager::CONVEYOR: return ui->cbSelectedConveyor;
    case DeviceManager::ENCODER: return ui->cbSelectedEncoder;
    case DeviceManager::SLIDER: return ui->cbSelectedSlider;
    default: return ui->cbSelectedDevice;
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
        if (typeFor(id) == DeviceManager::CONVEYOR && ui->cbConveyorLinkToEncoder->findText(id) < 0)
            ui->cbConveyorLinkToEncoder->addItem(id);
}

void RobotWindow::addInventoryDevice(const QString& id)
{
    const int type = typeFor(id);
    if (type < 0 || m_inventoryIds.contains(id)) return;
    m_inventoryIds.append(id);
    if (type == DeviceManager::CONVEYOR && ui->cbConveyorLinkToEncoder->findText(id) < 0)
        ui->cbConveyorLinkToEncoder->addItem(id);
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
        if (m_onlineDevices.contains(id) || m_localJogDevices.contains(id))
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
    for (auto* selector : {ui->cbConveyorLinkToEncoder, ui->cbTrackingEncoderSource}) {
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
    m_deviceNavigation->setCurrentIndex(0);
    refreshDeviceInventory();
    refreshDetectorCameraRouting();
    return {};
}

void RobotWindow::setupDeviceInventory()
{
    ui->twDevices->tabBar()->hide();
    for (auto* field : customFields(ui)) {
        field->setProperty("defaultCommand", field->text());
        connect(field, &QLineEdit::textEdited, this, [this, field](const QString& value) {
            auto& vars = VariableManager::instance();
            vars.updateVarScoped(ProjectName, ui->cbSelectedConveyor->currentText() + ".Commands." + field->objectName(), value);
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
    auto* overview = new QWidget;
    auto* overviewLayout = new QVBoxLayout(overview);
    overviewLayout->setContentsMargins(0, 0, 0, 0);
    overviewLayout->setSpacing(4);
    auto* bar = new QWidget(overview);
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(12, 5, 8, 3);
    auto* heading = new QLabel(tr("Devices"), bar);
    heading->setObjectName("deviceOverviewHeading");
    row->addWidget(heading);
    row->addStretch();
    auto* add = new QToolButton(bar);
    add->setText(tr("+ Add device"));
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

    overviewLayout->addWidget(bar);
    auto* inventory = new InventoryList(overview);
    m_inventoryList = inventory;
    m_inventoryList->setObjectName(QStringLiteral("projectDeviceList"));
    m_inventoryList->setAccessibleName(tr("Project devices"));
    m_inventoryList->setColumnCount(1);
    m_inventoryList->setItemDelegate(new DeviceInventoryRow(m_inventoryList));
    m_inventoryList->setMouseTracking(true);
    m_inventoryList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_inventoryList->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_inventoryList->setHeaderHidden(true);
    m_inventoryList->setRootIsDecorated(false);
    m_inventoryList->setUniformRowHeights(true);
    m_inventoryList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_inventoryList->header()->setStretchLastSection(false);
    m_inventoryList->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    overviewLayout->addWidget(m_inventoryList, 1);
    m_deviceNavigation->addWidget(overview);

    auto* detail = new QWidget;
    auto* detailLayout = new QVBoxLayout(detail);
    detailLayout->setContentsMargins(0, 0, 0, 0);
    detailLayout->setSpacing(4);
    auto* nav = new QHBoxLayout;
    m_inventoryBack = new QToolButton(detail);
    m_inventoryBack->setText(tr("All devices"));
    m_inventoryBack->setArrowType(Qt::LeftArrow);
    m_inventoryBack->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_inventoryBack->setAccessibleName(tr("Back to all devices"));
    m_inventoryBack->setFocusPolicy(Qt::StrongFocus);
    nav->addWidget(m_inventoryBack);
    nav->addStretch();
    m_activeDeviceStatus = new QLabel(detail);
    nav->addWidget(m_activeDeviceStatus);
    detailLayout->addLayout(nav);
    ui->GeometryTabManagerLayout->removeWidget(ui->twDevices);
    detailLayout->addWidget(ui->twDevices, 1);
    m_deviceNavigation->addWidget(detail);
    m_deviceNavigation->addWidget(m_cameraDevicePage);
    ui->GeometryTabManagerLayout->addWidget(m_deviceNavigation);

    connect(m_inventoryBack, &QToolButton::clicked, this, [this, overview] {
        m_deviceNavigation->setCurrentWidget(overview);
        m_inventoryList->setFocus(Qt::OtherFocusReason);
        if (auto* last = m_inventoryList->currentItem()) m_inventoryList->scrollToItem(last);
    });
    const auto open = [this, overview](QTreeWidgetItem* item) {
        if (item && m_deviceNavigation->currentWidget() == overview)
            selectInventoryDevice(item->data(0, Qt::UserRole).toString());
    };
    connect(m_inventoryList, &QTreeWidget::itemClicked, this, open);
    connect(m_inventoryList, &QTreeWidget::itemActivated, this, open);
    inventory->openMenu = [this](QTreeWidgetItem* item, QPoint position) {
        const QString id = item->data(0, Qt::UserRole).toString();
        const QString name = item->text(0);
        auto* actions = new QMenu(m_inventoryList);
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
        actions->popup(position);
    };
    m_inventoryList->setAccessibleDescription(tr("Use the Menu key or Shift+F10 for device actions."));
    applyRemovedSerialDevicesToSelectors();
    for (auto* combo : {ui->cbRobotModel, ui->cbEncoderType, ui->cbConveyorLinkToEncoder, ui->cbConveyorType})
        connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { refreshDeviceInventory(); });
    connect(ui->cbLinkToConveyorX, &QCheckBox::toggled, this, [this] { refreshDeviceInventory(); });
    if (auto* tabs = ui->tRobot->findChild<QTabWidget*>("robotControlTabs")) {
        const auto title = [this, tabs](int index) {
            if (auto* label = ui->frame_12->findChild<QLabel*>("activeRobotName"))
                label->setText(friendly(deviceSelector(DeviceManager::ROBOT)->currentText())
                               + QStringLiteral(" · ") + tabs->tabText(index));
        };
        connect(tabs, &QTabWidget::currentChanged, this, title);
    }
    refreshDeviceInventory();
}

void RobotWindow::selectInventoryDevice(const QString& id)
{
    // Opening controls from Devices must not bounce navigation back to overview.
    if (m_scene) { const QSignalBlocker guard(m_scene); m_scene->selectDevice(id); }
    if (id.startsWith("camera") || id==QStringLiteral("industrialSetup")) {
        showCameraDevice(id);
        return;
    }
    const int t = typeFor(id);
    if (t < 0 || !m_inventoryIds.contains(id)) return;
    deviceSelector(t)->setCurrentIndex(getIDfromName(id));
    ui->twDevices->setCurrentIndex(t);
    const bool online = m_onlineDevices.contains(id);
    const QString action = online ? tr("Disconnect") : tr("Connect");
    const QString port = m_inventoryPorts.value(id, QStringLiteral("NONE"));
    const QList<QLabel*> titles = {ui->frame_12->findChild<QLabel*>("activeRobotName"),
                                  ui->label, ui->label_9, ui->label_15, ui->label_16};
    if (auto* title = titles.value(t)) {
        title->setText(friendly(id));
        title->setToolTip(tr("G-Script ID: %1").arg(id));
        if (t == DeviceManager::ROBOT) {
            if (auto* tabs = ui->tRobot->findChild<QTabWidget*>("robotControlTabs")) {
                tabs->setCurrentIndex(online ? 0 : 2);
                title->setText(friendly(id) + QStringLiteral(" · ") + tabs->tabText(tabs->currentIndex()));
            }
        }
    }
    switch (t) {
    case DeviceManager::ROBOT:
        ui->pbConnectRobot->setText(action); ui->lbComName->setText(port); break;
    case DeviceManager::CONVEYOR:
        updateConveyorConnectionButton(); ui->lbConveyorCOMName->setText(port); break;
    case DeviceManager::ENCODER:
        ui->pbConnectEncoder->setText(action); ui->lbEncoderCOMname->setText(port); break;
    case DeviceManager::SLIDER:
        ui->pbSlidingConnect->setText(action); ui->lbSliderCOMName->setText(port); break;
    case DeviceManager::DEVICE:
        ui->pbExternalControllerConnect->setText(action); ui->lbExternalCOMName->setText(port); break;
    }
    m_deviceNavigation->setCurrentIndex(1);
    refreshDeviceInventory();
    m_inventoryBack->setFocus(Qt::OtherFocusReason);
}

void RobotWindow::refreshDeviceInventory()
{
    if (!m_inventoryList) return;
    const QSignalBlocker block(m_inventoryList);
    const auto& vars = VariableManager::instance();
    const QString selected = selectedDeviceName(ui->twDevices->currentIndex());
    int row = 0;
    QVector<CellDevice> sceneDevices;
    for (int t = 0; t < prefixes.size(); ++t) {
        for (int n = 0; n < maxPerType; ++n) {
            const QString id = prefixes[t] + QString::number(n);
            if (!m_inventoryIds.contains(id)) continue;
            auto* item = m_inventoryList->topLevelItem(row);
            if (!item || item->data(0, Qt::UserRole).toString() != id) {
                item = new QTreeWidgetItem;
                item->setData(0, Qt::UserRole, id);
                m_inventoryList->insertTopLevelItem(row, item);
            }
            ++row;
            const bool online = m_onlineDevices.contains(id);
            bool reachable = online;
            QString status = online ? tr("Connected") : tr("Offline");
            QString modelName;
            bool virtualDevice = false;
            if (t == DeviceManager::ROBOT) {
                const auto model = vars.getVarScoped(ProjectName, id + ".Model");
                if (model.isValid() && !ui->cbRobotModel->itemText(model.toInt()).isEmpty())
                    modelName = ui->cbRobotModel->itemText(model.toInt());
            } else if (t == DeviceManager::CONVEYOR && vars.getVarScoped(ProjectName, id + ".ConveyorType").toInt() == 3) {
                // Custom commands can address different devices. Only claim a
                // single upstream transport when all configured commands agree.
                QSet<QString> targets;
                for (auto* field : customFields(ui)) {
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
            const QString verb = reachable || virtualDevice ? tr("Open controls") : tr("Set up");
            item->setText(0, name);
            item->setData(0, DeviceInventoryRow::Status, status);
            item->setData(0, DeviceInventoryRow::Reachable, reachable);
            item->setData(0, DeviceInventoryRow::Action, verb);
            item->setData(0, Qt::AccessibleTextRole, name + ", " + status + ", " + verb);
            item->setToolTip(0, name + "\n" + status + "\n" + tr("G-Script ID: %1").arg(id));
            if (m_deviceNavigation->currentIndex() == 1 && id == selected) {
                m_inventoryList->setCurrentItem(item);
                m_activeDeviceStatus->setText(status + (modelName.isEmpty() ? QString() : QStringLiteral(" · ") + modelName));
            }
        }
    }
    const auto cameras = CellScene::cameras(ProjectName, {m_liveVisionCamera, m_liveIndustrialCamera});
    for (const auto& camera : cameras) {
        auto* item = m_inventoryList->topLevelItem(row);
        if (!item || item->data(0, Qt::UserRole).toString() != camera.id) {
            item = new QTreeWidgetItem;
            m_inventoryList->insertTopLevelItem(row,item);
        }
        const QString status = isCameraOpenPending && camera.id == m_pendingCameraDevice
            ? tr("Connecting…") : camera.status;
        const QString reason = m_cameraConnectionErrors.value(camera.id);
        item->setData(0,Qt::UserRole,camera.id);
        item->setText(0,camera.name);
        item->setData(0,DeviceInventoryRow::Status,status);
        item->setData(0,DeviceInventoryRow::Reachable,camera.status==tr("Connected"));
        item->setData(0,DeviceInventoryRow::Action,camera.status==tr("Connected")?tr("Open controls"):tr("Set up"));
        item->setData(0,Qt::AccessibleTextRole,camera.name + ", " + status +
                                               (reason.isEmpty() ? QString() : ", " + reason));
        item->setToolTip(0,camera.name+" · "+status+"\n"+camera.id +
                            (reason.isEmpty() ? QString() : "\n" + reason));
        ++row;
    }
    while (m_inventoryList->topLevelItemCount()>row) delete m_inventoryList->takeTopLevelItem(row);
    refreshProgramTargets();
    refreshCameraDevices();
    if (m_scene) {
        m_scene->setDevices(sceneDevices+cameras);
        refreshSceneTrackingSelector();
        refreshSceneTracking();
    }
}
