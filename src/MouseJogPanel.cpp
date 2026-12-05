#include "MouseJogPanel.h"
#include "MouseJogController.h"
#include "RelativeMouseCapture.h"
#include <QtWidgets>

MouseJogPanel::MouseJogPanel(DeviceCommandBroker* broker, QWidget* parent, RelativeMouseCapture* capture)
    : QWidget(parent), m_broker(broker), m_capture(capture ? capture : new RelativeMouseCapture(this))
{
    m_capture->setParent(this);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 4, 6, 4);
    m_pad = new QPushButton(this);
    m_pad->setObjectName("mouseJogPad");
    m_pad->setMinimumHeight(64);
    m_pad->setCursor(Qt::CrossCursor);
    m_pad->setCheckable(true);
    m_pad->setToolTip(tr("Move right for +X and up for +Y. Click or press Esc to stop."));
    layout->addWidget(m_pad);

    auto* options = new QHBoxLayout;
    m_gain = new QComboBox;
    m_gain->addItem(tr("Normal"), 0.15);
    m_gain->addItem(tr("Fine"), 0.03);
    m_gain->setToolTip(tr("XY sensitivity. Fine uses one fifth of normal travel."));
    m_wheel = new QCheckBox(tr("Wheel Z"));
    m_wheel->setToolTip(tr("Scroll up for +Z and down for −Z."));
    auto* settings = new QToolButton;
    settings->setText(tr("Settings"));
    settings->setCheckable(true);
    options->addWidget(m_gain);
    options->addWidget(m_wheel);
    options->addStretch();
    options->addWidget(settings);
    layout->addLayout(options);
    auto* details = new QWidget;
    auto* form = new QFormLayout(details);
    m_speed = new QDoubleSpinBox;
    m_speed->setRange(10, 150);
    m_speed->setValue(100);
    m_speed->setSuffix(tr(" mm/s"));
    form->addRow(tr("Speed limit"), m_speed);
    m_zStep = new QDoubleSpinBox;
    m_zStep->setRange(0.25, 2);
    m_zStep->setValue(1);
    m_zStep->setSuffix(tr(" mm"));
    form->addRow(tr("Wheel step"), m_zStep);
    m_raw = new QCheckBox(tr("Screen-edge tracking"));
    if (m_capture->available()) form->addRow(m_raw);
    else { m_raw->setParent(details); m_raw->hide(); }
    layout->addWidget(details);
    details->hide();
    connect(settings, &QToolButton::toggled, details, &QWidget::setVisible);
    m_status = new QLabel;
    m_status->setObjectName("mouseJogStatus");
    m_status->setWordWrap(true);
    m_status->setTextFormat(Qt::PlainText);
    layout->addWidget(m_status);
    updatePad();

    m_flush.setInterval(8);
    m_flush.setSingleShot(false);
    m_flush.setTimerType(Qt::PreciseTimer);
    connect(&m_flush, &QTimer::timeout, this, &MouseJogPanel::flush);
    m_rawWatch.setInterval(180);
    m_rawWatch.setSingleShot(true);
    connect(&m_rawWatch, &QTimer::timeout, this, [this] {
        m_error = tr("No relative mouse input. Click to retry with window tracking.");
        m_raw->setChecked(false);
        stop();
    });
    connect(m_capture, &RelativeMouseCapture::moved, this, [this](QPoint delta) {
        if (m_state != State::Following) return;
        m_rawSeen = true;
        m_rawWatch.stop();
        m_delta += delta;
    });
    connect(m_capture, &RelativeMouseCapture::scrolled, this, [this](int angle) {
        if (m_state != State::Following || !m_wheel->isChecked()) return;
        m_scroll += angle / 120.0;
    });
    connect(m_capture, &RelativeMouseCapture::released, this, &MouseJogPanel::stop);
    connect(m_capture, &RelativeMouseCapture::failed, this, [this](const QString& reason) {
        m_error = reason;
        m_raw->setChecked(false);
        stop();
    });
    connect(m_pad, &QPushButton::clicked, this, [this] {
        if (m_state == State::Idle) start();
        else stop();
    });
}

MouseJogPanel::~MouseJogPanel()
{
    stop();
}

void MouseJogPanel::setRobot(const QString& device, bool available, const QString& hint)
{
    if (device != m_device || !available) stop();
    if (device != m_device || available != m_available) m_error.clear();
    m_device = device;
    m_available = available;
    m_hint = hint;
    updatePad();
}

void MouseJogPanel::updatePad()
{
    m_pad->setChecked(m_state == State::Following);
    m_pad->setEnabled(m_available && m_state != State::Stopping);
    switch (m_state) {
    case State::Idle:
        m_pad->setText(tr("Click to control XY"));
        m_status->setText(m_available ? m_error : m_hint);
        break;
    case State::Preparing:
        m_pad->setText(tr("Reading position…   ·   Cancel"));
        m_status->clear();
        break;
    case State::Following:
        m_pad->setText(tr("Following XY   ·   Click or Esc to stop"));
        m_status->clear();
        break;
    case State::Stopping:
        m_pad->setText(tr("Stopping…"));
        m_status->setText(m_error);
        break;
    }
    m_status->setVisible(!m_status->text().isEmpty());
}

void MouseJogPanel::start()
{
    if (!m_available || m_session || !isVisible()) return;
    m_state = State::Preparing;
    m_error.clear();
    updatePad();
    qApp->installEventFilter(this);
    m_session = new MouseJogController(m_broker, m_device, this);
    m_session->setSpeed(m_speed->value());
    connect(m_session, &MouseJogController::prepared, this, [this] {
        if (m_state != State::Preparing || !m_session->beginHold()) { stop(); return; }
        if (m_raw->isChecked() && !m_capture->start(m_pad)) {
            m_raw->setChecked(false);
            m_error = tr("Mouse capture unavailable. Click to retry with window tracking.");
            stop();
            return;
        }
        m_last = QCursor::pos();
        m_state = State::Following;
        m_flush.start();
        updatePad();
    });
    connect(m_session, &MouseJogController::failed, this, [this](const QString& reason) {
        m_error = reason;
        stop();
        updatePad();
    });
    connect(m_session, &MouseJogController::settled, this, &MouseJogPanel::finish);
    if (!m_session->start()) stop();
}

void MouseJogPanel::flush()
{
    if (m_state != State::Following) return;
    // Sampling the foreground pointer also covers native child views and widgets
    // with no mouse tracking, without changing their input policies or grabbing.
    const QPoint point = QCursor::pos();
    if (!m_capture->active()) {
        if (!window()->rect().contains(window()->mapFromGlobal(point))) {
            stop();
            return;
        }
        m_delta = point - m_last;
    } else if (!m_rawSeen && point != m_last && !m_rawWatch.isActive()) {
        m_rawWatch.start();
    }
    m_last = point;
    if (m_delta.isNull() && m_scroll == 0) return;
    const double gain = m_gain->currentData().toDouble();
    const auto delta = m_delta;
    const double z = m_scroll * m_zStep->value();
    m_delta = {};
    m_scroll = 0;
    m_session->addInput(delta.x() * gain, -delta.y() * gain, z);
}

void MouseJogPanel::clearInput()
{
    qApp->removeEventFilter(this);
    m_flush.stop();
    m_rawWatch.stop();
    m_rawSeen = false;
    m_capture->stop();
    m_delta = {};
    m_scroll = 0;
}

void MouseJogPanel::stop()
{
    if (m_state == State::Idle || m_state == State::Stopping) return;
    m_state = State::Stopping;
    clearInput();
    updatePad();
    const bool draining = m_session->hasStream();
    m_session->shutdown();
    if (!draining) finish();
}

void MouseJogPanel::finish()
{
    if (m_session) {
        m_session->disconnect(this);
        m_session->deleteLater();
        m_session = nullptr;
    }
    m_state = State::Idle;
    updatePad();
}

void MouseJogPanel::hideEvent(QHideEvent* event)
{
    stop();
    QWidget::hideEvent(event);
}

bool MouseJogPanel::eventFilter(QObject* object, QEvent* event)
{
    if (m_state != State::Following && m_state != State::Preparing) return false;
    auto* target = qobject_cast<QWidget*>(object);
    switch (event->type()) {
    case QEvent::ApplicationDeactivate:
        stop();
        break;
    case QEvent::WindowDeactivate:
        if (object == window() || object == window()->windowHandle()) stop();
        break;
    case QEvent::Leave:
        if ((object == window() || object == window()->windowHandle()) && !m_capture->active()) stop();
        break;
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress:
        if (static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            event->accept();
            if (event->type() == QEvent::KeyPress) stop();
            return true;
        }
        break;
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
        if (!target) break;
        stop();
        // A stop click must never also activate Home or another motion button.
        return !qobject_cast<QTabBar*>(target);
    case QEvent::Wheel:
        if (!target) break;
        if (m_state == State::Following && !m_capture->active() && m_wheel->isChecked()) {
            m_scroll += static_cast<QWheelEvent*>(event)->angleDelta().y() / 120.0;
        }
        return true;
    default: break;
    }
    return false;
}
