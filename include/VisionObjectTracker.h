#pragma once
#include "MultiCameraVision.h"

namespace MultiVision
{
// Per-camera tracking and crossing history. Predictions are only used for association;
// reported boxes and coordinates always come from an observed detection.
class ObjectTracker
{
  public:
    void resetTracks();
    void resetCounts();
    void update(const Config& config, Result& result, QSize imageSize, bool countAllowed);

  private:
    struct Track
    {
        Object object;
        QPointF velocity;
        qint64 observedMs = 0;
        int side = 0;
        bool counted = false;
    };
    QVector<Track> tracks;
    quint64 nextUid = 1, forward = 0, reverse = 0;
    qint64 lastCapture = 0;
    QSize lastSize;
    QString epoch;
    QJsonArray events;
};
} // namespace MultiVision
