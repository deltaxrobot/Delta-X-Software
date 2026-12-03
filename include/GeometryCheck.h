#pragma once

#include <QLineF>
#include <QTransform>
#include <QVector>
#include <cmath>
#include <optional>

namespace GeometryCheck {
struct Result {
    std::optional<QPointF> mapped;
    std::optional<double> error;
    bool passes = false;
};

enum class Workflow { QuickCalibration, NamedTransform };

inline bool canApply(const Result& check, Workflow workflow, bool hasSavedDraft)
{
    return check.passes && check.error.has_value() &&
        (workflow == Workflow::QuickCalibration || hasSavedDraft);
}

inline bool finitePoint(const QPointF& point)
{
    return std::abs(point.x()) < 1.e6 && std::abs(point.y()) < 1.e6;
}

inline Result verify(const QTransform& draft, const QVector<QPointF>& references,
                     QPointF pixel, std::optional<QPointF> measured, double maxErrorMm)
{
    if (!finitePoint(pixel)) return {};
    for (const auto& reference : references)
        if (QLineF(reference, pixel).length() < 4.) return {};
    const double w = draft.m13()*pixel.x() + draft.m23()*pixel.y() + draft.m33();
    if (!std::isfinite(w) || std::abs(w) < 1.e-12) return {};
    const auto mapped = draft.map(pixel);
    if (!finitePoint(mapped)) return {};
    if (!measured || !finitePoint(*measured)) return {mapped, {}, false};
    const double error = QLineF(mapped, *measured).length();
    return {mapped, error, std::isfinite(maxErrorMm) && maxErrorMm > 0. && error <= maxErrorMm};
}
}
