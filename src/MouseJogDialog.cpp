#include "MouseJogDialog.h"
#include "MouseJogController.h"
#include "RelativeMouseCapture.h"
#include "UiTheme.h"
#include <QtWidgets>

namespace {
// A palette-aware input surface. The marker represents the cursor, not measured
// robot position; all motion continues through MouseJogController.
class MousePad final : public QLabel
{
public:
    explicit MousePad(QWidget* parent) : QLabel(parent) {
        setMinimumSize(320, 220);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::CrossCursor);
        setAccessibleName(tr("XY mouse control pad"));
        setAccessibleDescription(tr("Hold the left mouse button and drag. Right is positive X, up is positive Y. Scroll while holding to change Z. Release to brake."));
    }
    MouseJogController::State state = MouseJogController::State::Preparing;
    bool continuous = false;
    bool toggle = false;
    QPointF marker;
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF bounds = QRectF(rect()).adjusted(1, 1, -1, -1);
        const QColor ink = palette().color(QPalette::Text);
        const QColor muted = palette().color(QPalette::PlaceholderText);
        const QColor accent = palette().color(QPalette::Highlight);
        QColor line = ink;
        line.setAlpha(25);
        p.setPen(QPen(state == MouseJogController::State::Following || hasFocus() ? accent : line, 1.5));
        p.setBrush(palette().brush(QPalette::Base));
        p.drawRoundedRect(bounds, 12, 12);
        p.save();
        p.setClipRect(bounds.adjusted(12, 12, -12, -12));
        p.setPen(QPen(line, 1));
        const QPointF center = bounds.center();
        for (int x = 24; x < width(); x += 24)
            for (int y = 24; y < height(); y += 24) p.drawPoint(x, y);
        p.drawLine(QPointF(40, center.y()), QPointF(width() - 40, center.y()));
        p.drawLine(QPointF(center.x(), 36), QPointF(center.x(), height() - 36));
        p.setPen(muted);
        p.drawText(QRectF(0, 12, width(), 22), Qt::AlignCenter, tr("↑  +Y"));
        p.drawText(QRectF(0, height() - 34, width(), 22), Qt::AlignCenter, tr("−Y  ↓"));
        p.drawText(QRectF(14, center.y() - 12, 65, 24), Qt::AlignLeft | Qt::AlignVCenter, tr("−X  ←"));
        p.drawText(QRectF(width() - 79, center.y() - 12, 65, 24), Qt::AlignRight | Qt::AlignVCenter, tr("→  +X"));
        QString title;
        using State = MouseJogController::State;
        switch (state) {
        case State::Preparing: title = tr("Preparing…"); break;
        case State::Ready: title = toggle ? tr("Click to start") : tr("Hold to move"); break;
        case State::Following: title = toggle ? tr("Click to pause") : tr("Release to pause"); break;
        case State::Braking: title = tr("Braking…"); break;
        case State::Unavailable: title = tr("Unavailable"); break;
        }
        QRectF message(center.x() - 136, center.y() - 24, 272, 48);
        p.setPen(Qt::NoPen);
        p.setBrush(palette().brush(QPalette::Base));
        p.drawRoundedRect(message, 10, 10);
        QFont titleFont = font(); titleFont.setPointSizeF(font().pointSizeF() + 3); titleFont.setWeight(QFont::DemiBold);
        p.setFont(titleFont); p.setPen(ink);
        p.drawText(message, Qt::AlignCenter, title);
        if (state == State::Following && !continuous) {
            p.setPen(QPen(accent, 2)); p.setBrush(Qt::NoBrush);
            p.drawEllipse(marker, 9, 9);
            p.drawLine(marker + QPointF(-14, 0), marker + QPointF(14, 0));
            p.drawLine(marker + QPointF(0, -14), marker + QPointF(0, 14));
        }
        p.restore();
    }
};
}

MouseJogDialog::MouseJogDialog(DeviceCommandBroker* broker, const QString& device, QWidget* parent,
                               RelativeMouseCapture* capture)
    : QDialog(parent), m_controller(new MouseJogController(broker, device, this))
{
    setWindowTitle(tr("Mouse control · %1").arg(device));
    setModal(true);
    resize(700, 540);
    m_capture = capture ? capture : new RelativeMouseCapture(this);
    m_capture->setParent(this);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 20, 20, 16);
    layout->setSpacing(12);

    auto* heading = new QHBoxLayout;
    auto* deviceLabel = new QLabel(device, this);
    deviceLabel->setProperty("settingsLabel", true);
    heading->addWidget(deviceLabel);
    heading->addStretch();
    auto* badge = new QLabel(this);
    badge->setObjectName(QStringLiteral("mouseJogState"));
    heading->addWidget(badge);
    layout->addLayout(heading);

    auto* controls = new QWidget(this);
    auto* settings = new QHBoxLayout(controls);
    settings->setSpacing(12);
    settings->setContentsMargins(0, 0, 0, 0);
    const auto spin = [this, settings](const QString& name, const QString& text,
                                     double low, double high, double value, const QString& suffix) {
        auto* column = new QVBoxLayout;
        auto* label = new QLabel(text, this);
        label->setProperty("settingsLabel", true);
        auto* control = new QDoubleSpinBox(this);
        control->setObjectName(name);
        control->setRange(low, high);
        control->setDecimals(2);
        control->setValue(value);
        control->setSuffix(suffix);
        control->setKeyboardTracking(false);
        control->setAccessibleName(text);
        label->setBuddy(control);
        column->addWidget(label);
        column->addWidget(control);
        settings->addLayout(column, 1);
        return control;
    };
    m_scale = spin(QStringLiteral("mouseJogSensitivity"), tr("Sensitivity"), 0.01, 1.0, 0.15, tr(" mm/pixel"));
    m_scale->setSingleStep(0.01);
    m_zStep = spin(QStringLiteral("mouseJogZStep"), tr("Z step"), 0.25, 2.0, 1.0, tr(" mm/notch"));
    m_zStep->setSingleStep(0.25);
    m_zStep->setToolTip(tr("One wheel notch moves this distance on Z. Scroll up for +Z, down for −Z, while control is active."));
    auto* speed = spin(QStringLiteral("mouseJogSpeed"), tr("Speed"), 10, 150, 100, tr(" mm/s"));
    speed->setDecimals(0);
    speed->setSingleStep(10);
    speed->setToolTip(tr("Maximum requested speed. Actual speed depends on the robot's motion limits."));
    connect(speed, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this](double value) { m_controller->setSpeed(float(value)); });
    layout->addWidget(controls);

    auto* options = new QWidget(this);
    options->setObjectName(QStringLiteral("mouseJogOptions"));
    auto* modeRow = new QHBoxLayout(options);
    modeRow->setContentsMargins(0, 0, 0, 0);
    auto* modeLabel = new QLabel(tr("Activation"), this);
    m_mode = new QComboBox(this);
    m_mode->setObjectName(QStringLiteral("mouseJogActivation"));
    m_mode->addItem(tr("Click to toggle"));
    m_mode->addItem(tr("Hold to move"));
    m_mode->setAccessibleName(tr("Mouse control activation"));
    m_mode->setCurrentIndex(m_capture->available() ? 0 : 1);
    m_mode->setToolTip(tr("Click to toggle requires continuous capture. Control always starts paused."));
    modeLabel->setBuddy(m_mode);
    modeRow->addWidget(modeLabel);
    modeRow->addWidget(m_mode);
    modeRow->addStretch();
    options->hide();
    layout->addWidget(options);
    auto* pad = new MousePad(this);
    pad->setObjectName(QStringLiteral("mouseJogPad"));
    m_pad = pad;
    m_pad->installEventFilter(this);
    layout->addWidget(pad, 1);
    m_continuous = new QCheckBox(tr("Continuous capture"), this);
    m_continuous->setObjectName(QStringLiteral("mouseJogContinuous"));
    m_continuous->setChecked(m_capture->available());
    m_continuous->setEnabled(m_capture->available());
    m_continuous->setToolTip(m_capture->available()
        ? tr("Hide and lock the cursor during control. Mouse movement continues without a pad or screen-edge limit. Pausing restores the cursor.")
        : tr("Available on macOS and Windows. Without capture, use hold-to-move; leaving the pad brakes."));
    modeRow->addWidget(m_continuous);
    const auto updateScaleUnits = [this, pad]() {
        pad->continuous = m_continuous->isChecked();
        pad->update();
        m_scale->setSuffix(m_continuous->isChecked() ? tr(" mm/count") : tr(" mm/pixel"));
        m_scale->setToolTip(m_continuous->isChecked()
            ? tr("Relative movement is independent of screen edges. Sensitivity depends on your mouse or trackpad; start with small movements.")
            : tr("At 0.15 mm/pixel, 100 cursor pixels requests 15 mm. Leaving the pad stops this mode."));
    };
    updateScaleUnits();
    connect(m_continuous, &QCheckBox::toggled, this, [this, updateScaleUnits]() {
        endDrag();
        if (!m_continuous->isChecked()) m_mode->setCurrentIndex(1);
        updateScaleUnits();
        updateMode();
    });
    connect(m_mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
        endDrag();
        if (clickMode()) {
            if (!m_capture->available()) m_mode->setCurrentIndex(1);
            else m_continuous->setChecked(true);
        }
        updateMode();
    });
    connect(m_capture, &RelativeMouseCapture::moved, this, [this](QPoint delta) {
        if (m_dragging && m_capture->active())
            m_controller->addInput(float(delta.x() * m_scale->value()), float(-delta.y() * m_scale->value()), 0);
    });
    connect(m_capture, &RelativeMouseCapture::released, this, &MouseJogDialog::endDrag);

    auto* feedback = new QHBoxLayout;
    auto* status = new QLabel(this);
    status->setObjectName(QStringLiteral("mouseJogStatus"));
    status->setWordWrap(true);
    status->hide();
    feedback->addWidget(status, 1);
    auto* remaining = new QLabel(tr("0.00 mm"), this);
    remaining->setObjectName(QStringLiteral("mouseJogRemaining"));
    remaining->setToolTip(tr("Distance from the last acknowledged endpoint to the mouse target. This is not an encoder measurement."));
    heading->addWidget(remaining);
    layout->addLayout(feedback);
    connect(m_controller, &MouseJogController::statusChanged, this, [this, status](const QString& text) {
        status->setText(text);
        status->setVisible(m_controller->state() == MouseJogController::State::Unavailable);
        if (m_controller->state() == MouseJogController::State::Ready ||
            m_controller->state() == MouseJogController::State::Following) updateMode();
    });
    connect(m_controller, &MouseJogController::statusChanged, this, [this]() {
        if (m_dragging && !m_controller->ready()) endDrag();
    });
    connect(m_controller, &MouseJogController::stateChanged, this, [this]() { updateState(); });
    connect(m_capture, &RelativeMouseCapture::failed, this, [this, status](const QString& reason) {
        endDrag();
        status->setText(reason);
        status->show();
    });
    connect(m_controller, &MouseJogController::remainingDistanceChanged, this,
            [remaining](float distance) { remaining->setText(tr("%1 mm").arg(distance, 0, 'f', 2)); });

    auto* warning = new QLabel(this);
    warning->setObjectName(QStringLiteral("mouseJogWarning"));
    warning->setWordWrap(true);
    warning->setProperty("statusRole", "warning");
    layout->addWidget(warning);
    auto* detailsToggle = new QToolButton(this);
    detailsToggle->setObjectName(QStringLiteral("mouseJogHelpToggle"));
    detailsToggle->setText(QStringLiteral("?"));
    detailsToggle->setToolTip(tr("Guide and motion details"));
    detailsToggle->setAccessibleName(tr("Mouse control help"));
    detailsToggle->setProperty("iconOnly", true);
    detailsToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    detailsToggle->setCheckable(true);
    detailsToggle->setProperty("controlRole", "quiet");
    auto* details = new QScrollArea(this);
    details->setObjectName(QStringLiteral("mouseJogHelp"));
    details->setWidgetResizable(true);
    details->setMinimumHeight(120);
    details->setMaximumHeight(150);
    details->setVisible(false);
    auto* content = new QWidget(details);
    auto* helpLayout = new QVBoxLayout(content);
    auto* note = new QLabel(tr(
        "<b>Before moving</b><br>Home the robot and clear its workspace. Start with small movements. "
        "Stay active until the target is reached; pausing cancels the unsent target.<br><br>"
        "<b>Stopping & resuming</b><br>In Click to toggle, click once in the pad to start, then click again to pause. "
        "In Hold to move, release to pause. Right-click, Esc or switching windows also brakes. "
        "Esc pauses first; when already paused it closes the window. "
        "Continuous capture hides and locks the pointer so movement has no screen-edge limit. "
        "Without capture, leaving the pad brakes. Wait for Ready before starting again.<br><br>"
        "<b>Motion behavior</b><br>Live prediction can aim up to 3 mm ahead and expires after 80 ms without input. "
        "Stopping or reversing may overshoot; a reversal can briefly continue in the old direction while braking. "
        "Up to two committed moves and a braking tail can finish after pausing. The 250 ms queue target is an estimate, "
        "not a measured or guaranteed stop time. Tracking may lag if mouse input exceeds the speed limit.<br><br>"
        "<b>Controller settings</b><br>Adaptive follower v2 uses G90 and F/A/J/S/E. Closing resets modal edge speeds; "
        "programs should set their own motion profile."), content);
    note->setWordWrap(true);
    helpLayout->addWidget(note);
    auto* metrics = new QLabel(tr("Queued: 0/2 · Motion + braking estimate: 0 ms"), content);
    metrics->setObjectName(QStringLiteral("mouseJogStreamMetrics"));
    metrics->setWordWrap(true);
    helpLayout->insertWidget(0, metrics);
    details->setWidget(content);
    layout->addWidget(details);
    connect(m_controller, &MouseJogController::streamMetricsChanged, this,
            [metrics](int count, double seconds) {
        metrics->setText(tr("Queued: %1/2 · Motion + braking estimate: %2 ms").arg(count).arg(qRound(seconds * 1000)));
    });
    connect(detailsToggle, &QToolButton::toggled, this, [details, detailsToggle](bool shown) {
        details->setVisible(shown);

    });
    auto* footer = new QHBoxLayout;
    auto* optionsToggle = new QToolButton(this);
    optionsToggle->setText(tr("Options"));
    optionsToggle->setCheckable(true);
    optionsToggle->setProperty("controlRole", "quiet");
    optionsToggle->setToolTip(tr("Activation mode and continuous capture"));
    connect(optionsToggle, &QToolButton::toggled, options, &QWidget::setVisible);
    footer->addWidget(optionsToggle);
    footer->addWidget(detailsToggle);
    auto* pauseHint = new QLabel(tr("Esc · Pause"), this);
    pauseHint->setProperty("settingsLabel", true);
    pauseHint->setToolTip(tr("Click again, right-click or press Esc to pause. In Hold to move, release to pause."));
    footer->addWidget(pauseHint);
    footer->addStretch();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    buttons->button(QDialogButtonBox::Close)->setAutoDefault(false);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    footer->addWidget(buttons);
    layout->addLayout(footer);
    updateState();
    updateMode();
    QTimer::singleShot(0, this, [this]() { if (isVisible()) m_controller->start(); });
}

void MouseJogDialog::updateState()
{
    using State = MouseJogController::State;
    const State state = m_controller->state();
    auto* pad = static_cast<MousePad*>(m_pad);
    pad->state = state;
    pad->update();
    auto* badge = findChild<QLabel*>(QStringLiteral("mouseJogState"));
    QString text, role;
    switch (state) {
    case State::Preparing: text = tr("Preparing"); role = QStringLiteral("info"); break;
    case State::Ready: text = tr("● Ready"); role = QStringLiteral("success"); break;
    case State::Following: text = tr("● Following"); role = QStringLiteral("info"); break;
    case State::Braking: text = tr("● Braking"); role = QStringLiteral("warning"); break;
    case State::Unavailable: text = tr("Unavailable"); role = QStringLiteral("danger"); break;
    }
    badge->setText(text);
    UiTheme::setStatusRole(badge, role);
    UiTheme::setStatusRole(findChild<QLabel*>(QStringLiteral("mouseJogStatus")),
                          state == State::Unavailable ? QStringLiteral("danger") : QStringLiteral("muted"));
    const bool idle = state != State::Following && state != State::Braking;
    m_mode->setEnabled(idle);
    m_scale->setEnabled(idle);
    m_zStep->setEnabled(idle);
    findChild<QDoubleSpinBox*>(QStringLiteral("mouseJogSpeed"))->setEnabled(idle);
    m_continuous->setEnabled(idle && m_capture->available());
    updateMode();
}

bool MouseJogDialog::clickMode() const { return m_mode->currentIndex() == 0; }

void MouseJogDialog::updateMode()
{
    const bool toggle = clickMode();
    auto* pad = static_cast<MousePad*>(m_pad);
    pad->toggle = toggle;
    pad->setMouseTracking(toggle);
    pad->setAccessibleDescription(toggle
        ? tr("Click once to start. Move for X/Y and scroll for Z. Click again, right-click or press Esc to pause.")
        : tr("Hold the left button and move for X/Y. Scroll for Z. Release, right-click or press Esc to pause."));
    pad->update();
    findChild<QLabel*>(QStringLiteral("mouseJogWarning"))->setText(
        tr("Braking takes time · Not an emergency stop"));
    auto* status = findChild<QLabel*>(QStringLiteral("mouseJogStatus"));
    if (m_controller->state() == MouseJogController::State::Ready)
        status->setText(toggle ? tr("Ready. Click inside the pad to start; no need to hold.")
                               : tr("Ready. Hold inside the pad to move."));
    else if (m_controller->state() == MouseJogController::State::Following)
        status->setText(toggle ? tr("Active · Click again or Esc to pause.")
                               : tr("Active · Release to pause."));
}

MouseJogDialog::~MouseJogDialog() { endDrag(); }

void MouseJogDialog::endDrag()
{
    m_dragging = false;
    m_capture->stop();
    m_controller->endHold();
}

bool MouseJogDialog::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != m_pad)
        return QDialog::eventFilter(watched, event);
    if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::RightButton) {
            endDrag();
            return true;
        }
        if (mouse->button() == Qt::LeftButton) {
            if (m_dragging && clickMode()) { endDrag(); return true; }
            // A double-click is never a second activation after a pause.
            if (event->type() == QEvent::MouseButtonDblClick) return true;
            if (clickMode() && (!m_continuous->isChecked() || !m_capture->available())) return true;
            m_capture->setHoldRequired(!clickMode());
            m_pad->setFocus(Qt::MouseFocusReason);
            m_lastPoint = mouse->position();
            static_cast<MousePad*>(m_pad)->marker = m_lastPoint;
            m_dragging = m_controller->beginHold();
            if (m_dragging && m_continuous->isChecked() && !m_capture->start(m_pad)) {
                endDrag();
                findChild<QLabel*>(QStringLiteral("mouseJogStatus"))->show();
                findChild<QLabel*>(QStringLiteral("mouseJogStatus"))->setText(
                    tr("Could not capture the mouse. Control is paused. Choose Hold to move and turn off continuous capture to use pad mode."));
            }
            return true;
        }
    } else if (event->type() == QEvent::MouseMove && m_dragging) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (!clickMode() && !(mouse->buttons() & Qt::LeftButton)) {
            endDrag();
        } else if (m_capture->active()) {
            // Raw input is authoritative; do not count the legacy move twice.
            return true;
        } else if (!m_pad->rect().contains(mouse->position().toPoint())) {
            endDrag();
        } else {
            const QPointF delta = mouse->position() - m_lastPoint;
            m_lastPoint = mouse->position();
            static_cast<MousePad*>(m_pad)->marker = m_lastPoint;
            m_pad->update();
            m_controller->addInput(float(delta.x() * m_scale->value()),
                                   float(-delta.y() * m_scale->value()), 0);
        }
        return true;
    } else if (event->type() == QEvent::Wheel) {
        auto* wheel = static_cast<QWheelEvent*>(event);
        // Windows can report NoButton for wheel events while the pad owns an
        // explicit mouse grab. m_dragging already proves that a valid hold is
        // active and is cleared on release, focus loss, Esc and capture faults.
        if (m_dragging)
            m_controller->addInput(0, 0, float(wheel->angleDelta().y() / 120.0 * m_zStep->value()));
        event->accept();
        return true;
    } else if ((event->type() == QEvent::MouseButtonRelease && !clickMode()) ||
               (event->type() == QEvent::Leave && !m_capture->active()) ||
               event->type() == QEvent::UngrabMouse) {
        endDrag();
    }
    return QDialog::eventFilter(watched, event);
}

bool MouseJogDialog::event(QEvent* event)
{
    if (event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape && (m_dragging ||
                m_controller->state() == MouseJogController::State::Braking)) {
            endDrag();
            return true;
        }
    }
    if (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::Hide) {
        endDrag();
    }
    return QDialog::event(event);
}

void MouseJogDialog::done(int result)
{
    endDrag();
    m_controller->shutdown();
    QDialog::done(result);
}
