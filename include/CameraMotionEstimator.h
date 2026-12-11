#ifndef CAMERAMOTIONESTIMATOR_H
#define CAMERAMOTIONESTIMATOR_H

#include "ObjectInfo.h"
#include <QPointF>
#include <QVector>
#include <deque>

class CameraMotionEstimator
{
public:
    struct Sample {
        QPointF travel;
        QPointF velocity;
        QPointF passVelocity;
        double fps = 0;
        int visibleObjects = 0;
        int matches = 0;
        bool ready = false;
        bool speedValid = false;
        bool moving = false;
    };

    Sample update(qint64 captureNs, const QVector<ObjectInfo>& detections);
    void reset();

private:
    struct Observation {
        qint64 captureNs;
        QPointF position;
    };

    void resetFit();
    void updateSpeed(qint64 captureNs, Sample& sample);

    QVector<ObjectInfo> previous;
    qint64 previousNs = 0;
    qint64 lastCaptureNs = 0;
    double capturePeriod = 0;
    QPointF associationVelocity;
    int consecutive = 0;
    std::deque<Observation> trajectory;
    std::deque<QPointF> passEstimates;
    qint64 lastPassEstimateNs = 0;
};

#endif
