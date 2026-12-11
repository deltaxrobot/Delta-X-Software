#include "MouseReach.h"

#include <QVector2D>
#include <cmath>

MouseReach MouseReach::forModel(const QString& model)
{
    // Same limits as Delta X Software Pro's robot profiles: the firmware's
    // compiled XY radius and moving Z span. Delta X 2 home reads Z -238.
    if (model == QStringLiteral("Delta X 2"))
        return {160.0, -450.0, -235.0};
    if (model == QStringLiteral("Delta X 3"))
        return {170.0, -518.0, -300.0};
    return {};
}

bool clampMouseTarget(const MouseReach& reach, QVector3D offset, double floorZ,
                      QVector3D desired, QVector3D* allowed, bool* clamped)
{
    if (clamped)
        *clamped = false;
    if (!reach.valid() || !std::isfinite(floorZ))
        return false;
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(desired[i]) || !std::isfinite(offset[i]))
            return false;

    const double low = std::max(reach.zMin - offset.z(), floorZ);
    const double high = reach.zMax - offset.z();
    if (low > high)
        return false;

    // The reach is centred on the robot axis, which sits at -offset in G-code XY.
    const QVector2D centre(-offset.x(), -offset.y());
    QVector2D xy(desired.x(), desired.y());
    const QVector2D fromCentre = xy - centre;
    bool changed = false;
    if (fromCentre.length() > reach.radius) {
        xy = centre + fromCentre.normalized() * float(reach.radius);
        changed = true;
    }
    double z = desired.z();
    if (z < low || z > high) {
        z = std::clamp(z, low, high);
        changed = true;
    }
    if (allowed)
        *allowed = QVector3D(xy.x(), xy.y(), float(z));
    if (clamped)
        *clamped = changed;
    return true;
}
