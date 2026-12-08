#include "ConveyorCaptureSelector.h"

#include <opencv2/imgproc.hpp>
#if CV_VERSION_MAJOR >= 5
#include <opencv2/geometry.hpp>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <numeric>
#include <vector>

namespace {
constexpr int analysisWidth = 384;
constexpr int maxRegions = 64;
constexpr int maxMisses = 3;

cv::Mat sample(const QImage& image)
{
    QImage small = image;
    if (std::max(image.width(), image.height()) > analysisWidth)
        small = image.scaled(analysisWidth, analysisWidth, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    small = small.convertToFormat(QImage::Format_RGB888);
    if (small.width() < 8 || small.height() < 8)
        return {};
    cv::Mat rgb(small.height(), small.width(), CV_8UC3, small.bits(), small.bytesPerLine());
    cv::Mat smooth;
    cv::GaussianBlur(rgb, smooth, {3, 3}, 0);
    return smooth;
}

// Remove a common exposure or white-balance shift before comparing individual pixels.
cv::Scalar brightnessShift(const cv::Mat& image, const cv::Mat& background)
{
    // A pixel-wise median can jump between light and dark stripes when a moving
    // part covers just a few of them. Average tiles first, then reject occupied tiles.
    const cv::Size grid(std::min(12, image.cols), std::min(8, image.rows));
    cv::Mat current, empty;
    cv::resize(image, current, grid, 0, 0, cv::INTER_AREA);
    cv::resize(background, empty, grid, 0, 0, cv::INTER_AREA);
    std::array<std::vector<int>, 3> diffs;
    for (int y = 0; y < grid.height; ++y) {
        const auto* frame = current.ptr<cv::Vec3b>(y);
        const auto* ref = empty.ptr<cv::Vec3b>(y);
        for (int x = 0; x < grid.width; ++x)
            for (int c = 0; c < 3; ++c)
                diffs[c].push_back(int(frame[x][c]) - ref[x][c]);
    }
    cv::Scalar result;
    for (int c = 0; c < 3; ++c) {
        auto& values = diffs[c];
        std::sort(values.begin(), values.end());
        const auto trim = values.size() / 5;
        const auto first = values.begin() + trim;
        const auto last = values.end() - trim;
        result[c] = double(std::accumulate(first, last, 0)) / std::distance(first, last);
    }
    return result;
}

struct Region {
    cv::Rect bounds;
    cv::Point2f center;
    bool contained;
};

std::vector<Region> foreground(const cv::Mat& image, const cv::Mat& low, const cv::Mat& high, cv::Mat& mask)
{
    cv::Mat darker, brighter, contrast;
    cv::subtract(low, image, darker);
    cv::subtract(image, high, brighter);
    cv::max(darker, brighter, contrast);
    cv::inRange(contrast, cv::Scalar::all(0), cv::Scalar::all(20), mask);
    cv::bitwise_not(mask, mask);
    const auto kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, {3, 3});
    cv::morphologyEx(mask, mask, cv::MORPH_OPEN, kernel);
    cv::morphologyEx(mask, mask, cv::MORPH_CLOSE, kernel);
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    std::vector<Region> result;
    const double minArea = std::max(8.0, image.total() * 0.00014);
    const int margin = std::max(2, std::min(image.cols, image.rows) / 80);
    const cv::Rect interior(margin, margin, image.cols - 2 * margin, image.rows - 2 * margin);
    for (const auto& contour : contours) {
        if (cv::contourArea(contour) < minArea)
            continue;
        const cv::Rect box = cv::boundingRect(contour);
        result.push_back({box, {box.x + box.width * .5f, box.y + box.height * .5f},
                          (box & interior) == box});
        if (result.size() > maxRegions)
            return {};  // Unusable background or heavy moving texture.
    }
    return result;
}

// Edge strength in the part, sampled across RGB so equal-luminance colors still count.
double sharpness(const cv::Mat& image, const cv::Rect& box)
{
    const auto roi = box & cv::Rect(0, 0, image.cols, image.rows);
    cv::Mat dx, dy;
    cv::Sobel(image(roi), dx, CV_32F, 1, 0);
    cv::Sobel(image(roi), dy, CV_32F, 0, 1);
    const double strength = cv::norm(dx, cv::NORM_L1) + cv::norm(dy, cv::NORM_L1);
    if (strength == 0)
        return 0;
    return std::min(1.0, (cv::norm(dx, cv::NORM_L2SQR) + cv::norm(dy, cv::NORM_L2SQR))
                        / (400.0 * strength));
}

struct Track {
    int id;
    Region region;
    cv::Point2f velocity{};
    int seen = 1;
    int missed = 0;
    bool saved = false;
};

void associate(std::vector<Track>& tracks, int& nextId, const std::vector<Region>& regions, cv::Size size)
{
    struct Match { double cost; size_t track; size_t region; };
    std::vector<Match> matches;
    for (size_t i = 0; i < tracks.size(); ++i) {
        const auto& t = tracks[i];
        const int steps = t.missed + 1;
        const auto predicted = t.region.center + t.velocity * steps;
        const auto gate = std::max({12., std::min(size.width, size.height) * .16,
                                    std::hypot(t.region.bounds.width, t.region.bounds.height) * 1.25,
                                    cv::norm(t.velocity) * 1.4}) * std::sqrt(steps);
        for (size_t j = 0; j < regions.size(); ++j) {
            const double distance = cv::norm(predicted - regions[j].center);
            const double ratio = double(t.region.bounds.area()) / regions[j].bounds.area();
            if (distance > gate || (t.region.contained && regions[j].contained && (ratio < .4 || ratio > 2.5)))
                continue;
            matches.push_back({distance / gate + .12 * std::abs(std::log(ratio)), i, j});
        }
    }
    std::sort(matches.begin(), matches.end(), [](const Match& a, const Match& b) { return a.cost < b.cost; });
    std::vector<bool> usedRegion(regions.size()), usedTrack(tracks.size());
    for (const auto& m : matches) {
        if (usedTrack[m.track] || usedRegion[m.region])
            continue;
        usedTrack[m.track] = usedRegion[m.region] = true;
        auto& t = tracks[m.track];
        const auto& found = regions[m.region];
        const auto velocity = (found.center - t.region.center) / float(t.missed + 1);
        t.velocity = t.seen == 1 ? velocity : (velocity * .7f + t.velocity * .3f);
        t.region = found;
        ++t.seen;
        t.missed = 0;
    }
    for (size_t i = 0; i < tracks.size(); ++i)
        if (!usedTrack[i]) ++tracks[i].missed;
    tracks.erase(std::remove_if(tracks.begin(), tracks.end(),
                 [](const Track& t) { return t.missed > maxMisses; }), tracks.end());
    for (size_t j = 0; j < regions.size(); ++j)
        if (!usedRegion[j]) tracks.push_back({++nextId, regions[j]});
}

struct PartView {
    cv::Rect box;
    cv::Mat colors, silhouette;
};

struct ViewSignature {
    std::vector<PartView> parts;
    cv::Mat context;
};

// Describe the layout and appearance of the visible parts at the instant of capture.
// Black out the belt inside each patch. An empty background can otherwise dominate
// the comparison, making two small objects with different ends appear identical.
ViewSignature describe(const cv::Mat& rgb, const cv::Mat& mask, const std::vector<Region>& regions)
{
    ViewSignature view;
    for (const auto& region : regions) {
        PartView part;
        part.box = region.bounds;
        cv::Mat cutout = cv::Mat::zeros(part.box.size(), CV_8UC3);
        rgb(part.box).copyTo(cutout, mask(part.box));
        cv::resize(cutout, part.colors, {24, 24}, 0, 0, cv::INTER_AREA);
        cv::resize(mask(part.box), part.silhouette, {24, 24}, 0, 0, cv::INTER_AREA);
        view.parts.push_back(std::move(part));
    }
    // Low-frequency scene context is only a veto, after matching the parts.
    cv::resize(rgb, view.context, {6, 4}, 0, 0, cv::INTER_AREA);
    return view;
}

bool samePart(const PartView& a, const PartView& b, cv::Size frame)
{
    const auto delta = (a.box.tl() + a.box.br()) - (b.box.tl() + b.box.br());
    if (std::abs(delta.x) > std::max(4., frame.width * .055) ||
        std::abs(delta.y) > std::max(4., frame.height * .055) ||
        std::abs(a.box.width - b.box.width) > std::max(1., a.box.width * .08) ||
        std::abs(a.box.height - b.box.height) > std::max(1., a.box.height * .08))
        return false;
    cv::Mat diff;
    cv::absdiff(a.silhouette, b.silhouette, diff);
    if (cv::mean(diff)[0] > 12.)
        return false;
    cv::absdiff(a.colors, b.colors, diff);
    const auto means = cv::mean(diff);
    if (std::max({means[0], means[1], means[2]}) > 10.)
        return false;

    // Also check local changes. A small colored head can occupy too few pixels
    // to move the mean even when a symmetric part has turned by 180 degrees.
    cv::Mat similar;
    cv::inRange(diff, cv::Scalar::all(0), cv::Scalar::all(43), similar);
    return int(similar.total()) - cv::countNonZero(similar) < int(similar.total() * .024);
}

bool sameView(const ViewSignature& a, const ViewSignature& b, cv::Size frame)
{
    if (a.parts.size() != b.parts.size() || a.parts.empty())
        return false;
    std::vector<bool> matched(b.parts.size());
    for (const auto& part : a.parts) {
        size_t j = 0;
        for (; j < b.parts.size(); ++j)
            if (!matched[j] && samePart(part, b.parts[j], frame)) break;
        if (j == b.parts.size()) return false;
        matched[j] = true;
    }
    return cv::norm(a.context, b.context, cv::NORM_INF) <= 22;
}

struct Candidate {
    int target = 0;
    double quality = -1;
    int age = 0;
    QImage image;
    std::vector<int> covered;
    ViewSignature signature;
};
}

struct ConveyorCaptureSelector::State {
    QSize sourceSize;
    cv::Mat background, low, high;
    std::vector<Track> tracks;
    int nextId = 0;
    Candidate best;
    std::deque<ViewSignature> recent;
};

ConveyorCaptureSelector::ConveyorCaptureSelector() : state(std::make_unique<State>()) {}
ConveyorCaptureSelector::~ConveyorCaptureSelector() = default;

void ConveyorCaptureSelector::clearTracks()
{
    state->tracks.clear();
    state->nextId = 0;
    state->best = {};
    state->recent.clear();
}

void ConveyorCaptureSelector::setSkipSimilarViews(bool enabled)
{
    if (skipSimilarViews != enabled) {
        state->recent.clear();
        state->best = {};
        skipSimilarViews = enabled;
    }
}

void ConveyorCaptureSelector::reset() { *state = {}; }
bool ConveyorCaptureSelector::hasReference() const { return !state->background.empty(); }

bool ConveyorCaptureSelector::setEmptyReference(const QImage& image)
{
    reset();
    state->background = sample(image);
    if (!hasReference())
        return false;
    state->sourceSize = image.size();
    state->low = state->background.clone();
    state->high = state->background.clone();
    return true;
}

bool ConveyorCaptureSelector::addEmptyReferenceSample(const QImage& image)
{
    if (!hasReference() || image.size() != state->sourceSize)
        return false;
    const auto frame = sample(image);
    if (frame.empty())
        return false;
    cv::Mat aligned;
    cv::subtract(frame, brightnessShift(frame, state->background), aligned);
    cv::min(state->low, aligned, state->low);
    cv::max(state->high, aligned, state->high);
    return true;
}

ConveyorCaptureSelector::Result ConveyorCaptureSelector::observe(const QImage& image)
{
    Result result;
    if (!hasReference() || image.isNull())
        return result;
    if (image.size() != state->sourceSize) {
        reset();
        result.geometryChanged = true;
        return result;
    }
    const auto frame = sample(image);
    if (frame.empty())
        return result;
    cv::Mat aligned;
    cv::subtract(frame, brightnessShift(frame, state->background), aligned);
    cv::Mat mask;
    const auto regions = foreground(aligned, state->low, state->high, mask);
    result.visibleObjects = int(regions.size());
    associate(state->tracks, state->nextId, regions, frame.size());

    auto& best = state->best;
    Track* target = nullptr;
    std::vector<int> covered;
    double highest = -1;
    const cv::Point2f middle(frame.cols * .5f, frame.rows * .5f);
    const double halfDiagonal = std::hypot(middle.x, middle.y);
    for (auto& track : state->tracks) {
        if (track.missed || track.seen < 2 || !track.region.contained || track.saved)
            continue;
        covered.push_back(track.id);
        const double position = 1.0 - cv::norm(middle - track.region.center) / halfDiagonal;
        if ((!best.target || track.id == best.target) && position > highest) {
            target = &track;
            highest = position;
        }
    }
    if (best.target) ++best.age;
    if (target) {
        const double focus = sharpness(frame, target->region.bounds);
        const double quality = highest + focus + .15 * std::min<int>(3, covered.size() - 1);
        if (focus > .035 && (best.image.isNull() || quality > best.quality + .004)) {
            best.target = target->id;
            best.covered = covered;
            best.quality = quality;
            best.image = image.copy(); // The camera can reuse its buffer. Keep only one full-size frame.
            if (skipSimilarViews)
                best.signature = describe(frame, mask, regions);
            best.age = 0;
        }
    }
    if (best.image.isNull())
        return result;
    const bool passedCenter = target && target->velocity.dot(middle - target->region.center) < 0;
    const bool stopped = target && cv::norm(target->velocity) < 0.7;
    if (!target || (best.age >= 1 && passedCenter) || (best.age >= 2 && stopped)) {
        if (skipSimilarViews) {
            result.similarSkipped = std::any_of(state->recent.begin(), state->recent.end(),
                [&](const auto& saved) { return sameView(saved, best.signature, frame.size()); });
            if (!result.similarSkipped) {
                if (state->recent.size() == 32) state->recent.pop_front();
                state->recent.push_back(std::move(best.signature));
            }
        }
        if (!result.similarSkipped)
            result.selected = std::move(best.image);
        for (auto& track : state->tracks)
            if (std::find(best.covered.begin(), best.covered.end(), track.id) != best.covered.end())
                track.saved = true;
        best = {};
    }
    return result;
}
