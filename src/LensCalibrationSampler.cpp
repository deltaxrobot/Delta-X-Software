#include "LensCalibrationSampler.h"

#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
// OpenCV 5 moved findChessboardCorners from calib3d to objdetect.
#include <opencv2/objdetect.hpp>

#include <vector>

namespace
{
// Views closer than this (in frame-relative centre and area) count as the same.
constexpr float MinimumViewDistance = 0.015f;
} // namespace

LensCalibrationSampler::AddResult LensCalibrationSampler::add(const cv::Mat& frame,
                                                              const QSize& innerCorners)
{
    AddResult result;
    if (frame.empty())
        return result;

    cv::Mat gray;
    if (frame.channels() == 1)
        gray = frame;
    else if (frame.channels() == 4)
        cv::cvtColor(frame, gray, cv::COLOR_BGRA2GRAY);
    else
        cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);

    std::vector<cv::Point2f> corners;
    const cv::Size board(innerCorners.width(), innerCorners.height());
    const bool found = cv::findChessboardCorners(gray, board, corners,
                                                 cv::CALIB_CB_ADAPTIVE_THRESH |
                                                     cv::CALIB_CB_NORMALIZE_IMAGE |
                                                     cv::CALIB_CB_FAST_CHECK);
    if (!found)
    {
        result.outcome = Outcome::BoardNotFound;
        return result;
    }

    const cv::Rect bounds = cv::boundingRect(corners);
    const QVector3D view((bounds.x + bounds.width * 0.5f) / frame.cols,
                         (bounds.y + bounds.height * 0.5f) / frame.rows,
                         static_cast<float>(bounds.area()) / (frame.cols * frame.rows));
    for (const QVector3D& existing : m_views)
    {
        if ((existing - view).length() < MinimumViewDistance)
        {
            result.outcome = Outcome::TooSimilar;
            return result;
        }
    }

    m_images.append(frame.clone());
    m_views.append(view);
    result.outcome = Outcome::Accepted;
    result.corners = static_cast<int>(corners.size());
    return result;
}

void LensCalibrationSampler::removeLast()
{
    if (m_images.isEmpty())
        return;
    m_images.removeLast();
    m_views.removeLast();
}

void LensCalibrationSampler::clear()
{
    m_images.clear();
    m_views.clear();
}
