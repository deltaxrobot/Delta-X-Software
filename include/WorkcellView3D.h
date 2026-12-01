#pragma once
#include <QImage>
#include <QJsonObject>
#include <QVector3D>
#include <optional>

// Orthographic inspection camera and depth-buffered workcell viewport, in millimetres.
class WorkcellView3D
{
  public:
    void fit(const QJsonObject& layout);
    void orbit(QPointF delta);
    void pan(QPointF delta, QSize viewport);
    void zoom(double factor, QPointF anchor, QSize viewport);
    bool focus(QPointF pixel, QSize viewport);
    std::optional<QPointF> beltPoint(QPointF pixel, QSize viewport) const;
    QString deviceAt(QPoint pixel) const;
    const QImage& render(QSize viewport, const QJsonObject& layout, const QJsonObject& state,
                         const QString& selected);

  private:
    QVector3D right, up, toward, center;
    void updateBasis();
    QVector3D screenOffset(QPointF pixel, QSize viewport) const;
    double azimuth = -64, elevation = 23, span = 640, pixelRatio = 1;
    double scale(QSize viewport) const;
    QImage frame, devices;
    QVector<float> depth;
};
