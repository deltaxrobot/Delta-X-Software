#include "DevicePillBar.h"

#include <QContextMenuEvent>
#include "UiTheme.h"
#include <QIconEngine>
#include <QKeyEvent>
#include <QPainter>
#include <QSignalBlocker>

namespace {
class StateIcon final : public QIconEngine {
public:
    explicit StateIcon(DevicePill::State state) : m_state(state) {}
    QIconEngine* clone() const override { return new StateIcon(m_state); }
    void paint(QPainter* painter, const QRect& rect, QIcon::Mode, QIcon::State) override
    {
        const QString role = m_state == DevicePill::Online ? QStringLiteral("success") :
            m_state == DevicePill::Connecting ? QStringLiteral("warning") :
            m_state == DevicePill::Virtual ? QStringLiteral("info") : QStringLiteral("muted");
        const QColor color = UiTheme::statusColor(role);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->translate(rect.center() + QPointF(0.5, 0.5));
        painter->scale(rect.width() / 12., rect.height() / 12.);
        painter->setPen(QPen(color, 1.4));
        painter->setBrush(m_state == DevicePill::Online ? QBrush(color) : Qt::NoBrush);
        const QRectF bounds(-3.5, -3.5, 7, 7);
        if (m_state == DevicePill::Connecting)
            painter->drawArc(bounds, 30 * 16, 275 * 16);
        else if (m_state == DevicePill::Virtual)
            painter->drawRoundedRect(bounds, 1, 1);
        else
            painter->drawEllipse(bounds);
        painter->restore();
    }
private:
    DevicePill::State m_state;
};

QIcon stateIcon(DevicePill::State state)
{
    static const QIcon icons[] = {
        QIcon(new StateIcon(DevicePill::Offline)), QIcon(new StateIcon(DevicePill::Online)),
        QIcon(new StateIcon(DevicePill::Connecting)), QIcon(new StateIcon(DevicePill::Virtual))
    };
    return icons[state];
}
}

DevicePillBar::DevicePillBar(QWidget* parent) : QTabBar(parent)
{
    setObjectName(QStringLiteral("devicePills"));
    setAccessibleName(tr("Project devices"));
    setAccessibleDescription(tr("Use the arrow keys to switch devices. Shift+F10 opens device actions."));
    setDrawBase(false);
    setExpanding(false);
    setUsesScrollButtons(true);
    setElideMode(Qt::ElideNone);
    setIconSize({12, 12});
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    setCursor(Qt::PointingHandCursor);
}

int DevicePillBar::indexOfDevice(const QString& id) const
{
    for (int i = 0; i < count(); ++i)
        if (tabData(i).toString() == id)
            return i;
    return -1;
}

void DevicePillBar::sync(const QVector<DevicePill>& devices, const QString& activeId, bool showIds)
{
    const QSignalBlocker guard(this);
    for (int i = 0; i < devices.size(); ++i) {
        const auto& d = devices.at(i);
        QString label = fontMetrics().elidedText(d.label, Qt::ElideRight, 155);
        if (showIds && d.id != QStringLiteral("industrialSetup"))
            label += QStringLiteral(" (%1)").arg(d.id);
        // Keep stable tabs in place across telemetry refreshes so horizontal
        // scrolling, focus and the active device survive status changes.
        if (tabData(i).toString() != d.id) {
            const int previous = indexOfDevice(d.id);
            if (previous >= 0)
                moveTab(previous, i);
            else {
                insertTab(i, label);
                setTabData(i, d.id);
            }
        }
        label.replace('&', "&&");
        if (tabText(i) != label)
            setTabText(i, label);
        const auto icon = stateIcon(d.state);
        if (tabIcon(i).cacheKey() != icon.cacheKey())
            setTabIcon(i, icon);
        const auto description = d.name + QStringLiteral(" · ") + d.status;
        setAccessibleTabName(i, description);
        setTabToolTip(i, d.name + QStringLiteral("\n") + d.status + QStringLiteral(" · ") + d.id
                      + tr("\nRight-click for actions"));
    }
    while (count() > devices.size())
        removeTab(count() - 1);
    const int active = indexOfDevice(activeId);
    if (active >= 0 && active != currentIndex())
        setCurrentIndex(active);
}

bool DevicePillBar::event(QEvent* event)
{
    if (event->type() == QEvent::KeyPress && currentIndex() >= 0) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Menu ||
            (key->key() == Qt::Key_F10 && key->modifiers() == Qt::ShiftModifier)) {
            emit customContextMenuRequested(tabRect(currentIndex()).center());
            return true;
        }
    }
    if (event->type() == QEvent::ShortcutOverride) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Left || key->key() == Qt::Key_Right) {
            event->accept();
            return true;
        }
    }
    return QTabBar::event(event);
}

void DevicePillBar::contextMenuEvent(QContextMenuEvent* event)
{
    const auto point = event->reason() == QContextMenuEvent::Keyboard
        ? tabRect(currentIndex()).center() : event->pos();
    if (tabAt(point) >= 0) {
        emit customContextMenuRequested(point);
        event->accept();
    }
}
