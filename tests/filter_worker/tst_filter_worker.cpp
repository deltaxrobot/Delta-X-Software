#include <QtTest>

#include "FilterWork.h"
#include "ColorMask.h"
#include "DetectorTools.h"
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

class FilterWorkerTest : public QObject
{
    Q_OBJECT

private slots:
    void thresholdProducesBinaryImage();
    void hsvProducesMask();
    void evenBlurSizeIsNormalized();
    void invalidParametersReportFailure();
    void emptyImageProducesNoOutput();
    void samplesRedDespiteBackgroundAndHueWrap();
    void samplesNeutralBrightObject();
    void ignoresMutedInkOfSimilarHue();
    void rejectsUniformOrAmbiguousSamples();
    void matchesColorAndRotatedSize();
    void rejectsAmbiguousAndClippedSizeSamples();
    void toolsRecognizeSameFrameAndFlagOverlap();
    void toolsRecognizeSuppliedPhoto();
};

void FilterWorkerTest::thresholdProducesBinaryImage()
{
    FilterWork worker;
    cv::Mat output;
    QString error;
    connect(&worker, &FilterWork::FinishedFilter, this,
            [&output](const cv::Mat& result) { output = result.clone(); });
    connect(&worker, &FilterWork::FilterFailed, this,
            [&error](const QString& message) { error = message; });

    cv::Mat input(1, 2, CV_8UC3);
    input.at<cv::Vec3b>(0, 0) = cv::Vec3b(0, 0, 0);
    input.at<cv::Vec3b>(0, 1) = cv::Vec3b(255, 255, 255);
    worker.DoFilter(input, {127}, false, 1);

    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(output.type(), CV_8UC1);
    QCOMPARE(output.at<uchar>(0, 0), uchar(0));
    QCOMPARE(output.at<uchar>(0, 1), uchar(255));
}

void FilterWorkerTest::hsvProducesMask()
{
    FilterWork worker;
    cv::Mat output;
    connect(&worker, &FilterWork::FinishedFilter, this,
            [&output](const cv::Mat& result) { output = result.clone(); });

    const cv::Mat redPixel(1, 1, CV_8UC3, cv::Scalar(0, 0, 255));
    worker.DoFilter(redPixel, {0, 10, 200, 255, 200, 255}, false, 1);

    QCOMPARE(output.type(), CV_8UC1);
    QCOMPARE(output.at<uchar>(0, 0), uchar(255));
}

void FilterWorkerTest::evenBlurSizeIsNormalized()
{
    FilterWork worker;
    int outputs = 0;
    QString error;
    connect(&worker, &FilterWork::FinishedFilter, this,
            [&outputs](const cv::Mat&) { ++outputs; });
    connect(&worker, &FilterWork::FilterFailed, this,
            [&error](const QString& message) { error = message; });

    worker.DoFilter(cv::Mat::zeros(5, 5, CV_8UC3), {127}, false, 2);

    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(outputs, 1);
}

void FilterWorkerTest::invalidParametersReportFailure()
{
    FilterWork worker;
    int outputs = 0;
    QString error;
    connect(&worker, &FilterWork::FinishedFilter, this,
            [&outputs](const cv::Mat&) { ++outputs; });
    connect(&worker, &FilterWork::FilterFailed, this,
            [&error](const QString& message) { error = message; });

    worker.DoFilter(cv::Mat::zeros(2, 2, CV_8UC3), {1, 2}, false, 1);

    QCOMPARE(outputs, 0);
    QVERIFY(error.contains(QStringLiteral("parameter count")));
}

void FilterWorkerTest::emptyImageProducesNoOutput()
{
    FilterWork worker;
    int outputs = 0;
    int failures = 0;
    connect(&worker, &FilterWork::FinishedFilter, this,
            [&outputs](const cv::Mat&) { ++outputs; });
    connect(&worker, &FilterWork::FilterFailed, this,
            [&failures](const QString&) { ++failures; });

    worker.DoFilter({}, {127}, false, 1);

    QCOMPARE(outputs, 0);
    QCOMPARE(failures, 0);
}

void FilterWorkerTest::samplesRedDespiteBackgroundAndHueWrap()
{
    cv::Mat hsv(220, 360, CV_8UC3, cv::Scalar(58, 150, 111));
    cv::rectangle(hsv, {0, 0, 360, 110}, cv::Scalar(63, 181, 130), cv::FILLED);
    cv::circle(hsv, {97, 108}, 35, cv::Scalar(178, 237, 226), cv::FILLED);
    cv::ellipse(hsv, {97, 108}, {35,35}, 0, 270, 90, cv::Scalar(2, 220, 218), cv::FILLED);
    cv::circle(hsv, {85, 100}, 7, cv::Scalar(0, 4, 255), cv::FILLED);
    cv::circle(hsv, {246, 85}, 24, cv::Scalar(1, 213, 186), cv::FILLED);
    cv::circle(hsv, {310, 155}, 20, cv::Scalar(100, 240, 225), cv::FILLED);
    cv::Mat bgr;
    cv::cvtColor(hsv, bgr, cv::COLOR_HSV2BGR);
    const auto values = ColorMask::sample(bgr, {48, 56, 125, 105});
    QCOMPARE(values.size(), 6);
    QVERIFY(values[0] > values[1]);
    const auto output = ColorMask::apply(bgr, values, false, 1);
    QCOMPARE(output.at<uchar>(107, 78), uchar(255));
    QCOMPARE(output.at<uchar>(107, 107), uchar(255));
    QCOMPARE(output.at<uchar>(85, 246), uchar(255));
    QCOMPARE(output.at<uchar>(60, 55), uchar(0));
    QCOMPARE(output.at<uchar>(155, 310), uchar(0));
    cv::Mat bgra;
    cv::cvtColor(bgr, bgra, cv::COLOR_BGR2BGRA);
    QCOMPARE(cv::norm(output, ColorMask::apply(bgra, values, false, 1), cv::NORM_INF), 0.);
}

void FilterWorkerTest::samplesNeutralBrightObject()
{
    cv::Mat source(180, 220, CV_8UC1, cv::Scalar(83));
    cv::circle(source, {65, 80}, 32, cv::Scalar(208), cv::FILLED);
    cv::circle(source, {175, 130}, 17, cv::Scalar(221), cv::FILLED);
    const auto values = ColorMask::sample(source, {23, 35, 85, 88});
    QCOMPARE(values.size(), 6);
    QCOMPARE(values[0], 0);
    QCOMPARE(values[1], 179);
    const auto output = ColorMask::apply(source, values, false, 1);
    QCOMPARE(output.at<uchar>(80, 65), uchar(255));
    QCOMPARE(output.at<uchar>(130, 175), uchar(255));
    QCOMPARE(output.at<uchar>(80, 135), uchar(0));
}

void FilterWorkerTest::ignoresMutedInkOfSimilarHue()
{
    cv::Mat hsv(150, 250, CV_8UC3, cv::Scalar(20,12,170));
    // Muted print and the blended edge around the sample share its hue.
    cv::rectangle(hsv, {190, 45, 26, 42}, cv::Scalar(159,56,81), cv::FILLED);
    cv::circle(hsv, {63, 65}, 22, cv::Scalar(159,50,80), cv::FILLED);
    cv::circle(hsv, {63, 65}, 19, cv::Scalar(159,108,107), cv::FILLED);
    cv::circle(hsv, {140,100}, 14, cv::Scalar(160,100,97), cv::FILLED);
    cv::Mat bgr;
    cv::cvtColor(hsv, bgr, cv::COLOR_HSV2BGR);
    const auto range = ColorMask::sample(bgr, {35,38,56,56});
    QCOMPARE(range.size(), 6);
    const auto mask = ColorMask::apply(bgr, range, false, 1);
    QCOMPARE(mask.at<uchar>(65, 63), uchar(255));
    QCOMPARE(mask.at<uchar>(100, 140), uchar(255));
    QCOMPARE(mask.at<uchar>(65, 201), uchar(0));
}

void FilterWorkerTest::rejectsUniformOrAmbiguousSamples()
{
    cv::Mat image(130, 150, CV_8UC3, cv::Scalar(145,145,145));
    QVERIFY(ColorMask::sample(image, {10, 11, 100, 100}).isEmpty());
    QVERIFY(ColorMask::sample(image, {0, 0, 150, 130}).isEmpty());
    cv::rectangle(image, {40, 30, 30, 60}, cv::Scalar(0,0,255), cv::FILLED);
    cv::rectangle(image, {70, 30, 30, 60}, cv::Scalar(255,0,0), cv::FILLED);
    QVERIFY(ColorMask::sample(image, {20, 10, 105, 105}).isEmpty());
}

void FilterWorkerTest::matchesColorAndRotatedSize()
{
    const cv::Scalar red(15,15,225);
    cv::Mat frame(240, 350, CV_8UC3, cv::Scalar(110,145,80));
    cv::rectangle(frame, {42, 40, 51, 29}, red, cv::FILLED);
    const cv::RotatedRect rotated({190, 80}, {50,28}, 36);
    cv::Point2f corners[4];
    rotated.points(corners);
    std::vector<cv::Point> polygon(corners, corners + 4);
    cv::fillConvexPoly(frame, polygon, red);
    cv::rectangle(frame, {290, 67, 16, 16}, red, cv::FILLED);
    cv::rectangle(frame, {126, 160, 98, 50}, red, cv::FILLED);
    cv::rectangle(frame, {270, 170, 51, 29}, cv::Scalar(255,30,10), cv::FILLED);
    const QRect sample(24, 23, 85, 62);
    const auto hsv = ColorMask::sample(frame, sample);
    QCOMPARE(hsv.size(), 6);
    const auto colors = ColorMask::apply(frame, hsv, false, 1);
    const auto measured = ColorMask::measureObject(colors, sample);
    QCOMPARE(measured, QSizeF(28, 50));
    const ColorMask::ObjectSize size{measured, {frame.cols, frame.rows}, 25};
    const auto mask = ColorMask::apply(frame, hsv, false, 1, size);
    QCOMPARE(mask.at<uchar>(51, 63), uchar(255));
    QCOMPARE(mask.at<uchar>(80, 190), uchar(255));
    QCOMPARE(mask.at<uchar>(72, 295), uchar(0));
    QCOMPARE(mask.at<uchar>(173, 155), uchar(0));
    QCOMPARE(mask.at<uchar>(176, 285), uchar(0));
    QCOMPARE(colors.at<uchar>(72, 295), uchar(255));
    QCOMPARE(cv::countNonZero(ColorMask::apply(frame.colRange(0, 340), hsv, false, 1, size)), 0);
}

void FilterWorkerTest::rejectsAmbiguousAndClippedSizeSamples()
{
    cv::Mat mask = cv::Mat::zeros(140, 220, CV_8UC1);
    cv::rectangle(mask, {40, 30, 50, 40}, 255, cv::FILLED);
    cv::rectangle(mask, {105, 34, 49, 39}, 255, cv::FILLED);
    QVERIFY(ColorMask::measureObject(mask, {20, 20, 150, 72}).isEmpty());
    QVERIFY(ColorMask::measureObject(mask, {50, 21, 48, 65}).isEmpty());
    QCOMPARE(ColorMask::measureObject(mask, {26, 22, 73, 61}), QSizeF(39,49));
}

void FilterWorkerTest::toolsRecognizeSameFrameAndFlagOverlap()
{
    cv::Mat image(200, 360, CV_8UC3, cv::Scalar(90,90,90));
    cv::rectangle(image, {30,30}, {100,73}, cv::Scalar(30,230,30), cv::FILLED);
    cv::rectangle(image, {135,80}, {200,130}, cv::Scalar(20,20,215), cv::FILLED);
    cv::circle(image, {281,146}, 22, cv::Scalar(245,245,245), cv::FILLED);
    DetectorTools::Tool green, red, circle;
    green.id = 1; green.label = "Green";
    red.id = 2; red.label = "Red";
    circle.id = 3; circle.label = "Ring"; circle.method = DetectorTools::Tool::Circle;
    circle.minRadius = 17; circle.maxRadius = 28; circle.votes = 12;
    QVERIFY(DetectorTools::sample(green, image, {25,25,81,54}));
    QVERIFY(DetectorTools::sample(red, image, {130,75,76,61}));
    auto tools = DetectorTools::load(DetectorTools::save({green, red, circle}));
    QCOMPARE(tools[0].size.frameSize, QSize(360, 200));
    auto result = DetectorTools::run(image, tools);
    QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
    QCOMPARE(result.objects.size(), 3);
    QCOMPARE(result.objects[0].type, 1);
    QCOMPARE(result.objects[1].type, 2);
    QCOMPARE(result.objects[2].type, 3);
    QVERIFY(!result.objects[2].angleKnown);
    green.id = 4;
    tools.append(green);
    result = DetectorTools::run(image, tools);
    QCOMPARE(result.objects.size(), 3);
    QCOMPARE(result.objects[0].type, -1);
    QCOMPARE(result.objects[1].type, 2);
    QCOMPARE(DetectorTools::run(cv::Mat(100,100,CV_8UC3), tools).error,
             QStringLiteral("Green was sampled on a 360 × 200 image, but the image is now "
                            "100 × 100. Sample it again."));
}

void FilterWorkerTest::toolsRecognizeSuppliedPhoto()
{
    const auto path = qEnvironmentVariable("DELTA_DETECTOR_SAMPLE_PHOTO");
    if (path.isEmpty()) QSKIP("Set DELTA_DETECTOR_SAMPLE_PHOTO to the optional four-part photo.");
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    auto bytes = file.readAll();
    const auto image = cv::imdecode(cv::Mat(1, int(bytes.size()), CV_8UC1, bytes.data()), cv::IMREAD_COLOR);
    QVERIFY(!image.empty());
    const QList<QRect> boxes{{318,360,255,210}, {334,624,247,176}, {313,902,252,187}, {333,1100,263,211}};
    const QStringList names{"Green", "Red", "Yellow", "White"};
    QVector<DetectorTools::Tool> tools;
    for (int i = 0; i < boxes.size(); ++i) {
        const auto box = boxes[i];
        DetectorTools::Tool tool;
        tool.id = i + 1;
        tool.label = names[i];
        QVERIFY2(DetectorTools::sample(tool, image, {box.x()*image.cols/900, box.y()*image.rows/1600,
                    box.width()*image.cols/900, box.height()*image.rows/1600}), qPrintable(tool.label));
        tools << tool;
    }
    const auto result = DetectorTools::run(image, tools);
    QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
    QCOMPARE(result.objects.size(), 4);
    for (int i = 0; i < 4; ++i) QCOMPARE(result.objects[i].label, names[i]);
}

QTEST_MAIN(FilterWorkerTest)
#include "tst_filter_worker.moc"
