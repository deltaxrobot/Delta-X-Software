#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QVariantMap>
#include <cmath>

// R maps conveyor vectors into robot coordinates; origin is the conveyor origin
// expressed in robot mm. Joint W/U/V are deliberately not transformed here.
namespace ConveyorFrame
{
inline bool valid(const QJsonObject& f)
{
    const auto r = f["rotation"].toArray(), t = f["origin"].toArray();
    if (r.size() != 9 || t.size() != 3)
        return false;
    for (const auto& a : {r, t})
        for (const auto& v : a)
            if (!v.isDouble() || !std::isfinite(v.toDouble()))
                return false;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
        {
            double dot = 0;
            for (int k = 0; k < 3; ++k)
                dot += r[k * 3 + i].toDouble() * r[k * 3 + j].toDouble();
            if (std::abs(dot - (i == j ? 1 : 0)) > 1e-5)
                return false;
        }
    const double det =
        r[0].toDouble() * (r[4].toDouble() * r[8].toDouble() - r[5].toDouble() * r[7].toDouble()) -
        r[1].toDouble() * (r[3].toDouble() * r[8].toDouble() - r[5].toDouble() * r[6].toDouble()) +
        r[2].toDouble() * (r[3].toDouble() * r[7].toDouble() - r[4].toDouble() * r[6].toDouble());
    return std::abs(det - 1) < 1e-5 && r[8].toDouble() >= .1;
}
inline void apply(QVariantMap& p, const QJsonObject& f, const QString& robot)
{
    const auto r = f["rotation"].toArray(), t = f["origin"].toArray();
    const QStringList axes{"X", "Y", "Z"};
    for (const QString prefix : {QString(), QString("Velocity"), QString("Normal")})
    {
        double v[3];
        for (int i = 0; i < 3; ++i)
            v[i] = p[prefix + axes[i]].toDouble();
        for (int i = 0; i < 3; ++i)
        {
            double x = prefix.isEmpty() ? t[i].toDouble() : 0;
            for (int j = 0; j < 3; ++j)
                x += r[i * 3 + j].toDouble() * v[j];
            p[prefix + axes[i]] = x;
        }
    }
    p["CoordinateTarget"] = robot;
    p["ConveyorAngle"] = p["Angle"];
    p["ConveyorAngleValid"] = p["AngleValid"];
    p["ConveyorAngleAxial"] = p["AngleAxial"];
    // A planar visual angle is not a robot joint angle.
    p["AngleValid"] = 0;
}
} // namespace ConveyorFrame
