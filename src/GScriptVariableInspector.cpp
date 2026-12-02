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
#include <QScopedValueRollback>
#include <QShortcut>
#include <QTextEdit>
#include <QVBoxLayout>

#include <cmath>
#include <limits>
#include <utility>

namespace {
constexpr double maxDialValue = std::numeric_limits<double>::max();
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
        setFixedSize(diameter, diameter);
        setCursor(Qt::OpenHandCursor);
        // Exposed for tests and accessibility tools that need the ring geometry.
        setProperty("outerRadius", outerRadius);
        setProperty("innerRadius", innerRadius);
    }

    static constexpr int diameter = 104;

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
        if (std::hypot(delta.x(), delta.y()) < 12.0) {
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

    static constexpr int outerRadius = 45;
    static constexpr int innerRadius = 31;
    static constexpr double ringWidth = 12.0;
    std::function<void(double)> m_step;
    int m_activeRing = 0;
    double m_previousAngle = 0.0;
    double m_pendingAngle = 0.0;
    bool m_hasAngle = false;
};
} // namespace

GScriptVariableInspector::GScriptVariableInspector(const QString& project, QTextEdit* editor,
                                                     QWidget* parent, std::function<bool()> canEditSource)
    : QFrame(parent), m_project(project), m_editor(editor), m_canEditSource(std::move(canEditSource)),
      m_title(new QLabel(this)),
      m_description(new QLabel(this)), m_status(new QLabel(this)),
      m_knob(new RotaryKnob(this, [this](double amount) { stepBy(amount); })),
      m_input(new QLineEdit(this)),
      m_reloadButton(new QPushButton(tr("Reload"), this))
{
    setObjectName(QStringLiteral("gscriptVariableInspector"));
    setFrameShape(QFrame::StyledPanel);
    setAutoFillBackground(true);
    setFixedWidth(124);

    m_title->setTextFormat(Qt::PlainText);
    m_title->setObjectName(QStringLiteral("gscriptVariableTitle"));
    m_status->setObjectName(QStringLiteral("gscriptLiveSpeedStatus"));
    m_description->setTextFormat(Qt::PlainText);
    m_description->setWordWrap(true);
    m_description->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_knob->setObjectName(QStringLiteral("variableRotaryKnob"));
    m_knob->setToolTip(tr("Drag around a ring. Outer: 1. Inner: 0.1. Clockwise increases the value."));
    m_input->setObjectName(QStringLiteral("gscriptVariableValue"));
    // Under the rings, as wide as the panel, so signed coordinates such as
    // -385.25 stay readable whatever padding the theme gives line edits.
    m_input->setAlignment(Qt::AlignCenter);
    m_input->setAccessibleName(tr("Numeric value"));
    m_input->setToolTip(tr("Turn a ring or type a number and press Enter."));
    auto* validator = new QDoubleValidator(-maxDialValue, maxDialValue,
                                           std::numeric_limits<double>::max_digits10, m_input);
    auto locale = QLocale::c();
    locale.setNumberOptions(QLocale::RejectGroupSeparator);
    validator->setLocale(locale);
    m_input->setValidator(validator);
    m_reloadButton->setObjectName(QStringLiteral("gscriptVariableReload"));
    m_reloadButton->setToolTip(tr("Discard the draft and load the current shared value."));

    auto* footer = new QHBoxLayout;
    footer->addWidget(m_status, 1);
    footer->addWidget(m_reloadButton);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 4, 6, 4);
    layout->setSpacing(4);
    layout->addWidget(m_title);
    layout->addWidget(m_description);
    layout->addWidget(m_knob, 0, Qt::AlignHCenter);
    layout->addWidget(m_input);
    layout->addLayout(footer);

    connect(m_input, &QLineEdit::textChanged, this, &GScriptVariableInspector::updateActions);
    connect(m_input, &QLineEdit::returnPressed, this, &GScriptVariableInspector::apply);
    connect(m_reloadButton, &QPushButton::clicked, this, &GScriptVariableInspector::reload);
    connect(new QShortcut(QKeySequence(Qt::Key_Escape), this), &QShortcut::activated, this, &QWidget::hide);
    connect(m_editor, &QTextEdit::textChanged, this, [this] {
        if (!m_applyingNumber)
            hide();
    });
    connect(&m_refreshTimer, &QTimer::timeout, this, &GScriptVariableInspector::refresh);
    m_refreshTimer.setInterval(150);
    hide();
}

void GScriptVariableInspector::inspect(const QString& name, bool mayBeLocal)
{
    if (name.isEmpty()) {
        hide();
        return;
    }
    const bool needsReload = !isVisible() || !m_number.isNull() || m_name != name || m_mayBeLocal != mayBeLocal;
    m_number = {};
    m_name = name;
    m_mayBeLocal = mayBeLocal;
    m_title->setText(m_title->fontMetrics().elidedText(name, Qt::ElideMiddle, width() - 24));
    m_title->setToolTip(name);
    if (needsReload)
        reload();
    else
        updateActions();
    show();
    m_refreshTimer.start();
}

void GScriptVariableInspector::inspectNumber(const QTextCursor& number)
{
    if (!number.hasSelection() || number.document() != m_editor->document())
        return;
    if (isVisible() && !m_number.isNull() && m_number == number)
        return;
    m_number = number;
    m_title->setText(tr("Line %1").arg(number.blockNumber() + 1));
    m_title->setToolTip(number.selectedText());
    reload();
    show();
    m_refreshTimer.start();
}

void GScriptVariableInspector::setLiveSpeedAccess(
    std::function<std::optional<GScriptSyntax::LiveSpeed>(const QTextCursor&)> read,
    std::function<bool(const QTextCursor&, quint64, double)> queue)
{
    m_readLiveSpeed = std::move(read);
    m_queueLiveSpeed = std::move(queue);
}

void GScriptVariableInspector::hideEvent(QHideEvent* event)
{
    m_refreshTimer.stop();
    QFrame::hideEvent(event);
}

void GScriptVariableInspector::keyPressEvent(QKeyEvent* event)
{
    // QLineEdit may let Enter bubble after emitting returnPressed. Keep it out of the script.
    event->accept();
}

void GScriptVariableInspector::reload()
{
    m_conflict = false;
    m_liveSpeed.reset();
    if (!m_number.isNull()) {
        if (!sourceEditable() && m_readLiveSpeed)
            m_liveSpeed = m_readLiveSpeed(m_number);
        m_initialText = m_liveSpeed ? QString::number(m_liveSpeed->pending.value_or(m_liveSpeed->active), 'g', 16)
                                    : m_number.selectedText();
        m_title->setToolTip(m_number.selectedText());
        m_knob->setVisible(isNumeric(m_initialText));
        m_input->setVisible(m_knob->isVisibleTo(this));
        m_input->setText(m_initialText);
        updateActions();
        return;
    }
    auto& variables = VariableManager::instance();
    m_persistent = m_mayBeLocal ? QVariant() : variables.getPersistentVarScoped(m_project, m_name);
    m_value = m_persistent.isValid() || m_mayBeLocal ? m_persistent : variables.getVarScoped(m_project, m_name);
    const bool editable = isNumeric(m_persistent);
    m_knob->setVisible(editable);
    m_input->setVisible(editable);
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
    if (!m_number.isNull()) {
        const auto latest = !sourceEditable() && m_readLiveSpeed
            ? m_readLiveSpeed(m_number) : std::nullopt;
        const bool changedRun = bool(latest) != bool(m_liveSpeed) ||
                                (latest && latest->run != m_liveSpeed->run);
        if (changedRun) {
            reload();
        } else if (latest && (latest->active != m_liveSpeed->active || latest->pending != m_liveSpeed->pending)) {
            if (m_input->text() == m_initialText)
                reload();
            else
                m_liveSpeed = latest;
        }
        updateActions();
        return;
    }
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
    const bool literal = !m_number.isNull();
    const bool locked = literal && !m_liveSpeed && !sourceEditable();
    const bool hasKnob = !m_knob->isHidden();
    m_knob->setEnabled(!locked);
    m_input->setEnabled(!locked);
    m_input->setToolTip(m_liveSpeed && !m_liveSpeed->signedSpeed
        ? tr("Use a positive speed. Turn a ring or type a value and press Enter.")
        : tr("Turn a ring or type a number and press Enter."));
    if (literal) {
        m_description->setText(hasKnob ? tr("Stop the worker to edit.") : m_initialText);
        m_description->setToolTip({});
        m_description->setVisible(locked || !hasKnob);
    }
    m_reloadButton->setVisible(m_conflict);
    const bool pending = m_liveSpeed && m_liveSpeed->pending.has_value();
    m_status->setVisible(m_conflict || pending);
    m_status->setText(m_conflict ? tr("Value changed") : pending ? tr("Next cycle") : QString());
    m_status->setToolTip(pending ? tr("Current speed: %1").arg(m_liveSpeed->active) : QString());
}

void GScriptVariableInspector::apply()
{
    if (!isVisible() || m_conflict || !m_knob->isEnabled() || m_knob->isHidden() ||
        !m_input->hasAcceptableInput() || m_input->text() == m_initialText)
        return;
    const auto text = m_input->text();
    if (!m_number.isNull()) {
        if (m_liveSpeed) {
            if (m_queueLiveSpeed && m_queueLiveSpeed(m_number, m_liveSpeed->run, text.toDouble()))
                reload();
            else
                m_input->setText(m_initialText);
            return;
        }
        if (!sourceEditable() || m_number.document() != m_editor->document() ||
            m_number.selectedText() != m_initialText)
            return;
        const QScopedValueRollback editing(m_applyingNumber, true);
        int first = m_number.selectionStart();
        const QChar previous = first > 0 ? m_number.document()->characterAt(first - 1) : QChar();
        if ((previous == '+' || previous == '-') && (text.startsWith('+') || text.startsWith('-'))) {
            m_number.insertText(QStringLiteral(" ") + text);
            ++first;
        } else {
            m_number.insertText(text);
        }
        m_number.setPosition(first);
        m_number.setPosition(first + text.size(), QTextCursor::KeepAnchor);
        reload();
        return;
    }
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
    if (m_conflict || !m_knob->isEnabled())
        return;
    const double current = (m_input->hasAcceptableInput() ? m_input->text() : m_initialText).toDouble();
    m_input->setText(QString::number(qBound(-maxDialValue, current + amount, maxDialValue), 'g', 16));
    apply();
}

bool GScriptVariableInspector::sourceEditable() const
{
    return !m_editor->isReadOnly() && (!m_canEditSource || m_canEditSource());
}
