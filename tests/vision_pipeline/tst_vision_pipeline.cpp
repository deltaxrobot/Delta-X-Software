#include <QtTest>
#include <QSemaphore>
#include <array>
#include <atomic>
#include <cmath>

#include "CalibrationMath.h"
#include "ConveyorCaptureSelector.h"
#include <QPainter>
#include "ColorMask.h"
#include "GeometryCheck.h"
#include "ImagePipelineController.h"
#include "ImageProcessing.h"
#include "ImageRectification.h"
#include "ImageUnity.h"
#include "TaskNode.h"
#include "TrackingManager.h"
#include "VariableManager.h"
#include "VisionTypes.h"
#include "camera.h"
#include <opencv2/opencv_modules.hpp>
#if defined(HAVE_OPENCV_OBJDETECT) && __has_include(<opencv2/objdetect/aruco_detector.hpp>)
#include <opencv2/objdetect/aruco_detector.hpp>
#include <opencv2/objdetect/aruco_board.hpp>
#define TEST_HAS_MODERN_ARUCO 1
#endif

namespace {
void createPipeline(ImageProcessing& processing)
{
    processing.CreateTaskNode("GetImageNode", TaskNode::GET_IMAGE_NODE);
    processing.CreateTaskNode("ResizeImageNode", TaskNode::RESIZE_IMAGE_NODE, "GetImageNode");
    processing.CreateTaskNode("GetPerspectiveNode", TaskNode::GET_PERSPECTIVE_NODE);
    processing.CreateTaskNode("WarpImageNode", TaskNode::WARP_IMAGE_NODE, "ResizeImageNode|GetPerspectiveNode");
    processing.CreateTaskNode("CropImageNode", TaskNode::CROP_IMAGE_NODE, "WarpImageNode");
    processing.CreateTaskNode("ColorFilterNode", TaskNode::COLOR_FILTER_NODE, "CropImageNode");
    processing.CreateTaskNode("GetObjectsNode", TaskNode::GET_OBJECTS_NODE, "ColorFilterNode");
    processing.CreateTaskNode("FindCirclesNode", TaskNode::FIND_CIRCLES_NODE, "ColorFilterNode");
    processing.CreateTaskNode("MappingMatrixNode", TaskNode::MAPPING_MATRIX_NODE);
}

void configureBlobs(ImagePipelineController& pipeline)
{
    Object filter;
    filter.Type = "7";
    filter.RangeWidth.Min.Image = 5;
    filter.RangeWidth.Max.Image = 60;
    filter.RangeLength.Min.Image = 5;
    filter.RangeLength.Max.Image = 60;
    pipeline.inputObjectFilter(filter);
    pipeline.inputColorFilterValues({128});
}

cv::Mat imageWithObject(int x)
{
    cv::Mat image = cv::Mat::zeros(120, 160, CV_8UC3);
    cv::rectangle(image, {x - 13, 42}, {x + 13, 58}, cv::Scalar(255, 255, 255), cv::FILLED);
    return image;
}
}

class VisionPipelineTest : public QObject
{
    Q_OBJECT

private slots:
    void pickRoiKeepsFullFrameAndExcludesOutsideAmbiguity();
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void conveyorCollectorRejectsEmptyTextureAndResetGeometry();
    void conveyorCollectorGroupsPartsAndSuppressesStoppedDuplicates();
    void conveyorCollectorSelectsClearInteriorView();
    void conveyorCollectorSeparatesConsecutiveSimilarParts();
    void conveyorCollectorSkipsOnlyNearIdenticalViews();
    void detachedFrameOwnsPixels();
    void cropAcceptsImageBoundary();
    void togglingCropUpdatesPreviewAndDetectedObjects();
    void mappingRejectsCoincidentPoints();
    void identityMappingIsAValidCalibration();
    void geometryDraftVerificationAndStorageDoNotChangeActiveMapping();
    void detectorQuickCalibrationDoesNotRequireNamedVariable();
    void mappedListIsCorrelatedAndDoesNotFeedTracking();
    void toolThatNoLongerFitsIsAPartsIssueNotACameraFault();
    void cameraPreviewAndTrackingUseSeparateRoutes();
    void cameraMotionUsesCalibratedDisplacementAndCaptureTime();
    void cameraMotionKeepsTheLastPassAfterTheBoardExits();
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    void macUsbOpenRejectsMissingIdentityEvenWithValidListIndex();
#endif
    void lateLocalResultCannotCompleteAnotherFrame();
    void externalPreviewAndLateRepliesStayCorrelated();
    void yoloSnapshotsConfidenceForEachFrame();
    void calibrationCaptureUsesProcessedPixelsWithoutRunningDetection();
    void colorFilterNodeUsesTheSameMaskAsPreview();
    void sampledColorAndSizeGateLocalDetections_data();
    void sampledColorAndSizeGateLocalDetections();
    void projectiveCalibrationSurvivesSettingsRoundTrip();
    void perspectiveDetectsChessboardAndPreservesRectangleAspect();
    void perspectiveRecognizesDeltaXCharuco();
    void perspectiveFitsAllFrameEdges();
    void perspectiveRejectsHorizonAndPreservesLegacyCalibration();
    void perspectiveUsesUnwarpedFrameAndRejectsGeometryDrift();
};

#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
void VisionPipelineTest::macUsbOpenRejectsMissingIdentityEvenWithValidListIndex()
{
    Camera camera;
    QSignalSpy opened(&camera, &Camera::connectedResult);
    camera.OpenVerifiedUsbCamera(0, cv::CAP_AVFOUNDATION, {}, 0, 0, 41);
    camera.OpenVerifiedUsbCamera(0, cv::CAP_AVFOUNDATION,
                                 QStringLiteral("deltax-test-missing-camera-id"), 0, 0, 42);
    QCOMPARE(opened.size(), 2);
    QCOMPARE(opened.at(0), (QVariantList{false, 41}));
    QCOMPARE(opened.at(1), (QVariantList{false, 42}));
    QVERIFY(!camera.WebcamInstance->isOpened());
}
#endif

void VisionPipelineTest::detachedFrameOwnsPixels()
{
    VisionFrame source;
    source.frameId = 1;
    source.image = cv::Mat::zeros(4, 4, CV_8UC1);
    VisionFrame detached = source.detached();
    source.image.setTo(255);
    QCOMPARE(detached.image.at<uchar>(0, 0), uchar(0));
}

void VisionPipelineTest::cropAcceptsImageBoundary()
{
    TaskNode crop("crop", TaskNode::CROP_IMAGE_NODE);
    crop.SetPassThrough(false);
    cv::Mat received;
    auto imageSignal = static_cast<void (TaskNode::*)(cv::Mat)>(&TaskNode::HadOutput);
    connect(&crop, imageSignal, this, [&received](cv::Mat image) {
        received = image.clone();
    });

    crop.Input(QRectF(2, 2, 8, 8));
    crop.Input(cv::Mat::ones(10, 10, CV_8UC1));
    QCOMPARE(received.cols, 8);
    QCOMPARE(received.rows, 8);
}

void VisionPipelineTest::togglingCropUpdatesPreviewAndDetectedObjects()
{
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    configureBlobs(pipeline);
    pipeline.setInputEpoch(4);
    pipeline.inputCropArea({80, 20, 80, 80});

    VisionFrame frame;
    frame.inputEpoch = 4;
    frame.image = imageWithObject(35) | imageWithObject(120);
    QSignalSpy views(&pipeline, &ImagePipelineController::detectorViewReady);
    for (const bool crop : {false, true, false}) {
        pipeline.configureWarpCrop(false, crop);
        ++frame.frameId;
        pipeline.inputFrame(frame);
        QTRY_COMPARE(views.size(), 1);
        const auto view = views.takeFirst().first().value<DetectorViewFrame>();
        QCOMPARE(view.image.size(), crop ? QSize(80, 80) : QSize(160, 120));
        QCOMPARE(view.detections.objects.size(), crop ? 1 : 2);
        if (crop) {
            const auto center = view.detections.objects.first().center;
            QVERIFY(qAbs(center.x() - 40) < 1);
            QVERIFY(qAbs(center.y() - 30) < 1);
        }
    }
}

void VisionPipelineTest::mappingRejectsCoincidentPoints()
{
    TaskNode mapping("mapping", TaskNode::MAPPING_MATRIX_NODE);
    int outputs = 0;
    auto matrixSignal = static_cast<void (TaskNode::*)(QMatrix)>(&TaskNode::HadOutput);
    connect(&mapping, matrixSignal, this, [&outputs](QMatrix) { ++outputs; });
    mapping.Input(QPolygonF({ QPointF(2, 2), QPointF(2, 2),
                              QPointF(0, 0), QPointF(10, 0) }));
    QCOMPARE(outputs, 0);
}

void VisionPipelineTest::identityMappingIsAValidCalibration()
{
    TaskNode mapping("mapping", TaskNode::MAPPING_MATRIX_NODE);
    QMatrix result;
    int outputs = 0;
    auto matrixSignal = static_cast<void (TaskNode::*)(QMatrix)>(&TaskNode::HadOutput);
    connect(&mapping, matrixSignal, this, [&result, &outputs](QMatrix matrix) {
        result = matrix;
        ++outputs;
    });
    mapping.Input(QPolygonF({ QPointF(0, 0), QPointF(10, 0),
                              QPointF(0, 0), QPointF(10, 0) }));
    QCOMPARE(outputs, 1);
    QVERIFY(result.isIdentity());
    QVERIFY(!qFuzzyIsNull(result.determinant()));
}

void VisionPipelineTest::geometryDraftVerificationAndStorageDoNotChangeActiveMapping()
{
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    const QSize size(160,120);
    QVERIFY(pipeline.setProjectiveMapping(QTransform::fromScale(2,3), false, size));
    const QVector<QPointF> source{{0,0},{150,0},{150,110},{0,110}};
    const QVector<QPointF> target{{0,0},{150,0},{150,110},{0,110}};
    const auto draft = CalibrationMath::calculateHomography(source, target);
    QVERIFY(draft.isValid);
    const QPointF pixel(40,30);
    QVERIFY(!GeometryCheck::verify(draft.transform, source, source.first(), QPointF(0,0), 1.).mapped);
    QVERIFY(!GeometryCheck::verify(draft.transform, source, pixel, std::nullopt, 1.).passes);
    QVERIFY(!GeometryCheck::verify(draft.transform, source, pixel, QPointF(40.6,30.8), .5).passes);
    const auto check = GeometryCheck::verify(draft.transform, source, pixel, QPointF(40.48,30.64), 1.);
    QVERIFY(check.passes && check.error);
    QVERIFY(std::abs(*check.error - .8) < 1.e-8);
    const auto scoped = QStringLiteral("testGeometryDraft");
    const auto key = QStringLiteral("Geometry.Transforms.CameraToRobot");
    auto& vars = VariableManager::instance();
    vars.updateVarScoped(scoped, key, QVariant::fromValue(draft.transform));
    QCOMPARE(vars.getVarScoped(scoped, key).value<QTransform>(), draft.transform);

    QPointF mapped;
    QVERIFY(pipeline.mapImagePoint(pixel, mapped));
    QCOMPARE(mapped, QPointF(80,90));
    QVERIFY(pipeline.setProjectiveMapping(vars.getVarScoped(scoped, key).value<QTransform>(), false, size));
    QVERIFY(pipeline.mapImagePoint(pixel, mapped));
    QCOMPARE(mapped, pixel);
    vars.removeVarScoped(scoped, key);
}

void VisionPipelineTest::detectorQuickCalibrationDoesNotRequireNamedVariable()
{
    using GeometryCheck::Workflow;
    const QTransform draft = QTransform::fromScale(.5, .5);
    const QVector<QPointF> references{{10,10},{140,10},{140,100},{10,100}};
    const auto unmeasured = GeometryCheck::verify(draft, references, {80,60}, std::nullopt, 1.);
    const auto wrong = GeometryCheck::verify(draft, references, {80,60}, QPointF(44,35), 1.);
    const auto reused = GeometryCheck::verify(draft, references, {10,10}, QPointF(5,5), 1.);
    const auto valid = GeometryCheck::verify(draft, references, {80,60}, QPointF(40.5,30), 1.);
    QVERIFY(!GeometryCheck::canApply(unmeasured, Workflow::QuickCalibration, false));
    QVERIFY(!GeometryCheck::canApply(wrong, Workflow::QuickCalibration, false));
    QVERIFY(!GeometryCheck::canApply(reused, Workflow::QuickCalibration, false));
    QVERIFY(GeometryCheck::canApply(valid, Workflow::QuickCalibration, false));
    QVERIFY(!GeometryCheck::canApply(valid, Workflow::NamedTransform, false));
    QVERIFY(GeometryCheck::canApply(valid, Workflow::NamedTransform, true));
    QVERIFY(!GeometryCheck::canApply(wrong, Workflow::NamedTransform, true));
}

void VisionPipelineTest::pickRoiKeepsFullFrameAndExcludesOutsideAmbiguity()
{
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    pipeline.setInputEpoch(3);
    pipeline.configureAlgorithm(QLatin1String(DetectorTools::Mode), nullptr);
    DetectorTools::Tool white, bright;
    white.mask = {120}; bright.mask = {220}; bright.id = 2;
    pipeline.configureTools({white, bright}, QRectF(60, -215, 120, 130));
    QVERIFY(pipeline.setProjectiveMapping(QTransform::fromScale(2,3), true, {160,120}));
    VisionFrame frame;
    frame.inputEpoch = 3; frame.frameId = 1; frame.requestId = 17;
    frame.trackingId = VisionFrame::DetectionRequest;
    frame.image = cv::Mat::zeros(120,160,CV_8UC3);
    cv::rectangle(frame.image, {45,40}, {65,60}, cv::Scalar::all(170), cv::FILLED);
    cv::rectangle(frame.image, {100,40}, {120,60}, cv::Scalar::all(250), cv::FILLED);
    QSignalSpy results(&pipeline, &ImagePipelineController::detectionListReady);
    QSignalSpy display(&pipeline, &ImagePipelineController::detectorViewReady);
    QVERIFY(pipeline.prepareDetectionRequest(17));
    pipeline.inputFrame(frame);
    QTRY_COMPARE(results.size(), 1);
    const auto list = results.first()[2].toMap();
    QCOMPARE(list.value("PickRoi").toBool(), true);
    QCOMPARE(list.value("Count").toInt(), 1);
    QCOMPARE(list.value("Ambiguous").toInt(), 0);
    QCOMPARE(list.value("0.X").toDouble(), 110.);
    QCOMPARE(list.value("0.Y").toDouble(), -150.);
    const auto shown = display.first().first().value<DetectorViewFrame>().image.toImage();
    QCOMPARE(shown.size(), QSize(160,120));
    QVERIFY(shown.pixelColor(110,50).red() > 220);
}

void VisionPipelineTest::toolThatNoLongerFitsIsAPartsIssueNotACameraFault()
{
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    pipeline.setInputEpoch(6);
    DetectorTools::Tool tool;
    tool.id = 7; tool.label = "Orange"; tool.mask = {128};
    tool.size = {QSizeF(16, 26), QSize(238, 280), 25}; // sampled on another camera's image
    pipeline.configureAlgorithm(QLatin1String(DetectorTools::Mode), nullptr);
    pipeline.configureTools({tool});
    QVERIFY(pipeline.setProjectiveMapping(QTransform::fromScale(2,3), false, {160,120}));
    QSignalSpy cameraFault(&pipeline, &ImagePipelineController::previewFailed);
    QSignalSpy displayed(&pipeline, &ImagePipelineController::detectorViewReady);
    QSignalSpy results(&pipeline, &ImagePipelineController::detectionListReady);
    VisionFrame frame;
    frame.frameId = 1; frame.inputEpoch = 6; frame.trackingId = -1; frame.image = imageWithObject(55);
    pipeline.inputFrame(frame);
    QTRY_COMPARE(displayed.size(), 1);
    // The camera is fine and the preview keeps showing its image.
    QCOMPARE(cameraFault.size(), 0);
    QVERIFY(!displayed.first().first().value<DetectorViewFrame>().image.isNull());
    QCOMPARE(pipeline.detectorToolIssue(),
             QStringLiteral("Orange was sampled on a 238 × 280 image, but the image is now "
                            "160 × 120. Sample it again."));

    // A program that asks for parts still gets the reason.
    QVERIFY(pipeline.prepareDetectionRequest(31));
    frame.frameId++; frame.requestId = 31; frame.trackingId = VisionFrame::DetectionRequest;
    pipeline.inputFrame(frame);
    QTRY_COMPARE(results.size(), 1);
    QCOMPARE(results.first()[2].toMap().value("Error").toString(), pipeline.detectorToolIssue());

    // Sampling again clears the issue, and a frame the tools can run on keeps it clear.
    tool.size.frameSize = QSize(160, 120);
    pipeline.configureTools({tool});
    QVERIFY(pipeline.detectorToolIssue().isEmpty());
    frame.frameId++; frame.requestId = 0; frame.trackingId = -1;
    pipeline.inputFrame(frame);
    QTRY_COMPARE(displayed.size(), 3);
    QVERIFY(pipeline.detectorToolIssue().isEmpty());
    QCOMPARE(cameraFault.size(), 0);
}

void VisionPipelineTest::mappedListIsCorrelatedAndDoesNotFeedTracking()
{
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    pipeline.setInputEpoch(4);
    DetectorTools::Tool tool;
    tool.id = 5; tool.mask = {128};
    pipeline.configureAlgorithm(QLatin1String(DetectorTools::Mode), nullptr);
    pipeline.configureTools({tool});
    QVERIFY(pipeline.setProjectiveMapping(QTransform::fromScale(2,3), false, {160,120}));
    QSignalSpy results(&pipeline, &ImagePipelineController::detectionListReady);
    QSignalSpy tracking(&pipeline, &ImagePipelineController::detectionsReady);
    QSignalSpy displayed(&pipeline, &ImagePipelineController::detectorViewReady);
    VisionFrame frame;
    frame.frameId = 12; frame.inputEpoch = 4; frame.trackingId = -1; frame.image = imageWithObject(55);
    pipeline.inputFrame(frame);
    QTRY_COMPARE(displayed.size(), 1);
    QCOMPARE(results.size(), 0);
    QVERIFY(pipeline.prepareDetectionRequest(55));
    frame.frameId++; frame.requestId = 55; frame.trackingId = VisionFrame::DetectionRequest;
    pipeline.inputFrame(frame);
    QTRY_COMPARE(results.size(), 1);
    QCOMPARE(results.first()[0].toULongLong(), quint64(55));
    QCOMPARE(results.first()[1].toULongLong(), frame.frameId);
    const auto fields = results.first()[2].toMap();
    QCOMPARE(fields.value("Count").toInt(), 1);
    QCOMPARE(fields.value("0.Type").toInt(), 5);
    QCOMPARE(fields.value("0.X").toDouble(), 110.);
    QCOMPARE(fields.value("0.Y").toDouble(), 150.);
    QCOMPARE(tracking.size(), 0);
    QVERIFY(pipeline.prepareDetectionRequest(56));
    pipeline.configureTools({tool});
    QCOMPARE(results.size(), 2);
    QCOMPARE(results.last()[1].toULongLong(), quint64(0));
    QVERIFY(!results.last()[2].toMap().value("Error").toString().isEmpty());
}

void VisionPipelineTest::cameraPreviewAndTrackingUseSeparateRoutes()
{
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    configureBlobs(pipeline);
    pipeline.setInputEpoch(9);
    const QVector<QPointF> pixels{{0,0},{150,0},{150,110},{0,110}};
    const QVector<QPointF> millimeters{{0,0},{140,8},{101,100},{20,95}};
    const auto calibration = CalibrationMath::calculateHomography(pixels, millimeters);
    QVERIFY(calibration.isValid);
    QVERIFY(!calibration.transform.isAffine());
    QVERIFY(pipeline.setProjectiveMapping(calibration.transform, false, {160, 120}));

    Tracking first, selected;
    first.ID = 0;
    selected.ID = 1;
    selected.ProjectName = QStringLiteral("detectorIntegration");
    selected.SetTrackingBounds(-1000, 1000, -1000, 1000);
    selected.SetSceneDirection({1, 0, 0});
    selected.SetEncoderSourceType("Virtual Encoder");
    selected.StopVirtualEncoder();
    selected.SetVirtualEncoderPosition(20);
    TrackingManager tracking;
    tracking.Trackings = {&first, &selected};
    Camera camera;
    camera.SetDetectorInput("Industrial Camera", 9);
    connect(&camera, &Camera::RequestCapture, &camera,
            [&camera]{ camera.GetImageFromExternal(imageWithObject(70)); }, Qt::QueuedConnection);
    connect(&camera, &Camera::StartedCapture, &tracking, &TrackingManager::SaveCapturePosition);
    connect(&camera, &Camera::FrameCaptured, this, [&selected](const VisionFrame& frame) {
        if (frame.feedsTracking()) selected.SetVirtualEncoderPosition(28);
    });
    connect(&camera, &Camera::FrameCaptured, &pipeline, &ImagePipelineController::inputFrame);
    connect(&pipeline, &ImagePipelineController::detectionsReady, &tracking, &TrackingManager::SubmitDetections);
    QSignalSpy encoderRequest(&camera, &Camera::StartedCapture);
    QSignalSpy commit(&selected, &Tracking::DetectionFrameCommitted);
    QSignalSpy frames(&pipeline, &ImagePipelineController::frameFinished);
    QSignalSpy overlays(&pipeline, &ImagePipelineController::detectorOverlayReady);
    QSignalSpy detectorViews(&pipeline, &ImagePipelineController::detectorViewReady);
    QSignalSpy failure(&camera, &Camera::CaptureFailed);

    camera.GeneralCapture();
    QTRY_COMPARE(frames.size(), 1);
    QCOMPARE(encoderRequest.size(), 0);
    QCOMPARE(commit.size(), 0);
    QVERIFY(!qvariant_cast<QList<QPolygonF>>(overlays.last().at(0)).isEmpty());
    QCOMPARE(detectorViews.size(), 1);
    const auto preview = qvariant_cast<DetectorViewFrame>(detectorViews.first().at(0));
    QCOMPARE(preview.image.size(), QSize(160, 120));
    QCOMPARE(preview.detections.frameId, quint64(1));
    QCOMPARE(preview.detections.coordinateSpace, QStringLiteral("image"));
    QCOMPARE(preview.detections.objects.size(), 1);
    QCOMPARE(preview.outlines.size(), 1);
    QVERIFY(selected.getTrackedObjectsCopy().isEmpty());

    camera.queuePeriodicCapture(1, 9);
    QTRY_COMPARE(commit.size(), 1);
    QCOMPARE(commit.first().at(0).toInt(), 1);
    QCOMPARE(commit.first().at(1).toULongLong(), quint64(2));
    QVERIFY(first.getTrackedObjectsCopy().isEmpty());
    const auto objects = selected.getTrackedObjectsCopy();
    QCOMPARE(objects.size(), 1);
    QCOMPARE(objects.first().type, 7);
    const auto expected = calibration.transform.map(QPointF(70, 50));
    QPointF picked;
    QVERIFY(pipeline.mapImagePoint(QPointF(70, 50), picked));
    QVERIFY(QLineF(picked, expected).length() < 0.01);
    QVERIFY(qAbs(objects.first().center.x() - expected.x() - 8.) < 0.01);
    QVERIFY(qAbs(objects.first().center.y() - expected.y()) < 0.01);
    QVERIFY(objects.first().width > 0 && objects.first().height > 0);
    QCOMPARE(detectorViews.size(), 2);
    const auto trackedView = qvariant_cast<DetectorViewFrame>(detectorViews.last().at(0));
    QCOMPARE(trackedView.detections.coordinateSpace, QStringLiteral("image"));
    QVERIFY(qAbs(trackedView.detections.objects.first().center.x() - 70) < 0.01);

    const double x = expected.x() + 8.0;
    const double y = expected.y();
    QCOMPARE(selected.ObjectsInRectangleSnapshot(x - 5, x + 5, y - 5, y + 5, 7)
                 .value("Count").toInt(), 0); // One frame is still tentative.
    selected.SetVirtualEncoderPosition(20);
    camera.queuePeriodicCapture(1, 9);
    QTRY_COMPARE(commit.size(), 2);
    QCOMPARE(selected.ObjectsInRectangleSnapshot(x - 5, x + 5, y - 5, y + 5, 7)
                 .value("Count").toInt(), 1);
    const auto claim = selected.ClaimObject("vision-test", x - 5, x + 5, y - 5, y + 5, 7);
    QVERIFY(claim.value("Found").toBool());
    QVERIFY(selected.RemoveObject(claim.value("UID").toInt(), "vision-test"));
    selected.SetVirtualEncoderPosition(20);
    camera.queuePeriodicCapture(1, 9);
    QTRY_COMPARE(commit.size(), 3);
    QVERIFY(selected.getTrackedObjectsCopy().isEmpty());

    camera.SetImages({imageWithObject(40)});
    camera.SetDetectorInput("Images", 10);
    pipeline.setInputEpoch(10);
    camera.CaptureAndDetect(21, 1);
    QCOMPARE(failure.size(), 1);
    QCOMPARE(encoderRequest.size(), 3);
    camera.GeneralCapture();
    QTRY_COMPARE(frames.size(), 5);
    QCOMPARE(encoderRequest.size(), 3);
    QCOMPARE(commit.size(), 3);
}

void VisionPipelineTest::cameraMotionUsesCalibratedDisplacementAndCaptureTime()
{
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    configureBlobs(pipeline);
    pipeline.setInputEpoch(9);
    QVERIFY(pipeline.setProjectiveMapping(QTransform::fromScale(1.5, 2), false, {160, 120}));
    Tracking tracking;
    tracking.ProjectName = QStringLiteral("cameraMotionIntegration");
    tracking.SetEncoderSourceType(Tracking::cameraMotionSource());
    // Stale checks read this clock, so a slow machine cannot make a fresh frame stale.
    std::atomic<qint64> nowMs{0};
    tracking.SetMonotonicClockForTesting([&nowMs] { return nowMs.load(); });
    TrackingManager manager;
    manager.Trackings = {&tracking};
    connect(&pipeline, &ImagePipelineController::detectionsReady, &manager, &TrackingManager::SubmitDetections);
    QSignalSpy encoder(&tracking, &Tracking::SendGcodeRequest);
    QSignalSpy committed(&tracking, &Tracking::DetectionFrameCommitted);
    QSignalSpy rejected(&tracking, &Tracking::DetectionFrameRejected);

    const auto capture = [&](quint64 id, int elapsedMs, bool visible = true) {
        VisionFrame frame;
        frame.frameId = id;
        frame.inputEpoch = 9;
        frame.capturedAtMonotonicNs = qint64(1000 + elapsedMs) * 1000000;
        nowMs = 1000 + elapsedMs;
        frame.image = cv::Mat::zeros(120, 160, CV_8UC3);
        if (visible) {
            const cv::Point center(40 + 6 * elapsedMs / 100, 35 + 4 * elapsedMs / 100);
            cv::rectangle(frame.image, center - cv::Point(9, 7), center + cv::Point(9, 7),
                          cv::Scalar(255, 255, 255), cv::FILLED);
        }
        manager.SaveCapturePosition(0, id, 0);
        pipeline.inputFrame(frame);
    };
    capture(1, 0);
    QTRY_COMPARE(rejected.size(), 1);
    capture(2, 100);
    QTRY_COMPARE(rejected.size(), 2);
    capture(3, 200);
    QTRY_COMPARE(rejected.size(), 3);
    capture(4, 300);
    QTRY_COMPARE(committed.size(), 1);
    const int uid = tracking.getTrackedObjectsCopy().first().uid;
    capture(5, 500); // One missed capture must not skew the velocity.
    QTRY_COMPARE(committed.size(), 2);
    const auto measured = tracking.RealtimeSnapshot();
    QVERIFY(measured.value("Belt.CameraMotionReady").toBool());
    QVERIFY(measured.value("Belt.CameraFps").toDouble() > 5.);
    QVERIFY(measured.value("Belt.CameraFps").toDouble() < 10.);
    QVERIFY(qAbs(measured.value("Belt.SpeedMmPerSec").toDouble() - std::hypot(90., 80.)) < .01);
    QCOMPARE(tracking.getTrackedObjectsCopy().size(), 1);
    const auto object = tracking.getTrackedObjectsCopy().first();
    QCOMPARE(object.uid, uid);
    QVERIFY(object.confirmed);
    QVERIFY((object.center - QVector3D(105, 110, 0)).length() < .01);
    QCOMPARE(encoder.size(), 0);
    nowMs += 2001; // Longer than any camera motion sample timeout.
    QCOMPARE(tracking.HealthStatus(), QStringLiteral("CAMERA_MOTION_STALE"));
    QVERIFY(!tracking.RealtimeSnapshot().value("Belt.CameraMotionReady").toBool());
    QVERIFY(!tracking.RealtimeSnapshot().value("Belt.SpeedMmPerSec").isValid());

    capture(6, 600, false);
    QTRY_COMPARE(rejected.size(), 4);
    QVERIFY(!tracking.RealtimeSnapshot().value("Belt.CameraMotionReady").toBool());
    QVERIFY(tracking.getTrackedObjectsCopy().isEmpty());
}

void VisionPipelineTest::cameraMotionKeepsTheLastPassAfterTheBoardExits()
{
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    configureBlobs(pipeline);
    pipeline.configureColorFilter({173, 7, 160, 255, 135, 255}, false, 1);
    pipeline.setInputEpoch(2);
    QVERIFY(pipeline.setProjectiveMapping(QTransform::fromScale(1.25, 1.5), false, {160, 120}));
    Tracking tracking;
    tracking.ProjectName = QStringLiteral("cameraMotionRedBoard");
    tracking.SetEncoderSourceType(Tracking::cameraMotionSource());
    std::atomic<qint64> nowMs{0};
    tracking.SetMonotonicClockForTesting([&nowMs] { return nowMs.load(); });
    TrackingManager manager;
    manager.Trackings = {&tracking};
    connect(&pipeline, &ImagePipelineController::detectionsReady, &manager, &TrackingManager::SubmitDetections);
    QSignalSpy finished(&pipeline, &ImagePipelineController::frameFinished);

    const auto capture = [&](int id, int offset, bool visible = true) {
        VisionFrame frame;
        frame.frameId = id;
        frame.inputEpoch = 2;
        frame.capturedAtMonotonicNs = (1000LL + 50LL * id) * 1000000;
        nowMs = 1000LL + 50LL * id;
        frame.image = cv::Mat(120, 160, CV_8UC3, cv::Scalar(35, 65, 32));
        if (visible)
            for (const int y : {35, 60})
                for (const int x : {24, 44, 64})
                    cv::circle(frame.image, {x + offset, y}, 5, cv::Scalar(10, 10, 220), cv::FILLED);
        manager.SaveCapturePosition(0, id, 0);
        pipeline.inputFrame(frame);
        QTRY_COMPARE(finished.size(), id);
        QTRY_COMPARE(tracking.RealtimeSnapshot().value("PendingFrames").toInt(), 0);
    };
    capture(1, 0);
    capture(2, 0);
    capture(3, 0);
    QVERIFY(!tracking.RealtimeSnapshot().value("Belt.LastMovingSpeedMmPerSec").isValid());
    capture(4, 9);
    capture(5, 0, false); // A blurred frame has no usable detections.
    QVERIFY(!tracking.RealtimeSnapshot().value("Belt.CameraMotionReady").toBool());
    capture(6, 27);
    for (int id = 7; id <= 13; ++id)
        capture(id, 27 + 9 * (id - 6));
    const auto moving = tracking.RealtimeSnapshot();
    QVERIFY(moving.value("Belt.CameraMotionReady").toBool());
    QCOMPARE(moving.value("Belt.MatchedObjects").toInt(), 4); // The leading dots are at the image edge.
    QVERIFY(qAbs(moving.value("Belt.SpeedMmPerSec").toDouble() - 225.) < .01);
    capture(14, 0, false);
    const auto after = tracking.RealtimeSnapshot();
    QVERIFY(!after.value("Belt.SpeedMmPerSec").isValid());
    QCOMPARE(after.value("Belt.CameraVisibleObjects").toInt(), 0);
    QVERIFY(qAbs(after.value("Belt.LastMovingSpeedMmPerSec").toDouble() - 225.) < .01);
    tracking.CancelPeriodicVisionFrames();
    QVERIFY(tracking.RealtimeSnapshot().value("Belt.LastMovingSpeedMmPerSec").isValid());
}

void VisionPipelineTest::lateLocalResultCannotCompleteAnotherFrame()
{
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    configureBlobs(pipeline);
    pipeline.setInputEpoch(4);
    pipeline.inputMappingMatrix(QMatrix());
    QSignalSpy display(&pipeline, &ImagePipelineController::detectorImageReady);
    QSignalSpy accepted(&pipeline, &ImagePipelineController::detectionsReady);
    QSignalSpy rejected(&pipeline, &ImagePipelineController::frameRejected);
    auto held = QSharedPointer<QSemaphore>::create();
    // Block the local detector so frame 1's actual result arrives after frame 2 starts.
    auto* blob = processing.GetNode("GetObjectsNode");
    const bool queued = QMetaObject::invokeMethod(blob, [held] { held->tryAcquire(1, 6000); },
                                                  Qt::QueuedConnection);
    QVERIFY(queued);
    VisionFrame a;
    a.frameId = 1;
    a.requestId = 41;
    a.inputEpoch = 4;
    a.image = imageWithObject(45);
    pipeline.inputFrame(a);
    QTRY_COMPARE(display.size(), 1);
    QTRY_COMPARE_WITH_TIMEOUT(rejected.size(), 1, 5500);
    VisionFrame b = a;
    b.frameId = 2;
    b.requestId = 42;
    b.image = imageWithObject(105);
    pipeline.inputFrame(b);
    QTRY_COMPARE(display.size(), 2);
    held->release();
    QTRY_COMPARE(accepted.size(), 1);
    const auto result = qvariant_cast<VisionDetections>(accepted.first().at(0));
    QCOMPARE(result.frameId, quint64(2));
    QCOMPARE(result.requestId, quint64(42));
    QCOMPARE(result.objects.size(), 1);
    QCOMPARE(result.objects.first().center.x(), 105.0f);
}

void VisionPipelineTest::yoloSnapshotsConfidenceForEachFrame()
{
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    pipeline.configureAlgorithm("YOLO", nullptr);
    pipeline.setInputEpoch(7);
    QSignalSpy outgoing(&pipeline, &ImagePipelineController::externalFrameReady);
    VisionFrame frame;
    frame.frameId = 1;
    frame.inputEpoch = 7;
    frame.trackingId = -1;
    frame.image = imageWithObject(45);
    pipeline.inputFrame(frame);
    QTRY_COMPARE(outgoing.size(), 1);
    const auto revision = pipeline.revision();
    pipeline.setYoloConfidence(90);
    QCOMPARE(pipeline.revision(), revision);
    QCOMPARE(outgoing.first().at(1).toInt(), 25);
    QSignalSpy view(&pipeline, &ImagePipelineController::detectorViewReady);
    VisionDetections result;
    result.frameId = frame.frameId;
    result.trackingId = -1;
    result.coordinateSpace = QStringLiteral("image");
    ObjectInfo part;
    part.angleDirected = true;
    part.imageCorners = {{8, 12}, {29, 6}, {33, 17}, {12, 23}};
    result.objects.append(part);
    part.rejectionReason = "Hole unclear";
    result.previewRejected.append(part);
    pipeline.inputExternalDetections(result);
    QCOMPARE(view.size(), 1);
    const auto display = qvariant_cast<DetectorViewFrame>(view.first().first());
    QCOMPARE(display.outlines, QList<QPolygonF>{part.imageCorners});
    QCOMPARE(display.boxLabels.size(), 2);
    QCOMPARE(display.boxLabels.first().outline, part.imageCorners);
    QVERIFY(display.boxLabels.first().pickPoint.has_value());
    QVERIFY(!display.boxLabels.last().pickPoint.has_value());
    QCOMPARE(display.boxLabels.last().rejectionReason, QStringLiteral("Hole unclear"));
    QCOMPARE(display.boxLabels.last().outline, part.imageCorners);
    ++frame.frameId;
    pipeline.inputFrame(frame);
    QTRY_COMPARE(outgoing.size(), 2);
    QCOMPARE(outgoing.last().at(1).toInt(), 90);
}

void VisionPipelineTest::externalPreviewAndLateRepliesStayCorrelated()
{
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    pipeline.configureAlgorithm("External Script", nullptr);
    pipeline.setInputEpoch(7);
    QSignalSpy outbound(&pipeline, &ImagePipelineController::externalFrameReady);
    QSignalSpy accepted(&pipeline, &ImagePipelineController::detectionsReady);
    QSignalSpy ignored(&pipeline, &ImagePipelineController::externalResponseIgnored);
    QSignalSpy finished(&pipeline, &ImagePipelineController::frameFinished);
    VisionFrame frame;
    frame.frameId = 1;
    frame.inputEpoch = 7;
    frame.trackingId = -1;
    frame.image = imageWithObject(45);
    pipeline.inputFrame(frame);
    QTRY_COMPARE(outbound.size(), 1);

    QCOMPARE(outbound.first().at(1).toInt(), -1);
    pipeline.setInputEpoch(8);
    frame.frameId = 2;
    frame.inputEpoch = 8;
    pipeline.inputFrame(frame);
    QTRY_COMPARE(outbound.size(), 2);
    VisionDetections late;
    late.frameId = 1;
    late.trackingId = -1;
    pipeline.inputExternalDetections(late);
    QCOMPARE(ignored.size(), 1);
    late.frameId = 2;
    pipeline.inputExternalDetections(late);
    QCOMPARE(finished.size(), 2);
    QCOMPARE(accepted.size(), 0);
}

void VisionPipelineTest::projectiveCalibrationSurvivesSettingsRoundTrip()
{
    auto& vars = VariableManager::instance();
    const QString key = QStringLiteral("detectorIntegration.Cell.Vision.detect0.camera0.ProjectiveMapping");
    const QTransform matrix(1.2, .05, .001, -.03, 1.1, .003, 2.3, 4.5, 1.0);
    vars.updateVar(key, QVariant::fromValue(matrix));
    vars.saveToQSettings();
    QCOMPARE(vars.getSettings()->value(key).toString().split(',').size(), 9);
    // Exercise the legacy six-coefficient reader in the same reload.
    const QString oldKey = QStringLiteral("detectorIntegration.Legacy");
    const QStringList keys{key, oldKey};
    vars.getSettings()->setValue("__variables/keys", keys);
    vars.getSettings()->setValue("__variable_types/" + oldKey, "QTransform");
    vars.getSettings()->setValue(oldKey, "1,0,0,1,2.3,4.5");
    vars.loadFromQSettings();
    QCOMPARE(vars.getVar(key).value<QTransform>(), matrix);
    QCOMPARE(vars.getVar(oldKey).value<QTransform>().map(QPointF(0,0)), QPointF(2.3,4.5));
}

void VisionPipelineTest::calibrationCaptureUsesProcessedPixelsWithoutRunningDetection()
{
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    pipeline.setInputEpoch(18);
    pipeline.configureAlgorithm("External Script", nullptr);
    pipeline.configureAutoResize(true);
    pipeline.inputResize({80, 60});
    pipeline.inputCropArea({12, 8, 60, 45});
    pipeline.configureWarpCrop(false, true);
    Camera camera;
    camera.SetImages({imageWithObject(90)});
    camera.SetDetectorInput("Images", 18);
    connect(&camera, &Camera::FrameCaptured, &pipeline, &ImagePipelineController::inputFrame);
    QSignalSpy snapshots(&pipeline, &ImagePipelineController::calibrationImageReady);
    QSignalSpy previews(&pipeline, &ImagePipelineController::detectorImageReady);
    QSignalSpy outgoing(&pipeline, &ImagePipelineController::externalFrameReady);
    QSignalSpy encoder(&camera, &Camera::StartedCapture);
    QSignalSpy legacy(&camera, &Camera::GotImage);
    QSignalSpy detected(&pipeline, &ImagePipelineController::detectionsReady);
    camera.CaptureCalibration(99);
    QTRY_COMPARE(snapshots.size(), 1);
    QCOMPARE(snapshots.first().at(0).toULongLong(), quint64(99));
    const auto image = qvariant_cast<QPixmap>(snapshots.first().at(1)).toImage();
    QCOMPARE(image.size(), QSize(60, 45));
    // Original center (90, 50) becomes (45,25), then (33,17) after crop.
    QCOMPARE(image.pixelColor(33, 17), QColor(Qt::white));
    QCOMPARE(image.pixelColor(0, 0), QColor(Qt::black));
    QVERIFY(!pipeline.busy());
    QCOMPARE(previews.size(), 0);
    QCOMPARE(outgoing.size(), 0);
    QCOMPARE(encoder.size(), 0);
    QCOMPARE(legacy.size(), 0);
    QCOMPARE(detected.size(), 0);
}

void VisionPipelineTest::colorFilterNodeUsesTheSameMaskAsPreview()
{
    const QList<int> range{173, 7, 160, 255, 135, 255};
    cv::Mat hsv(70, 140, CV_8UC3, cv::Scalar(50, 180, 165));
    cv::circle(hsv, {30, 35}, 14, cv::Scalar(178, 230, 210), cv::FILLED);
    cv::circle(hsv, {100, 35}, 14, cv::Scalar(1, 225, 180), cv::FILLED);
    cv::Mat bgr;
    cv::cvtColor(hsv, bgr, cv::COLOR_HSV2BGR);
    TaskNode color("color", TaskNode::COLOR_FILTER_NODE);
    QSignalSpy mask(&color, qOverload<cv::Mat>(&TaskNode::HadOutput));
    color.SetColorFilter(range, false, 3);
    color.Input(bgr);
    QCOMPARE(mask.size(), 1);
    const auto result = qvariant_cast<cv::Mat>(mask.first().at(0));
    QCOMPARE(cv::norm(result, ColorMask::apply(bgr, range, false, 3), cv::NORM_INF), 0.);
    QCOMPARE(result.at<uchar>(35,30), uchar(255));
    QCOMPARE(result.at<uchar>(35,100), uchar(255));
    QCOMPARE(result.at<uchar>(35,65), uchar(0));
}

void VisionPipelineTest::sampledColorAndSizeGateLocalDetections_data()
{
    QTest::addColumn<QString>("algorithm");
    QTest::newRow("blobs") << QString("Find Blobs");
    QTest::newRow("circles") << QString("Find Circles");
}

void VisionPipelineTest::sampledColorAndSizeGateLocalDetections()
{
    QFETCH(QString, algorithm);
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    pipeline.setInputEpoch(17);
    pipeline.configureAlgorithm(algorithm, nullptr);
    pipeline.inputCircleParameters(100, 12, 65, 90); // Learned size replaces these obsolete limits.
    Object legacy;
    legacy.RangeWidth.Min.Image = legacy.RangeLength.Min.Image = 130;
    legacy.RangeWidth.Max.Image = legacy.RangeLength.Max.Image = 150;
    pipeline.inputObjectFilter(legacy);

    cv::Mat image(250, 410, CV_8UC3, cv::Scalar(35,65,32));
    const cv::Scalar red(10,10,220);
    cv::circle(image, {65,65}, 33, red, cv::FILLED);
    cv::circle(image, {175,65}, 32, red, cv::FILLED);
    cv::circle(image, {276,68}, 13, red, cv::FILLED);
    cv::circle(image, {113,168}, 57, red, cv::FILLED);
    cv::circle(image, {315,174}, 33, cv::Scalar(195,28,25), cv::FILLED);
    const QRect box(22,22,86,86);
    const auto range = ColorMask::sample(image, box);
    QCOMPARE(range.size(), 6);
    const auto measured = ColorMask::measureObject(ColorMask::apply(image, range, false, 1), box);
    const ColorMask::ObjectSize size{measured, {image.cols, image.rows}, 25};
    QVERIFY(size.isValid());
    pipeline.configureColorFilter(range, false, 1, size);

    Camera camera;
    camera.SetDetectorInput("Images", 17);
    camera.SetImages({image, image.colRange(0, image.cols - 1).clone()});
    connect(&camera, &Camera::FrameCaptured, &pipeline, &ImagePipelineController::inputFrame);
    QSignalSpy frames(&pipeline, &ImagePipelineController::frameFinished);
    QSignalSpy overlays(&pipeline, &ImagePipelineController::detectorOverlayReady);
    camera.GeneralCapture();
    QTRY_COMPARE(frames.size(), 1);
    auto accepted = qvariant_cast<QList<QPolygonF>>(overlays.last().at(0));
    QCOMPARE(accepted.size(), 2);
    for (const auto& outline : accepted) {
        const auto center = outline.boundingRect().center();
        QVERIFY(qAbs(center.y() - 65.) < 5.);
        QVERIFY(qAbs(center.x() - 65.) < 5. || qAbs(center.x() - 175.) < 5.);
    }
    camera.GeneralCapture();
    QTRY_COMPARE(frames.size(), 2);
    QVERIFY(qvariant_cast<QList<QPolygonF>>(overlays.last().at(0)).isEmpty());
}

void VisionPipelineTest::perspectiveDetectsChessboardAndPreservesRectangleAspect()
{
    cv::Mat board(400, 520, CV_8UC1, cv::Scalar(255));
    for (int row = 0; row < 6; ++row)
        for (int col = 0; col < 8; ++col)
            if ((row + col) % 2 == 0)
                cv::rectangle(board, cv::Rect(90+40*col, 80+40*row, 40, 40), cv::Scalar(0), cv::FILLED);
    const cv::Point2f original[] = {{0,0},{519,0},{519,399},{0,399}};
    const cv::Point2f tilted[] = {{55,10},{480,55},{510,390},{20,355}};
    cv::Mat captured;
    const auto tilt = cv::getPerspectiveTransform(original, tilted);
    cv::warpPerspective(board, captured, tilt, board.size(), cv::INTER_LINEAR, cv::BORDER_CONSTANT, cv::Scalar(255));

    QPolygonF corners;
    double ratio = 0;
    QVERIFY(ImageRectification::findBoard(captured, {7, 5}, corners, ratio));
    QCOMPARE(corners.size(), 4);
    QCOMPARE(ratio, 1.5);
    auto transform = ImageRectification::solve({corners, ratio, {520,400}, {520,400}, {}});
    QVERIFY(transform.isValid());
    const auto mapped = CalibrationMath::homographyToQTransform(transform.matrix);
    QVERIFY(QLineF(mapped.map(corners[0]), transform.rectangle.topLeft()).length() < 1e-4);
    QVERIFY(QLineF(mapped.map(corners[2]), transform.rectangle.bottomRight()).length() < 1e-4);
    QCOMPARE(transform.rectangle.width() / transform.rectangle.height(), ratio);

    std::swap(corners[1], corners[2]);
    QVERIFY(!ImageRectification::solve({corners, ratio, {520,400}, {520,400}, {}}).isValid());
    QVERIFY(!ImageRectification::findBoard(cv::Mat::zeros(120, 160, CV_8UC1), {7, 5}, corners, ratio));

    const auto autoGrid = ImageRectification::detectBoard(captured);
    QVERIFY(autoGrid.isValid());
    QVERIFY(autoGrid.kind == ImageRectification::BoardKind::Chessboard);
    QCOMPARE(autoGrid.innerCorners, QSize(7,5));
    QCOMPARE(autoGrid.observations, 35);
    QCOMPARE(autoGrid.aspect, 1.5);
    QVERIFY(!ImageRectification::detectBoard(cv::Mat::zeros(120,160,CV_8UC1)).isValid());
}

void VisionPipelineTest::perspectiveRecognizesDeltaXCharuco()
{
#ifdef TEST_HAS_MODERN_ARUCO
    QFile sample(QFINDTESTDATA("../../script-example/calib/charuco/charuco.jpg"));
    QVERIFY(sample.open(QIODevice::ReadOnly));
    const auto bytes = sample.readAll();
    const cv::Mat encoded(1, int(bytes.size()), CV_8UC1, const_cast<char*>(bytes.constData()));
    const auto image = cv::imdecode(encoded, cv::IMREAD_COLOR);
    QVERIFY(!image.empty());
    const auto board = ImageRectification::detectBoard(image);
    QVERIFY(board.isValid());
    QVERIFY(board.kind == ImageRectification::BoardKind::DeltaXCharuco);
    QCOMPARE(board.innerCorners, QSize(7,7));
    QCOMPARE(board.aspect, 1.);
    QVERIFY(board.observations >= 20);

    const auto dict = cv::aruco::getPredefinedDictionary(cv::aruco::DICT_4X4_50);
    auto pattern = cv::aruco::CharucoBoard({4,4}, 1.f, .8f, dict);
    pattern.setLegacyPattern(true);
    cv::Mat small;
    pattern.generateImage({480,480}, small, 40);
    cv::rotate(small, small, cv::ROTATE_90_CLOCKWISE);
    const auto rotated = ImageRectification::detectBoard(small);
    QVERIFY(rotated.isValid());
    QVERIFY(rotated.kind == ImageRectification::BoardKind::DeltaXCharuco);
    QCOMPARE(rotated.innerCorners, QSize(3,3));

    cv::rectangle(small, {0,280,480,200}, cv::Scalar(255), cv::FILLED);
    QVERIFY(!ImageRectification::detectBoard(small).isValid());
#else
    QSKIP("This OpenCV build does not provide the modern ArUco detector.");
#endif
}

void VisionPipelineTest::perspectiveFitsAllFrameEdges()
{
    constexpr int w = 320, h = 240;
    const QPolygonF reference{{117,83},{207,72},{202,147},{112,136}};
    const auto full = ImageRectification::solve({reference, 1., {w,h}, {w,h}, {}});
    QVERIFY(full.isValid());
    const auto mapping = CalibrationMath::homographyToQTransform(full.matrix);
    for (const auto& p : QPolygonF{{-.5,-.5},{w-.5,-.5},{w-.5,h-.5},{-.5,h-.5}}) {
        const auto q = mapping.map(p);
        QVERIFY(q.x() >= -.501 && q.x() <= w-.499 && q.y() >= -.501 && q.y() <= h-.499);
    }
    const QPolygonF rect{{full.rectangle.topLeft(), full.rectangle.topRight(),
                         full.rectangle.bottomRight(), full.rectangle.bottomLeft()}};
    for (int i = 0; i < 4; ++i)
        QVERIFY(QLineF(mapping.map(reference[i]), rect[i]).length() < 1e-4);
    QCOMPARE(full.rectangle.width(), full.rectangle.height());
    QVERIFY(full.rectangle.width() < w / 2.);

    cv::Mat source(h, w, CV_8UC1, cv::Scalar(24));
    const std::array<cv::Point,4> markers{{{10,10},{w-11,10},{w-11,h-11},{10,h-11}}};
    for (size_t i = 0; i < markers.size(); ++i)
        cv::circle(source, markers[i], 7, cv::Scalar(80+40*i), cv::FILLED);
    cv::Mat output;
    QVERIFY(ImageRectification::warp(source, full, output));
    QCOMPARE(output.size(), source.size());
    for (size_t i = 0; i < markers.size(); ++i) {
        const auto p = mapping.map(QPointF(markers[i].x, markers[i].y)).toPoint();
        QCOMPARE(output.at<uchar>(p.y(), p.x()), uchar(80+40*i));
    }
    QCOMPARE(uchar(0), output.at<uchar>(0, 0));

    // An already front-facing frame should not be zoomed or shifted.
    const auto aligned = ImageRectification::solve({{{40,50},{140,50},{140,150},{40,150}},
                                                     1., {w,h}, {w,h}, {}});
    QVERIFY(ImageRectification::warp(source, aligned, output));
    QCOMPARE(cv::norm(source, output, cv::NORM_INF), 0.);
}

void VisionPipelineTest::perspectiveRejectsHorizonAndPreservesLegacyCalibration()
{
    ImageRectification::Settings settings{{{44,20},{116,20},{98,60},{62,60}},
                                         1., {160,120}, {160,120}, {}};
    const auto invalid = ImageRectification::solve(settings);
    QVERIFY(!invalid.isValid());
    QVERIFY(invalid.error == ImageRectification::SolveError::UnboundedFrame);

    settings.framing = ImageRectification::Framing::LegacyZoom;
    QVERIFY(ImageRectification::solve(settings).isValid());
    settings.corners = {{50,35},{110,31},{115,84},{46,84}};
    const auto legacy = ImageRectification::solve(settings);
    QVERIFY(legacy.isValid());

    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    pipeline.setRectification(legacy);
    pipeline.configureWarpCrop(true, false);
    QVERIFY(pipeline.setProjectiveMapping(QTransform(), false, settings.inputSize));
    pipeline.setRectification(legacy);
    QVERIFY(pipeline.hasValidMapping());

    settings.framing = ImageRectification::Framing::FullFrame;
    const auto full = ImageRectification::solve(settings);
    QVERIFY(full.isValid());
    pipeline.setRectification(full);
    QVERIFY(!pipeline.hasValidMapping());
}

void VisionPipelineTest::perspectiveUsesUnwarpedFrameAndRejectsGeometryDrift()
{
    ImageProcessing processing;
    createPipeline(processing);
    ImagePipelineController pipeline(&processing);
    pipeline.setInputEpoch(5);
    const QPolygonF corners{{40,28},{121,30},{131,94},{28,94}};
    const auto transform = ImageRectification::solve({corners, 1.8, {160,120},{160,120}, {}});
    QVERIFY(transform.isValid());
    pipeline.setRectification(transform);
    pipeline.configureWarpCrop(true, false);

    QSignalSpy displayed(&pipeline, &ImagePipelineController::detectorImageReady);
    QSignalSpy rejected(&pipeline, &ImagePipelineController::previewFailed);
    QSignalSpy frames(&pipeline, &ImagePipelineController::frameFinished);
    VisionFrame image;
    image.frameId = 1;
    image.trackingId = -1;
    image.inputEpoch = 5;
    image.image = imageWithObject(76);
    pipeline.inputFrame(image);
    QTRY_COMPARE(frames.size(), 1);
    QCOMPARE(displayed.size(), 1);
    const auto snapshot = pipeline.perspectiveFrame();
    QCOMPARE(snapshot.rawSize, QSize(160,120));
    QCOMPARE(cv::norm(snapshot.image, image.image, cv::NORM_INF), 0.);
    const auto output = qvariant_cast<QPixmap>(displayed.first().at(0)).toImage();
    QCOMPARE(output.size(), QSize(160,120));
    cv::Mat preview;
    QVERIFY(ImageRectification::warp(image.image, transform, preview));
    QCOMPARE(output, ImageTool::cvMatToQPixmap(preview).toImage());

    image.frameId = 2;
    cv::resize(image.image, image.image, {180, 120});
    pipeline.inputFrame(image);
    QTRY_COMPARE(frames.size(), 2);
    QCOMPARE(displayed.size(), 1);
    QCOMPARE(rejected.size(), 1);
    QCOMPARE(pipeline.perspectiveFrame().rawSize, QSize(180,120));
}

namespace {
QImage beltFrame(int phase, const QList<QPoint>& centers = {}, int brightness = 0)
{
    QImage frame(216, 128, QImage::Format_RGB32);
    for (int y = 0; y < frame.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(frame.scanLine(y));
        for (int x = 0; x < frame.width(); ++x) {
            // A translated belt with a strong, periodic woven texture.
            int g = 70 + ((x + phase) % 12 < 6 ? 55 : 0) + ((y + phase) % 6 < 3 ? 12 : 0) + brightness;
            row[x] = qRgb(g, g, g);
        }
    }
    QPainter p(&frame);
    for (const QPoint& center : centers)
        p.fillRect(QRect(center - QPoint(10, 8), QSize(21, 17)), QColor(215, 45, 55));
    return frame;
}
void learnRunningBelt(ConveyorCaptureSelector& selector)
{
    QVERIFY(selector.setEmptyReference(beltFrame(0)));
    for (int i = 1; i < 8; ++i)
        QVERIFY(selector.addEmptyReferenceSample(beltFrame(i)));
}
}

void VisionPipelineTest::conveyorCollectorRejectsEmptyTextureAndResetGeometry()
{
    ConveyorCaptureSelector selector;
    learnRunningBelt(selector);
    for (int i = 0; i < 45; ++i) {
        const auto result = selector.observe(beltFrame(i, {}, i / 3));
        QVERIFY(result.selected.isNull());
        QCOMPARE(result.visibleObjects, 0);
    }
    const auto changed = selector.observe(beltFrame(2).scaled(120, 100));
    QVERIFY(changed.selected.isNull());
    QVERIFY(changed.geometryChanged);
    QVERIFY(!selector.hasReference());
}

void VisionPipelineTest::conveyorCollectorGroupsPartsAndSuppressesStoppedDuplicates()
{
    ConveyorCaptureSelector selector;
    learnRunningBelt(selector);
    int saves = 0, frame = 0;
    auto observe = [&](int x) {
        const auto result = selector.observe(beltFrame(++frame, {{x, 40}, {x + 6, 90}}));
        if (!result.selected.isNull()) {
            QCOMPARE(result.selected.size(), QSize(216, 128));
            ++saves;
        }
    };
    for (int x = 0; x <= 108; x += 9) observe(x);
    for (int n = 0; n < 60; ++n) observe(108);
    // A two-frame dropout is shorter than the track's reacquisition window.
    selector.observe(beltFrame(++frame)); selector.observe(beltFrame(++frame));
    for (int x = 108; x < 216; x += 9) observe(x);
    QCOMPARE(saves, 1);
}

void VisionPipelineTest::conveyorCollectorSelectsClearInteriorView()
{
    ConveyorCaptureSelector selector;
    QImage empty(216, 128, QImage::Format_RGB32);
    empty.fill(QColor(85, 85, 85));
    QVERIFY(selector.setEmptyReference(empty));
    QImage selected;
    int saves = 0;
    for (int x = -6; x <= 230; x += 6) {
        QImage image = empty.copy();
        const bool blurred = x > 88 && x < 134;
        if (blurred) {
            // Feather all edges to simulate motion blur/defocus near the center.
            for (int yy = -12; yy <= 12; ++yy)
                for (int xx = -19; xx <= 19; ++xx) {
                    const int depth = std::min(12 - std::abs(yy), 19 - std::abs(xx));
                    const int v = 85 + std::min(120, depth * 10);
                    image.setPixelColor(x + xx, 60 + yy, QColor(v, v, v));
                }
        } else {
            QPainter p(&image);
            p.fillRect(QRect(x - 14, 50, 29, 21), QColor(205, 205, 205));
        }
        const auto r = selector.observe(image);
        if (!r.selected.isNull()) { ++saves; selected = r.selected; }
    }
    QCOMPARE(saves, 1);
    int left = -1, right = -1;
    for (int x = 0; x < selected.width(); ++x) {
        if (selected.pixelColor(x, 60).red() == 205) {
            if (left < 0) left = x;
            right = x;
        }
    }
    QCOMPARE(right - left + 1, 29);  // A sharp candidate won over the blurred center.
    QVERIFY(left > 40 && right < 175);
}

void VisionPipelineTest::conveyorCollectorSeparatesConsecutiveSimilarParts()
{
    ConveyorCaptureSelector selector;
    learnRunningBelt(selector);
    int saves = 0;
    for (int t = 0; t < 50; ++t) {
        QList<QPoint> centers;
        for (int id = 0; id < 3; ++id) {
            const int x = t * 14 - id * 188;
            if (x >= -10 && x < 226) centers.push_back({x, 65});
        }
        if (!selector.observe(beltFrame(t, centers)).selected.isNull()) ++saves;
    }
    QCOMPARE(saves, 3); // Each arrives while the previous part is still in view.
}

void VisionPipelineTest::conveyorCollectorSkipsOnlyNearIdenticalViews()
{
    ConveyorCaptureSelector selector;
    QImage belt(220, 124, QImage::Format_RGB32);
    belt.fill(QColor(90, 90, 90));
    QVERIFY(selector.setEmptyReference(belt));
    selector.setSkipSimilarViews(true);
    int selected = 0, skipped = 0;
    auto pass = [&](bool reversed, int y, QColor body, int noise, bool changeContext) {
        for (int x = -10; x <= 244; x += 7) {
            QImage image = belt.copy();
            if (x > -10 && x < 234) {
                QPainter p(&image);
                if (changeContext) p.fillRect(QRect(0, 0, 75, 36), QColor(170, 168, 169));
                p.fillRect(x - 18, y - 10, 37, 21, body.lighter(100 + noise));
                p.fillRect(x + (reversed ? -14 : 10), y - 3, 5, 7, QColor(30, 35, 220));
            }
            const auto r = selector.observe(image);
            selected += !r.selected.isNull();
            skipped += r.similarSkipped;
        }
        for (int i = 0; i < 5; ++i) selector.observe(belt);
    };
    const QColor part(203, 79, 39);
    pass(false, 63, part, 0, false);
    pass(false, 63, part, 2, false);
    QCOMPARE(selected, 1);
    QCOMPARE(skipped, 1);
    pass(true, 63, part, 0, false);
    QCOMPARE(selected, 2);
    pass(false, 85, part, 0, false);
    QCOMPARE(selected, 3);
    pass(false, 63, QColor(140, 140, 26), 0, false);
    QCOMPARE(selected, 4);
    pass(false, 63, part, 0, true);
    QCOMPARE(selected, 5);
    selector.clearTracks();
    pass(false, 63, part, 0, false);
    QCOMPARE(selected, 6);
}

QTEST_MAIN(VisionPipelineTest)
#include "tst_vision_pipeline.moc"
