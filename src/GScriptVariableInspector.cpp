#include "GScriptVariableInspector.h"

#include "VariableManager.h"

#include <QDoubleValidator>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QShortcut>
#include <QVBoxLayout>

#include <cmath>
#include <functional>
#include <utility>

namespace {
constexpr double maxDialValue = 1e12;
constexpr double turn = 6.283185307179586;
constexpr int ticksPerTurn = 24;

bool isNumeric(const QVariant& value)
{
    switch (value.userType()) {
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Float:
    case QMetaType::Double:
    case QMetaType::QString: {
        bool ok = false;
        const double number = value.toDouble(&ok);
        return ok && std::abs(number) <= maxDialValue;
    }
    default:
        return false;
    }
}

bool sameValue(const QVariant& left, const QVariant& right)
{
    return left.userType() == right.userType() && left == right;
}

class RotaryKnob final : public QWidget
{
public:
    explicit RotaryKnob(QWidget* parent, std::function<void(double)> step)
        : QWidget(parent), m_step(std::move(step))
    {
        setFixedSize(170, 170);
        setCursor(Qt::OpenHandCursor);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        const auto colors = palette();
        const QColor accent = colors.color(QPalette::Highlight);
        const QColor surface = colors.color(QPalette::Base);
        const QColor outline = colors.color(QPalette::Mid);
        const QColor text = colors.color(QPalette::Text);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(width() / 2.0, height() / 2.0);
        QFont font = p.font();
        font.setBold(true);
        p.setFont(font);

        for (int radius : {outerRadius, innerRadius}) {
            const bool active = radius == m_activeRing;
            p.setPen(QPen(active ? accent : outline, ringWidth + 2));
            p.drawEllipse(QPointF(), radius, radius);
            p.setPen(QPen(surface, ringWidth));
            p.drawEllipse(QPointF(), radius, radius);
            p.setPen(Qt::NoPen);
            p.setBrush(active ? accent : outline);
            for (int tick = 1; tick < ticksPerTurn; ++tick) {
                const double angle = (tick - ticksPerTurn / 4) * turn / ticksPerTurn;
                const QPointF mark(radius * std::cos(angle), radius * std::sin(angle));
                const double size = tick % 3 == 0 ? 1.8 : 1.1;
                p.drawEllipse(mark, size, size);
            }

            p.setPen(text);
            p.drawText(QRectF(-19, -radius - ringWidth / 2.0, 38, ringWidth), Qt::AlignCenter,
                       radius == outerRadius ? QStringLiteral("1") : QStringLiteral("0.1"));
            if (active) {
                const int edge = radius - 6;
                constexpr double arcUnitsPerRadian = 360.0 * 16.0 / turn;
                p.setPen(QPen(accent, 2.5, Qt::SolidLine, Qt::RoundCap));
                p.drawArc(QRectF(-edge, -edge, 2 * edge, 2 * edge),
                          qRound(-m_previousAngle * arcUnitsPerRadian) - 7 * 16, 14 * 16);
            }
        }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton)
            return;
        const QPointF delta = event->pos() - QPointF(width() / 2.0, height() / 2.0);
        const double radius = std::hypot(delta.x(), delta.y());
        if (radius < innerRadius - ringWidth / 2.0 || radius > outerRadius + ringWidth / 2.0)
            return;

        m_activeRing = radius < (innerRadius + outerRadius) / 2.0 ? innerRadius : outerRadius;
        m_previousAngle = std::atan2(delta.y(), delta.x());
        m_pendingAngle = 0.0;
        m_hasAngle = true;
        setCursor(Qt::ClosedHandCursor);
        update();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!m_activeRing)
            return;
        const QPointF delta = event->pos() - QPointF(width() / 2.0, height() / 2.0);
        if (std::hypot(delta.x(), delta.y()) < 16.0) {
            m_hasAngle = false;
            return;
        }

        const double angle = std::atan2(delta.y(), delta.x());
        if (m_hasAngle) {
            constexpr double tickAngle = turn / ticksPerTurn;
            m_pendingAngle += std::remainder(angle - m_previousAngle, turn);
            const int ticks = static_cast<int>(m_pendingAngle / tickAngle);
            if (ticks != 0) {
                m_pendingAngle -= ticks * tickAngle;
                m_step(ticks * (m_activeRing == outerRadius ? 1.0 : 0.1));
            }
        }
        m_previousAngle = angle;
        m_hasAngle = true;
        update();
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton)
            reset();
    }

    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::UngrabMouse || event->type() == QEvent::Hide)
            reset();
        return QWidget::event(event);
    }

private:
    void reset()
    {
        m_activeRing = 0;
        setCursor(Qt::OpenHandCursor);
        update();
    }

    static constexpr int outerRadius = 74;
    static constexpr int innerRadius = 52;
    static constexpr double ringWidth = 18.0;
    std::function<void(double)> m_step;
    int m_activeRing = 0;
    double m_previousAngle = 0.0;
    double m_pendingAngle = 0.0;
    bool m_hasAngle = false;
};
} // namespace

GScriptVariableInspector::GScriptVariableInspector(const QString& project, QWidget* viewport)
    : QFrame(viewport), m_project(project), m_title(new QLabel(this)),
      m_description(new QLabel(this)), m_status(new QLabel(this)),
      m_knob(new RotaryKnob(this, [this](double amount) { stepBy(amount); })),
      m_input(new QLineEdit(m_knob)), m_applyButton(new QPushButton(tr("Apply"), this)),
      m_reloadButton(new QPushButton(tr("Reload"), this))
{
    setObjectName(QStringLiteral("gscriptVariableInspector"));
    setFrameShape(QFrame::StyledPanel);
    setAutoFillBackground(true);
    setFixedWidth(208);

    m_title->setTextFormat(Qt::PlainText);
    m_title->setObjectName(QStringLiteral("gscriptVariableTitle"));
    m_description->setTextFormat(Qt::PlainText);
    m_description->setWordWrap(true);
    m_description->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_knob->setObjectName(QStringLiteral("variableRotaryKnob"));
    m_knob->setToolTip(tr("Drag around a ring. Outer: 1. Inner: 0.1. Clockwise increases the value."));
    m_input->setObjectName(QStringLiteral("gscriptVariableValue"));
    m_input->setGeometry(46, 69, 78, 32);
    m_input->setAlignment(Qt::AlignCenter);
    m_input->setAccessibleName(tr("Variable value"));
    m_input->setToolTip(tr("Type a value and press Enter to apply."));
    auto* validator = new QDoubleValidator(-maxDialValue, maxDialValue, 16, m_input);
    auto locale = QLocale::c();
    locale.setNumberOptions(QLocale::RejectGroupSeparator);
    validator->setLocale(locale);
    m_input->setValidator(validator);
    m_applyButton->setObjectName(QStringLiteral("gscriptVariableApply"));
    m_applyButton->setProperty("controlRole", QStringLiteral("primary"));
    m_applyButton->setToolTip(tr("Update the shared variable. A running program can read it on its next access."));
    m_reloadButton->setObjectName(QStringLiteral("gscriptVariableReload"));
    m_reloadButton->setToolTip(tr("Discard the draft and load the current shared value."));

    auto* footer = new QHBoxLayout;
    footer->addWidget(m_status, 1);
    footer->addWidget(m_reloadButton);
    footer->addWidget(m_applyButton);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 9, 10, 9);
    layout->setSpacing(4);
    layout->addWidget(m_title);
    layout->addWidget(m_description);
    layout->addWidget(m_knob, 0, Qt::AlignHCenter);
    layout->addLayout(footer);

    connect(m_input, &QLineEdit::textChanged, this, &GScriptVariableInspector::updateActions);
    connect(m_input, &QLineEdit::returnPressed, this, &GScriptVariableInspector::apply);
    connect(m_applyButton, &QPushButton::clicked, this, &GScriptVariableInspector::apply);
    connect(m_reloadButton, &QPushButton::clicked, this, &GScriptVariableInspector::reload);
    connect(new QShortcut(QKeySequence(Qt::Key_Escape), this), &QShortcut::activated, this, &QWidget::hide);
    connect(&m_refreshTimer, &QTimer::timeout, this, &GScriptVariableInspector::refresh);
    m_refreshTimer.setInterval(150);
    hide();
}

void GScriptVariableInspector::inspect(const QString& name, const QRect& anchor, bool mayBeLocal)
{
    if (name.isEmpty()) {
        hide();
        return;
    }
    m_anchor = anchor;
    const bool needsReload = !isVisible() || m_name != name || m_mayBeLocal != mayBeLocal;
    m_name = name;
    m_mayBeLocal = mayBeLocal;
    m_title->setText(m_title->fontMetrics().elidedText(name, Qt::ElideMiddle, width() - 24));
    m_title->setToolTip(name);
    // Show the frame before calculating the visible layout's size.
    setUpdatesEnabled(false);
    show();
    if (needsReload)
        reload();
    else
        updateActions();
    raise();
    setUpdatesEnabled(true);
    m_refreshTimer.start();
}

void GScriptVariableInspector::hideEvent(QHideEvent* event)
{
    m_refreshTimer.stop();
    QFrame::hideEvent(event);
}

void GScriptVariableInspector::keyPressEvent(QKeyEvent* event)
{
    // QLineEdit may let Enter bubble after emitting returnPressed. Keep it out of the script.
    if (m_applyButton->hasFocus() && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter))
        apply();
    event->accept();
}

void GScriptVariableInspector::reload()
{
    auto& variables = VariableManager::instance();
    m_conflict = false;
    m_persistent = m_mayBeLocal ? QVariant() : variables.getPersistentVarScoped(m_project, m_name);
    m_value = m_persistent.isValid() || m_mayBeLocal ? m_persistent : variables.getVarScoped(m_project, m_name);
    const bool editable = isNumeric(m_persistent);
    m_knob->setVisible(editable);
    m_description->setVisible(!editable);
    if (!editable) {
        if (m_mayBeLocal)
            m_description->setText(tr("Function scope"));
        else if (!m_value.isValid())
            m_description->setText(tr("No shared value"));
        else {
            const QString text = m_value.toString();
            m_description->setText(text.isEmpty() ? tr("Read only") : text.left(120));
            m_description->setToolTip(tr("Read-only value"));
        }
    }

    m_initialText = editable ? QString::number(m_persistent.toDouble(), 'g', 16) : QString();
    m_input->setText(m_initialText);
    updateActions();
}

void GScriptVariableInspector::refresh()
{
    if (m_mayBeLocal || m_conflict)
        return;
    auto& variables = VariableManager::instance();
    const QVariant persistent = variables.getPersistentVarScoped(m_project, m_name);
    const QVariant value = persistent.isValid() ? persistent : variables.getVarScoped(m_project, m_name);
    if (sameValue(m_persistent, persistent) && sameValue(m_value, value))
        return;
    if (m_input->text() == m_initialText) {
        reload();
    } else {
        m_conflict = true;
        updateActions();
    }
}

void GScriptVariableInspector::updateActions()
{
    const bool editable = !m_knob->isHidden();
    m_applyButton->setVisible(editable && !m_conflict);
    m_applyButton->setEnabled(m_input->hasAcceptableInput() && m_input->text() != m_initialText);
    m_reloadButton->setVisible(m_conflict);
    m_status->setVisible(m_conflict);
    m_status->setText(m_conflict ? tr("Value changed") : QString());

    layout()->activate();
    const QSize size = sizeHint();
    resize(width(), size.height());
    constexpr int gap = 6;
    const QRect available = parentWidget()->rect().adjusted(gap, gap, -gap, -gap);
    const int below = m_anchor.bottom() + gap;
    const int y = below + height() <= available.bottom() ? below : m_anchor.top() - gap - height();
    move(qBound(available.left(), m_anchor.left(), qMax(available.left(), available.right() - width() + 1)),
         qBound(available.top(), y, qMax(available.top(), available.bottom() - height() + 1)));
}

void GScriptVariableInspector::apply()
{
    if (m_conflict || !m_applyButton->isEnabled() || m_applyButton->isHidden())
        return;
    const auto text = m_input->text();
    const QVariant value = m_persistent.userType() == QMetaType::QString
        ? QVariant(text) : QVariant(text.toDouble());
    if (VariableManager::instance().compareAndSetPersistentVarScoped(m_project, m_name, m_persistent, value)) {
        reload();
    } else {
        m_conflict = true;
        updateActions();
    }
}

void GScriptVariableInspector::stepBy(double amount)
{
    const double current = m_input->hasAcceptableInput() ? m_input->text().toDouble() : m_persistent.toDouble();
    m_input->setText(QString::number(qBound(-maxDialValue, current + amount, maxDialValue), 'g', 16));
}
