#ifndef VISIONDETECTIONS_H
#define VISIONDETECTIONS_H

#include <QMetaType>
#include <QString>
#include <QVector>
#include <QtGlobal>

#include "ObjectInfo.h"

struct VisionDetections
{
    quint64 frameId = 0;
    quint64 requestId = 0;
    int trackingId = 0;
    QString coordinateSpace = QStringLiteral("conveyor");
    QVector<ObjectInfo> objects;
    // Set by the image pipeline after mapping observations from the captured image.
    qint64 capturedAtMonotonicNs = 0;
    quint64 inputEpoch = 0;
    quint64 detectorRevision = 0;
    QVector<ObjectInfo> previewRejected; // Display only. Excluded from objects and tracking.
};

Q_DECLARE_METATYPE(VisionDetections)

#endif // VISIONDETECTIONS_H
