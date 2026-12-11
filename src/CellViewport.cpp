#include "CellViewport.h"
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Cell3D
{
using V = QVector3D;
View::View()
{
    resetOrientation();
}
void View::resetOrientation()
{
    rotation =
        QQuaternion::fromAxisAndAngle(0, 0, 1, 32) * QQuaternion::fromAxisAndAngle(1, 0, 0, 58);
}
void View::orbit(QPointF p)
{
    rotation = (rotation * QQuaternion::fromAxisAndAngle(0, 1, 0, -p.x() * .45) *
                QQuaternion::fromAxisAndAngle(1, 0, 0, -p.y() * .45))
                   .normalized();
}
void View::roll(double dx)
{
    rotation = (rotation * QQuaternion::fromAxisAndAngle(0, 0, 1, dx * .45)).normalized();
}
double View::scale(QSize size) const
{
    return std::max(1, std::min(size.width(), size.height())) / span;
}
V View::screenVector(QPointF p, QSize size) const
{
    return rotation.rotatedVector(V(p.x() / scale(size), -p.y() / scale(size), 0));
}
void View::pan(QPointF p, QSize size)
{
    center -= screenVector(p, size);
}
void View::zoomAt(double steps, QPointF cursor, QSize size)
{
    QPointF offset = cursor - QPointF(size.width() * .5, size.height() * .5);
    V anchor = center + screenVector(offset, size);
    // Numerical guards, in physical units, independent of the last Fit command.
    span = std::clamp(span * std::exp(-.19 * steps), .1, 1.e7);
    center = anchor - screenVector(offset, size);
}
QPointF View::project(V world, QSize size) const
{
    const V p = rotation.conjugated().rotatedVector(world - center);
    return QPointF(size.width() * .5, size.height() * .5) + scale(size) * QPointF(p.x(), -p.y());
}
V View::planeDrag(QPointF d, QSize size, bool vertical) const
{
    const V eye = rotation.rotatedVector(V(0, 0, 1)), delta = screenVector(d, size);
    if (vertical)
    {
        // If Z points directly at the viewer, use screen up for depth instead.
        double visible = 1. - double(eye.z()) * eye.z();
        return V(0, 0, visible > .03 ? delta.z() / visible : -d.y() / scale(size));
    }
    // Edge-on, depth in the XY plane is unobservable. Slide along its visible
    // horizontal component, never divide by a near-zero ray/plane angle.
    if (std::abs(eye.z()) < .15)
    {
        const V across = V::crossProduct(eye, V(0, 0, 1)).normalized();
        return across * V::dotProduct(across, delta);
    }
    return delta - eye * (delta.z() / eye.z());
}

void Surface::begin(QSize size, double samples)
{
    logical = size.expandedTo(QSize(1, 1));
    // Bound the backing store on ultra-wide/HiDPI screens.
    samples = std::min(samples, std::sqrt(4000000. / (double(logical.width()) * logical.height())));
    QSize target(std::max(1, qRound(logical.width() * samples)),
                 std::max(1, qRound(logical.height() * samples)));
    if (color.size() != target)
        color = QImage(target, QImage::Format_ARGB32_Premultiplied);
    color.fill(Qt::transparent);
    depths.fill(-std::numeric_limits<float>::infinity(), target.width() * target.height());
    ids.fill(-1, depths.size());
}
void Surface::draw(const Mesh& mesh, const QMatrix4x4& pose, const View& view, int device)
{
    const int w = color.width(), h = color.height();
    const double sx = view.scale(logical) * w / logical.width(),
                 sy = view.scale(logical) * h / logical.height();
    QMatrix4x4 toEye;
    toEye.rotate(view.rotation.conjugated());
    toEye.translate(-view.center);
    toEye *= pose;
    auto pixel = [&](V p) { return QPointF(w * .5 + p.x() * sx, h * .5 - p.y() * sy); };
    auto cross = [](QPointF a, QPointF b) { return a.x() * b.y() - a.y() * b.x(); };
    const V light = V(-.4, .65, .8).normalized(), halfway = (light + V(0, 0, 1)).normalized();
    for (const auto& t : mesh)
    {
        const V a = toEye.map(t.a), b = toEye.map(t.b), c = toEye.map(t.c);
        V normal = V::crossProduct(b - a, c - a).normalized();
        if (normal.z() <= 0)
            continue;
        const QPointF p = pixel(a), q = pixel(b), r = pixel(c), u = q - p, v = r - p;
        const double det = cross(u, v);
        if (std::abs(det) < 1.e-6)
            continue;
        const int x0 = int(std::clamp(std::floor(std::min({p.x(), q.x(), r.x()})), 0., double(w)));
        const int x1 = int(std::clamp(std::ceil(std::max({p.x(), q.x(), r.x()})), 0., double(w)));
        const int y0 = int(std::clamp(std::floor(std::min({p.y(), q.y(), r.y()})), 0., double(h)));
        const int y1 = int(std::clamp(std::ceil(std::max({p.y(), q.y(), r.y()})), 0., double(h)));
        const double diffuse = .54 + .49 * std::max(0.f, V::dotProduct(normal, light));
        const double spec = 24 * std::pow(std::max(0.f, V::dotProduct(normal, halfway)), 24.);
        auto lit = [&](int channel)
        { return std::clamp(qRound(channel * diffuse + spec), 0, 255); };
        const QRgb shade = qRgb(lit(qRed(t.color)), lit(qGreen(t.color)), lit(qBlue(t.color)));
        const double du = v.y() / det, dv = -u.y() / det;
        for (int y = y0; y < y1; ++y)
        {
            auto* row = reinterpret_cast<QRgb*>(color.scanLine(y));
            QPointF d = QPointF(x0 + .5, y + .5) - p;
            double s = cross(d, v) / det, k = cross(u, d) / det;
            for (int x = x0; x < x1; ++x, s += du, k += dv)
            {
                if (s < -1e-8 || k < -1e-8 || s + k > 1.00000001)
                    continue;
                const float z = float(a.z() + s * (b.z() - a.z()) + k * (c.z() - a.z()));
                const int idx = y * w + x;
                if (z > depths[idx])
                {
                    depths[idx] = z;
                    ids[idx] = device;
                    row[x] = shade;
                }
            }
        }
    }
}
void Surface::outline(int device)
{
    if (device < 0)
        return;
    const int w = color.width(), h = color.height();
    for (int y = 1; y < h - 1; ++y)
    {
        auto* row = reinterpret_cast<QRgb*>(color.scanLine(y));
        for (int x = 1; x < w - 1; ++x)
        {
            int i = y * w + x;
            if (ids[i] == device && (ids[i - 1] != device || ids[i + 1] != device ||
                                     ids[i - w] != device || ids[i + w] != device))
                row[x] = qRgb(164, 225, 255);
        }
    }
}
int Surface::pick(QPointF p) const
{
    if (color.isNull() || p.x() < 0 || p.y() < 0 || p.x() >= logical.width() ||
        p.y() >= logical.height())
        return -1;
    return ids[int(p.y() * color.height() / logical.height()) * color.width() +
               int(p.x() * color.width() / logical.width())];
}
} // namespace Cell3D
