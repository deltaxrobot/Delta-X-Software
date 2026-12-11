#pragma once

#include <QMatrix4x4>
#include <QPolygonF>
#include <QStringList>
#include <QTransform>
#include <cmath>

namespace CellCalibration
{
inline QString trackingConveyor(const QStringList& conveyors, const QString& choice,
                                const QString& encoderRoute)
{
    if (choice == QStringLiteral("manual"))
        return {};
    if (!choice.isEmpty())
        return conveyors.contains(choice) ? choice : QString();
    if (!encoderRoute.isEmpty())
        return conveyors.contains(encoderRoute) ? encoderRoute : QString();
    return conveyors.size() == 1 ? conveyors.first() : QString();
}

inline QVector3D trackingDirection(const QMatrix4x4& belt, const QMatrix4x4& robot)
{
    return robot.inverted().mapVector(belt.mapVector(QVector3D(1, 0, 0))).normalized();
}

struct BeltMeasurement
{
    QVector3D direction;
    double travelMm = 0;
    double mmPerRawUnit = 0; // Signed: downstream travel divided by the raw encoder change.

    QVector3D travel(double rawDelta) const { return direction * (rawDelta * mmPerRawUnit); }
};

inline BeltMeasurement measureBelt(QVector3D start, QVector3D end)
{
    const QVector3D delta = end - start;
    const double length = std::hypot(delta.x(), delta.y(), delta.z());
    if (!std::isfinite(length) || length < 1e-3)
        return {};
    return {delta / length, length, 0};
}

inline BeltMeasurement measureBelt(QVector3D start, QVector3D end, double rawStart, double rawEnd)
{
    auto result = measureBelt(start, end);
    const double rawDelta = rawEnd - rawStart;
    if (std::isfinite(rawDelta) && std::abs(rawDelta) > 1e-9)
        result.mmPerRawUnit = result.travelMm / rawDelta;
    return result;
}

inline QPolygonF footprint(const QTransform& mapping, QSize pixels, bool negativeY)
{
    if (!mapping.isInvertible() || pixels.width() < 2 || pixels.height() < 2)
        return {};
    const double w = pixels.width() - 1, h = (pixels.height() - 1) * (negativeY ? -1 : 1);
    QPolygonF out;
    double sign = 0;
    for (const QPointF& p : {QPointF(0, 0), QPointF(w, 0), QPointF(w, h), QPointF(0, h)})
    {
        const double d = mapping.m13() * p.x() + mapping.m23() * p.y() + mapping.m33();
        if (!std::isfinite(d) || d == 0 || sign * d < 0)
            return {}; // Projective horizon crosses the image.
        sign = std::copysign(1., d);
        const QPointF q = mapping.map(p);
        if (!std::isfinite(q.x()) || !std::isfinite(q.y()) || std::abs(q.x()) > 1.e6 ||
            std::abs(q.y()) > 1.e6)
            return {};
        out << q;
    }
    return out;
}

inline QVector3D onPlane(const QMatrix4x4& robot, QPointF xy, float worldZ)
{
    auto p = robot.map(QVector3D(xy.x(), xy.y(), 0));
    const auto z = robot.mapVector(QVector3D(0, 0, 1));
    if (std::abs(z.z()) > 1.e-4f)
        return p + z * ((worldZ - p.z()) / z.z());
    return QVector3D(p.x(), p.y(), worldZ);
}
} // namespace CellCalibration
