#include "MouseWorkspaceMap.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <cmath>

namespace {
constexpr double BarWidth = 54;
constexpr double Gap = 10;
constexpr double Pad = 14;
constexpr double BarInset = 14;
const QColor FloorColor(226, 75, 74);

QString millimetres(double value)
{
    return QString::number(value, 'f', 0);
}
}

MouseWorkspaceMap::MouseWorkspaceMap(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("mouseWorkspaceMap"));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setFocusPolicy(Qt::NoFocus);
}

void MouseWorkspaceMap::setReach(const MouseReach& reach, QVector3D offset, double floorZ)
{
    m_reach = reach;
    m_offset = offset;
    m_floorZ = floorZ;
    update();
}

void MouseWorkspaceMap::setRotation(int quarterTurns)
{
    m_rotation = ((quarterTurns % 4) + 4) % 4;
    update();
}

void MouseWorkspaceMap::setPoints(const QVector<MousePoint>& points)
{
    m_points = points;
    update();
}

void MouseWorkspaceMap::setRobot(std::optional<QVector3D> position)
{
    m_robot = position;
    update();
}

void MouseWorkspaceMap::setTarget(std::optional<QVector3D> target)
{
    m_target = target;
    update();
}

void MouseWorkspaceMap::setMessage(const QString& text)
{
    m_message = text;
    update();
}

void MouseWorkspaceMap::setActive(bool active)
{
    m_active = active;
    setCursor(active ? Qt::CrossCursor : Qt::ArrowCursor);
    if (!active)
        endHold();
    update();
}

void MouseWorkspaceMap::endHold()
{
    const Hold hold = m_hold;
    m_hold = Hold::None;
    if (hold == Hold::Map) emit released();
    if (hold == Hold::Z) emit zReleased();
}

QRectF MouseWorkspaceMap::mapRect() const
{
    const double available = width() - BarWidth - Gap;
    const double side = std::max(20.0, std::min(available, double(height())));
    return {(available - side) / 2, (height() - side) / 2, side, side};
}

QRectF MouseWorkspaceMap::barRect() const
{
    return {width() - BarWidth, Pad, BarWidth, std::max(20.0, height() - 2 * Pad)};
}

QRectF MouseWorkspaceMap::zBar() const
{
    return barRect();
}

double MouseWorkspaceMap::scale() const
{
    const double radius = m_reach.valid() ? m_reach.radius : 200.0;
    return std::max(1.0, mapRect().width() / 2 - Pad) / radius;
}

QPointF MouseWorkspaceMap::turned(QPointF v, int quarterTurns) const
{
    switch (((quarterTurns % 4) + 4) % 4) {
    case 1: return {-v.y(), v.x()};
    case 2: return {-v.x(), -v.y()};
    case 3: return {v.y(), -v.x()};
    default: return v;
    }
}

QPointF MouseWorkspaceMap::millimetresAt(QPointF pixel) const
{
    const QPointF centre = mapRect().center();
    const double s = scale();
    const QPointF view((pixel.x() - centre.x()) / s, -(pixel.y() - centre.y()) / s);
    const QPointF fromAxis = turned(view, -m_rotation);
    return {fromAxis.x() - m_offset.x(), fromAxis.y() - m_offset.y()};
}

QPointF MouseWorkspaceMap::pixelAt(QPointF mm) const
{
    const QPointF centre = mapRect().center();
    const double s = scale();
    const QPointF view = turned({mm.x() + m_offset.x(), mm.y() + m_offset.y()}, m_rotation);
    return {centre.x() + view.x() * s, centre.y() - view.y() * s};
}

double MouseWorkspaceMap::pixelForZ(double z) const
{
    const QRectF bar = barRect().adjusted(0, BarInset, 0, -BarInset);
    const double top = m_reach.zMax - m_offset.z();
    const double bottom = m_reach.zMin - m_offset.z();
    if (!(top > bottom))
        return bar.center().y();
    const double t = std::clamp((top - z) / (top - bottom), 0.0, 1.0);
    return bar.top() + t * bar.height();
}

double MouseWorkspaceMap::zAt(double pixelY) const
{
    const QRectF bar = barRect().adjusted(0, BarInset, 0, -BarInset);
    const double top = m_reach.zMax - m_offset.z();
    const double bottom = m_reach.zMin - m_offset.z();
    const double t = std::clamp((pixelY - bar.top()) / std::max(1.0, bar.height()), 0.0, 1.0);
    return top - t * (top - bottom);
}

int MouseWorkspaceMap::pointNear(QPointF mm, double pixels) const
{
    const QPointF at = pixelAt(mm);
    int best = -1;
    double bestDistance = pixels;
    for (int i = 0; i < m_points.size(); ++i) {
        const QPointF p = pixelAt({m_points[i].position.x(), m_points[i].position.y()});
        const double d = std::hypot(p.x() - at.x(), p.y() - at.y());
        if (d <= bestDistance) {
            bestDistance = d;
            best = i;
        }
    }
    return best;
}

void MouseWorkspaceMap::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QPalette pal = palette();
    const QColor ink = pal.color(QPalette::WindowText);
    QColor faint = ink;
    faint.setAlphaF(0.18);
    QColor muted = ink;
    muted.setAlphaF(0.55);
    const QColor accent = pal.color(QPalette::Highlight);

    const QRectF area = mapRect();
    const QPointF centre = area.center();
    const double s = scale();
    const double radius = (m_reach.valid() ? m_reach.radius : 200.0) * s;

    painter.setPen(Qt::NoPen);
    QColor field = pal.color(QPalette::Base);
    if (!m_active)
        field.setAlphaF(0.55);
    painter.setBrush(field);
    painter.drawEllipse(centre, radius, radius);

    // 50 mm grid clipped to the reach. Quarter turns keep it axis-aligned.
    QPainterPath disc;
    disc.addEllipse(centre, radius, radius);
    painter.save();
    painter.setClipPath(disc);
    painter.setPen(QPen(faint, 1));
    const double step = 50 * s;
    const QPointF origin = pixelAt({0, 0});
    for (double x = origin.x() - std::ceil((origin.x() - area.left()) / step) * step; x <= area.right(); x += step)
        painter.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
    for (double y = origin.y() - std::ceil((origin.y() - area.top()) / step) * step; y <= area.bottom(); y += step)
        painter.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
    painter.setPen(QPen(muted, 1));
    painter.drawLine(QPointF(origin.x(), area.top()), QPointF(origin.x(), area.bottom()));
    painter.drawLine(QPointF(area.left(), origin.y()), QPointF(area.right(), origin.y()));
    painter.restore();

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(muted, 1, Qt::DashLine));
    painter.drawEllipse(centre, radius, radius);
    painter.setPen(muted);
    const auto axisLabel = [&](QPointF direction, const QString& text) {
        const QPointF view = turned(direction, m_rotation);
        const QPointF at(centre.x() + view.x() * (radius - 16), centre.y() - view.y() * (radius - 16));
        painter.drawText(QRectF(at.x() - 16, at.y() - 9, 32, 18), Qt::AlignCenter, text);
    };
    axisLabel({1, 0}, QStringLiteral("+X"));
    axisLabel({0, 1}, QStringLiteral("+Y"));

    if (m_reach.valid()) {
        QFont small = font();
        small.setPointSizeF(std::max(7.0, small.pointSizeF() - 1));
        painter.setFont(small);
        for (const auto& point : m_points) {
            const QPointF p = pixelAt({point.position.x(), point.position.y()});
            painter.setPen(QPen(accent, 1.2));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(p, 4, 4);
            painter.drawText(QPointF(p.x() + 6, p.y() - 5), point.name);
        }
        painter.setFont(font());
    }

    if (m_reach.valid() && m_target && m_robot) {
        painter.setPen(QPen(muted, 1, Qt::DashLine));
        painter.drawLine(pixelAt({m_robot->x(), m_robot->y()}), pixelAt({m_target->x(), m_target->y()}));
    }
    if (m_reach.valid() && m_target) {
        painter.setPen(QPen(accent, 1.5, Qt::DashLine));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(pixelAt({m_target->x(), m_target->y()}), 8, 8);
    }
    if (m_reach.valid() && m_robot) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        painter.drawEllipse(pixelAt({m_robot->x(), m_robot->y()}), 6, 6);
    }

    if (m_reach.valid())
        paintZBar(painter);

    if (!m_message.isEmpty()) {
        const QRectF bounds = area.adjusted(area.width() * 0.12, 0, -area.width() * 0.12, 0);
        const QRectF text = painter.boundingRect(bounds, Qt::AlignCenter | Qt::TextWordWrap, m_message);
        painter.setPen(Qt::NoPen);
        painter.setBrush(pal.color(QPalette::Window));
        painter.drawRoundedRect(text.adjusted(-10, -6, 10, 6), 6, 6);
        painter.setPen(ink);
        painter.drawText(bounds, Qt::AlignCenter | Qt::TextWordWrap, m_message);
    }
}

void MouseWorkspaceMap::paintZBar(QPainter& painter) const
{
    const QPalette pal = palette();
    const QColor ink = pal.color(QPalette::WindowText);
    QColor muted = ink;
    muted.setAlphaF(0.55);
    const QRectF bar = barRect();
    const double top = pixelForZ(m_reach.zMax - m_offset.z());
    const double bottom = pixelForZ(m_reach.zMin - m_offset.z());
    const QRectF column(bar.center().x() - 8, top, 16, bottom - top);

    painter.setPen(QPen(muted, 1, Qt::DashLine));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(column);
    painter.setPen(muted);
    painter.drawText(QRectF(bar.left(), bar.top() - 2, bar.width(), 14), Qt::AlignCenter, QStringLiteral("Z"));

    const double floorY = pixelForZ(m_floorZ);
    painter.setPen(QPen(FloorColor, 2));
    painter.drawLine(QPointF(bar.left() + 4, floorY), QPointF(bar.right() - 4, floorY));
    painter.setPen(FloorColor);
    painter.drawText(QRectF(bar.left(), floorY + 1, bar.width(), 14), Qt::AlignCenter, millimetres(m_floorZ));

    if (m_target) {
        painter.setPen(QPen(pal.color(QPalette::Highlight), 1.5, Qt::DashLine));
        painter.drawRect(QRectF(column.left() - 3, pixelForZ(m_target->z()) - 4, column.width() + 6, 8));
    }
    if (m_robot) {
        const double y = pixelForZ(m_robot->z());
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        painter.drawRoundedRect(QRectF(column.left() - 2, y - 4, column.width() + 4, 8), 2, 2);
        painter.setPen(ink);
        painter.drawText(QRectF(bar.left(), y - 18, bar.width(), 14), Qt::AlignCenter, millimetres(m_robot->z()));
    }
}

void MouseWorkspaceMap::mousePressEvent(QMouseEvent* event)
{
    m_modifiers = event->modifiers();
    if (event->button() != Qt::LeftButton || !m_active || m_hold != Hold::None) {
        QWidget::mousePressEvent(event);
        return;
    }
    event->accept();
    if (m_reach.valid() && barRect().contains(event->position())) {
        m_hold = Hold::Z;
        emit zPressed(zAt(event->position().y()));
        return;
    }
    m_hold = Hold::Map;
    emit pressed(millimetresAt(event->position()));
}

void MouseWorkspaceMap::mouseMoveEvent(QMouseEvent* event)
{
    m_modifiers = event->modifiers();
    if (m_hold == Hold::None) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    event->accept();
    if (m_hold == Hold::Z) emit zDragged(zAt(event->position().y()));
    else emit dragged(millimetresAt(event->position()));
}

void MouseWorkspaceMap::mouseReleaseEvent(QMouseEvent* event)
{
    m_modifiers = event->modifiers();
    if (event->button() != Qt::LeftButton || m_hold == Hold::None) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    event->accept();
    endHold();
}

void MouseWorkspaceMap::mouseDoubleClickEvent(QMouseEvent* event)
{
    m_modifiers = event->modifiers();
    if (event->button() != Qt::LeftButton || !m_active || barRect().contains(event->position())) {
        QWidget::mouseDoubleClickEvent(event);
        return;
    }
    event->accept();
    emit doubleClicked(millimetresAt(event->position()));
}

void MouseWorkspaceMap::wheelEvent(QWheelEvent* event)
{
    m_modifiers = event->modifiers();
    if (m_hold == Hold::None && !(m_hoverWheel && m_active)) {
        QWidget::wheelEvent(event);
        return;
    }
    event->accept();
    emit wheeled(event->angleDelta().y() / 120.0);
}
