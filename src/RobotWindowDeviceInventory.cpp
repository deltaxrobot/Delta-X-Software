#include "RobotWindow.h"
#include "ui_RobotWindow.h"
#include "DeviceInventoryRow.h"
#include "CellScene.h"

#include <QHeaderView>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSignalBlocker>
#include <QTabBar>

namespace {

class InventoryList final : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;
protected:
    void mouseMoveEvent(QMouseEvent* event) override
    {
        viewport()->setCursor(itemAt(event->pos()) ? Qt::PointingHandCursor : Qt::ArrowCursor);
        QTreeWidget::mouseMoveEvent(event);
    }
    void keyPressEvent(QKeyEvent* event) override
    {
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
    if (m_inventoryIds.isEmpty()) m_inventoryIds.append("robot0");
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
    vars.updateVarScoped(ProjectName, rosterKey, m_inventoryIds);
    vars.scheduleSave();
    const int slot = getIDfromName(id);
    QMetaObject::invokeMethod(DeviceManagerInstance, "EnsureRegistered", Qt::QueuedConnection,
                              Q_ARG(int, type), Q_ARG(int, slot));
    refreshDeviceInventory();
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
            action->setEnabled(used < maxPerType);
        });
        connect(action, &QAction::triggered, this, [this, t] {
            for (int i = 0; i < maxPerType; ++i) {
                const QString id = prefixes[t] + QString::number(i);
                if (m_inventoryIds.contains(id)) continue;
                addInventoryDevice(id);
                selectInventoryDevice(id);
                break;
            }
        });
    }
    setupCameraDevices(menu);
    add->setMenu(menu);
    row->addWidget(add);

    overviewLayout->addWidget(bar);
    m_inventoryList = new InventoryList(overview);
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
    auto* copy = new QAction(tr("Copy G-Script ID"), m_inventoryList);
    connect(copy, &QAction::triggered, this, [this] {
        if (auto* item = m_inventoryList->currentItem())
            QApplication::clipboard()->setText(item->data(0, Qt::UserRole).toString());
    });
    m_inventoryList->addAction(copy);
    m_inventoryList->setContextMenuPolicy(Qt::ActionsContextMenu);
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
        ui->pbConveyorConnect->setText(action); ui->lbConveyorCOMName->setText(port); break;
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
    refreshCameraDevices();
    if (m_scene) {
        m_scene->setDevices(sceneDevices+cameras);
        refreshSceneTrackingSelector();
        refreshSceneTracking();
    }
}
