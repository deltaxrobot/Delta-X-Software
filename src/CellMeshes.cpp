#include "CellViewport.h"
#include <QtMath>
#include <cmath>

namespace Cell3D
{
namespace
{
using V = QVector3D;
constexpr QRgb alloy = 0xffc9d6df, graphite = 0xff43505e, rubber = 0xff303e47, blue = 0xff3795c4,
               teal = 0xff499889, violet = 0xffa48dc9, gold = 0xffefa94e;
class Builder
{
  public:
    Mesh triangles;
    void tri(V a, V b, V c, QRgb color)
    {
        triangles.append({a, b, c, color});
    }
    void quad(V a, V b, V c, V d, QRgb color)
    {
        tri(a, b, c, color);
        tri(a, c, d, color);
    }
    // Two CCW rings (looking down the extrusion towards the first ring).
    void hull(const QVector<V>& lower, const QVector<V>& upper, QRgb color)
    {
        for (int i = 0; i < lower.size(); ++i)
        {
            int j = (i + 1) % lower.size();
            quad(lower[i], lower[j], upper[j], upper[i], color);
            if (i > 0 && i + 1 < lower.size())
            {
                tri(lower[0], lower[j], lower[i], color);
                tri(upper[0], upper[i], upper[j], color);
            }
        }
    }
    void housing(V min, V max, float cut, QRgb color)
    {
        float x = min.x(), y = min.y(), X = max.x(), Y = max.y(), z = min.z();
        QVector<V> base = {{x + cut, y, z}, {X - cut, y, z}, {X, y + cut, z}, {X, Y - cut, z},
                           {X - cut, Y, z}, {x + cut, Y, z}, {x, Y - cut, z}, {x, y + cut, z}};
        auto top = base;
        for (V& p : top)
            p.setZ(max.z());
        hull(base, top, color);
    }
    void rod(V a, V b, float radius, QRgb color, int sides = 18)
    {
        const V axis = (b - a).normalized();
        const V u =
            V::crossProduct(axis, std::abs(axis.z()) > .9f ? V(0, 1, 0) : V(0, 0, 1)).normalized() *
            radius;
        const V v = V::crossProduct(axis, u);
        QVector<V> base, top;
        for (int i = 0; i < sides; ++i)
        {
            double angle = qDegreesToRadians(i * 360. / sides);
            V d = u * float(std::cos(angle)) + v * float(std::sin(angle));
            base << a + d;
            top << b + d;
        }
        hull(base, top, color);
    }
};
Mesh robot()
{
    Builder m;
    m.rod({0, 0, -13}, {0, 0, 0}, 63, alloy, 6);
    m.rod({0, 0, -14}, {0, 0, -12}, 54, graphite, 6);
    m.rod({0, 0, 0}, {0, 0, 4}, 39, blue, 6);
    for (int i = 0; i < 3; ++i)
    {
        const double angle = qDegreesToRadians(120. * i);
        V out(std::cos(angle), std::sin(angle), 0), side(-out.y(), out.x(), 0);
        const V s = out * 49 + V(0, 0, -10), e = out * 72 + V(0, 0, -49),
                w = out * 13 + V(0, 0, -130);
        m.rod(s - side * 15, s + side * 15, 12, graphite, 24);
        m.rod(s - side * 16, s - side * 13, 9, blue);
        m.rod(s + side * 13, s + side * 16, 9, blue);
        m.rod(s, e, 5.8f, blue);
        m.rod(e - side * 10, e + side * 10, 5.3f, alloy);
        for (int sign : {-1, 1})
        {
            V off = side * float(sign * 7);
            m.rod(e + off, w + off, 2.3f, graphite, 12);
            m.rod(e + off, e + off + (w - e) * .09f, 3.2f, alloy);
            m.rod(w + off, w + off + (e - w) * .08f, 3.2f, alloy);
        }
        m.rod(out * 42 + V(0, 0, 0), out * 42 + V(0, 0, 2), 3, graphite, 8);
    }
    m.rod({0, 0, -137}, {0, 0, -130}, 19, alloy, 6);
    m.rod({0, 0, -148}, {0, 0, -137}, 6, graphite);
    m.rod({0, 0, -152}, {0, 0, -148}, 10, blue);
    return m.triangles;
}
Mesh conveyor()
{
    Builder m;
    m.housing({-190, -49, -18}, {190, 49, 0}, 2, teal);
    for (float x : {-190.f, 190.f})
    {
        m.rod({x, -49, -10}, {x, 49, -10}, 10, teal, 32);
        m.rod({x, -57, -10}, {x, 57, -10}, 4, graphite);
    }
    for (float y : {-54.f, 50.f})
    {
        m.housing({-201, y, -24}, {201, y + 4, -2}, 1, alloy);
        for (float x : {-145.f, 145.f})
        {
            m.housing({x - 5, y, -58}, {x + 5, y + 4, -23}, 1, alloy);
            m.housing({x - 10, y - 4, -61}, {x + 10, y + 8, -57}, 2, graphite);
        }
    }
    // Belt seam and travel direction are visible even when viewed straight down.
    for (int x : {-130, 130})
        m.quad({float(x), -48, .1f}, {float(x + 1), -48, .1f}, {float(x + 1), 48, .1f},
               {float(x), 48, .1f}, 0xff37796d);
    m.quad({-19, -3, .2f}, {9, -3, .2f}, {9, 3, .2f}, {-19, 3, .2f}, alloy);
    m.tri({9, -10, .2f}, {27, 0, .2f}, {9, 10, .2f}, alloy);
    return m.triangles;
}
Mesh camera()
{
    Builder m;
    m.housing({-21, -17, 0}, {21, 17, 32}, 3, gold);
    m.housing({-20, -16, 30}, {20, 16, 35}, 2, graphite);
    for (int x = -14; x <= 14; x += 7)
        m.housing({float(x), -14, 35}, {float(x + 2), 14, 37}, .5f, alloy);
    m.rod({0, 0, -8}, {0, 0, 0}, 13, graphite, 32);
    m.rod({0, 0, -18}, {0, 0, -8}, 11, alloy, 32);
    m.rod({0, 0, -21}, {0, 0, -17}, 13, graphite, 32);
    m.rod({0, 0, -21.5f}, {0, 0, -21}, 9, 0xff3885a0, 32);
    m.rod({0, 10, 35}, {0, 10, 41}, 4, graphite);
    return m.triangles;
}
Mesh encoder()
{
    Builder m;
    m.rod({-17, 0, 0}, {10, 0, 0}, 18, violet, 32);
    m.rod({9, 0, 0}, {14, 0, 0}, 20, alloy, 24);
    m.rod({14, 0, 0}, {28, 0, 0}, 5, graphite);
    for (int i = 0; i < 4; ++i)
    {
        double t = qDegreesToRadians(45. + 90. * i);
        V p(14, 15 * std::cos(t), 15 * std::sin(t));
        m.rod(p, p + V(1, 0, 0), 2, graphite, 8);
    }
    m.housing({-15, -7, 13}, {-4, 7, 23}, 2, graphite);
    return m.triangles;
}
Mesh slider()
{
    Builder m;
    m.housing({-130, -17, -14}, {130, 17, -4}, 3, graphite);
    for (float y : {-10.f, 10.f})
        m.rod({-129, y, -1}, {129, y, -1}, 3, alloy);
    m.housing({-21, -17, 0}, {21, 17, 10}, 3, blue);
    return m.triangles;
}
Mesh external()
{
    Builder m;
    m.housing({-21, -15, -12}, {21, 15, 12}, 3, alloy);
    m.housing({-19, -13, 12}, {19, 13, 14}, 2, graphite);
    for (int i = -12; i <= 12; i += 6)
        m.rod({float(i), 6, 14}, {float(i), 6, 15}, 1.6f, teal);
    return m.triangles;
}
} // namespace
const Mesh& mesh(const QString& id)
{
    static const Mesh robotModel = robot(), belt = conveyor(), cam = camera(), enc = encoder(),
                      rail = slider(), other = external();
    if (id.startsWith("robot"))
        return robotModel;
    if (id.startsWith("conveyor"))
        return belt;
    if (id.startsWith("camera"))
        return cam;
    if (id.startsWith("encoder"))
        return enc;
    if (id.startsWith("slider"))
        return rail;
    return other;
}
} // namespace Cell3D
