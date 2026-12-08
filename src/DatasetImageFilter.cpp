#include "DatasetImageFilter.h"

#include <QFileInfo>
#include <QImageReader>
#include <opencv2/imgproc.hpp>
#include <algorithm>

DatasetImageFilter::Sample DatasetImageFilter::read(const QString& path)
{
    QImageReader reader(path);
    const QSize original = reader.size();
    if (!original.isValid()) return {};
    const auto size = original.scaled(256, 256, Qt::KeepAspectRatio).boundedTo(original);
    reader.setScaledSize((size * 2).boundedTo(original));
    const auto image = reader.read();
    if (image.isNull()) return {};
    return {original, image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                           .convertToFormat(QImage::Format_RGB888)};
}

DatasetImageFilter::DatasetImageFilter(const QDir& directory) : dataset(directory)
{

}

namespace {
// Shadows vary slowly across the belt, while a new part typically changes local
// structure or color. Compensate only the achromatic component of that drift.
bool matchesEmptyBelt(const cv::Mat& delta, const cv::Mat& reference)
{
    cv::Mat light;
    const cv::Mat meanChannels = (cv::Mat_<float>(1, 3) << 1.f/3, 1.f/3, 1.f/3);
    cv::transform(delta, light, meanChannels);
    cv::GaussianBlur(light, light, {}, 8.);
    cv::max(light, -35., light);
    cv::min(light, 35., light);
    cv::Mat illumination;
    cv::cvtColor(light, illumination, cv::COLOR_GRAY2RGB);
    const cv::Mat residual = delta - illumination;
    const double noise = cv::norm(residual, cv::NORM_L1) / (3. * residual.total());
    if (noise > 8.) return false;

    // A few pixels of belt vibration can move an existing edge. Limit the
    // tolerance to contrast already present in that part of the empty image.
    cv::Mat base, tolerance;
    reference.convertTo(base, CV_32F);
    cv::blur(base, base, {3, 3});
    cv::morphologyEx(base, tolerance, cv::MORPH_GRADIENT,
                     cv::getStructuringElement(cv::MORPH_RECT, {5, 5}));
    tolerance *= .65f;
    cv::min(tolerance, 20., tolerance);
    const auto peakAboveBackground = [&](int width) {
        cv::Mat local;
        cv::blur(residual, local, {width, width});
        cv::subtract(cv::abs(local), tolerance, local);
        cv::max(local, 0., local);
        return cv::norm(local, cv::NORM_INF);
    };
    return peakAboveBackground(3) <= std::min(43., 12. + 7.*noise) &&
           peakAboveBackground(7) <= std::min(28., 7. + 5.*noise);
}
}

bool DatasetImageFilter::similar(const Sample& a, const Sample& b, bool emptyReference)
{
    if (a.original != b.original || a.rgb.size() != b.rgb.size()) return false;
    const auto wrap = [](const QImage& image) {
        return cv::Mat(image.height(), image.width(), CV_8UC3,
                       const_cast<uchar*>(image.constBits()), image.bytesPerLine());
    };
    cv::Mat delta;
    cv::subtract(wrap(a.rgb), wrap(b.rgb), delta, cv::noArray(), CV_32F);
    if (emptyReference) return matchesEmptyBelt(delta, wrap(b.rgb));
    // Allow a small global exposure drift. A change in one small part must
    // still veto a match even when the rest of the frame is identical.
    cv::Scalar shift = cv::mean(delta);
    for (int c = 0; c < 3; ++c) shift[c] = std::clamp(shift[c], -4., 4.);
    cv::subtract(delta, shift, delta);
    if (cv::norm(delta, cv::NORM_L1) > 6.5 * delta.total() * 3 ||
        cv::norm(delta, cv::NORM_INF) > 75.) return false;
    cv::Mat local;
    cv::blur(delta, local, {5, 5});
    return cv::norm(local, cv::NORM_INF) <= 24.;
}

QStringList DatasetImageFilter::analyze(const QStringList& names, const QSet<QString>& kept)
{
    if (!loadedReference) {
        loadedReference = true;
        const auto ref = read(dataset.filePath(".empty-belt.png"));
        if (!ref.rgb.isNull()) backgrounds.push_back(ref);
    }
    QStringList exclude;
    for (const auto& name : names) {
        const auto image = read(dataset.filePath("images/" + name));
        if (image.rgb.isNull()) continue;
        const QFileInfo label(dataset.filePath("labels/" + QFileInfo(name).completeBaseName() + ".txt"));
        const bool reviewed = label.exists();
        // Restoring a redundant view must not cause its original keeper to
        // disappear on the next scan.
        if (!reviewed && kept.contains(name)) continue;
        const auto empty = [&](const Sample& ref) { return similar(image, ref, true); };
        const auto duplicate = [&](const Sample& other) { return similar(image, other, false); };
        if (!reviewed && (std::any_of(backgrounds.begin(), backgrounds.end(), empty) ||
                          std::any_of(recent.rbegin(), recent.rend(), duplicate))) {
            exclude.append(name);
            continue;
        }
        if (reviewed && !label.size()) {
            backgrounds.push_back(image);
            if (backgrounds.size() > 12) backgrounds.pop_front();
        } else {
            recent.push_back(image);
            if (recent.size() > 32) recent.pop_front();
        }
    }
    return exclude;
}
