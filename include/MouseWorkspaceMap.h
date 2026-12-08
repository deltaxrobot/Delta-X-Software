#pragma once

#include "MouseReach.h"
#include <QVector>
#include <QWidget>
#include <optional>

// A named point drawn on the map, in G-code millimetres.
struct MousePoint {
    QString name;
    QVector3D position;
};

// Top view (X-Y) of the reach with a Z bar beside it, in G-code millimetres.
// It reports where the operator points; it moves nothing itself.
class MouseWorkspaceMap final : public QWidget
{
    Q_OBJECT
public:
    explicit MouseWorkspaceMap(QWidget* parent = nullptr);

    void setReach(const MouseReach& reach, QVector3D offset, double floorZ);
    // Quarter turns counterclockwise, so the map can match where the operator stands.
    void setRotation(int quarterTurns);
    int rotation() const { return m_rotation; }
    void setPoints(const QVector<MousePoint>& points);
    void setRobot(std::optional<QVector3D> position);
    void setTarget(std::optional<QVector3D> target);
    void setMessage(const QString& text);
    void setActive(bool active);
    // When set, the wheel is reported while the pointer is over the map, not only while held.
    void setHoverWheel(bool enabled) { m_hoverWheel = enabled; }

    // Pixel <-> G-code coordinates for the current size and rotation; public for tests.
    QPointF millimetresAt(QPointF pixel) const;
    QPointF pixelAt(QPointF millimetres) const;
    double zAt(double pixelY) const;
    double pixelForZ(double z) const;
    QRectF zBar() const;
    // Index of the point drawn within `pixels` of this G-code XY, or -1.
    int pointNear(QPointF millimetres, double pixels) const;
    // Keyboard modifiers of the last mouse event, read by slots of the signals below.
    Qt::KeyboardModifiers modifiers() const { return m_modifiers; }

    QSize sizeHint() const override { return {320, 260}; }
    QSize minimumSizeHint() const override { return {200, 160}; }

signals:
    void pressed(QPointF millimetres);
    void dragged(QPointF millimetres);
    void released();
    void doubleClicked(QPointF millimetres);
    void zPressed(double z);
    void zDragged(double z);
    void zReleased();
    void wheeled(double notches);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    enum class Hold { None, Map, Z };
    QRectF mapRect() const;
    QRectF barRect() const;
    double scale() const;
    QPointF turned(QPointF xy, int quarterTurns) const;
    void paintZBar(class QPainter& painter) const;
    void endHold();

    MouseReach m_reach;
    QVector3D m_offset;
    double m_floorZ = 0;
    int m_rotation = 0;
    QVector<MousePoint> m_points;
    std::optional<QVector3D> m_robot, m_target;
    QString m_message;
    bool m_active = false;
    bool m_hoverWheel = false;
    Hold m_hold = Hold::None;
    Qt::KeyboardModifiers m_modifiers;
};
