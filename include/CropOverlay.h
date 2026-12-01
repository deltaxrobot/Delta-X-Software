#pragma once

#include <QPainter>
#include <QPainterPath>

namespace CropOverlay
{
// This is a view-only overlay. Use view pixels for the strokes and handles so
// their weight stays readable at any image zoom.
inline void paint(QPainter& painter, const QRectF& imageBounds, const QRectF& selection)
{
    const auto area = selection.normalized();
    if (imageBounds.isEmpty() || area.isEmpty())
        return;

    const auto transform = painter.worldTransform();
    const auto image = transform.mapRect(imageBounds);
    const auto crop = transform.mapRect(area);
    if (image.isEmpty() || crop.isEmpty())
        return;

    painter.save();
    painter.setWorldTransform(QTransform());

    QPainterPath shade;
    shade.setFillRule(Qt::OddEvenFill);
    shade.addRect(image);
    const auto kept = crop.intersected(image);
    if (!kept.isEmpty())
        shade.addRect(kept);
    painter.fillPath(shade, QColor(0, 0, 0, 68));

    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(Qt::NoBrush);
    const QColor ink("#101010");
    painter.setPen(QPen(ink, 3.4, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
    painter.drawRect(crop);
    QPen dashes(Qt::white, 1.5, Qt::CustomDashLine, Qt::FlatCap, Qt::MiterJoin);
    dashes.setDashPattern({4., 3.});
    painter.setPen(dashes);
    painter.drawRect(crop);

    painter.setPen(QPen(ink, 1.8));
    painter.setBrush(Qt::white);
    for (const auto& corner : {selection.topLeft(), selection.bottomRight()}) {
        const auto center = transform.map(corner);
        painter.drawRect(QRectF(center.x() - 4., center.y() - 4., 8., 8.));
    }
    painter.restore();
}
}
