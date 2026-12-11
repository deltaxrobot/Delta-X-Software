#include "MouseJogPanel.h"
#include "DeviceCommandBroker.h"
#include "DeviceReplies.h"
#include "MouseJogController.h"
#include <QtWidgets>
#include <cmath>

namespace {
const QString ProbeOwner = QStringLiteral("manual/mouse-view");
// A press this close to a taught point, in pixels, takes the point's XYZ.
constexpr double PointSnapPixels = 10;

std::optional<QVector3D> readPosition(const QString& reply)
{
    if (!DeviceReplies::position(reply.trimmed()))
        return std::nullopt;
    const auto axes = reply.trimmed().split(',');
    return QVector3D(axes[0].toFloat(), axes[1].toFloat(), axes[2].toFloat());
}

QDoubleSpinBox* millimetreBox(double low, double high, double value, int decimals = 1)
{
    auto* box = new QDoubleSpinBox;
    box->setRange(low, high);
    box->setDecimals(decimals);
    box->setValue(value);
    box->setSuffix(QStringLiteral(" mm"));
    box->setKeyboardTracking(false);
    return box;
}

QString xyz(QVector3D p)
{
    return QStringLiteral("X %1   Y %2   Z %3").arg(p.x(), 0, 'f', 1).arg(p.y(), 0, 'f', 1).arg(p.z(), 0, 'f', 1);
}
}

MouseJogPanel::MouseJogPanel(DeviceCommandBroker* broker, QWidget* parent)
    : QWidget(parent), m_broker(broker)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 4, 6, 4);

    auto* header = new QHBoxLayout;
    m_position = new QLabel;
    m_position->setObjectName(QStringLiteral("mouseJogPosition"));
    m_position->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_reachLabel = new QLabel;
    m_reachLabel->setObjectName(QStringLiteral("mouseJogReach"));
    m_reachLabel->setEnabled(false);
    header->addWidget(m_position);
    header->addStretch();
    header->addWidget(m_reachLabel);
    layout->addLayout(header);

    auto* modes = new QHBoxLayout;
    m_followButton = new QToolButton;
    m_followButton->setText(tr("Follow"));
    m_followButton->setObjectName(QStringLiteral("mouseJogFollow"));
    m_followButton->setToolTip(tr("Hold the left button: the robot follows the pointer until you release."));
    m_placeButton = new QToolButton;
    m_placeButton->setText(tr("Place"));
    m_placeButton->setObjectName(QStringLiteral("mouseJogPlace"));
    m_placeButton->setToolTip(tr("Click to set a target, then Go. The robot moves only when you press Go."));
    auto* modeGroup = new QButtonGroup(this);
    for (auto* button : {m_followButton, m_placeButton}) {
        button->setCheckable(true);
        button->setAutoRaise(false);
        modeGroup->addButton(button);
        modes->addWidget(button);
    }
    m_followButton->setChecked(true);
    modes->addStretch();
    m_targetLabel = new QLabel;
    m_targetLabel->setObjectName(QStringLiteral("mouseJogTarget"));
    m_targetLabel->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    modes->addWidget(m_targetLabel);
    m_goButton = new QPushButton(tr("Go"));
    m_goButton->setObjectName(QStringLiteral("mouseJogGo"));
    m_goButton->setToolTip(tr("Move to the target (Enter or double-click). While moving, stops the robot."));
    modes->addWidget(m_goButton);
    layout->addLayout(modes);

    m_map = new MouseWorkspaceMap;
    // Clicking the map takes focus, so Enter reaches this panel.
    m_map->setFocusPolicy(Qt::ClickFocus);
    layout->addWidget(m_map, 1);

    m_status = new QLabel;
    m_status->setObjectName(QStringLiteral("mouseJogStatus"));
    m_status->setWordWrap(true);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    // A fixed height: the map must not change size, and so move under the pointer, while held.
    m_status->setFixedHeight(m_status->fontMetrics().lineSpacing() * 2 + 2);
    layout->addWidget(m_status);

    auto* options = new QHBoxLayout;
    options->addWidget(new QLabel(tr("Speed")));
    m_speed = new QDoubleSpinBox;
    m_speed->setRange(10, 150);
    m_speed->setDecimals(0);
    m_speed->setValue(100);
    m_speed->setSuffix(tr(" mm/s"));
    m_speed->setObjectName(QStringLiteral("mouseJogSpeed"));
    m_speed->setToolTip(tr("Highest speed of mouse moves."));
    options->addWidget(m_speed);
    m_wheel = new QCheckBox(tr("Wheel Z"));
    m_wheel->setObjectName(QStringLiteral("mouseJogWheel"));
    m_wheel->setToolTip(tr("While holding, scroll up for +Z and down for -Z."));
    options->addWidget(m_wheel);
    options->addStretch();
    m_settingsButton = new QToolButton;
    m_settingsButton->setText(tr("Settings"));
    m_settingsButton->setCheckable(true);
    options->addWidget(m_settingsButton);
    layout->addLayout(options);

    m_settings = new QWidget;
    auto* form = new QFormLayout(m_settings);
    form->setContentsMargins(0, 0, 0, 0);
    m_floor = millimetreBox(-2000, 0, -400);
    m_floor->setObjectName(QStringLiteral("mouseJogFloor"));
    m_floor->setToolTip(tr("Mouse control never sends the tool below this Z (G-code coordinates)."));
    form->addRow(tr("Z floor"), m_floor);
    m_zStep = millimetreBox(0.25, 2, 1, 2);
    m_zStep->setObjectName(QStringLiteral("mouseJogWheelStep"));
    form->addRow(tr("Wheel step"), m_zStep);
    m_grid = millimetreBox(0, 50, 5);
    m_grid->setObjectName(QStringLiteral("mouseJogGrid"));
    m_grid->setSpecialValueText(tr("Off"));
    m_grid->setToolTip(tr("Place targets snap to this grid in X and Y. Hold Alt to place freely."));
    form->addRow(tr("Snap grid"), m_grid);
    m_rotation = new QComboBox;
    m_rotation->setObjectName(QStringLiteral("mouseJogRotation"));
    m_rotation->setToolTip(tr("Turn the map so it matches where you stand at the robot."));
    for (int turns = 0; turns < 4; ++turns)
        m_rotation->addItem(QStringLiteral("%1°").arg(turns * 90), turns);
    form->addRow(tr("Map rotation"), m_rotation);
    m_customReach = new QWidget;
    auto* reachForm = new QFormLayout(m_customReach);
    reachForm->setContentsMargins(0, 0, 0, 0);
    auto* note = new QLabel(tr("This model has no built-in reach. Enter the radius and Z range "
                               "the tool may use, in robot coordinates without the origin offset."));
    note->setWordWrap(true);
    reachForm->addRow(note);
    m_radius = millimetreBox(0, 1000, 0);
    m_radius->setSpecialValueText(tr("Not set"));
    m_zMin = millimetreBox(-2000, 0, 0);
    m_zMax = millimetreBox(-2000, 0, 0);
    m_radius->setObjectName(QStringLiteral("mouseJogRadius"));
    m_zMin->setObjectName(QStringLiteral("mouseJogZMin"));
    m_zMax->setObjectName(QStringLiteral("mouseJogZMax"));
    reachForm->addRow(tr("Reach radius"), m_radius);
    reachForm->addRow(tr("Lowest Z"), m_zMin);
    reachForm->addRow(tr("Highest Z"), m_zMax);
    form->addRow(m_customReach);
    layout->addWidget(m_settings);
    m_settings->hide();
    connect(m_settingsButton, &QToolButton::toggled, m_settings, &QWidget::setVisible);

    // A floor below the entered reach means nothing; start it at the lowest Z.
    connect(m_zMin, &QDoubleSpinBox::valueChanged, this, [this](double zMin) {
        if (!m_loading && m_floor->value() < zMin) m_floor->setValue(zMin);
    });
    for (auto* box : {m_floor, m_zStep, m_grid, m_radius, m_zMin, m_zMax})
        connect(box, &QDoubleSpinBox::valueChanged, this, [this] { saveSettings(); refresh(); });
    connect(m_rotation, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_map->setRotation(index);
        saveSettings();
    });
    connect(m_speed, &QDoubleSpinBox::valueChanged, this, [this](double speed) {
        if (m_session) m_session->setSpeed(float(speed));
    });
    connect(m_followButton, &QToolButton::clicked, this, [this] { setMode(Mode::Follow); });
    connect(m_placeButton, &QToolButton::clicked, this, [this] { setMode(Mode::Place); });
    connect(m_goButton, &QPushButton::clicked, this, [this] {
        if (m_state == State::Idle) go();
        else stop();
    });

    connect(m_map, &MouseWorkspaceMap::pressed, this, &MouseJogPanel::press);
    connect(m_map, &MouseWorkspaceMap::dragged, this, &MouseJogPanel::drag);
    connect(m_map, &MouseWorkspaceMap::released, this, &MouseJogPanel::release);
    connect(m_map, &MouseWorkspaceMap::wheeled, this, &MouseJogPanel::wheel);
    connect(m_map, &MouseWorkspaceMap::zPressed, this, &MouseJogPanel::zPress);
    connect(m_map, &MouseWorkspaceMap::zDragged, this, &MouseJogPanel::zDrag);
    connect(m_map, &MouseWorkspaceMap::zReleased, this, &MouseJogPanel::release);
    connect(m_map, &MouseWorkspaceMap::doubleClicked, this, &MouseJogPanel::doubleClick);

    connect(m_broker, &DeviceCommandBroker::ResponseForOwner, this,
            [this](const QString& owner, const QString&, const QString& reply, quint64 id) {
        if (owner == ProbeOwner && id && id == m_probe) probeReply(reply);
    }, Qt::QueuedConnection); // A synchronous provider replies before Submit returns the id.
    connect(m_broker, &DeviceCommandBroker::CommandRejected, this,
            [this](const QString& owner, const QString&, const QString&, const QString&) {
        if (owner == ProbeOwner && m_probe) probeDone();
    });
    connect(m_broker, &DeviceCommandBroker::CommandTimedOut, this,
            [this](quint64 id, const QString& owner, const QString&, const QString&) {
        if (owner == ProbeOwner && id == m_probe) probeDone();
    });
    refresh();
}

MouseJogPanel::~MouseJogPanel()
{
    stop();
}

void MouseJogPanel::setRobot(const QString& device, bool available, const QString& hint)
{
    const bool changed = device != m_device;
    if (changed || !available) stop();
    if (changed || available != m_available) m_error.clear();
    if (changed) {
        m_device = device;
        m_known.reset();
        m_place.reset();
        m_offset = {};
        loadSettings();
    }
    const bool becameAvailable = available && !m_available;
    m_available = available;
    m_hint = hint;
    if (changed || becameAvailable) requestPosition();
    refresh();
}

void MouseJogPanel::setRobotModel(const QString& model)
{
    if (model == m_model) return;
    stop();
    m_model = model;
    m_place.reset();
    loadSettings();
    refresh();
}

void MouseJogPanel::setPointSource(std::function<QVector<MousePoint>()> source)
{
    m_pointSource = std::move(source);
    refreshPoints();
}

void MouseJogPanel::refreshPoints()
{
    m_points = m_pointSource ? m_pointSource() : QVector<MousePoint>{};
    m_map->setPoints(m_points);
}

void MouseJogPanel::setMode(Mode mode)
{
    if (m_state != State::Idle) {
        // The buttons are disabled while moving; keep them showing the active mode.
        m_followButton->setChecked(m_mode == Mode::Follow);
        m_placeButton->setChecked(m_mode == Mode::Place);
        return;
    }
    m_mode = mode;
    m_followButton->setChecked(mode == Mode::Follow);
    m_placeButton->setChecked(mode == Mode::Place);
    if (mode == Mode::Place) refreshPoints();
    saveSettings();
    refresh();
}

MouseReach MouseJogPanel::reach() const
{
    const auto known = MouseReach::forModel(m_model);
    if (known.valid()) return known;
    return {m_radius->value(), m_zMin->value(), m_zMax->value()};
}

std::optional<QVector3D> MouseJogPanel::placeTarget() const
{
    if (!m_place) return std::nullopt;
    QVector3D allowed;
    if (!clampMouseTarget(reach(), m_offset, m_floor->value(), *m_place, &allowed)) return std::nullopt;
    return allowed;
}

void MouseJogPanel::loadSettings()
{
    if (m_device.isEmpty()) return;
    m_loading = true;
    QSettings settings;
    settings.beginGroup(QStringLiteral("MouseControl/") + m_device);
    const QString model = QString(m_model).remove(' ');
    m_radius->setValue(settings.value(model + QStringLiteral("/radius"), 0).toDouble());
    m_zMin->setValue(settings.value(model + QStringLiteral("/zMin"), 0).toDouble());
    m_zMax->setValue(settings.value(model + QStringLiteral("/zMax"), 0).toDouble());
    const auto r = reach();
    m_floor->setValue(settings.value(QStringLiteral("floorZ"), r.valid() ? r.zMin : m_floor->minimum()).toDouble());
    m_zStep->setValue(settings.value(QStringLiteral("wheelStep"), 1.0).toDouble());
    m_grid->setValue(settings.value(QStringLiteral("snapGrid"), 5.0).toDouble());
    m_rotation->setCurrentIndex(qBound(0, settings.value(QStringLiteral("rotation"), 0).toInt(), 3));
    m_map->setRotation(m_rotation->currentIndex());
    const bool place = settings.value(QStringLiteral("mode")).toString() == QStringLiteral("place");
    m_loading = false;
    if (m_state == State::Idle) {
        m_mode = place ? Mode::Place : Mode::Follow;
        m_followButton->setChecked(!place);
        m_placeButton->setChecked(place);
    }
    // A model without a built-in reach opens its settings so the operator sees what is missing.
    if (!MouseReach::forModel(m_model).valid() && !m_model.isEmpty())
        m_settingsButton->setChecked(true);
}

void MouseJogPanel::saveSettings()
{
    if (m_loading || m_device.isEmpty()) return;
    QSettings settings;
    settings.beginGroup(QStringLiteral("MouseControl/") + m_device);
    settings.setValue(QStringLiteral("floorZ"), m_floor->value());
    settings.setValue(QStringLiteral("wheelStep"), m_zStep->value());
    settings.setValue(QStringLiteral("snapGrid"), m_grid->value());
    settings.setValue(QStringLiteral("rotation"), m_rotation->currentIndex());
    settings.setValue(QStringLiteral("mode"), m_mode == Mode::Place ? QStringLiteral("place")
                                                                    : QStringLiteral("follow"));
    if (!MouseReach::forModel(m_model).valid()) {
        const QString model = QString(m_model).remove(' ');
        settings.setValue(model + QStringLiteral("/radius"), m_radius->value());
        settings.setValue(model + QStringLiteral("/zMin"), m_zMin->value());
        settings.setValue(model + QStringLiteral("/zMax"), m_zMax->value());
    }
}

void MouseJogPanel::refresh()
{
    const auto r = reach();
    const bool floorOk = r.valid() && m_floor->value() <= r.zMax - m_offset.z();
    const bool idle = m_state == State::Idle;
    const bool place = m_mode == Mode::Place;
    const bool active = m_available && floorOk;
    m_customReach->setVisible(!MouseReach::forModel(m_model).valid());
    m_settings->setEnabled(idle);
    m_followButton->setEnabled(idle);
    m_placeButton->setEnabled(idle);
    m_wheel->setVisible(!place);
    m_reachLabel->setText(r.valid()
        ? tr("%1  ·  R %2 mm  ·  Z %3 to %4").arg(m_model.isEmpty() ? tr("Robot") : m_model)
              .arg(r.radius, 0, 'f', 0).arg(r.zMin, 0, 'f', 0).arg(r.zMax, 0, 'f', 0)
        : tr("Reach not set"));

    std::optional<QVector3D> robot = m_known;
    std::optional<QVector3D> target;
    if (m_session && m_session->hasStream()) {
        robot = m_session->position();
        if (m_state == State::Following || m_state == State::Moving) target = m_session->target();
    }
    const auto placed = placeTarget();
    if (place && !target) target = placed;
    m_map->setReach(r, m_offset, m_floor->value());
    m_map->setRobot(robot);
    m_map->setTarget(target);
    m_map->setHoverWheel(place);
    m_map->setActive(active);
    m_position->setText(robot ? xyz(*robot) : tr("Position unknown"));

    m_targetLabel->setVisible(place);
    m_goButton->setVisible(place);
    QString targetText = tr("No target");
    if (placed) {
        targetText = (m_placeName.isEmpty() ? tr("Target") : m_placeName) + QStringLiteral("  ") + xyz(*placed);
        if ((*placed - *m_place).length() > 0.01f) targetText += tr("  (limited)");
    }
    m_targetLabel->setText(targetText);
    const bool moving = m_state == State::Preparing || m_state == State::Moving;
    m_goButton->setText(place && moving ? tr("Stop") : tr("Go"));
    m_goButton->setEnabled(place && (moving || (idle && active && placed)));

    QString message;
    if (!m_available) message = m_hint;
    else if (!r.valid()) message = tr("Enter the reach for %1 under Settings.")
                                       .arg(m_model.isEmpty() ? tr("this robot") : m_model);
    else if (!floorOk) message = tr("The Z floor is above the robot's reach. Lower it under Settings.");
    m_map->setMessage(message);

    QString status;
    switch (m_state) {
    case State::Idle:
        if (!m_error.isEmpty()) status = m_error;
        else if (!message.isEmpty()) status.clear();
        else if (!place)
            status = tr("Hold the map and the robot follows until you release. Hold the Z bar to move Z only.");
        else if (!placed)
            status = tr("Click to set a target; it snaps to points and the grid (Alt: free). Scroll to set Z.");
        else
            status = tr("Go, Enter or a double-click moves to the target.");
        break;
    case State::Preparing: status = tr("Reading the robot position..."); break;
    case State::Following:
        status = m_clamped ? tr("Held at the edge of the reach or the Z floor.")
                           : tr("Following. Release to stop.");
        break;
    case State::Moving: status = tr("Moving to the target. Esc or Stop halts the robot."); break;
    case State::Stopping: status = !m_error.isEmpty() ? m_error : tr("Stopping..."); break;
    }
    m_status->setText(status);
}

void MouseJogPanel::requestPosition()
{
    if (m_probe || m_session || !m_available || m_device.isEmpty() || !isVisible()) return;
    m_probeRaw = false;
    m_probe = m_broker->Submit(ProbeOwner, m_device, QStringLiteral("PositionOffset"),
                               DeviceCommandBroker::Origin::Manual, true, 3000);
}

void MouseJogPanel::probeReply(const QString& reply)
{
    const auto position = readPosition(reply);
    if (!position) { probeDone(); return; }
    if (!m_probeRaw) {
        m_known = position;
        m_probeRaw = true;
        m_probe = m_broker->Submit(ProbeOwner, m_device, QStringLiteral("Position"),
                                   DeviceCommandBroker::Origin::Manual, true, 3000);
        if (!m_probe) probeDone();
        refresh();
        return;
    }
    m_offset = *position - *m_known;
    probeDone();
}

void MouseJogPanel::probeDone()
{
    m_probe = 0;
    m_probeRaw = false;
    refresh();
    // A press that arrived while the position was being read starts now.
    if (m_state == State::Preparing && !m_session) launch();
}

void MouseJogPanel::press(QPointF millimetres)
{
    if (m_state != State::Idle) return;
    if (m_mode == Mode::Place) {
        place(millimetres);
        return;
    }
    m_pointer = millimetres;
    m_zDelta = 0;
    begin(Action::Map);
}

void MouseJogPanel::zPress(double z)
{
    if (m_state != State::Idle) return;
    if (m_mode == Mode::Place) {
        setPlaceZ(z);
        return;
    }
    m_zAim = z;
    begin(Action::Z);
}

void MouseJogPanel::begin(Action action)
{
    m_error.clear();
    m_action = action;
    m_clamped = false;
    m_state = State::Preparing;
    qApp->installEventFilter(this);
    if (!m_probe) launch();
    refresh();
}

void MouseJogPanel::launch()
{
    if (m_state != State::Preparing || m_session) return;
    m_session = new MouseJogController(m_broker, m_device, m_model, this);
    m_session->setLimits(reach(), m_floor->value());
    m_session->setSpeed(float(m_speed->value()));
    connect(m_session, &MouseJogController::prepared, this, [this] {
        if (m_state != State::Preparing || !m_session->beginHold()) { stop(); return; }
        m_known = m_anchor = m_session->position();
        m_offset = m_session->offset();
        if (m_action == Action::Go) {
            const auto target = placeTarget();
            m_state = State::Moving;
            if (!target || !m_session->goTo(*target)) stop();
            refresh();
            return;
        }
        m_state = State::Following;
        aim();
    });
    connect(m_session, &MouseJogController::moved, this, [this](QVector3D position, QVector3D) {
        m_known = position;
        refresh();
    });
    connect(m_session, &MouseJogController::clampedChanged, this, [this](bool clamped) {
        m_clamped = clamped;
        refresh();
    });
    connect(m_session, &MouseJogController::arrived, this, [this] {
        if (m_state == State::Moving) stop();
    });
    connect(m_session, &MouseJogController::failed, this, [this](const QString& reason) {
        m_error = reason;
        stop();
        refresh();
    });
    connect(m_session, &MouseJogController::settled, this, &MouseJogPanel::finish);
    if (!m_session->start()) stop();
    refresh();
}

void MouseJogPanel::aim()
{
    if (m_state != State::Following || !m_session) return;
    // Both are relative to where this hold started, so repeated aims do not drift.
    const QVector3D target = m_action == Action::Z
        ? QVector3D(m_anchor.x(), m_anchor.y(), float(m_zAim))
        : QVector3D(float(m_pointer.x()), float(m_pointer.y()), float(m_anchor.z() + m_zDelta));
    m_session->aim(target);
}

void MouseJogPanel::drag(QPointF millimetres)
{
    if (m_mode == Mode::Place) {
        if (m_state == State::Idle) place(millimetres);
        return;
    }
    m_pointer = millimetres;
    aim();
}

void MouseJogPanel::zDrag(double z)
{
    if (m_mode == Mode::Place) {
        if (m_state == State::Idle) setPlaceZ(z);
        return;
    }
    if (m_action != Action::Z) return;
    m_zAim = z;
    aim();
}

void MouseJogPanel::wheel(double notches)
{
    if (m_mode == Mode::Place) {
        if (m_state != State::Idle) return;
        const auto base = m_place ? m_place : m_known;
        if (base) setPlaceZ(base->z() + notches * m_zStep->value());
        return;
    }
    if (m_state != State::Following || m_action != Action::Map || !m_wheel->isChecked()) return;
    m_zDelta += notches * m_zStep->value();
    const double startZ = m_anchor.z();
    const double low = m_floor->value() - startZ;
    const double high = reach().zMax - m_offset.z() - startZ;
    m_zDelta = std::clamp(m_zDelta, std::min(low, 0.0), std::max(high, 0.0));
    aim();
}

void MouseJogPanel::doubleClick(QPointF millimetres)
{
    if (m_mode != Mode::Place || m_state != State::Idle) return;
    place(millimetres);
    go();
}

void MouseJogPanel::place(QPointF millimetres)
{
    const bool free = m_map->modifiers().testFlag(Qt::AltModifier);
    const int point = free ? -1 : m_map->pointNear(millimetres, PointSnapPixels);
    QVector3D target;
    if (point >= 0) {
        target = m_points[point].position;
        m_placeName = m_points[point].name;
    } else {
        double x = millimetres.x(), y = millimetres.y();
        const double grid = m_grid->value();
        if (!free && grid > 0) {
            x = std::round(x / grid) * grid;
            y = std::round(y / grid) * grid;
        }
        double z = m_place ? m_place->z() : m_known ? m_known->z() : reach().zMax - m_offset.z();
        target = QVector3D(float(x), float(y), float(z));
        m_placeName.clear();
    }
    m_place = target;
    m_place = placeTarget().value_or(target);
    refresh();
}

void MouseJogPanel::setPlaceZ(double z)
{
    const auto base = m_place ? m_place : m_known;
    if (!base) return;
    m_place = QVector3D(base->x(), base->y(), float(z));
    m_place = placeTarget().value_or(*m_place);
    m_placeName.clear();
    refresh();
}

bool MouseJogPanel::go()
{
    if (m_mode != Mode::Place || m_state != State::Idle || !placeTarget() || !m_goButton->isEnabled())
        return false;
    begin(Action::Go);
    return true;
}

void MouseJogPanel::release()
{
    if (m_mode == Mode::Follow) stop();
}

void MouseJogPanel::stop()
{
    if (m_state == State::Idle || m_state == State::Stopping) return;
    qApp->removeEventFilter(this);
    if (!m_session) {
        m_state = State::Idle;
        refresh();
        return;
    }
    m_state = State::Stopping;
    refresh();
    const bool draining = m_session->hasStream();
    m_session->shutdown();
    if (!draining) finish();
}

void MouseJogPanel::finish()
{
    if (m_session) {
        if (m_session->hasStream() || m_session->ready())
            m_known = m_session->position();
        m_session->disconnect(this);
        m_session->deleteLater();
        m_session = nullptr;
    }
    m_state = State::Idle;
    m_clamped = false;
    refresh();
    // Read where the braking tail actually ended.
    QTimer::singleShot(0, this, &MouseJogPanel::requestPosition);
}

void MouseJogPanel::keyPressEvent(QKeyEvent* event)
{
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && m_mode == Mode::Place) {
        event->accept();
        go();
        return;
    }
    QWidget::keyPressEvent(event);
}

void MouseJogPanel::hideEvent(QHideEvent* event)
{
    stop();
    QWidget::hideEvent(event);
}

void MouseJogPanel::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    refreshPoints();
    requestPosition();
}

bool MouseJogPanel::eventFilter(QObject* object, QEvent* event)
{
    if (m_state != State::Following && m_state != State::Preparing && m_state != State::Moving)
        return false;
    switch (event->type()) {
    case QEvent::ApplicationDeactivate:
        stop();
        break;
    case QEvent::WindowDeactivate:
        if (object == window() || object == window()->windowHandle()) stop();
        break;
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress:
        if (static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            event->accept();
            if (event->type() == QEvent::KeyPress) stop();
            return true;
        }
        break;
    default: break;
    }
    return false;
}
