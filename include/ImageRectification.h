#pragma once

#include <QPolygonF>
#include <QSize>
#include <QString>
#include <opencv2/core.hpp>

namespace ImageRectification
{
enum class Framing { FullFrame, LegacyZoom };
enum class SolveError { InvalidReference, UnboundedFrame, None };

struct Settings
{
    QPolygonF corners; // TL, TR, BR, BL (clockwise in image pixels).
    double aspect = 1.0;
    QSize inputSize;
    QSize rawSize;
    QString lensRevision;
    Framing framing = Framing::FullFrame;
};

struct Transform
{
    Settings settings;
    cv::Mat matrix;
    QRectF rectangle;
    SolveError error = SolveError::InvalidReference;
    bool isValid() const { return !matrix.empty(); }
};

Transform solve(const Settings& settings);
bool warp(const cv::Mat& source, const Transform& transform, cv::Mat& output);
enum class BoardKind { Chessboard, DeltaXCharuco };
struct BoardDetection
{
    QPolygonF corners;
    QSize innerCorners;
    double aspect = 1.0;
    int observations = 0;
    BoardKind kind = BoardKind::Chessboard;
    bool isValid() const { return corners.size() == 4; }
};

// No size: look for the supported Delta X marker layouts and infer an ordinary
// checkerboard grid. A specified size requests an exact ordinary grid.
BoardDetection detectBoard(const cv::Mat& source, QSize innerCorners = {});
bool findBoard(const cv::Mat& source, QSize innerCorners, QPolygonF& corners, double& aspect);
}
