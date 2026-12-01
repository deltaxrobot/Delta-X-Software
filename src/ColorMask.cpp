#include "ColorMask.h"

#include <QtMath>
#include <opencv2/imgproc.hpp>
#if CV_VERSION_MAJOR >= 5
#include <opencv2/geometry.hpp>
#endif
#include <array>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace
{
void validateImage(const cv::Mat& source)
{
    if (source.depth() != CV_8U ||
        (source.channels() != 1 && source.channels() != 3 && source.channels() != 4))
        throw std::invalid_argument("Color filter requires an 8-bit gray, BGR or BGRA image");
}

cv::Mat asBgr(const cv::Mat& source)
{
    if (source.channels() == 3)
        return source;
    cv::Mat bgr;
    cv::cvtColor(source, bgr, source.channels() == 1 ? cv::COLOR_GRAY2BGR : cv::COLOR_BGRA2BGR);
    return bgr;
}

cv::Mat applyHsv(const cv::Mat& hsv, const QList<int>& p)
{
    const int h0 = qBound(0, p[0], 179), h1 = qBound(0, p[1], 179);
    const int s0 = qBound(0, p[2], 255), s1 = qBound(0, p[3], 255);
    const int v0 = qBound(0, p[4], 255), v1 = qBound(0, p[5], 255);
    cv::Mat result;
    if (h0 <= h1) {
        cv::inRange(hsv, cv::Scalar(h0, s0, v0), cv::Scalar(h1, s1, v1), result);
    } else {
        cv::Mat upper;
        cv::inRange(hsv, cv::Scalar(h0, s0, v0), cv::Scalar(179, s1, v1), result);
        cv::inRange(hsv, cv::Scalar(0, s0, v0), cv::Scalar(h1, s1, v1), upper);
        cv::bitwise_or(result, upper, result);
    }
    return result;
}

int hueWrap(int n) { return (n + 180) % 180; }
int hueOffset(int hue, int center) { return hueWrap(hue - center + 90) - 90; }

template<size_t N>
int quantile(const std::array<int, N>& histogram, int count, double fraction)
{
    const int rank = int((count - 1) * fraction);
    int sum = 0;
    for (int i = 0; i < int(N); ++i) {
        sum += histogram[i];
        if (sum > rank)
            return i;
    }
    return int(N) - 1;
}

bool chromatic(const cv::Vec3b& p) { return p[1] >= 38 && p[2] >= 30; }

using Contours = std::vector<std::vector<cv::Point>>;

QSizeF contourSize(const std::vector<cv::Point>& contour)
{
    if (contour.size() < 3)
        return {};
    const auto size = cv::minAreaRect(contour).size;
    return {qMin(size.width, size.height), qMax(size.width, size.height)};
}

bool insideDetectorBorder(const cv::Rect& box, const cv::Mat& mask)
{
    // Same exclusion margin as the live blob detector.
    constexpr int margin = 5;
    return box.x > margin && box.y > margin &&
           box.br().x < mask.cols - margin && box.br().y < mask.rows - margin;
}

cv::Mat keepMatchingObjects(const cv::Mat& mask, const ColorMask::ObjectSize& size)
{
    cv::Mat kept = cv::Mat::zeros(mask.size(), CV_8UC1);
    if (size.frameSize != QSize(mask.cols, mask.rows))
        return kept;
    Contours contours;
    cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    for (int i = 0; i < int(contours.size()); ++i) {
        if (insideDetectorBorder(cv::boundingRect(contours[i]), mask) && size.matches(contourSize(contours[i])))
            cv::drawContours(kept, contours, i, cv::Scalar(255), cv::FILLED);
    }
    cv::bitwise_and(kept, mask, kept);
    return kept;
}

// Keeps the sample cost bounded for UHD cameras; this copy is only used to
// learn the range. The actual detector still thresholds the full input.
cv::Mat samplingPatch(const cv::Mat& source, cv::Rect& roi)
{
    const int pad = qBound(10, qMax(roi.width, roi.height) / 4, 120);
    const auto bounds = cv::Rect(0, 0, source.cols, source.rows);
    const auto region = cv::Rect(roi.x - pad, roi.y - pad, roi.width + 2*pad, roi.height + 2*pad) & bounds;
    auto patch = asBgr(source(region));
    roi.x -= region.x;
    roi.y -= region.y;
    const double scale = qMin(1., 320. / qMax(region.width, region.height));
    if (scale < 1.) {
        cv::Mat resized;
        cv::resize(patch, resized, {}, scale, scale, cv::INTER_AREA);
        patch = resized;
        const int x = qRound(roi.x * scale), y = qRound(roi.y * scale);
        roi = cv::Rect(x, y, qRound((roi.x+roi.width)*scale)-x,
                      qRound((roi.y+roi.height)*scale)-y) & cv::Rect(0,0,patch.cols,patch.rows);
    }
    return patch;
}
}

bool ColorMask::ObjectSize::isValid() const
{
    return !frameSize.isEmpty() && std::isfinite(sides.width()) && std::isfinite(sides.height()) &&
           sides.width() >= 3 && sides.height() >= sides.width() &&
           sides.height() <= std::hypot(frameSize.width(), frameSize.height()) &&
           tolerance >= 5 && tolerance <= 75;
}

double ColorMask::ObjectSize::allowance(double side) const
{
    return qMax(2., side * tolerance / 100.);
}

bool ColorMask::ObjectSize::matches(const QSizeF& measured) const
{
    return !measured.isEmpty() &&
           std::abs(measured.width() - sides.width()) <= allowance(sides.width()) &&
           std::abs(measured.height() - sides.height()) <= allowance(sides.height());
}

cv::Mat ColorMask::apply(const cv::Mat& source, const QList<int>& p, bool inverted, int blurSize,
                         const ObjectSize& size)
{
    if (source.empty())
        return {};
    validateImage(source);
    cv::Mat mask;
    if (p.size() == 1) {
        cv::Mat gray;
        if (source.channels() == 1)
            gray = source;
        else
            cv::cvtColor(source, gray, source.channels() == 4 ? cv::COLOR_BGRA2GRAY : cv::COLOR_BGR2GRAY);
        cv::threshold(gray, mask, qBound(0, p[0], 255), 255, cv::THRESH_BINARY);
    } else if (p.size() == 6) {
        cv::Mat hsv;
        cv::cvtColor(asBgr(source), hsv, cv::COLOR_BGR2HSV);
        mask = applyHsv(hsv, p);
    } else {
        throw std::invalid_argument("Unsupported filter parameter count (expected threshold or six HSV limits)");
    }
    if (inverted)
        cv::bitwise_not(mask, mask);
    const int blur = qBound(1, blurSize, 99) | 1;
    if (blur > 1)
        cv::medianBlur(mask, mask, blur);
    return size.isValid() ? keepMatchingObjects(mask, size) : mask;
}

QSizeF ColorMask::measureObject(const cv::Mat& mask, const QRect& box)
{
    if (mask.empty() || mask.type() != CV_8UC1)
        return {};
    const QRect roi = box.normalized().intersected(QRect(0, 0, mask.cols, mask.rows));
    if (roi.width() < 8 || roi.height() < 8)
        return {};
    const cv::Rect selected(roi.x(), roi.y(), roi.width(), roi.height());
    Contours contours;
    cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    QSizeF best;
    double largest = 0., second = 0.;
    for (const auto& contour : contours) {
        const auto bounds = cv::boundingRect(contour);
        const auto inside = bounds & selected;
        if (inside.empty())
            continue;
        const double area = cv::contourArea(contour);
        if (area < 12. || inside.area() < .35 * bounds.area())
            continue;
        if (area > largest) {
            second = largest;
            largest = area;
            const auto size = contourSize(contour);
            best = inside == bounds && insideDetectorBorder(bounds, mask) && size.width() >= 3
                ? size : QSizeF{};
        } else {
            second = qMax(second, area);
        }
    }
    return second > .40 * largest ? QSizeF{} : best;
}

QList<int> ColorMask::sample(const cv::Mat& source, const QRect& box)
{
    if (source.empty())
        return {};
    validateImage(source);
    const auto selected = box.normalized().intersected(QRect(0, 0, source.cols, source.rows));
    if (selected.width() < 8 || selected.height() < 8)
        return {};
    cv::Rect roi(selected.x(), selected.y(), selected.width(), selected.height());
    const auto patch = samplingPatch(source, roi);
    const auto backgroundArea = patch.total() - size_t(roi.area());
    if (roi.width < 5 || roi.height < 5 || backgroundArea < 40)
        return {}; // No visible reference background.

    cv::Mat labels, bgModel, fgModel, hsv;
    cv::grabCut(patch, labels, roi, bgModel, fgModel, 2, cv::GC_INIT_WITH_RECT);
    cv::cvtColor(patch, hsv, cv::COLOR_BGR2HSV);
    // Ignore interpolated/shadowed boundary pixels when learning the limits.
    // On very small or thin objects, keep the original segment if erosion
    // would discard too much of the material.
    cv::Mat foreground, interior;
    cv::bitwise_and(labels, cv::Scalar(1), foreground); // GC_FGD and GC_PR_FGD are odd.
    const int side = qMin(roi.width, roi.height) >= 45 ? 5 : 3;
    cv::erode(foreground, interior, cv::getStructuringElement(cv::MORPH_ELLIPSE, {side,side}));
    if (cv::countNonZero(interior) >= qMax(24, qRound(.60 * cv::countNonZero(foreground))))
        foreground = interior;
    std::array<int,180> hue{};
    int colored = 0, count = 0;
    for (int y = roi.y; y < roi.br().y; ++y) {
        for (int x = roi.x; x < roi.br().x; ++x) {
            if (!foreground.at<uchar>(y,x))
                continue;
            const auto p = hsv.at<cv::Vec3b>(y,x);
            ++count;
            if (chromatic(p)) {
                ++hue[p[0]];
                ++colored;
            }
        }
    }
    if (count < qMax(24, roi.area() / 70))
        return {};

    const bool useHue = colored >= .55 * count;
    if (!useHue && count - colored < .55 * count)
        return {};
    int center = 0, maxVotes = 0;
    if (useHue) {
        for (int h = 0; h < 180; ++h) {
            int votes = 0;
            for (int delta = -12; delta <= 12; ++delta)
                votes += (13-std::abs(delta)) * hue[hueWrap(h+delta)];
            if (votes > maxVotes) {
                center = h;
                maxVotes = votes;
            }
        }
    }
    std::array<int,180> offsets{};
    std::array<int,256> saturation{}, value{};
    int used = 0;
    for (int y = roi.y; y < roi.br().y; ++y) {
        for (int x = roi.x; x < roi.br().x; ++x) {
            if (!foreground.at<uchar>(y,x))
                continue;
            const auto p = hsv.at<cv::Vec3b>(y,x);
            const int offset = hueOffset(p[0], center);
            if (chromatic(p) != useHue || (useHue && std::abs(offset) > 18))
                continue;
            ++used;
            ++offsets[offset+90];
            ++saturation[p[1]];
            ++value[p[2]];
        }
    }
    if (used < qMax(20, qCeil(.55 * count)))
        return {}; // No single dominant color.

    const int h0 = useHue ? hueWrap(center + quantile(offsets, used, .05) - 90 - 5) : 0;
    const int h1 = useHue ? hueWrap(center + quantile(offsets, used, .95) - 90 + 5) : 179;
    const int medianV = quantile(value, used, .5);
    const int padV = useHue ? qMax(14, qRound(.17 * medianV)) : 19;
    const int medianS = quantile(saturation, used, .5);
    const int padS = qBound(14, qRound(.17 * medianS), 37);
    // A little low-saturation edge is common even after erosion. Don't let
    // that tail make a saturated sample match nearly neutral ink elsewhere.
    const int s0 = useHue ? qMax(qMax(30, quantile(saturation, used, .12) - padS),
                                 medianS - qMax(26, qRound(.35 * medianS))) : 0;
    const int s1 = useHue ? qMin(255, quantile(saturation, used, .95) + padS) :
                          medianV < 30 ? 255 : qMin(67, quantile(saturation, used, .95) + 24);
    const QList<int> range{h0, h1, s0, s1,
                           qMax(useHue ? 24 : 0, quantile(value, used, .05) - padV),
                           qMin(255, quantile(value, used, .95) + padV)};
    const auto fitted = applyHsv(hsv, range);
    int backgroundMatches = cv::countNonZero(fitted) - cv::countNonZero(fitted(roi));
    int foregroundMatches = 0;
    for (int y = roi.y; y < roi.br().y; ++y)
        for (int x = roi.x; x < roi.br().x; ++x)
            foregroundMatches += foreground.at<uchar>(y,x) && fitted.at<uchar>(y,x);
    if (foregroundMatches < .52 * count || backgroundMatches > .75 * backgroundArea)
        return {};
    return range;
}
