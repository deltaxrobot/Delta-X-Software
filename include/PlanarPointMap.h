#pragma once

#include <QTransform>
#include <cmath>
#include <optional>

namespace PlanarPointMap {
// Divide explicitly: points on the projective horizon have no finite XY.
inline std::optional<QPointF> map(const QTransform& t, QPointF p)
{
    const double a = t.m13() * p.x(), b = t.m23() * p.y();
    const double w = a + b + t.m33();
    if (!std::isfinite(w) || std::abs(w) <= 1.e-12 * (std::abs(a) + std::abs(b) + std::abs(t.m33())))
        return {};
    QPointF mapped((t.m11()*p.x() + t.m21()*p.y() + t.dx()) / w,
                   (t.m12()*p.x() + t.m22()*p.y() + t.dy()) / w);
    if (!std::isfinite(mapped.x()) || !std::isfinite(mapped.y())) return {};
    return mapped;
}
}
