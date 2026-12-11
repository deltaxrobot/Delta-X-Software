#include "LensCalibrationDialog.h"
#include "LensCalibrationSampler.h"

#include <QApplication>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QtTest>

#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>

#include <vector>

namespace
{
constexpr int Columns = 9; // Inner corners.
constexpr int Rows = 6;
constexpr double SquareMm = 25.0;
constexpr double FocalPx = 600.0;

// A 10 x 7 chessboard seen by an ideal 640 x 480 camera from a pose given as
// a rotation (degrees about X and Y) and the board origin in camera space (mm).
cv::Mat boardView(double tiltXDeg, double tiltYDeg, cv::Vec3d originMm)
{
    constexpr int Scale = 4; // Draw large, then shrink: smooth square edges.
    const cv::Matx33d camera(FocalPx * Scale, 0, 320.0 * Scale, 0, FocalPx * Scale, 240.0 * Scale,
                             0, 0, 1);
    const cv::Vec3d rotation(tiltXDeg * CV_PI / 180.0, tiltYDeg * CV_PI / 180.0, 0.0);
    cv::Mat image(480 * Scale, 640 * Scale, CV_8UC1, cv::Scalar(255));
    for (int i = 0; i < Columns + 1; ++i)
    {
        for (int j = 0; j < Rows + 1; ++j)
        {
            if ((i + j) % 2 != 0)
                continue;
            const double x = (i - 1) * SquareMm;
            const double y = (j - 1) * SquareMm;
            const std::vector<cv::Point3d> square = {
                {x, y, 0}, {x + SquareMm, y, 0}, {x + SquareMm, y + SquareMm, 0}, {x, y + SquareMm, 0}};
            std::vector<cv::Point2d> projected;
            cv::projectPoints(square, rotation, originMm, camera, cv::noArray(), projected);
            std::vector<cv::Point> polygon;
            for (const auto& point : projected)
                polygon.emplace_back(cvRound(point.x), cvRound(point.y));
            cv::fillConvexPoly(image, polygon, cv::Scalar(0), cv::LINE_AA);
        }
    }
    cv::Mat view;
    cv::resize(image, view, cv::Size(640, 480), 0, 0, cv::INTER_AREA);
    return view;
}

// Eight views spread over the frame, at several distances and tilts.
std::vector<cv::Mat> eightViews()
{
    return {boardView(0, 0, {-100, -60, 500}),    boardView(20, 0, {-200, -60, 520}),
            boardView(-20, 0, {0, -60, 520}),     boardView(0, 20, {-100, -140, 520}),
            boardView(0, -20, {-100, 10, 520}),   boardView(15, 15, {-180, -130, 560}),
            boardView(-15, 15, {-20, -10, 560}),  boardView(10, -15, {-100, -60, 700})};
}

QSize innerCorners() { return QSize(Columns, Rows); }

// Closes any message box the dialog opens, so a failure cannot hang the test.
void closeModalBoxes(QString* seen)
{
    QTimer::singleShot(0, qApp, [seen] {
        if (auto* box = QApplication::activeModalWidget())
        {
            if (box->inherits("QMessageBox"))
            {
                *seen = box->windowTitle();
                box->close();
            }
        }
    });
}
} // namespace

class LensCalibrationTest : public QObject
{
    Q_OBJECT

private slots:
    void acceptsAWholeBoardInAnyChannelLayout();
    void rejectsMissingFramesAndBoards();
    void rejectsAViewLikeOneAlreadyKept();
    void removeLastAndClearForgetViews();
    void dialogLocksTheBoardOnceViewsAreKept();
    void dialogAppliesTheSolvedProfile();
    void dialogDoesNotApplyWhenTheCameraChanged();
};

void LensCalibrationTest::acceptsAWholeBoardInAnyChannelLayout()
{
    const cv::Mat gray = boardView(0, 0, {-100, -60, 500});
    cv::Mat bgr, bgra;
    cv::cvtColor(gray, bgr, cv::COLOR_GRAY2BGR);
    cv::cvtColor(gray, bgra, cv::COLOR_GRAY2BGRA);
    for (const cv::Mat& frame : {gray, bgr, bgra})
    {
        LensCalibrationSampler sampler;
        const auto added = sampler.add(frame, innerCorners());
        QCOMPARE(added.outcome, LensCalibrationSampler::Outcome::Accepted);
        QCOMPARE(added.corners, Columns * Rows);
        QCOMPARE(sampler.count(), 1);
    }
}

void LensCalibrationTest::rejectsMissingFramesAndBoards()
{
    LensCalibrationSampler sampler;
    QCOMPARE(sampler.add(cv::Mat(), innerCorners()).outcome,
             LensCalibrationSampler::Outcome::NoFrame);
    QCOMPARE(sampler.add(cv::Mat(480, 640, CV_8UC1, cv::Scalar(255)), innerCorners()).outcome,
             LensCalibrationSampler::Outcome::BoardNotFound);
    // A board with other corner counts is not the board being asked for.
    QCOMPARE(sampler.add(boardView(0, 0, {-100, -60, 500}), QSize(7, 5)).outcome,
             LensCalibrationSampler::Outcome::BoardNotFound);
    QVERIFY(sampler.isEmpty());
}

void LensCalibrationTest::rejectsAViewLikeOneAlreadyKept()
{
    LensCalibrationSampler sampler;
    QCOMPARE(sampler.add(boardView(0, 0, {-100, -60, 500}), innerCorners()).outcome,
             LensCalibrationSampler::Outcome::Accepted);
    QCOMPARE(sampler.add(boardView(0, 0, {-100, -60, 500}), innerCorners()).outcome,
             LensCalibrationSampler::Outcome::TooSimilar);
    QCOMPARE(sampler.add(boardView(0, 0, {-101, -60, 500}), innerCorners()).outcome,
             LensCalibrationSampler::Outcome::TooSimilar);
    QCOMPARE(sampler.add(boardView(0, 0, {-40, -20, 500}), innerCorners()).outcome,
             LensCalibrationSampler::Outcome::Accepted);
    QCOMPARE(sampler.count(), 2);
}

void LensCalibrationTest::removeLastAndClearForgetViews()
{
    LensCalibrationSampler sampler;
    const cv::Mat view = boardView(0, 0, {-100, -60, 500});
    QVERIFY(sampler.add(view, innerCorners()).outcome == LensCalibrationSampler::Outcome::Accepted);
    sampler.removeLast();
    QVERIFY(sampler.isEmpty());
    // The view is forgotten too, so the same view is accepted again.
    QVERIFY(sampler.add(view, innerCorners()).outcome == LensCalibrationSampler::Outcome::Accepted);
    sampler.clear();
    QVERIFY(sampler.add(view, innerCorners()).outcome == LensCalibrationSampler::Outcome::Accepted);
    sampler.removeLast();
    sampler.removeLast(); // Nothing left: no effect.
    QVERIFY(sampler.isEmpty());
}

void LensCalibrationTest::dialogLocksTheBoardOnceViewsAreKept()
{
    LensCalibrationDialog dialog(nullptr, cv::Mat(), {}, {});
    auto* capture = dialog.findChild<QPushButton*>("lensCapture");
    auto* removeLast = dialog.findChild<QPushButton*>("lensRemoveLast");
    auto* calculate = dialog.findChild<QPushButton*>("lensCalculate");
    auto* columns = dialog.findChild<QSpinBox*>("lensBoardColumns");
    auto* samples = dialog.findChild<QLabel*>("lensSampleStatus");
    QVERIFY(capture && removeLast && calculate && columns && samples);
    QCOMPARE(samples->text(), QString("Accepted samples: 0 / 8 minimum"));
    QVERIFY(!removeLast->isEnabled());
    QVERIFY(!calculate->isEnabled());

    const auto views = eightViews();
    for (size_t i = 0; i < views.size(); ++i)
    {
        dialog.showFrame(views[i]);
        capture->click();
        QCOMPARE(samples->text(), QString("Accepted samples: %1 / 8 minimum").arg(i + 1));
        QVERIFY(!columns->isEnabled());
        QVERIFY(removeLast->isEnabled());
        QCOMPARE(calculate->isEnabled(), i + 1 == views.size());
    }
    removeLast->click();
    QVERIFY(!calculate->isEnabled());
    dialog.findChild<QPushButton*>("lensClear")->click();
    QVERIFY(columns->isEnabled());
    QVERIFY(!removeLast->isEnabled());
}

void LensCalibrationTest::dialogAppliesTheSolvedProfile()
{
    CameraCalibration::Profile applied;
    LensCalibrationDialog dialog(
        nullptr, cv::Mat(), [] { return true; },
        [&applied](const CameraCalibration::Profile& profile) {
            applied = profile;
            return true;
        });
    auto* capture = dialog.findChild<QPushButton*>("lensCapture");
    for (const cv::Mat& view : eightViews())
    {
        dialog.showFrame(view);
        capture->click();
    }
    QString messageBox;
    closeModalBoxes(&messageBox);
    dialog.findChild<QPushButton*>("lensCalculate")->click();
    QVERIFY2(messageBox.isEmpty(), qPrintable(messageBox));
    QCOMPARE(dialog.result(), int(QDialog::Accepted));
    QVERIFY(applied.isValid);
    QCOMPARE(dialog.appliedProfile().sampleCount, applied.sampleCount);
    QCOMPARE(applied.imageSize, QSize(640, 480));
    QVERIFY2(qAbs(applied.cameraMatrix.at<double>(0, 0) - FocalPx) < 15.0,
             qPrintable(QString::number(applied.cameraMatrix.at<double>(0, 0))));
}

void LensCalibrationTest::dialogDoesNotApplyWhenTheCameraChanged()
{
    bool applyCalled = false;
    LensCalibrationDialog dialog(
        nullptr, boardView(0, 0, {-100, -60, 500}), [] { return false; },
        [&applyCalled](const CameraCalibration::Profile&) {
            applyCalled = true;
            return true;
        });
    auto* capture = dialog.findChild<QPushButton*>("lensCapture");
    capture->click(); // The frame given at start can be captured.
    for (const cv::Mat& view : eightViews())
    {
        dialog.showFrame(view);
        capture->click();
    }
    dialog.findChild<QPushButton*>("lensCalculate")->click();
    QCOMPARE(dialog.result(), int(QDialog::Rejected));
    QVERIFY(!applyCalled);
}

QTEST_MAIN(LensCalibrationTest)
#include "tst_lens_calibration.moc"
