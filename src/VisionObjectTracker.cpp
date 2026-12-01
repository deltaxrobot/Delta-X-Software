#include "VisionObjectTracker.h"
#include <QLineF>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace MultiVision
{
namespace
{
// Rectangular minimum-cost assignment. Dummy columns allow an unmatched detection.
QVector<int> assign(const std::vector<std::vector<double>>& cost)
{
    const int n = int(cost.size());
    if (!n)
        return {};
    const int m = int(cost.front().size());
    std::vector<double> u(n + 1), v(m + 1);
    std::vector<int> p(m + 1), way(m + 1);
    for (int i = 1; i <= n; ++i)
    {
        p[0] = i;
        int j0 = 0;
        std::vector<double> minimum(m + 1, 1e9);
        std::vector<bool> used(m + 1);
        do
        {
            used[j0] = true;
            const int i0 = p[j0];
            double delta = 1e9;
            int j1 = 0;
            for (int j = 1; j <= m; ++j)
                if (!used[j])
                {
                    const double current = cost[i0 - 1][j - 1] - u[i0] - v[j];
                    if (current < minimum[j])
                    {
                        minimum[j] = current;
                        way[j] = j0;
                    }
                    if (minimum[j] < delta)
                    {
                        delta = minimum[j];
                        j1 = j;
                    }
                }
            for (int j = 0; j <= m; ++j)
                if (used[j])
                {
                    u[p[j]] += delta;
                    v[j] -= delta;
                }
                else
                    minimum[j] -= delta;
            j0 = j1;
        } while (p[j0] != 0);
        do
        {
            const int j1 = way[j0];
            p[j0] = p[j1];
            j0 = j1;
        } while (j0);
    }
    QVector<int> result(n, -1);
    for (int j = 1; j <= m; ++j)
        if (p[j])
            result[p[j] - 1] = j - 1;
    return result;
}
} // namespace
void ObjectTracker::resetTracks()
{
    tracks.clear();
    lastCapture = 0;
    lastSize = {};
}
void ObjectTracker::resetCounts()
{
    resetTracks();
    forward = reverse = 0;
    events = {};
    epoch = QUuid::createUuid().toString(QUuid::WithoutBraces);
}
void ObjectTracker::update(const Config& c, Result& out, QSize size, bool countAllowed)
{
    out.tracks.clear();
    if (epoch.isEmpty())
        resetCounts();
    if (!lastSize.isEmpty() && lastSize != size)
        resetCounts();
    if (lastCapture && (out.capturedMs <= lastCapture || out.capturedMs - lastCapture > 1500))
        resetTracks();
    lastSize = size;
    lastCapture = out.capturedMs;
    const int n = qMin(300, int(out.detections.size())), m = int(tracks.size());
    if (c.tracking)
    {
        std::vector<std::vector<double>> costs(n, std::vector<double>(m + n, 1.3));
        for (int i = 0; i < n; ++i)
            for (int t = 0; t < m; ++t)
            {
                costs[i][t] = 1e6;
                const auto& old = tracks[t];
                const auto& object = out.detections[i];
                if (old.object.algorithm != object.algorithm ||
                    old.object.classId != object.classId || old.object.label != object.label ||
                    old.object.code != object.code)
                    continue;
                const double dt = qBound(0.0, double(out.capturedMs - old.observedMs) / 1000., 1.5);
                const QPointF predicted =
                    old.object.box.center() + (c.predictMotion ? old.velocity * dt : QPointF());
                const double distance = QLineF(predicted, object.box.center()).length();
                const double a = qMax(1., old.object.box.width() * old.object.box.height());
                const double b = qMax(1., object.box.width() * object.box.height());
                const double ratio = qMax(a / b, b / a);
                if (distance <= c.matchDistance && ratio <= 4.)
                    costs[i][t] =
                        distance / qMax(1., c.matchDistance) + .15 * std::abs(std::log(b / a));
            }
        const auto assignment = assign(costs);
        QVector<bool> matched(m, false);
        for (int i = 0; i < n; ++i)
        {
            auto& object = out.detections[i];
            const int t = assignment[i];
            if (t >= 0 && t < m && costs[i][t] < 1.3)
            {
                auto& old = tracks[t];
                const double dt = double(out.capturedMs - old.observedMs) / 1000.;
                if (dt > 0.)
                {
                    const QPointF measured = (object.box.center() - old.object.box.center()) / dt;
                    old.velocity =
                        old.object.hits <= 1 ? measured : old.velocity * .25 + measured * .75;
                }
                object.uid = old.object.uid;
                object.hits = old.object.hits + 1;
                object.confirmed = object.hits >= c.confirmFrames;
                old.object = object;
                old.observedMs = out.capturedMs;
                matched[t] = true;
            }
            else
            {
                object.uid = nextUid++;
                object.confirmed = c.confirmFrames <= 1;
                tracks.append({object, {}, out.capturedMs, 0, false});
            }
        }
        for (int t = 0; t < m; ++t)
            if (!matched[t])
                ++tracks[t].object.missed;
        tracks.erase(std::remove_if(tracks.begin(), tracks.end(),
                                    [&](const Track& t) { return t.object.missed > c.maxMisses; }),
                     tracks.end());
        if (tracks.size() > 600)
        {
            std::stable_sort(tracks.begin(), tracks.end(), [](const Track& a, const Track& b)
                             { return a.object.missed < b.object.missed; });
            tracks.resize(600);
        }
    }
    else
        resetTracks();

    const bool enabled = c.counting.value("enabled").toBool();
    const auto algorithm = c.counting.value("algorithm").toString("Blob");
    const auto label = c.counting.value("label").toString().trimmed();
    const bool valid = c.tracking && c.detectorEnabled(algorithm) && out.errors.isEmpty();
    out.countingState = !enabled ? "Off" : !valid ? "Error" : !countAllowed ? "Review" : "Counting";
    const bool vertical = c.counting.value("axis").toString("Vertical") != "Horizontal";
    const double line = qBound(.05, c.counting.value("position").toDouble(.5), .95) *
                        (vertical ? size.width() : size.height());
    const double band = qBound(1., c.counting.value("band").toDouble(3), 100.);
    const QString direction = c.counting.value("direction").toString("Both");
    for (auto& track : tracks)
    {
        const auto& object = track.object;
        out.tracks.append(object);
        if (!enabled || !valid || !countAllowed)
        {
            // Do not bridge an error/review interval into a later crossing.
            track.side = 0;
            continue;
        }
        if (object.missed || object.algorithm != algorithm ||
            (!label.isEmpty() && object.label.compare(label, Qt::CaseInsensitive)))
            continue;
        const auto center = object.box.center();
        const double delta = (vertical ? center.x() : center.y()) - line;
        const int side = delta > band ? 1 : delta < -band ? -1 : 0;
        if (!side)
            continue;
        if (track.side && side != track.side && object.confirmed && !track.counted)
        {
            const bool positive = side > 0;
            if (direction == "Both" || (direction == "Forward" && positive) ||
                (direction == "Reverse" && !positive))
            {
                track.counted = true;
                if (positive)
                    ++forward;
                else
                    ++reverse;
                QJsonObject event{{"sequence", QString::number(forward + reverse)},
                                  {"trackId", QString::number(object.uid)},
                                  {"frameId", QString::number(out.frameId)},
                                  {"capturedMonotonicMs", QString::number(out.capturedMs)},
                                  {"direction", positive ? "Forward" : "Reverse"},
                                  {"label", object.label},
                                  {"algorithm", object.algorithm},
                                  {"classId", object.classId},
                                  {"x", center.x()},
                                  {"y", center.y()},
                                  {"worldValid", object.worldValid}};
                if (object.worldValid)
                {
                    event["worldXmm"] = object.worldCenter.x();
                    event["worldYmm"] = object.worldCenter.y();
                }
                events.append(event);
                while (events.size() > 100)
                    events.removeFirst();
            }
        }
        track.side = side;
    }
    out.countEpoch = epoch;
    out.forwardCount = forward;
    out.reverseCount = reverse;
    out.crossings = events;
}
} // namespace MultiVision
