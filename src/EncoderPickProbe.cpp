#include "EncoderPickProbe.h"

#include <QStringList>
#include <algorithm>
#include <cmath>
#include <iterator>

namespace {
constexpr qint64 ms = 1000000;
constexpr double nsPerSec = 1000000000.0;
constexpr qint64 maxCaptureAge = 1000 * ms;
constexpr qint64 velocityWindow = 250 * ms;
constexpr qint64 minVelocitySpan = 60 * ms;
constexpr int maxPending = 128;

QString field(double value)
{
    return std::isfinite(value) ? QString::number(value, 'f', 4) : QString();
}
}

EncoderPickProbe::EncoderPickProbe(qint64 start, int leadMs, int maxGapMs)
    : startNs(start), leadNs(qBound(20, leadMs, 2000) * ms),
      maxGapNs(qBound(25, maxGapMs, 500) * ms)
{}

QList<EncoderPickProbe::Row> EncoderPickProbe::addSample(qint64 atNs, double signedTravelMm)
{
    if (atNs < startNs || !std::isfinite(signedTravelMm) ||
        (!samples.isEmpty() && atNs <= samples.constLast().atNs))
        return {};
    samples.append({atNs, signedTravelMm});
    auto rows = settle(atNs);
    while (samples.size() > 1024 || samples.constFirst().atNs < atNs - 3000 * ms)
        samples.removeFirst();
    return rows;
}

std::optional<EncoderPickProbe::Anchor> EncoderPickProbe::interpolate(qint64 atNs) const
{
    const auto after = std::lower_bound(samples.cbegin(), samples.cend(), atNs,
        [](const Sample& sample, qint64 target) { return sample.atNs < target; });
    if (after == samples.cend())
        return {};
    if (after->atNs == atNs)
        return Anchor{after->travelMm, 0};
    if (after == samples.cbegin())
        return {};
    const auto before = std::prev(after);
    const qint64 gap = after->atNs - before->atNs;
    if (gap > maxGapNs)
        return {};
    const double fraction = double(atNs - before->atNs) / double(gap);
    return Anchor{before->travelMm + (after->travelMm - before->travelMm) * fraction, gap};
}

std::optional<double> EncoderPickProbe::speed() const
{
    if (samples.size() < 3)
        return {};
    const auto& newest = samples.constLast();
    auto first = samples.size() - 1;
    while (first > 0 && newest.atNs - samples.at(first - 1).atNs <= velocityWindow &&
           samples.at(first).atNs - samples.at(first - 1).atNs <= maxGapNs)
        --first;
    const auto& oldest = samples.at(first);
    const qint64 span = newest.atNs - oldest.atNs;
    if (samples.size() - first < 3 || span < minVelocitySpan)
        return {};
    return (newest.travelMm - oldest.travelMm) * nsPerSec / double(span);
}

QList<EncoderPickProbe::Row> EncoderPickProbe::observe(quint64 frameId, qint64 captureNs, qint64 nowNs,
                                                       int count, QPointF observedXY, QPointF directionXY)
{
    if (!count || (captureNs > 0 && captureNs < startNs))
        return {}; // Empty frames still supply encoder reads; no object to predict.
    Row row;
    row.frameId = frameId;
    row.captureNs = captureNs;
    row.planNs = nowNs;
    row.count = count;
    auto reject = [&row](const char* reason) {
        row.status = QString::fromLatin1(reason);
        return QList<Row>{row};
    };
    if (count != 1)
        return reject("MULTIPLE_PARTS");
    if (!std::isfinite(observedXY.x()) || !std::isfinite(observedXY.y()))
        return reject("INVALID_OBSERVATION");
    row.observed = observedXY;
    if (!std::isfinite(directionXY.x()) || !std::isfinite(directionXY.y()) ||
        std::hypot(directionXY.x(), directionXY.y()) < 1e-6)
        return reject("INVALID_BELT_DIRECTION");
    if (captureNs <= 0 || captureNs > nowNs || nowNs - captureNs > maxCaptureAge)
        return reject("INVALID_CAPTURE_TIME");
    if (samples.isEmpty() || samples.constLast().atNs > nowNs ||
        nowNs - samples.constLast().atNs > maxGapNs)
        return reject("NO_FRESH_ENCODER");
    const auto atCapture = interpolate(captureNs);
    if (!atCapture)
        return reject("NO_CAPTURE_BRACKET");
    row.captureGapNs = atCapture->gapNs;
    const auto velocity = speed();
    if (!velocity || !std::isfinite(*velocity))
        return reject("WARMUP");
    row.speedMmPerSec = *velocity;
    if (std::abs(*velocity) < 1.0)
        return reject("BELT_NEAR_STOP");
    if (pending.size() >= maxPending)
        return reject("PROBE_QUEUE_FULL");

    row.contactNs = nowNs + leadNs;
    const auto& last = samples.constLast();
    const double forecast = last.travelMm + *velocity * (row.contactNs - last.atNs) / nsPerSec;
    row.predicted = observedXY + directionXY * (forecast - atCapture->mm);
    pending.append({row, directionXY, atCapture->mm, forecast});
    return {};
}

QList<EncoderPickProbe::Row> EncoderPickProbe::settle(qint64 nowNs)
{
    QList<Row> rows;
    while (!pending.isEmpty()) {
        const auto contact = pending.constFirst().row.contactNs;
        const bool pastContact = !samples.isEmpty() && samples.constLast().atNs >= contact;
        if (!pastContact && nowNs < contact + maxGapNs)
            break;
        auto plan = pending.takeFirst();
        if (pastContact) {
            if (const auto actual = interpolate(contact)) {
                plan.row.contactGapNs = actual->gapNs;
                plan.row.encoderAtContact = *plan.row.observed + plan.direction * (actual->mm - plan.captureTravel);
                plan.row.alongErrorMm = actual->mm - plan.predictedTravel;
                const QPointF error = *plan.row.encoderAtContact - *plan.row.predicted;
                plan.row.xyErrorMm = std::hypot(error.x(), error.y());
                plan.row.status = QStringLiteral("COMPARED_WITH_ENCODER");
            } else {
                plan.row.status = QStringLiteral("NO_CONTACT_BRACKET");
            }
        } else {
            plan.row.status = QStringLiteral("CONTACT_SAMPLE_TIMEOUT");
        }
        rows.append(plan.row);
    }
    return rows;
}

QList<EncoderPickProbe::Row> EncoderPickProbe::invalidate(const QString& reason)
{
    QList<Row> rows;
    for (auto& plan : pending) {
        plan.row.status = reason;
        rows.append(plan.row);
    }
    pending.clear();
    samples.clear();
    return rows;
}

QString EncoderPickProbe::csvHeader()
{
    return QStringLiteral("frame_id,objects,capture_ms,plan_ms,target_ms,max_gap_ms,capture_gap_ms,contact_gap_ms,"
                          "signed_speed_mm_s,observed_x_mm,observed_y_mm,predicted_x_mm,predicted_y_mm,"
                          "encoder_x_mm,encoder_y_mm,along_error_mm,xy_error_mm,status");
}

QString EncoderPickProbe::csvFields(const Row& r) const
{
    auto time = [this](qint64 ns) { return ns ? field(double(ns - startNs) / ms) : QString(); };
    auto gap = [](qint64 ns) { return ns >= 0 ? field(double(ns) / ms) : QString(); };
    auto xy = [](const std::optional<QPointF>& p, bool x) {
        return p ? field(x ? p->x() : p->y()) : QString();
    };
    return QStringList{QString::number(r.frameId), QString::number(r.count), time(r.captureNs), time(r.planNs),
                       time(r.contactNs), gap(maxGapNs), gap(r.captureGapNs), gap(r.contactGapNs),
                       field(r.speedMmPerSec), xy(r.observed, true), xy(r.observed, false), xy(r.predicted, true),
                       xy(r.predicted, false), xy(r.encoderAtContact, true), xy(r.encoderAtContact, false),
                       field(r.alongErrorMm), field(r.xyErrorMm), r.status}.join(QLatin1Char(','));
}
