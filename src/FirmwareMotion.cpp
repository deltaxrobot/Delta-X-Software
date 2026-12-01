#include "FirmwareMotion.h"
#include <QStringList>
#include <algorithm>
#include <array>
#include <cmath>
namespace FirmwareMotion
{
Model model(const QString& name)
{
    if (name == "Delta X 1")
        return Model::X1;
    if (name == "Delta X 2")
        return Model::X2;
    if (name == "Delta X S" || name == "Delta X S V4/V5")
        return Model::XS;
    if (name == "Delta X S V4")
        return Model::XS4;
    if (name == "Delta X S V6")
        return Model::XS6;
    if (name == "Delta X 3")
        return Model::X3;
    return Model::Unknown;
}
Rates defaults(Model m)
{
    Rates r;
    r.f = 600;
    r.a = 8000;
    r.j = 800000;
    r.s = r.e = 30;
    if (m == Model::X1)
    {
        r.f = 300;
        r.a = 2000;
        r.s = r.e = 12;
    }
    if (m == Model::X2)
    {
        r.a = 7000;
        r.s = r.e = 40;
    }
    if (m == Model::XS4)
    {
        r.f = 700;
        r.a = 9000;
        r.j = 900000;
        r.wStart = r.wEnd = 300;
    }
    if (m == Model::XS4 || m == Model::XS)
    {
        r.wLimit = 2000;
        r.wAccLimit = 150000;
        r.wJerkLimit = 5000000;
    }
    return r;
}
bool updateControllerRates(Model m, const QString& command, Rates& rates)
{
    const QStringList words = command.simplified().toUpper().split(' ');
    const auto op = words.first();
    const bool legacy = m == Model::X1 || m == Model::X2;
    if (!QStringList{"M203", "M204", "M205", "M210", "M211", "M60", "M214"}.contains(op))
        return false;
    if (legacy && !(op == "M203" || op == "M204" || (op == "M205" && m == Model::X2)))
        return false;
    if (op == "M214" && m != Model::XS6)
        return false;
    Rates next = rates;
    for (const auto& word : words.mid(1))
    {
        bool ok = false;
        const double v = word.mid(1).toDouble(&ok);
        if (!ok || !std::isfinite(v) || (op != "M60" && v < 0))
            return false;
        const auto key = word.front();
        if (op == "M214" && m == Model::XS6 && key == 'P')
        {
            if (v > 2)
                return false;
            next.payloadKg = v;
        }
        if (op == "M204" && key == 'A')
            next.a = v;
        if (op == "M205" && key == 'S' && m != Model::X1)
        {
            next.s = v;
            next.e = v;
        }
        if (!legacy && op == "M203" && key == 'J')
            next.j = v;
        if (!legacy && op == "M210")
        {
            if (key == 'F')
                next.f = v;
            if (key == 'A')
                next.a = v;
            if (key == 'J')
                next.j = v;
            if (key == 'S')
                next.s = v;
            if (key == 'E')
                next.e = v;
        }
        if (!legacy && op == "M211")
        {
            if (key == 'F')
                next.wSpeed = v;
            if (key == 'A')
                next.wAcc = v;
            if (key == 'J')
                next.wJerk = v;
            if (key == 'S')
                next.wStart = v;
            if (key == 'E')
                next.wEnd = v;
        }
        if (!legacy && op == "M60")
        {
            if (key == 'F')
                next.wLimit = std::abs(v);
            if (key == 'A')
                next.wAccLimit = std::abs(v);
            if (key == 'J')
                next.wJerkLimit = std::abs(v);
            if (key == 'U')
                next.wStepsPerDegree = std::abs(v);
        }
    }
    rates = next;
    return true;
}
namespace
{
using Angles = std::array<float, 3>;
struct Segment
{
    int ticks;
    std::array<int, 3> steps;
};
bool angles(QVector3D point, bool x1, Angles& result)
{
    const float z = point.z();
    if (std::abs(z) < .001f)
        return false;
    const float upper = x1 ? 130 : 120, lower = x1 ? 315 : 340.5;
    const float shoulder = -(x1 ? 259.04 : 290.) / std::sqrt(12.);
    const float platform = (x1 ? 120. : 106.7) / std::sqrt(12.);
    for (int i = 0; i < 3; ++i)
    {
        const double sine = i == 0 ? 0 : (i == 1 ? 1 : -1) * std::sqrt(.75);
        const double cosine = i == 0 ? 1 : -.5;
        const float x = point.x() * cosine + point.y() * sine;
        const float y = point.y() * cosine - point.x() * sine - platform;
        const float a =
            (x * x + y * y + z * z + upper * upper - lower * lower - shoulder * shoulder) / (2 * z);
        const float b = (shoulder - y) / z, k = a + b * shoulder;
        const float disc = (1 + b * b) * upper * upper - k * k;
        if (!(disc >= 0))
            return false;
        const float elbow = (shoulder - a * b - std::sqrt(disc)) / (1 + b * b);
        result[i] = std::atan2(-(a + b * elbow), shoulder - elbow) * 180 / M_PI;
    }
    return true;
}
Rates effective(Model model, Rates r)
{
    if (model == Model::XS || model == Model::XS4)
    {
        r.f = std::min(r.f, 4000.);
        r.a = std::min(r.a, 60000.);
        r.j = std::min(r.j, 6000000.);
    }
    if (model != Model::XS6)
        return r;
    // Pinned V6 D800 payload rows. The firmware interpolates XYZ jerk geometrically.
    struct Row
    {
        double kg, f, a, j, w, wa, wj;
    };
    constexpr Row rows[] = {{0, 3200, 46000, 1800000, 2200, 500000, 18000000},
                            {.325, 1800, 46000, 1800000, 1900, 450000, 16000000},
                            {.9331, 1650, 46000, 400000, 1500, 400000, 12000000},
                            {1.3657, 1500, 46000, 350000, 1300, 400000, 10000000},
                            {1.9108, 1300, 46000, 250000, 1100, 400000, 7000000},
                            {2, 1300, 46000, 250000, 1100, 400000, 7000000}};
    for (size_t i = 1; i < std::size(rows); ++i)
    {
        const auto lo = rows[i - 1], hi = rows[i];
        if (r.payloadKg > hi.kg)
            continue;
        const double k = (r.payloadKg - lo.kg) / (hi.kg - lo.kg);
        auto mix = [k](double a, double b) { return a + (b - a) * k; };
        r.f = std::min(r.f, mix(lo.f, hi.f));
        r.a = std::min(r.a, mix(lo.a, hi.a));
        r.j = std::min(r.j, lo.j * std::pow(hi.j / lo.j, k));
        auto heldAt = [](double own, double cap) { return own > 0 ? std::min(own, cap) : cap; };
        r.wLimit = heldAt(r.wLimit, mix(lo.w, hi.w));
        r.wAccLimit = heldAt(r.wAccLimit, mix(lo.wa, hi.wa));
        r.wJerkLimit = heldAt(r.wJerkLimit, mix(lo.wj, hi.wj));
        break;
    }
    return r;
}
bool timerPath(Plan& out, bool x1, QVector3D start, QVector3D end, const Rates& r)
{
    const auto delta = end - start;
    const double length = delta.length();
    if (length == 0 || (!x1 && length < .2))
        return true;
    const double feed = std::min(r.f, x1 ? 850. : 900.), acc = std::min(r.a, 30000.);
    const int count = std::max(1, int(length / (x1 ? 12. : 20.)));
    const float minPeriod = x1 ? 170 : 150;
    const auto nominal = std::round(length / count / feed * 1e6 / minPeriod);
    if (nominal * count > 250000 || count > 1024 || r.s <= 0)
        return false;
    Angles previous{}, error{};
    if (!angles(start, x1, previous))
        return false;
    std::vector<Segment> segments;
    int total = 0;
    for (int i = 1; i <= count; ++i)
    {
        Angles next;
        if (!angles(start + delta * (float(i) / count), x1, next))
            return false;
        Segment segment{int(nominal), {}};
        for (int axis = 0; axis < 3; ++axis)
        {
            constexpr float stepsPerDegree = 9600.f / 360;
            const float deltaAngle = next[axis] - previous[axis];
            // X1 carries residual steps. X2 stores the residual in degrees.
            const float raw = x1 ? deltaAngle * stepsPerDegree - error[axis]
                                 : (deltaAngle - error[axis]) * stepsPerDegree;
            const int steps = std::lround(raw);
            error[axis] = x1 ? steps - raw : steps / stepsPerDegree - (deltaAngle - error[axis]);
            segment.steps[axis] = std::abs(steps);
            segment.ticks = std::max(segment.ticks, segment.steps[axis]);
        }
        previous = next;
        total += segment.ticks;
        segments.push_back(segment);
    }
    if (total > 250000)
        return false;
    const float initial = std::max<double>(minPeriod, minPeriod * feed / r.s);
    const float ramp = std::max(0., (feed - r.s) / acc * 1e6);
    const double rampTicks = std::round(ramp / minPeriod);
    const int half = x1 ? int(std::min(double(total / 2), rampTicks)) : total / 2;
    const int decelerateAfter = total / 2 < rampTicks ? half : total - half;
    const float slope = ramp > 0 ? (initial - minPeriod) / ramp : 0;
    float period = initial, elapsedRamp = 0, base = initial;
    int tick = 0, lastAccel = 0;
    out.samples.emplace_back(0, 0);
    for (int i = 0; i < count; ++i)
    {
        const auto& seg = segments[i];
        auto remain = seg.steps;
        std::array<float, 3> pulse{};
        for (int n = 1; n <= std::max(1, seg.ticks); ++n)
        {
            ++tick;
            out.xyzTime += period * 1e-6;
            if (x1)
            {
                if (tick < half)
                {
                    elapsedRamp += period;
                    period = base - elapsedRamp * slope;
                    if (period < minPeriod)
                        period = minPeriod;
                    else
                        lastAccel = tick;
                }
                else if (tick > decelerateAfter)
                {
                    if (tick > total - lastAccel)
                        elapsedRamp += period;
                    period = base + elapsedRamp * slope;
                }
                else
                {
                    elapsedRamp = 0;
                    base = period;
                }
                for (int axis = 0; axis < 3; ++axis)
                    if (remain[axis] && pulse[axis] < n)
                    {
                        pulse[axis] += float(seg.ticks) / seg.steps[axis];
                        --remain[axis];
                    }
                if (remain == std::array<int, 3>{})
                    break;
            }
            else if (ramp > 0)
            {
                if (tick <= half && period > minPeriod)
                {
                    elapsedRamp = std::min(ramp, elapsedRamp + period);
                    lastAccel = tick;
                }
                else if (tick > half && tick >= total - lastAccel - 2 && period < initial)
                {
                    elapsedRamp = std::max(0.f, elapsedRamp - period);
                }
                const float u = elapsedRamp / ramp;
                period = initial - (initial - minPeriod) * u * u * (3 - 2 * u);
            }
            if (n % 8 == 0 && n < seg.ticks)
                out.samples.emplace_back(out.xyzTime, (i + double(n) / seg.ticks) / count);
        }
        out.samples.emplace_back(out.xyzTime, double(i + 1) / count);
    }
    return true;
}
bool curve(Scurve_Interpolator& c, double distance, double f, double a, double j, double s,
           double e)
{
    if (distance == 0)
        return true;
    if (!(f > 0 && a > 0 && j > 0 && s >= 0 && e >= 0))
        return false;
    const double edge = std::max(0., f - 2);
    c.setMaxVel(f);
    c.setMaxAcc(a);
    c.setMaxJerk(j);
    c.setVelStart(std::min(edge, s));
    c.setVelEnd(std::min(edge, e));
    c.setTarget(distance);
    c.start();
    return std::isfinite(c.t_target) && c.t_target > 0;
}
} // namespace
double Plan::pathFraction(double t) const
{
    if (t >= xyzTime)
        return 1;
    if (t <= 0)
        return 0;
    if (samples.empty())
        return std::clamp(xyzCurve.positionAt(t) / xyzCurve.p_target, 0., 1.);
    auto next = std::upper_bound(samples.begin(), samples.end(), t,
                                 [](double time, const auto& p) { return time < p.first; });
    const auto& a = *(next - 1);
    const auto& b = *next;
    return a.second + (b.second - a.second) * (t - a.first) / (b.first - a.first);
}
double Plan::wFraction(double t) const
{
    if (wFollows)
        return pathFraction(t);
    if (t >= wTime)
        return 1;
    if (t <= 0)
        return 0;
    return wCurve.p_target > 0 ? std::clamp(wCurve.positionAt(t) / wCurve.p_target, 0., 1.)
                               : t / wTime;
}
Plan plan(Model m, Pose from, Pose to, const Rates& requested)
{
    const auto r = effective(m, requested);
    Plan out;
    const double d = (to.xyz - from.xyz).length(), w = std::abs(to.w - from.w);
    if (!std::isfinite(d + w + r.f + r.a + r.j + r.s + r.e) || d > 10000 || w > 3600 ||
        !(r.f > 0 && r.a > 0) || m == Model::Unknown)
        return {};
    if (m == Model::X1 || m == Model::X2)
    {
        if (!timerPath(out, m == Model::X1, from.xyz, to.xyz, r) || !(r.servoSpeed > 0))
            return {};
        if (w > 0 && (to.w < 0 || to.w > 170))
            return {};
        out.wTime = w / r.servoSpeed;
    }
    else
    {
        if (!curve(out.xyzCurve, d, r.f, r.a, r.j, r.s, r.e))
            return {};
        out.xyzTime = out.xyzCurve.t_target;
        if (w > 0)
        {
            const double ratio = d / w;
            const double wMax = m == Model::XS6 && r.wStepsPerDegree > 0
                                    ? std::min(r.wLimit, 18000. / r.wStepsPerDegree)
                                    : r.wLimit;
            const bool independent =
                d == 0 || (m == Model::XS6 ? wMax * ratio < 5 : w / out.xyzTime > wMax);
            if (independent)
            {
                if (!curve(out.wCurve, w, std::min(r.wSpeed, r.wLimit),
                           std::min(r.wAcc, r.wAccLimit), std::min(r.wJerk, r.wJerkLimit), r.wStart,
                           r.wEnd))
                    return {};
                out.wTime = out.wCurve.t_target;
            }
            else
            {
                out.wFollows = true;
                if (m == Model::XS6 && r.wStepsPerDegree > 0 &&
                    (out.xyzCurve.peakVelocity() > wMax * ratio || r.a > r.wAccLimit * ratio ||
                     r.j > r.wJerkLimit * ratio || std::max(r.s, r.e) > 300 * ratio))
                {
                    if (!curve(out.xyzCurve, d, std::min(r.f, wMax * ratio),
                               std::min(r.a, r.wAccLimit * ratio),
                               std::min(r.j, r.wJerkLimit * ratio), std::min(r.s, 300 * ratio),
                               std::min(r.e, 300 * ratio)))
                        return {};
                    out.xyzTime = out.xyzCurve.t_target;
                }
                out.wTime = out.xyzTime;
            }
        }
    }
    out.seconds = std::max(out.xyzTime, out.wTime);
    out.valid = std::isfinite(out.seconds);
    return out;
}
bool intercept(Model m, Pose from, Pose target, QVector3D belt, const Rates& rates, Pose& contact,
               Plan& motion)
{
    const double speed = belt.length();
    if (!std::isfinite(speed) || speed >= rates.f)
        return false;
    double t = 0, lower = 0, upper = 30;
    // Interrupt rounding makes arrival time piecewise constant. Bracket the
    // crossing when fixed-point iteration steps across it or oscillates.
    for (int i = 0; i < 64; ++i)
    {
        Pose candidate{target.xyz + belt * t, target.w};
        Plan p = plan(m, from, candidate, rates);
        if (!p.valid || p.seconds > 30)
            return false;
        double residual = p.seconds - t;
        if (speed * std::abs(residual) <= .2)
        {
            if ((m == Model::X1 || m == Model::X2) && p.wTime > p.xyzTime + .0001)
                return false;
            contact = candidate;
            motion = std::move(p);
            return true;
        }
        if (residual > 0)
            lower = t;
        else
            upper = t;
        t = (p.seconds > lower && p.seconds < upper) ? p.seconds : (lower + upper) * .5;
        if (!(t > lower && t < upper))
            return false;
    }
    return false;
}
} // namespace FirmwareMotion
