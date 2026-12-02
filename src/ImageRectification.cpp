#include "ImageRectification.h"
#include "CalibrationMath.h"

#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/opencv_modules.hpp>
#if CV_VERSION_MAJOR >= 5
#include <opencv2/objdetect.hpp>
#endif
#if defined(HAVE_OPENCV_OBJDETECT) && __has_include(<opencv2/objdetect/aruco_detector.hpp>)
#include <opencv2/objdetect/aruco_detector.hpp>
#define DELTAX_HAS_MODERN_ARUCO 1
#endif
#include <QSet>
#include <algorithm>
#include <array>
#include <cmath>

namespace ImageRectification
{
namespace
{
Transform solveReference(const Settings& settings)
{
    Transform result{settings, {}, {}, SolveError::InvalidReference};
    const auto& points = settings.corners;
    const int width = settings.inputSize.width();
    const int height = settings.inputSize.height();
    if (points.size() != 4 || width < 8 || height < 8 ||
        !std::isfinite(settings.aspect) || settings.aspect < .1 || settings.aspect > 10.)
        return result;
    for (int i = 0; i < 4; ++i) {
        const auto p = points[i], a = points[(i + 1) % 4] - p;
        const auto b = points[(i + 2) % 4] - points[(i + 1) % 4];
        if (!std::isfinite(p.x()) || !std::isfinite(p.y()) ||
            p.x() < 0 || p.y() < 0 || p.x() >= width || p.y() >= height ||
            std::hypot(a.x(), a.y()) < 3.0 || a.x()*b.y() - a.y()*b.x() <= 4.)
            return result; // Reject reversed order, crossing edges and near-collinear input.
    }

    // Establish a metric reference rectangle. For older saved profiles, this
    // is also their original (zoomed) framing and must not change on reload.
    const double w = qMin(.92 * (width - 1), .92 * (height - 1) * settings.aspect);
    const double h = w / settings.aspect;
    result.rectangle = QRectF((width - 1 - w) * .5, (height - 1 - h) * .5, w, h);
    const auto& r = result.rectangle;
    const auto solution = CalibrationMath::calculateHomography(points,
        {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()});
    if (solution.isValid) {
        result.matrix = solution.matrix;
        result.error = SolveError::None;
    }
    return result;
}
} // namespace

Transform solve(const Settings& settings)
{
    auto result = solveReference(settings);
    if (!result.isValid() || settings.framing == Framing::LegacyZoom)
        return result;

    const double width = settings.inputSize.width();
    const double height = settings.inputSize.height();
    const auto h = cv::Matx33d(result.matrix);
    // Project the boundary of the full pixel area, not just the reference.
    // With no projective pole inside the source, its four corners bound
    // the entire transformed frame. A pole would make that extent infinite.
    const std::array<cv::Vec3d, 4> boundary{{{-.5, -.5, 1.}, {width-.5, -.5, 1.},
        {width-.5, height-.5, 1.}, {-.5, height-.5, 1.}}};
    std::array<cv::Vec3d, 4> projected;
    std::transform(boundary.begin(), boundary.end(), projected.begin(),
                   [&h](const auto& p) { return h * p; });
    const bool positive = projected.front()[2] > 0.;
    const auto largest = std::max_element(projected.begin(), projected.end(),
        [](const auto& a, const auto& b) { return std::abs(a[2]) < std::abs(b[2]); });
    const double tolerance = 1e-6 * std::abs((*largest)[2]);
    const auto unbounded = [&settings] {
        return Transform{settings, {}, {}, SolveError::UnboundedFrame};
    };
    for (auto& p : projected) {
        if (!std::isfinite(p[2]) || std::abs(p[2]) <= tolerance || (p[2] > 0.) != positive)
            return unbounded();
        p /= p[2];
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]))
            return unbounded();
    }
    const auto x = std::minmax_element(projected.begin(), projected.end(),
        [](const auto& a, const auto& b) { return a[0] < b[0]; });
    const auto y = std::minmax_element(projected.begin(), projected.end(),
        [](const auto& a, const auto& b) { return a[1] < b[1]; });
    const double spanX = (*x.second)[0] - (*x.first)[0];
    const double spanY = (*y.second)[1] - (*y.first)[1];
    if (!(spanX > 0. && spanY > 0. && std::isfinite(spanX) && std::isfinite(spanY)))
        return unbounded();

    // Uniform scale preserves the target ratio. Keep the detector resolution
    // fixed; uncovered areas of this canvas become black, not cropped.
    const double scale = std::min(width / spanX, height / spanY);
    const double tx = (width - 1. - scale * spanX) * .5 - scale * (*x.first)[0];
    const double ty = (height - 1. - scale * spanY) * .5 - scale * (*y.first)[1];
    const auto fit = cv::Matx33d(scale, 0., tx, 0., scale, ty, 0., 0., 1.) * h;
    if (!cv::checkRange(cv::Mat(fit)))
        return unbounded();
    result.matrix = cv::Mat(fit);
    result.rectangle = QRectF(result.rectangle.topLeft() * scale + QPointF(tx, ty),
                              result.rectangle.size() * scale);
    return result;
}

bool warp(const cv::Mat& source, const Transform& transform, cv::Mat& output)
{
    if (!transform.isValid() || source.empty() ||
        QSize(source.cols, source.rows) != transform.settings.inputSize)
        return false;
    try {
        cv::warpPerspective(source, output, transform.matrix, source.size(),
                            cv::INTER_LINEAR, cv::BORDER_CONSTANT, cv::Scalar(0));
        return !output.empty();
    } catch (const cv::Exception&) {
        return false;
    }
}

namespace
{
BoardDetection resultFor(const std::array<cv::Point2f, 4>& p, QSize grid, QSize pixels,
                         BoardKind kind, int observations)
{
    const int topLeft = int(std::min_element(p.begin(), p.end(), [](auto a, auto b) {
        return a.x + a.y < b.x + b.y;
    }) - p.begin());
    const int step = (p[1] - p[0]).cross(p[2] - p[1]) > 0 ? 1 : 3;
    QPolygonF points;
    for (int i = 0; i < 4; ++i) {
        const auto q = p[(topLeft + i*step) % 4];
        points << QPointF(q.x, q.y);
    }
    const int next = (topLeft + step) % 4;
    if (qMax(topLeft, next) - qMin(topLeft, next) != 1 || qMin(topLeft, next) == 1)
        grid.transpose();
    const double ratio = double(grid.width() - 1) / (grid.height() - 1);
    if (!solveReference({points, ratio, pixels, {}, {}}).isValid())
        return {};
    return {points, grid, ratio, observations, kind};
}

BoardDetection plainBoard(const cv::Mat& gray, const cv::Mat& search, QSize requested)
{
    const bool automatic = !requested.isValid();
    cv::Mat meta;
    std::vector<cv::Point2f> found;
    const auto minimum = automatic ? cv::Size(3, 3) : cv::Size(requested.width(), requested.height());
    const int flags = cv::CALIB_CB_NORMALIZE_IMAGE | (automatic ? cv::CALIB_CB_LARGER : 0);
    if (!cv::findChessboardCornersSB(search, minimum, found, flags, meta))
        return {};
    const int cols = automatic ? meta.cols : requested.width();
    const int rows = automatic ? meta.rows : requested.height();
    if (cols < 3 || rows < 3 || cols > 40 || rows > 40 || int(found.size()) != rows*cols)
        return {};
    for (auto& p : found) {
        p.x *= float(gray.cols) / search.cols;
        p.y *= float(gray.rows) / search.rows;
        if (!(p.x >= 4 && p.y >= 4 && p.x < gray.cols-4 && p.y < gray.rows-4))
            return {};
    }
    auto refined = found;
    cv::cornerSubPix(gray, refined, {4, 4}, {-1, -1},
                     {cv::TermCriteria::EPS | cv::TermCriteria::MAX_ITER, 25, .02});
    for (size_t i = 0; i < found.size(); ++i)
        if (cv::norm(refined[i] - found[i]) < 3.)
            found[i] = refined[i];

    std::vector<cv::Point2f> lattice;
    for (int y = 0; y < rows; ++y)
        for (int x = 0; x < cols; ++x)
            lattice.emplace_back(float(x), float(y));
    cv::Mat mask;
    const auto fitted = cv::findHomography(lattice, found, cv::RANSAC,
                                          qMax(2., .004 * qMax(gray.cols, gray.rows)), mask);
    if (fitted.empty() || cv::countNonZero(mask) < .90 * found.size())
        return {};
    if (automatic) {
        // Refuse a grid which appears cropped at the edge of the image.
        const std::vector<cv::Point2f> margin{{-.7f,-.7f},{cols-.3f,-.7f},
            {cols-.3f,rows-.3f},{-.7f,rows-.3f}};
        std::vector<cv::Point2f> projected;
        cv::perspectiveTransform(margin, projected, fitted);
        for (auto q : projected)
            if (!(q.x >= 0 && q.y >= 0 && q.x < gray.cols && q.y < gray.rows))
                return {};
    }
    return resultFor({found[0], found[cols-1], found[cols*rows-1], found[cols*(rows-1)]},
                     {cols, rows}, {gray.cols, gray.rows}, BoardKind::Chessboard, int(found.size()));
}

#ifdef DELTAX_HAS_MODERN_ARUCO
BoardDetection markerBoard(const cv::Mat& gray, const cv::Mat& search, bool& sawMarkerGrid)
{
    const auto dict = cv::aruco::getPredefinedDictionary(cv::aruco::DICT_4X4_50);
    cv::aruco::DetectorParameters parameters;
    parameters.cornerRefinementMethod = cv::aruco::CORNER_REFINE_SUBPIX;
    std::vector<int> ids;
    std::vector<std::vector<cv::Point2f>> outlines;
    cv::aruco::ArucoDetector(dict, parameters).detectMarkers(search, outlines, ids);
    sawMarkerGrid |= ids.size() >= 4;

    BoardDetection best;
    for (const int size : {4, 8}) {
        for (const int parity : {0, 1}) { // Both legacy and current ChArUco layouts.
            std::vector<cv::Point2f> layout;
            for (int y = 0; y < size; ++y)
                for (int x = 0; x < size; ++x)
                    if ((x+y)%2 == parity)
                        layout.emplace_back(x+.5f, y+.5f);
            std::vector<cv::Point2f> grid, pixels;
            QSet<int> seen;
            bool duplicate = false;
            for (size_t i = 0; i < ids.size(); ++i) {
                const int id = ids[i];
                if (id < 0 || id >= int(layout.size()))
                    continue;
                if (seen.contains(id)) {
                    duplicate = true;
                    break;
                }
                const auto& p = outlines[i];
                const auto a = p[2]-p[0], b = p[3]-p[1];
                const double denominator = a.cross(b);
                if (std::abs(denominator) < 1.)
                    continue;
                // Intersection of the diagonals is the projective center.
                const auto center = p[0] + float((p[1]-p[0]).cross(b) / denominator) * a;
                seen.insert(id);
                grid.push_back(layout[id]);
                pixels.push_back({center.x * float(gray.cols) / search.cols,
                                  center.y * float(gray.rows) / search.rows});
            }
            if (duplicate || int(grid.size()) < (size == 4 ? 5 : 12))
                continue;
            cv::Mat mask;
            const auto fitted = cv::findHomography(grid, pixels, cv::RANSAC,
                                                  qMax(2., .003 * qMax(gray.cols,gray.rows)), mask);
            const int count = mask.empty() ? 0 : cv::countNonZero(mask);
            if (fitted.empty() || count <= best.observations || count < .80 * ids.size())
                continue;
            bool left = false, right = false, top = false, bottom = false;
            for (int i = 0; i < int(grid.size()); ++i) {
                if (!mask.ptr<uchar>()[i])
                    continue;
                left |= grid[i].x < 1; right |= grid[i].x > size-1;
                top |= grid[i].y < 1; bottom |= grid[i].y > size-1;
            }
            if (!left || !right || !top || !bottom)
                continue; // Do not extrapolate an edge unsupported by markers.
            const float last = size-1.f;
            const std::vector<cv::Point2f> inner{{1,1},{last,1},{last,last},{1,last}};
            std::vector<cv::Point2f> projected;
            cv::perspectiveTransform(inner, projected, fitted);
            const auto candidate = resultFor({projected[0],projected[1],projected[2],projected[3]},
                {size-1,size-1}, {gray.cols,gray.rows}, BoardKind::DeltaXCharuco, count);
            if (candidate.isValid())
                best = candidate;
        }
    }
    return best;
}
#endif
}

BoardDetection detectBoard(const cv::Mat& source, QSize requested)
{
    if (source.empty() || source.depth() != CV_8U ||
        (requested.isValid() && (requested.width() < 3 || requested.height() < 3 ||
                                 requested.width() > 20 || requested.height() > 20)))
        return {};
    try {
        cv::Mat gray;
        if (source.channels() == 1)
            gray = source;
        else if (source.channels() == 3 || source.channels() == 4)
            cv::cvtColor(source, gray, source.channels() == 4 ? cv::COLOR_BGRA2GRAY : cv::COLOR_BGR2GRAY);
        else
            return {};
        const double scale = qMin(1., 1200. / qMax(gray.cols, gray.rows));
        cv::Mat search = gray;
        if (scale < 1)
            cv::resize(gray, search, {}, scale, scale, cv::INTER_AREA);
        if (search.cols < 24 || search.rows < 24)
            return {};
        cv::Mat contrast;
        cv::createCLAHE(2.0, {8, 8})->apply(search, contrast);
#ifdef DELTAX_HAS_MODERN_ARUCO
        if (!requested.isValid()) {
            bool sawMarkers = false;
            auto result = markerBoard(gray, search, sawMarkers);
            if (result.isValid())
                return result;
            result = markerBoard(gray, contrast, sawMarkers);
            if (result.isValid() || sawMarkers)
                return result;
        }
#endif
        auto result = plainBoard(gray, search, requested);
        return result.isValid() ? result : plainBoard(gray, contrast, requested);
    } catch (const cv::Exception&) {
        return {};
    }
}

bool findBoard(const cv::Mat& source, QSize innerCorners, QPolygonF& corners, double& aspect)
{
    const auto result = detectBoard(source, innerCorners);
    if (!result.isValid())
        return false;
    corners = result.corners;
    aspect = result.aspect;
    return true;
}
}
