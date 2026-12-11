#ifndef LENSCALIBRATIONSAMPLER_H
#define LENSCALIBRATIONSAMPLER_H

#include <QList>
#include <QSize>
#include <QVector>
#include <QVector3D>

#include <opencv2/core.hpp>

// Collects chessboard views for a lens calibration. A view is kept only when
// the whole board is found and it differs from the views already kept: a
// calibration needs the board in many places, sizes and tilts.
class LensCalibrationSampler final
{
public:
    static constexpr int MinimumSamples = 8;

    enum class Outcome
    {
        Accepted,
        NoFrame,
        BoardNotFound,
        TooSimilar,
    };

    struct AddResult
    {
        Outcome outcome = Outcome::NoFrame;
        int corners = 0; // Inner corners found on an accepted view.
    };

    // innerCorners counts inner corners (columns x rows), not squares.
    AddResult add(const cv::Mat& frame, const QSize& innerCorners);
    void removeLast();
    void clear();

    int count() const { return m_images.size(); }
    bool isEmpty() const { return m_images.isEmpty(); }
    bool isEnough() const { return m_images.size() >= MinimumSamples; }
    const QList<cv::Mat>& images() const { return m_images; }

private:
    QList<cv::Mat> m_images;
    // Board centre (x, y) and area, each relative to the frame.
    QVector<QVector3D> m_views;
};

#endif // LENSCALIBRATIONSAMPLER_H
