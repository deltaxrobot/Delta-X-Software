#include "CameraMotionEstimator.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include <utility>

namespace {
constexpr int maxObjects = 48;
constexpr int maxHypotheses = 32;
constexpr double tolerance = 1.5; // mm, for residuals after a common translation
constexpr double maxSpeed = 3000; // mm/s
constexpr double movingThreshold = 3.; // mm/s

QPointF xy(const ObjectInfo& object)
{
    return {object.center.x(), object.center.y()};
}

double length(QPointF p)
{
    return std::hypot(p.x(), p.y());
}

double median(QVector<double> values)
{
    const auto middle = values.begin() + values.size() / 2;
    std::nth_element(values.begin(), middle, values.end());
    return values.size() % 2 ? *middle : (*middle + *std::max_element(values.begin(), middle)) / 2.;
}

template<class Points>
QPointF medianVelocity(const Points& points)
{
    QVector<double> x, y;
    for (const auto& point : points) {
        x.append(point.x());
        y.append(point.y());
    }
    return {median(std::move(x)), median(std::move(y))};
}

bool similarSize(double a, double b)
{
    return std::abs(a - b) <= std::max(1.0, .3 * std::max(a, b));
}

bool compatible(const ObjectInfo& a, const ObjectInfo& b)
{
    return a.type == b.type &&
           similarSize(std::min(a.width, a.height), std::min(b.width, b.height)) &&
           similarSize(std::max(a.width, a.height), std::max(b.width, b.height));
}

struct Pair {
    int before;
    int after;
    QPointF travel;
};

struct Match {
    QPointF travel;
    int count = 0;
    double error = 0;
};

Match matchTranslation(const QVector<Pair>& pairs, QPointF guess)
{
    // Mutual nearest neighbours prevent one detection voting for several objects.
    int left[maxObjects], right[maxObjects];
    double leftError[maxObjects], rightError[maxObjects];
    std::fill_n(left, maxObjects, -1);
    std::fill_n(right, maxObjects, -1);
    std::fill_n(leftError, maxObjects, tolerance);
    std::fill_n(rightError, maxObjects, tolerance);
    for (int i = 0; i < pairs.size(); ++i) {
        const auto& pair = pairs[i];
        const double error = length(pair.travel - guess);
        if (error < leftError[pair.before]) {
            left[pair.before] = i;
            leftError[pair.before] = error;
        }
        if (error < rightError[pair.after]) {
            right[pair.after] = i;
            rightError[pair.after] = error;
        }
    }
    Match result;
    for (const int i : left) {
        if (i < 0 || right[pairs[i].after] != i)
            continue;
        result.travel += pairs[i].travel;
        result.error += leftError[pairs[i].before];
        ++result.count;
    }
    if (result.count) {
        result.travel /= result.count;
        result.error /= result.count;
    }
    return result;
}
}

void CameraMotionEstimator::reset()
{
    previous.clear();
    previousNs = 0;
    lastCaptureNs = 0;
    capturePeriod = 0;
    resetFit();
}

void CameraMotionEstimator::resetFit()
{
    associationVelocity = {};
    consecutive = 0;
    trajectory.clear();
    passEstimates.clear();
    lastPassEstimateNs = 0;
}

void CameraMotionEstimator::updateSpeed(qint64 captureNs, Sample& sample)
{
    constexpr double secondsPerNs = 1.e-9;
    const double window = std::max(.55, capturePeriod * 3.5);
    const double baseline = std::max(.12, capturePeriod * 1.5);
    trajectory.push_back({captureNs, trajectory.back().position + sample.travel});
    while (trajectory.size() > 4 &&
           (trajectory.size() > 48 || (captureNs - trajectory.front().captureNs) * secondsPerNs > window))
        trajectory.pop_front();
    if (!sample.ready || trajectory.size() < 4)
        return;

    // Longer position baselines reduce pixel quantization and frame timing
    // noise. The median rejects slopes affected by a bad detection.
    QVector<QPointF> slopes;
    for (auto first = trajectory.cbegin(); first != trajectory.cend(); ++first) {
        for (auto last = std::next(first); last != trajectory.cend(); ++last) {
            const double elapsed = (last->captureNs - first->captureNs) * secondsPerNs;
            if (elapsed >= baseline)
                slopes.append((last->position - first->position) / elapsed);
        }
    }
    if (slopes.size() < 3)
        return;
    const QPointF estimate = medianVelocity(slopes);
    const double speed = length(estimate);
    QVector<double> deviations;
    for (const auto& slope : slopes)
        deviations.append(length(slope - estimate));
    if (median(std::move(deviations)) > std::max(7., .15 * speed))
        return;

    sample.speedValid = true;
    sample.moving = speed >= movingThreshold;
    sample.velocity = sample.moving ? estimate : QPointF();
    if (!sample.moving) {
        passEstimates.clear();
        lastPassEstimateNs = 0;
        return;
    }

    // Save a pass estimate from multiple fresh windows. A final clipped
    // detection cannot replace the result with its individual frame speed.
    if (passEstimates.empty() || captureNs - lastPassEstimateNs >= 100000000) {
        passEstimates.push_back(estimate);
        lastPassEstimateNs = captureNs;
        if (passEstimates.size() > 121)
            passEstimates.pop_front();
    }
    sample.passVelocity = medianVelocity(passEstimates);
}

CameraMotionEstimator::Sample CameraMotionEstimator::update(qint64 captureNs,
                                                            const QVector<ObjectInfo>& detections)
{
    Sample sample;
    if (captureNs <= lastCaptureNs)
        return sample;
    const double frameSeconds = lastCaptureNs ? (captureNs - lastCaptureNs) * 1.e-9 : 0;
    lastCaptureNs = captureNs;
    if (frameSeconds >= .001 && frameSeconds <= 1.) {
        const double weight = 1. - std::exp(-frameSeconds / .5);
        capturePeriod = capturePeriod > 0
            ? capturePeriod * (1. - weight) + frameSeconds * weight : frameSeconds;
    } else if (frameSeconds > 1.) {
        capturePeriod = 0;
    }
    if (capturePeriod > 0)
        sample.fps = 1. / capturePeriod;
    QVector<ObjectInfo> current;
    for (const auto& detection : detections) {
        if (qIsFinite(detection.center.x()) && qIsFinite(detection.center.y()) &&
            qIsFinite(detection.width) && qIsFinite(detection.height))
            current.append(detection);
        if (current.size() >= maxObjects)
            break;
    }
    sample.visibleObjects = current.size();
    const double seconds = previousNs ? (captureNs - previousNs) * 1.e-9 : 0;
    const double maxGap = std::clamp(2.75 * capturePeriod, .25, 1.);
    if (!previousNs || seconds > maxGap) {
        resetFit();
        previous = std::move(current);
        previousNs = previous.isEmpty() ? 0 : captureNs;
        if (previousNs)
            trajectory.push_back({captureNs, {}});
        return sample;
    }
    // Keep the last matched frame across a short dropout or ambiguous pair.
    if (current.isEmpty() || seconds < .001)
        return sample;

    struct Bin {
        QPointF total;
        int count = 0;
    };
    QVector<Pair> pairs;
    std::map<std::pair<int, int>, Bin> bins;
    for (int i = 0; i < previous.size(); ++i) {
        for (int j = 0; j < current.size(); ++j) {
            const auto travel = xy(current[j]) - xy(previous[i]);
            if (length(travel) > maxSpeed * seconds || !compatible(previous[i], current[j]))
                continue;
            pairs.append({i, j, travel});
            auto& bin = bins[{qRound(travel.x() / tolerance), qRound(travel.y() / tolerance)}];
            bin.total += travel;
            ++bin.count;
        }
    }
    QVector<Bin> votes;
    for (const auto& entry : bins)
        votes.append(entry.second);
    const int hypothesisCount = qMin(maxHypotheses, int(votes.size()));
    std::partial_sort(votes.begin(), votes.begin() + hypothesisCount, votes.end(),
                      [](const Bin& a, const Bin& b) { return a.count > b.count; });

    const QPointF prediction = associationVelocity * seconds;
    const bool movingPrediction = consecutive > 0 && length(associationVelocity) >= movingThreshold;
    QVector<Match> matches;
    matches.append(matchTranslation(pairs, prediction));
    for (int i = 0; i < hypothesisCount; ++i)
        matches.append(matchTranslation(pairs, votes[i].total / votes[i].count));
    std::sort(matches.begin(), matches.end(), [&](const Match& a, const Match& b) {
        if (a.count != b.count)
            return a.count > b.count;
        if (movingPrediction)
            return length(a.travel - prediction) < length(b.travel - prediction);
        return a.error < b.error;
    });
    const Match best = matches.first();
    const int minimum = previous.size() == 1 && current.size() == 1 ? 1 : 2;
    const bool ambiguous = std::any_of(matches.cbegin(), matches.cend(), [&](const Match& other) {
        return other.count == best.count && length(other.travel - best.travel) > tolerance * 2 &&
            (!movingPrediction || length(other.travel - prediction) <=
                                  length(best.travel - prediction) + tolerance);
    });
    if (best.count < minimum || ambiguous)
        return sample;

    previous = std::move(current);
    previousNs = captureNs;
    const QPointF instant = best.travel / seconds;
    // A single visible object needs a longer confirmation and consistent motion.
    if (best.count == 1 && consecutive > 0 &&
        length(best.travel - prediction) > std::max(2. * tolerance, .5 * length(prediction)))
        consecutive = 0;
    const double weight = 1. - std::exp(-seconds / .25);
    associationVelocity = consecutive ? associationVelocity * (1. - weight) + instant * weight : instant;
    consecutive = qMin(consecutive + 1, 3);
    sample.travel = best.travel;
    sample.matches = best.count;
    sample.ready = consecutive >= (best.count == 1 ? 3 : 2);

    updateSpeed(captureNs, sample);
    return sample;
}
