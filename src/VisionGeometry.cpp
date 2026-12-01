#include "VisionGeometry.h"
#include "CameraCalibration.h"
#include <QJsonArray>
#include <QStringList>
#include <cmath>
#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include <stdexcept>
namespace
{
QJsonArray values(const cv::Mat& m)
{
    QJsonArray a;
    cv::Mat v;
    m.convertTo(v, CV_64F);
    for (int r = 0; r < v.rows; ++r)
        for (int c = 0; c < v.cols; ++c)
            a.append(v.at<double>(r, c));
    return a;
}
cv::Mat matrix(const QJsonArray& a, int rows, int cols)
{
    if (a.size() != rows * cols)
        return {};
    cv::Mat m(rows, cols, CV_64F);
    for (int i = 0; i < a.size(); ++i)
    {
        if (!a[i].isDouble() || !std::isfinite(a[i].toDouble()))
            return {};
        m.at<double>(i / cols, i % cols) = a[i].toDouble();
    }
    return m;
}
} // namespace
namespace VisionGeometry
{
QJsonObject invalidate(const QJsonObject& old, QJsonObject next, bool sourceChanged)
{
    const bool acquisition = sourceChanged ||
                             old.value("width").toInt(640) != next.value("width").toInt(640) ||
                             old.value("height").toInt(480) != next.value("height").toInt(480);
    if (acquisition)
        next.remove("lens");
    bool changed = acquisition;
    changed |= old.value("rotation").toInt() != next.value("rotation").toInt() ||
               old.value("flipX").toBool() != next.value("flipX").toBool() ||
               old.value("flipY").toBool() != next.value("flipY").toBool();
    for (const auto& key : {"roi", "lens"})
        changed |= old.value(key) != next.value(key);
    if (changed)
        next.remove("mapping");
    return next;
}
cv::Mat transform(const cv::Mat& input, const QJsonObject& g, QStringList* errors)
{
    cv::Mat output = input.clone();
    const auto lens = g.value("lens").toObject();
    if (!lens.isEmpty())
    {
        auto k = matrix(lens.value("matrix").toArray(), 3, 3);
        auto coefficients = lens.value("distortion").toArray();
        auto d = matrix(coefficients, 1, coefficients.size());
        if (k.empty() || d.empty() || lens.value("width").toInt() != input.cols ||
            lens.value("height").toInt() != input.rows)
        {
            if (errors)
                errors->append("Lens profile does not match this image. Recalibrate.");
            // A geometry mismatch must never leave a previously calibrated mapping usable.
            throw std::runtime_error("Lens profile does not match this image. Recalibrate.");
        }
        cv::undistort(input, output, k, d);
    }
    const int angle = g.value("rotation").toInt();
    if (angle == 90)
        cv::rotate(output, output, cv::ROTATE_90_CLOCKWISE);
    else if (angle == 180)
        cv::rotate(output, output, cv::ROTATE_180);
    else if (angle == 270)
        cv::rotate(output, output, cv::ROTATE_90_COUNTERCLOCKWISE);
    const bool x = g.value("flipX").toBool(), y = g.value("flipY").toBool();
    if (x || y)
        cv::flip(output, output, x && y ? -1 : x ? 1 : 0);
    const auto roi = g.value("roi").toArray();
    if (roi.size() == 4)
    {
        cv::Rect r(qRound(roi[0].toDouble() * output.cols), qRound(roi[1].toDouble() * output.rows),
                   qRound(roi[2].toDouble() * output.cols),
                   qRound(roi[3].toDouble() * output.rows));
        r &= cv::Rect(0, 0, output.cols, output.rows);
        if (r.width < 2 || r.height < 2)
            throw std::runtime_error("Invalid image region");
        output = output(r).clone();
    }
    return output;
}
QJsonObject calibrate(const QList<cv::Mat>& images, QSize board, double square, QString* error)
{
    const auto result = CameraCalibration::calibrate(images, board, square);
    if (!result.isValid)
    {
        if (error)
            *error = result.errorMessage;
        return {};
    }
    const auto& p = result.profile;
    return {{"matrix", values(p.cameraMatrix)},
            {"distortion", values(p.distortionCoefficients)},
            {"width", p.imageSize.width()},
            {"height", p.imageSize.height()},
            {"rms", p.rmsErrorPx},
            {"samples", p.sampleCount},
            {"date", p.calibratedAt}};
}
QJsonObject mapping(const QVector<QPointF>& pixels, const QVector<QPointF>& world, QSize size,
                    const QString& target, QString* error)
{
    if (error)
        error->clear();
    if (pixels.size() < 4 || pixels.size() != world.size() || size.isEmpty())
    {
        if (error)
            *error = "Choose at least four matching points.";
        return {};
    }
    std::vector<cv::Point2d> a, b;
    for (int i = 0; i < pixels.size(); ++i)
    {
        if (!std::isfinite(pixels[i].x()) || !std::isfinite(pixels[i].y()) ||
            !std::isfinite(world[i].x()) || !std::isfinite(world[i].y()))
        {
            if (error)
                *error = "Coordinates must be finite.";
            return {};
        }
        a.emplace_back(pixels[i].x(), pixels[i].y());
        b.emplace_back(world[i].x(), world[i].y());
    }
    try
    {
        auto h = cv::findHomography(a, b, 0);
        if (h.empty() || !cv::checkRange(h) || std::abs(cv::determinant(h)) < 1e-12)
        {
            if (error)
                *error = "Points are degenerate. Use well-spaced, non-collinear points.";
            return {};
        }
        std::vector<cv::Point2d> projected;
        cv::perspectiveTransform(a, projected, h);
        double sum = 0;
        for (size_t i = 0; i < b.size(); ++i)
            sum += cv::norm(projected[i] - b[i]) * cv::norm(projected[i] - b[i]);
        return {{"matrix", values(h)},
                {"width", size.width()},
                {"height", size.height()},
                {"target", target},
                {"rmsMm", std::sqrt(sum / b.size())}};
    }
    catch (const cv::Exception& e)
    {
        if (error)
            *error = QString::fromUtf8(e.what());
        return {};
    }
}
bool mappingMatchesImage(const QJsonObject& profile, QSize size)
{
    if (size.isEmpty() || profile.value("width").toInt() != size.width() ||
        profile.value("height").toInt() != size.height())
        return false;
    const auto h = matrix(profile.value("matrix").toArray(), 3, 3);
    if (h.empty()) return false;
    const auto determinant = cv::determinant(h);
    return std::isfinite(determinant) && std::abs(determinant) >= 1e-12;
}
bool mapPoint(const QJsonObject& profile, QSize size, QPointF p, QPointF* mapped)
{
    if (profile.value("width").toInt() != size.width() ||
        profile.value("height").toInt() != size.height())
        return false;
    auto h = matrix(profile.value("matrix").toArray(), 3, 3);
    if (h.empty())
        return false;
    double z = h.at<double>(2, 0) * p.x() + h.at<double>(2, 1) * p.y() + h.at<double>(2, 2);
    if (std::abs(z) < 1e-12)
        return false;
    QPointF point(
        (h.at<double>(0, 0) * p.x() + h.at<double>(0, 1) * p.y() + h.at<double>(0, 2)) / z,
        (h.at<double>(1, 0) * p.x() + h.at<double>(1, 1) * p.y() + h.at<double>(1, 2)) / z);
    if (!std::isfinite(point.x()) || !std::isfinite(point.y()))
        return false;
    *mapped = point;
    return true;
}
} // namespace VisionGeometry
