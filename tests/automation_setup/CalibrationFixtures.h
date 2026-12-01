#pragma once
#include "AutomationCalibration.h"
#include "AutomationRecipe.h"
#include <cmath>
namespace CalibrationFixtures
{
using namespace Automation;
inline QJsonArray rotated(QJsonArray point, double w, double u, double v)
{
    double x = point[0].toDouble(), y = point[1].toDouble(), z = point[2].toDouble();
    const double rad = std::acos(-1) / 180;
    double yy = y * std::cos(v * rad) - z * std::sin(v * rad),
           zz = y * std::sin(v * rad) + z * std::cos(v * rad);
    y = yy;
    z = zz;
    double xx = x * std::cos(u * rad) + z * std::sin(u * rad);
    zz = -x * std::sin(u * rad) + z * std::cos(u * rad);
    x = xx;
    z = zz;
    xx = x * std::cos(w * rad) - y * std::sin(w * rad);
    yy = x * std::sin(w * rad) + y * std::cos(w * rad);
    return {xx, yy, z};
}
inline QJsonObject record(const Calibration::Task& t)
{
    QJsonArray fit, check;
    auto add = [&](QJsonArray row, bool holdout)
    {
        if (holdout)
            check.append(row);
        else
            fit.append(row);
    };
    if (t.method == "point")
    {
        auto p = t.binding["pose"].toArray();
        fit.append(p);
        check.append(p);
        check.append(p);
    }
    else if (t.method == "check")
    {
        for (auto e : t.binding["expected"].toArray())
            check.append(QJsonArray{e, e});
        while (check.size() < t.checkCount)
            check.append(check.first());
    }
    else if (t.method == "trial")
    {
        check = {QJsonArray{0, 0, -250, 0, 0, -250}, QJsonArray{20, 0, -250, 20, 0, -250},
                 QJsonArray{0, 20, -250, 0, 20, -250}};
        if (t.columns.size() == 12)
        {
            QJsonArray expanded;
            for (auto row : check)
            {
                auto a = row.toArray();
                expanded.append(QJsonArray{a[0], a[1], a[2], 0, 0, 0, a[3], a[4], a[5], 0, 0, 0});
            }
            check = expanded;
        }
    }
    else if (t.method == "joint")
    {
        int axis = t.key.endsWith('W') ? 0 : t.key.endsWith('U') ? 1 : 2;
        for (int i = 0; i < 6; ++i)
        {
            double angle = i < 4 ? i * 30 : 15 + (i - 4) * 60;
            auto p = rotated(axis == 2 ? QJsonArray{0, 10, 0} : QJsonArray{10, 0, 0},
                             axis == 0 ? angle : 0, axis == 1 ? angle : 0, axis == 2 ? angle : 0);
            add({angle, p[0], p[1], p[2]}, i >= 4);
        }
    }
    else if (t.method == "tool")
    {
        auto tip = t.binding["tip"].toArray();
        if (tip.size() != 3)
            tip = {0, 0, 0};
        int axes = t.binding["axes"].toInt();
        for (int i = 0; i < 5; ++i)
        {
            double w = axes >= 4 ? i * 15 : 0, u = axes >= 5 ? i * 10 : 0,
                   v = axes >= 6 ? i * 5 : 0;
            auto p = rotated(tip, w, u, v);
            add({0, 0, -200, w, u, v, p[0], p[1], p[2].toDouble() - 200}, i >= 3);
        }
    }
    else if (t.method == "frame" || t.method == "camera")
    {
        auto origin = t.binding["pose"].toObject();
        double x = origin["x"].toDouble(), y = origin["y"].toDouble(), z = origin["z"].toDouble();
        for (int i = 0; i < 6; ++i)
        {
            double a = i == 0   ? 0
                       : i == 1 ? 20
                       : i == 2 ? 0
                       : i == 3 ? 20
                       : i == 4 ? 5
                                : 15,
                   b = i == 0   ? 0
                       : i == 1 ? 0
                       : i == 2 ? 20
                       : i == 3 ? 20
                       : i == 4 ? 5
                                : 10;
            if (t.method == "camera")
                {
                QJsonArray row{a,b,a,b}; if(t.columns.size()==5) row.append(t.binding["workZ"]);
                add(row,i>=4);
            }
            else if(t.key.startsWith("frame/conveyor") || t.key.startsWith("frame/output")) {
                auto f=t.binding["frame"].toObject();
                auto R=f["rotation"].toArray(), T=f["origin"].toArray();
                if(R.size()!=9 || T.size()!=3) {R={1,0,0,0,1,0,0,0,1};T={0,0,-250};}
                add({a,b,0,R[0].toDouble()*a+R[1].toDouble()*b+T[0].toDouble(),
                          R[3].toDouble()*a+R[4].toDouble()*b+T[1].toDouble(),
                          R[6].toDouble()*a+R[7].toDouble()*b+T[2].toDouble()},i>=4);
            }
            else
                add({a, b, 0, a + x, b + y, z}, i >= 4);
        }
    }
    else if (t.method == "belt")
    {
        auto direction = t.binding["direction"].toArray();
        double x = direction[0].toDouble(), y = direction[1].toDouble(), z=direction[2].toDouble();
        double length = std::hypot(std::hypot(x, y),z);
        for (int i = 0; i < 5; ++i)
        {
            double raw = i < 3 ? i * 100 : 50 + (i - 3) * 100;
            QJsonArray row{raw,raw*x/length,raw*y/length}; if(t.columns.size()==4) row.append(raw*z/length);
            add(row,i>=3);
        }
    }
    else if (t.method == "speed")
    {
        for (int i = 1; i <= 5; ++i)
            add({1000. * i, 35. * i}, i > 3);
    }
    else if (t.method == "latency")
    {
        for (int i = 0; i < 5; ++i)
            add({50. + i * 30, 0}, i >= 3);
    }
    else if (t.method == "scalar")
    {
        for (int i = 0; i < 5; ++i)
            if(t.key=="pockets/phase")add({double(i),t.binding["datum"].toDouble()+i*t.binding["pitch"].toDouble()},i>=3);
            else add({i * 20., i * 20.}, i >= 3);
    }
    return {{"fit", fit}, {"check", check}, {"tolerance", .01}, {"angleTolerance", .1}};
}
inline bool commission(Recipe& r, QString* error = nullptr)
{
    auto cs = r.calibrationContext["cameras"].toObject();
    QStringList ids{r.camera, r.targetCamera, r.verifyCamera};
    for (auto w : r.workers)
        ids << w.camera;
    for (auto id : ids)
        if (!id.isEmpty() && !cs.contains(id))
            cs[id] = QJsonObject{{"id", id},
                                 {"width", 640},
                                 {"height", 480},
                                 {"geometry", QJsonObject{}},
                                 {"tracking", true},
                                 {"blobs", true},
                                 {"inspection", QJsonObject{{"enabled", true}}}};
    r.calibrationContext["cameras"] = cs;
    auto ts = r.calibrationContext["trackings"].toObject();
    QVector<Belt> belts{r.inputBelt, r.outputBelt};
    for (auto w : r.workers)
        belts << w.inputBelt;
    for (auto b : belts)
        if (b.tracking >= 0 && !ts.contains(QString::number(b.tracking)))
            ts[QString::number(b.tracking)] = QJsonObject{
                {"encoder", "encoder" + QString::number(b.tracking)}, {"reverse", false}};
    r.calibrationContext["trackings"] = ts;
    for (int pass = 0; pass < 5; ++pass)
    {
        const auto tasks = Calibration::tasks(r);
        for (auto old : tasks)
        {
            Calibration::Task t;
            for (auto current : Calibration::tasks(r))
                if (current.key == old.key)
                    t = current;
            if (Calibration::status(t, r.calibration[t.key].toObject()) == "Ready")
                continue;
            QJsonObject effect;
            QString message;
            if (!Calibration::apply(r, t, record(t), &effect, &message))
            {
                if (error)
                    *error = t.key + ": " + message;
                return false;
            }
        }
        if (Calibration::pending(r).isEmpty())
        {
            r.commissioned = true;
            return true;
        }
    }
    if (error)
        *error = Calibration::pending(r).join('\n');
    return false;
}
} // namespace CalibrationFixtures
