#pragma once
#include <QStringList>
#include <optional>
#include <cmath>
#include <stdexcept>
namespace GScriptMath {
// Angles use degrees, preserving the language's robot-facing convention.
inline std::optional<double> evaluate(const QString& name, const QStringList& args)
{
    const QString n = name.toLower();
    const QStringList unary{"sin", "cos", "tan", "atan", "sqrt", "abs", "round", "floor", "ceil", "log", "log10", "exp"};
    const QStringList binary{"atan2", "min", "max", "pow"};
    if (!unary.contains(n) && !binary.contains(n)) return std::nullopt;
    const int arity = binary.contains(n) ? 2 : 1;
    if (args.size() != arity) throw std::runtime_error("Incorrect math function argument count.");
    bool ok = false;
    const double a = args[0].toDouble(&ok);
    if (!ok || !std::isfinite(a)) throw std::runtime_error("Math arguments must be finite numbers.");
    double b = 0;
    if (arity == 2) { b = args[1].toDouble(&ok); if (!ok || !std::isfinite(b)) throw std::runtime_error("Math arguments must be finite numbers."); }
    constexpr double pi = 3.14159265358979323846;
    double result = 0;
    if (n == "sin") result = std::sin(a * pi / 180);
    else if (n == "cos") result = std::cos(a * pi / 180);
    else if (n == "tan") result = std::tan(a * pi / 180);
    else if (n == "atan") result = std::atan(a) * 180 / pi;
    else if (n == "atan2") result = std::atan2(a, b) * 180 / pi;
    else if (n == "sqrt") result = std::sqrt(a);
    else if (n == "abs") result = std::abs(a);
    else if (n == "round") result = std::round(a);
    else if (n == "floor") result = std::floor(a);
    else if (n == "ceil") result = std::ceil(a);
    else if (n == "min") result = qMin(a, b);
    else if (n == "max") result = qMax(a, b);
    else if (n == "pow") result = std::pow(a, b);
    else if (n == "log") result = std::log(a);
    else if (n == "log10") result = std::log10(a);
    else if (n == "exp") result = std::exp(a);
    if (!std::isfinite(result)) throw std::runtime_error("Math function result is not finite.");
    return result;
}
}
