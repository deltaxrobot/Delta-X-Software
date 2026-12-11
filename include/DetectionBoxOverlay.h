#pragma once

#include <QPolygonF>
#include <optional>
#include <QLineF>
#include <QString>

struct DetectionBoxOverlay
{
    QPolygonF outline;
    QString className;
    double confidence;
    bool belowThreshold;
    bool directed = false;
    QLineF heading;
    std::optional<QPointF> pickPoint;
    QString rejectionReason;
};
