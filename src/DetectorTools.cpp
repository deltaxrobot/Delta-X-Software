#include "DetectorTools.h"
#include <QSet>
#include <opencv2/imgproc.hpp>
#if CV_VERSION_MAJOR >= 5
#include <opencv2/geometry.hpp>
#endif
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace DetectorTools {
QVector<Tool> load(const QVariant& settings)
{
    QVector<Tool> tools;
    QSet<int> ids;
    for (const auto& entry : settings.toList()) {
        if (tools.size() == MaxTools) break;
        const auto map = entry.toMap();
        Tool tool;
        tool.id = map.value("id").toInt();
        if (tool.id <= 0 || ids.contains(tool.id)) continue;
        ids.insert(tool.id);
        tool.label = map.value("label").toString().left(48);
        tool.enabled = map.value("enabled", true).toBool();
        tool.method = map.value("method").toString() == "circle" ? Tool::Circle : Tool::Blob;
        for (const auto& n : map.value("mask").toList()) tool.mask << n.toInt();
        tool.size = {QSizeF(map.value("width").toDouble(), map.value("length").toDouble()),
                     QSize(map.value("frameWidth").toInt(), map.value("frameHeight").toInt()),
                     qBound(5, map.value("tolerance", 25).toInt(), 100)};
        tool.inverted = map.value("inverted").toBool();
        tool.minRadius = qBound(2, map.value("minRadius", 10).toInt(), 2000);
        tool.maxRadius = qBound(tool.minRadius + 1, map.value("maxRadius", 50).toInt(), 2001);
        tool.edge = qBound(1, map.value("edge", 100).toInt(), 1000);
        tool.votes = qBound(1, map.value("votes", 25).toInt(), 1000);
        tools << tool;
    }
    return tools;
}

QVariantList save(const QVector<Tool>& tools)
{
    QVariantList list;
    for (const auto& tool : tools) {
        QVariantList mask;
        for (int n : tool.mask) mask << n;
        list << QVariantMap{{"id", tool.id}, {"label", tool.label}, {"enabled", tool.enabled},
            {"method", tool.method == Tool::Circle ? "circle" : "blob"},
            {"mask", mask}, {"width", tool.size.sides.width()}, {"length", tool.size.sides.height()},
            {"frameWidth", tool.size.frameSize.width()}, {"frameHeight", tool.size.frameSize.height()},
            {"tolerance", tool.size.tolerance}, {"inverted", tool.inverted},
            {"minRadius", tool.minRadius}, {"maxRadius", tool.maxRadius},
            {"edge", tool.edge}, {"votes", tool.votes}};
    }
    return list;
}

bool sample(Tool& tool, const cv::Mat& image, const QRect& box)
{
    const auto limits = ColorMask::sample(image, box);
    if (limits.size() != 6) return false;
    const auto size = ColorMask::measureObject(ColorMask::apply(image, limits, false, 3), box);
    if (size.isEmpty()) return false;
    tool.mask = limits;
    tool.inverted = false;
    tool.size = {size, QSize(image.cols, image.rows), tool.size.tolerance};
    return true;
}

Result run(const cv::Mat& fullImage, const QVector<Tool>& tools, const QPolygonF& region)
{
    struct Hit { cv::RotatedRect rect; ObjectInfo object; };
    QVector<Hit> hits;
    Result result;
    if (fullImage.empty()) return {{}, {}, QStringLiteral("No detector image")};
    const QSize frameSize(fullImage.cols, fullImage.rows);
    const QRect frame(QPoint(), frameSize);
    const QRect box = region.isEmpty() ? frame : frame.intersected(region.boundingRect().toAlignedRect());
    if (box.isEmpty()) return {{}, {}, QStringLiteral("Pick ROI is outside the image")};
    const cv::Mat image = fullImage(cv::Rect(box.x(), box.y(), box.width(), box.height()));
    const cv::Point2f offset(box.x(), box.y());
    cv::Mat gray;
    bool enabled = false;
    try {
        for (const auto& tool : tools) {
            if (!tool.enabled) continue;
            enabled = true;
            QVector<cv::RotatedRect> candidates;
            if (tool.method == Tool::Blob) {
                if (tool.mask.size() != 1 && tool.mask.size() != 6)
                    throw std::invalid_argument("Sample a color or set a threshold for each enabled Blob tool");
                if (tool.size.isValid() && tool.size.frameSize != frameSize)
                    throw std::invalid_argument(
                        QStringLiteral("%1 was sampled on a %2 × %3 image, but the image is now "
                                       "%4 × %5. Sample it again.")
                            .arg(tool.label.isEmpty() ? QStringLiteral("A Blob tool") : tool.label)
                            .arg(tool.size.frameSize.width()).arg(tool.size.frameSize.height())
                            .arg(frameSize.width()).arg(frameSize.height())
                            .toStdString());
                auto measuredSize = tool.size;
                if (measuredSize.isValid()) measuredSize.frameSize = QSize(image.cols, image.rows);
                auto mask = ColorMask::apply(image, tool.mask, tool.inverted, 3, measuredSize);
                std::vector<std::vector<cv::Point>> contours;
                cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
                for (const auto& contour : contours) {
                    if (contour.size() < 3 || cv::contourArea(contour) < 12) continue;
                    const auto rect = cv::minAreaRect(contour);
                    if (rect.size.area() > 0) candidates << rect;

                }
            } else {
                if (gray.empty()) {
                    if (image.channels() == 1) gray = image.clone();
                    else cv::cvtColor(image, gray, image.channels() == 4 ? cv::COLOR_BGRA2GRAY : cv::COLOR_BGR2GRAY);
                    cv::GaussianBlur(gray, gray, {5,5}, 0);
                }
                const int maxRadius = qMin(tool.maxRadius, qMin(image.cols, image.rows) / 2);
                if (maxRadius <= tool.minRadius)
                    throw std::invalid_argument("Circle radius range does not fit the image");
                std::vector<cv::Vec3f> circles;
                cv::HoughCircles(gray, circles, cv::HOUGH_GRADIENT, 1, tool.minRadius * 2,
                                 tool.edge, tool.votes, tool.minRadius, maxRadius);

                for (const auto& c : circles)
                    candidates << cv::RotatedRect({c[0], c[1]}, {c[2] * 2, c[2] * 2}, 0);
            }
            const int priorHits = hits.size();
            for (auto rect : candidates) {
                const auto local = rect.boundingRect2f();
                if (local.x < 2 || local.y < 2 || local.br().x > image.cols - 2 ||
                    local.br().y > image.rows - 2) continue;
                rect.center += offset;
                if (!region.isEmpty()) {
                    cv::Point2f corners[4];
                    rect.points(corners);
                    if (!std::all_of(corners, corners + 4, [&](auto p) {
                        return region.containsPoint(QPointF(p.x, p.y), Qt::OddEvenFill);
                    })) continue;
                }
                const auto box = rect.boundingRect2f();
                bool duplicate = false;
                for (int i = 0; i < priorHits; ++i) {
                    auto& other = hits[i];
                    if ((box & other.rect.boundingRect2f()).empty()) continue;
                    const double a = rect.size.area(), b = other.rect.size.area();
                    if (qMin(a,b) < .60 * qMax(a,b)) continue;
                    std::vector<cv::Point2f> intersection;
                    cv::rotatedRectangleIntersection(other.rect, rect, intersection);
                    if (intersection.size() < 3 ||
                        std::abs(cv::contourArea(intersection)) < .65 * qMin(a,b)) continue;
                    // Keep one overlay, but do not publish competing classes as pickable items.
                    other.object.type = -1;
                    other.object.label = QStringLiteral("Ambiguous");
                    duplicate = true;
                }
                if (duplicate) continue;
                if (rect.size.width < rect.size.height) {
                    std::swap(rect.size.width, rect.size.height);
                    rect.angle += 90;
                }
                ObjectInfo object(-1, tool.id, QVector3D(rect.center.x, rect.center.y, 0),
                                  rect.size.height, rect.size.width, rect.angle,
                                  false, {}, {}, 0, 1.0, tool.label);
                object.angleKnown = tool.method == Tool::Blob && rect.size.width > 1.08 * rect.size.height;
                hits << Hit{rect, object};
                if (hits.size() > MaxObjects)
                    throw std::invalid_argument("Too many detections; tighten the detector filters");
            }
        }
        if (!enabled) throw std::invalid_argument("Enable at least one detector tool");
        std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
            if (a.rect.center.y != b.rect.center.y) return a.rect.center.y < b.rect.center.y;
            return a.rect.center.x < b.rect.center.x;
        });
        for (const auto& hit : hits) {
            cv::Point2f points[4];
            hit.rect.points(points);
            QPolygonF outline;
            for (const auto& point : points) outline << QPointF(point.x, point.y);
            result.objects << hit.object;
            result.outlines << outline;
        }
    } catch (const std::exception& e) {
        return {{}, {}, QString::fromUtf8(e.what())};
    }
    return result;
}
}
