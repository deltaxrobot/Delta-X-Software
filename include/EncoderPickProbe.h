#pragma once

#include <QList>
#include <QPointF>
#include <QString>
#include <limits>
#include <optional>

// Diagnostic only: takes mapped single-part observations and calibrated signed
// belt travel. Has no device I/O, ownership, or command dispatch.
class EncoderPickProbe
{
public:
    struct Row {
        quint64 frameId = 0;
        qint64 captureNs = 0;
        qint64 planNs = 0;
        qint64 contactNs = 0;
        qint64 captureGapNs = -1;
        qint64 contactGapNs = -1;
        int count = 0;
        std::optional<QPointF> observed;
        std::optional<QPointF> predicted;
        std::optional<QPointF> encoderAtContact;
        double speedMmPerSec = std::numeric_limits<double>::quiet_NaN();
        double alongErrorMm = std::numeric_limits<double>::quiet_NaN();
        double xyErrorMm = std::numeric_limits<double>::quiet_NaN();
        QString status;
    };

    EncoderPickProbe(qint64 startNs, int leadMs, int maxGapMs);
    QList<Row> addSample(qint64 atNs, double signedTravelMm);
    QList<Row> observe(quint64 frameId, qint64 captureNs, qint64 nowNs, int count,
                       QPointF observedXY, QPointF directionXY);
    QList<Row> settle(qint64 nowNs);
    QList<Row> invalidate(const QString& reason);

    static QString csvHeader();
    QString csvFields(const Row& row) const;

private:
    struct Sample { qint64 atNs; double travelMm; };
    struct Anchor { double mm; qint64 gapNs; };
    struct Pending { Row row; QPointF direction; double captureTravel; double predictedTravel; };
    std::optional<Anchor> interpolate(qint64 atNs) const;
    std::optional<double> speed() const;

    qint64 startNs;
    qint64 leadNs;
    qint64 maxGapNs;
    QList<Sample> samples;
    QList<Pending> pending;
};
