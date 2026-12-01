#pragma once
#include "ConveyorFrame.h"
#include <QHash>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>
#include <QVariantMap>
#include <cmath>

// GUI-thread cell service: fixed, populated fixtures are inferred from ONE
// authoritative encoder. Configuration is persistent; phase and claims are not.
class EncoderPocketPlanner final
{
  public:
    QVariantMap configuration;
    int tracking = -1;
    struct Lease
    {
        QString owner;
        qint64 index, deadline;
        QVariantMap bounds;
    };
    QHash<QString, Lease> leases;
    QHash<QString, QPair<QString, QJsonObject>> frames;
    QMap<qint64, QString> used;
    bool armed = false;
    QString fault, epoch;
    double position = 0, velocity = 0, previous = 0, reference = 0;
    qint64 sampled = 0, previousTime = 0, stationarySince = 0, retired = -1;
    qint64 placed = 0, uncertain = 0, missed = 0;
    static bool finite(double x)
    {
        return std::isfinite(x) && std::abs(x) <= 1e9;
    }
    QString setup(const QVariantMap& c)
    {
        const QStringList keys{"trackingId", "pitch", "datum", "x",      "y",       "z",
                               "dx",         "dy",    "dz",    "travel", "maxSpeed"};
        for (const auto& k : keys)
            if (!c.contains(k) || !finite(c[k].toDouble()))
                return "Invalid pocket configuration: " + k;
        const double length =
            std::hypot(std::hypot(c["dx"].toDouble(), c["dy"].toDouble()), c["dz"].toDouble());
        if (c["trackingId"].toDouble() != std::floor(c["trackingId"].toDouble()) ||
            c["trackingId"].toInt() < 0 || c["trackingId"].toInt() > 999 ||
            c["pitch"].toDouble() < 1 || c["pitch"].toDouble() > 100000 ||
            c["travel"].toDouble() < c["pitch"].toDouble() || c["travel"].toDouble() > 100000 ||
            c["travel"].toDouble() / c["pitch"].toDouble() > 4095 || std::abs(length - 1) > 1e-5 ||
            std::abs(c["dz"].toDouble()) > 1e-8 || c["maxSpeed"].toDouble() <= 0 ||
            c["maxSpeed"].toDouble() > 10000)
            return "Pockets need pitch >= 1 mm, a planar unit direction, bounded travel and "
                   "positive maximum speed";
        if (!configuration.isEmpty() && c != configuration)
            return "Pocket settings are already bound; stop workers and clear phase before "
                   "changing them";
        configuration = c;
        tracking = c["trackingId"].toInt();
        return {};
    }
    void sample(double p, qint64 time)
    {
        if (!finite(p) || time <= sampled)
            return;
        if (sampled)
        {
            velocity = (p - position) * 1000. / (time - sampled);
            if (std::abs(velocity) > .01)
                stationarySince = 0;
            else if (!stationarySince)
                stationarySince = sampled;
            if (armed && (time - sampled > 250 || velocity < -.01 ||
                          velocity > configuration["maxSpeed"].toDouble() + .01))
                invalidate("Output encoder gap, reverse travel or speed jump; clear the belt and "
                           "re-register phase");
        }
        previous = position;
        previousTime = sampled;
        position = p;
        sampled = time;
    }
    void invalidate(const QString& reason)
    {
        armed = false;
        fault = reason;
        for (const auto& l : leases)
        {
            used[l.index] = "uncertain";
            ++uncertain;
        }
        leases.clear();
    }
    QString arm(qint64 time)
    {
        if (!frames.isEmpty() || !leases.isEmpty())
            return "Stop all pocket workers before registering phase";
        if (!sampled || time - sampled < 0 || time - sampled > 150 || !previousTime ||
            !stationarySince || time - stationarySince < 100 || std::abs(velocity) > .01)
            return "Register phase with a stopped belt and fresh encoder samples";
        // The operator aligns an EMPTY box at the physical datum before this explicit action.
        // Incremental encoder counts do not need to be reset after every stop.
        reference = position;
        used.clear();
        retired = -1;
        placed = uncertain = missed = 0;
        fault.clear();
        epoch = QUuid::createUuid().toString(QUuid::WithoutBraces);
        armed = true;
        return {};
    }
    void poll(qint64 time)
    {
        if (armed && (!sampled || time - sampled > 150))
            invalidate("Output encoder stale; stop and re-register phase");
        for (auto i = leases.begin(); i != leases.end();)
        {
            if (time >= i->deadline)
            {
                used[i->index] = "uncertain";
                ++uncertain;
                i = leases.erase(i);
            }
            else
                ++i;
        }
        if (!armed)
            return;
        const double distance = position - reference;
        const qint64 last =
            qMax<qint64>(-1, qint64(std::ceil((distance - configuration["travel"].toDouble()) /
                                              configuration["pitch"].toDouble())) -
                                 1);
        if (last > retired)
        {
            qint64 handled = 0;
            for (auto i = used.begin(); i != used.end() && i.key() <= last;)
            {
                if (i.key() > retired)
                    ++handled;
                i = used.erase(i);
            }
            for (auto i = leases.begin(); i != leases.end();)
            {
                if (i->index <= last)
                {
                    ++uncertain;
                    ++handled;
                    i = leases.erase(i);
                }
                else
                    ++i;
            }
            missed += last - retired - handled;
            retired = last;
        }
    }
    void cancel(const QString& owner)
    {
        for (auto i = leases.begin(); i != leases.end();)
        {
            if (i->owner == owner)
            {
                used[i->index] = "uncertain";
                ++uncertain;
                i = leases.erase(i);
            }
            else
                ++i;
        }
        frames.remove(
            owner); // Normal worker completion does not invalidate another worker joining later.
    }
    QVariantMap status() const
    {
        return {{"Ready", int(armed && fault.isEmpty())},
                {"Found", 0},
                {"Token", QString()},
                {"Reason", fault.isEmpty() && !armed ? QString("Register empty box phase") : fault},
                {"PocketEpoch", epoch},
                {"Placed", placed},
                {"Uncertain", uncertain},
                {"Missed", missed},
                {"Reserved", leases.size()},
                {"EncoderPosition", position},
                {"ReferenceEncoder", reference},
                {"CoordinateTarget", "conveyor" + QString::number(tracking)}};
    }
    QVariantMap pose(qint64 index, const QString& owner, qint64 time) const
    {
        auto p = status();
        const double d = position + velocity * qMax<qint64>(0, time - sampled) / 1000. - reference -
                         index * configuration["pitch"].toDouble();
        p["Found"] = 1;
        p["UID"] = QString::number(index);
        p["Confidence"] = 1.;
        p["PlaneValid"] = 1;
        const QStringList a{"X", "Y", "Z"}, k{"x", "y", "z"}, v{"dx", "dy", "dz"};
        for (int n = 0; n < 3; ++n)
        {
            p[a[n]] = configuration[k[n]].toDouble() + configuration[v[n]].toDouble() * d;
            p["Velocity" + a[n]] = configuration[v[n]].toDouble() * velocity;
            p["Normal" + a[n]] = n == 2 ? 1. : 0.;
        }
        ConveyorFrame::apply(p, frames[owner].second, frames[owner].first);
        return p;
    }
    static bool inside(const QVariantMap& p, const QVariantMap& b, bool lead)
    {
        const double dt = lead ? b.value("leadMs", 0).toDouble() / 1000. : 0;
        for (auto a : {QString("X"), QString("Y")})
        {
            const double x = p[a].toDouble(), y = x + p["Velocity" + a].toDouble() * dt;
            if (qMin(x, y) < b["min" + a].toDouble() || qMax(x, y) > b["max" + a].toDouble())
                return false;
        }
        return true;
    }
    QString frame(const QString& owner, const QString& robot, const QJsonObject& transform)
    {
        if (!QRegularExpression("^robot[0-9]+$").match(robot).hasMatch() ||
            !ConveyorFrame::valid(transform))
            return "Teach a rigid output-conveyor to robot frame";
        for (const auto& l : leases)
            if (l.owner == owner)
                return "Finish the pocket claim before changing frame";
        frames[owner] = {robot, transform};
        return {};
    }
    QVariantMap claim(const QString& owner, const QVariantMap& b, qint64 time, QString& error)
    {
        poll(time);
        auto result = status();
        if (!armed || !fault.isEmpty())
        {
            error = fault.isEmpty() ? "Register box phase before running workers" : fault;
            return result;
        }
        if (!frames.contains(owner) || frames[owner].first != b["robot"].toString())
        {
            error = "Bind this robot's output frame first";
            return result;
        }
        for (auto k : {"minX", "maxX", "minY", "maxY", "leadMs", "leaseMs"})
            if (!b.contains(k) || !finite(b[k].toDouble()))
            {
                error = "Invalid pocket bounds or timing";
                return result;
            }
        if (b["minX"].toDouble() > b["maxX"].toDouble() ||
            b["minY"].toDouble() > b["maxY"].toDouble() || b["leadMs"].toDouble() < 0 ||
            b["leadMs"].toDouble() > 30000 || b["leaseMs"].toDouble() < 100 ||
            b["leaseMs"].toDouble() > 30000)
        {
            error = "Invalid pocket zone / lease / place lead";
            return result;
        }
        for (const auto& l : leases)
            if (l.owner == owner)
            {
                error = "Finish the current pocket claim first";
                return result;
            }
        const double distance = position - reference, pitch = configuration["pitch"].toDouble();
        const qint64 first = qMax<qint64>(0, retired + 1),
                     last = qint64(std::floor(distance / pitch));
        if (last - first > 4095)
        {
            error = "Pocket window exceeded";
            return result;
        }
        for (qint64 index = first; index <= last; ++index)
        {
            if (used.contains(index))
                continue;
            bool reserved = false;
            for (const auto& l : leases)
                if (l.index == index)
                    reserved = true;
            if (reserved)
                continue;
            auto p = pose(index, owner, time);
            if (!inside(p, b, true))
                continue;
            const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
            p["Token"] = token;
            leases[token] = {owner, index, time + qint64(b["leaseMs"].toDouble()), b};
            return p;
        }
        result["Reason"] = "No reachable empty pocket; wait for the next box";
        return result;
    }
    QVariantMap refresh(const QString& owner, const QString& token, qint64 time, QString& error)
    {
        poll(time);
        auto l = leases.constFind(token);
        if (!armed || l == leases.cend() || l->owner != owner)
        {
            error = "Pocket lease expired, phase lost or belongs to another worker";
            return status();
        }
        auto p = pose(l->index, owner, time);
        p["Token"] = token;
        if (!inside(p, l->bounds, false))
        {
            used[l->index] = "uncertain";
            ++uncertain;
            leases.remove(token);
            error = "Box left the taught place zone";
            return status();
        }
        return p;
    }
    QString finish(const QString& owner, const QString& token, bool complete, qint64 time)
    {
        QString error;
        if (complete)
        {
            refresh(owner, token, time, error);
            if (!error.isEmpty())
                return error;
        }
        else
        {
            poll(time);
            const auto l = leases.constFind(token);
            if (!armed || l == leases.cend() || l->owner != owner)
                return "Pocket lease expired, phase lost or belongs to another worker";
        }
        const auto l = leases.take(token);
        if (complete)
        {
            used[l.index] = "placed";
            ++placed;
        }
        return {};
    }
};
