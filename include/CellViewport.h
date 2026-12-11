#pragma once

#include <QColor>
#include <QImage>
#include <QMatrix4x4>
#include <QPointF>
#include <QQuaternion>
#include <QVector>

namespace Cell3D
{
// Camera axes are right, up and towards the viewer. Orbit is composed in
// camera space; there is no world-up pole or forbidden viewing hemisphere.
struct View
{
    QQuaternion rotation;
    QVector3D center;
    double span = 500.;
    View();
    void resetOrientation();
    void orbit(QPointF pixels);
    void roll(double pixels);
    double scale(QSize viewport) const;
    QVector3D screenVector(QPointF pixels, QSize viewport) const;
    void pan(QPointF pixels, QSize viewport);
    void zoomAt(double steps, QPointF cursor, QSize viewport);
    QPointF project(QVector3D world, QSize viewport) const;
    QVector3D planeDrag(QPointF pixels, QSize viewport, bool vertical) const;
};

struct Triangle
{
    QVector3D a, b, c;
    QRgb color;
};
using Mesh = QVector<Triangle>;
const Mesh& mesh(const QString& deviceId);

// Color, depth and picking buffers share the same triangle coverage.
class Surface
{
  public:
    void begin(QSize logicalSize, double sampleScale);
    void draw(const Mesh& mesh, const QMatrix4x4& pose, const View& view, int device);
    void outline(int device);
    int pick(QPointF logicalPoint) const;
    const QImage& image() const
    {
        return color;
    }

  private:
    QSize logical;
    QImage color;
    QVector<float> depths;
    QVector<int> ids;
};
} // namespace Cell3D
