#ifndef VISIONTYPES_H
#define VISIONTYPES_H

#include <QMetaType>
#include <QString>
#include <QtGlobal>
#include <opencv2/core.hpp>

#include "VisionDetections.h"

inline bool usesExternalVision(const QString& algorithm)
{
    return algorithm == QStringLiteral("External Script") || algorithm == QStringLiteral("YOLO");
}

// Immutable-at-the-boundary frame envelope used from acquisition through
// detection. Producers must call detached() before crossing a thread boundary
// so a VideoCapture/SDK buffer can never be overwritten under a consumer.
struct VisionFrame
{
    static constexpr int CalibrationSnapshot = -2;
    static constexpr int DetectionRequest = -3;
    quint64 frameId = 0;
    quint64 requestId = 0; // Nonzero for a correlated G-Script or calibration capture.
    int trackingId = 0;    // Negative for preview or calibration: no encoder snapshot.
    qint64 capturedAtMonotonicNs = 0;
    QString source;
    quint64 inputEpoch = 0;
    cv::Mat image;
    quint64 detectorRevision = 0;
    quint64 periodicGeneration = 0;

    bool feedsTracking() const { return trackingId >= 0; }
    bool isCalibrationSnapshot() const { return trackingId == CalibrationSnapshot; }
    bool isDetectionRequest() const { return trackingId == DetectionRequest; }

    bool sameJob(const VisionFrame& other) const
    {
        return frameId == other.frameId && requestId == other.requestId &&
               trackingId == other.trackingId && inputEpoch == other.inputEpoch &&
               detectorRevision == other.detectorRevision;
    }

    bool isValid() const
    {
        return frameId != 0 && !image.empty() && image.cols > 0 && image.rows > 0;
    }

    VisionFrame detached() const
    {
        VisionFrame copy = *this;
        copy.image = image.clone();
        return copy;
    }
};

Q_DECLARE_METATYPE(VisionFrame)

#endif // VISIONTYPES_H
