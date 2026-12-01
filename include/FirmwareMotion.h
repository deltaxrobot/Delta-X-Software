#pragma once
#include "ScurveInterpolator.h"
#include <QString>
#include <QVector3D>
#include <vector>

namespace FirmwareMotion
{
enum class Model
{
    X1,
    X2,
    XS,
    XS4,
    XS6,
    X3,
    Unknown
};
Model model(const QString& name);
struct Rates
{
    double f = 400, a = 4000, s = 40, e = 40, j = 100000;
    double wSpeed = 600, wAcc = 8000, wJerk = 420000, wStart = 100, wEnd = 100;
    double payloadKg = 0;
    double servoSpeed = 300, wLimit = 2200, wAccLimit = 500000, wJerkLimit = 18000000,
           wStepsPerDegree = 8.333333333;
};
Rates defaults(Model model);
bool updateControllerRates(Model model, const QString& command, Rates& rates);
struct Pose
{
    QVector3D xyz;
    double w = 0;
};
struct State
{
    Model model = Model::Unknown;
    Pose pose;
    Rates rates;
    bool absolute = false;
};
struct Plan
{
    bool valid = false;
    double seconds = 0, xyzTime = 0, wTime = 0;
    bool wFollows = false;
    Scurve_Interpolator xyzCurve{}, wCurve{};
    // Timestamp and normalized path position on timer-driven moves.
    std::vector<std::pair<double, double>> samples;
    double pathFraction(double t) const;
    double wFraction(double t) const;
};
Plan plan(Model model, Pose from, Pose to, const Rates& rates);
bool intercept(Model model, Pose from, Pose target, QVector3D belt, const Rates& rates,
               Pose& contact, Plan& motion);
} // namespace FirmwareMotion
