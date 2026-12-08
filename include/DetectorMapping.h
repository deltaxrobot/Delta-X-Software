#pragma once

#include "CellCalibration.h"
#include "ObjectInfo.h"
#include <QLineF>
#include <QtMath>

namespace DetectorMapping
{
// Width is measured across the object's angle axis, and height along it.
// Map endpoints, not just the center: scale and angle vary across a homography.
inline bool map(const QTransform& matrix, bool negativeY, ObjectInfo& object)
{
    const auto p = QPointF(object.center.x(), object.center.y());
    const double radians = qDegreesToRadians(object.angleDirected ? 0.0 : object.angle);
    const auto along = QPointF(std::cos(radians), std::sin(radians)) * (object.height * .5);
    const auto across = QPointF(-std::sin(radians), std::cos(radians)) * (object.width * .5);
    const auto direction = QPointF(std::cos(radians), std::sin(radians));
    const double cy = negativeY ? -p.y() : p.y();
    const double sign = matrix.m13() * p.x() + matrix.m23() * cy + matrix.m33();
    auto project = [&](QPointF input, QPointF& output) {
        if (negativeY)
            input.setY(-input.y());
        const double divisor = matrix.m13() * input.x() + matrix.m23() * input.y() + matrix.m33();
        if (!std::isfinite(divisor) || divisor == 0 ||
            std::signbit(divisor) != std::signbit(sign))
            return false;
        output = matrix.map(input);
        return std::isfinite(output.x()) && std::isfinite(output.y()) &&
               std::abs(output.x()) < 1.e6 && std::abs(output.y()) < 1.e6;
    };
    QPointF center, a, b, c, d;
    if (!project(p, center) || !project(p - along, a) || !project(p + along, b) ||
        !project(p - across, c) || !project(p + across, d))
        return false;
    double mappedAngle = 0;
    if (object.angleDirected) {
        if (object.angleKnown) {
            QPointF tail, head;
            if (!project(object.imageHeading.p1(), tail) || !project(object.imageHeading.p2(), head) ||
                QLineF(tail, head).length() < 1.e-9)
                return false;
            // In calibrated XY, increasing Y points toward +90 degrees.
            mappedAngle = std::fmod(360.0 + qRadiansToDegrees(
                std::atan2(head.y() - tail.y(), head.x() - tail.x())), 360.0);
        }
        object.imageHeading = {};
    } else {
        QPointF tip;
        if (!project(p + direction, tip))
            return false;
        mappedAngle = QLineF(center, tip).angle();
    }
    object.imageCorners.clear();
    object.center.setX(float(center.x()));
    object.center.setY(float(center.y()));
    object.width = QLineF(c, d).length();
    object.height = QLineF(a, b).length();
    object.angle = mappedAngle;
    return true;
}
}
