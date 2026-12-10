#include "ImagePipelineController.h"
#include "DetectorMapping.h"
#include "ImageProcessing.h"
#include "SocketConnectionManager.h"
#include "TaskNode.h"

#include <QRegularExpression>
#include <QFutureWatcher>
#include <QPointer>
#include <QPainter>
#include <QtConcurrentRun>
#include <algorithm>
#include <utility>

namespace {
void enqueueFrame(TaskNode* node, VisionFrame frame)
{
    if (node)
        QMetaObject::invokeMethod(node, [node, frame = std::move(frame)]() mutable {
            node->InputFrame(std::move(frame));
        }, Qt::QueuedConnection);
}

int typeId(const QString& type)
{
    bool ok = false;
    const int index = type.trimmed().toInt(&ok);
    if (ok)
        return index;
    const auto match = QRegularExpression(QStringLiteral("(\\d+)\\s*$")).match(type);
    return match.hasMatch() ? match.captured(1).toInt() : 0;
}
}

ImagePipelineController::ImagePipelineController(ImageProcessing* processing, QObject* parent)
    : QObject(parent), m_processing(processing)
{
    if (!m_processing)
        return;

    qRegisterMetaType<QMatrix>("QMatrix");
    qRegisterMetaType<VisionFrame>("VisionFrame");
    qRegisterMetaType<VisionDetections>("VisionDetections");

    m_resizeImageNode = node("ResizeImageNode");
    m_warpImageNode = node("WarpImageNode");
    m_cropImageNode = node("CropImageNode");
    m_colorFilterNode = node("ColorFilterNode");
    m_getObjectsNode = node("GetObjectsNode");
    m_findCirclesNode = node("FindCirclesNode");
    m_mappingMatrixNode = node("MappingMatrixNode");
    m_getImageNode = node("GetImageNode");

    configureWarpCrop(false, false);
    configureAutoResize(false);
    connectPipeline();

    m_frameTimeout.setSingleShot(true);
    m_frameTimeout.setInterval(4000);
    connect(&m_frameTimeout, &QTimer::timeout, this, [this]() {
        if (m_frameInFlight) {
            rejectFrame(m_activeFrame, tr("Vision pipeline timed out"));
            finishActiveFrame();
        }
    });
}

TaskNode* ImagePipelineController::node(const QString& name) const
{
    return m_processing ? m_processing->GetNode(name) : nullptr;
}

void ImagePipelineController::connectPipeline()
{
    const QList<TaskNode*> nodes{m_getImageNode, m_resizeImageNode, m_warpImageNode,
        m_cropImageNode, m_colorFilterNode, m_getObjectsNode, m_findCirclesNode};
    if (nodes.contains(nullptr))
        return;

    // Value-only legacy signals are not permitted to advance a frame job.
    for (auto* receiver : nodes) {
        receiver->ClearInputConnections();
        connect(receiver, &TaskNode::FrameStageFailed, this,
                [this](const VisionFrame& frame, const QString& reason) {
            if (!isActive(frame))
                return;
            rejectFrame(frame, reason);
            finishActiveFrame();
        });
    }
    auto* perspective = node("GetPerspectiveNode");
    auto* warp = m_warpImageNode;
    if (perspective)
        connect(perspective, qOverload<cv::Mat>(&TaskNode::HadOutput), warp, &TaskNode::Input2,
                Qt::QueuedConnection);

    connect(m_getImageNode, &TaskNode::FrameImage, this, [this](VisionFrame frame) {
        if (isActive(frame))
            enqueueFrame(m_resizeImageNode, std::move(frame));
    });
    const QPointer<TaskNode> guardedWarp(warp);
    connect(m_resizeImageNode, &TaskNode::FrameImage, this, [this, perspective, guardedWarp](VisionFrame frame) {
        if (!isActive(frame))
            return;
        const QSize rawSize(m_frameSnapshot.width, m_frameSnapshot.height);
        m_perspectiveFrame = {frame.image, rawSize, m_intrinsicCalibration.calibratedAt};
        emit perspectiveFrameReady();
        if (!isActive(frame))
            return;
        if (m_warpEnabled && m_rectification.isValid()) {
            const auto settings = m_rectification.settings;
            if (QSize(frame.image.cols, frame.image.rows) != settings.inputSize ||
                settings.rawSize != rawSize || settings.lensRevision != m_perspectiveFrame.lensRevision) {
                rejectFrame(frame, tr("Image geometry changed. Reapply or turn off Perspective."));
                finishActiveFrame();
                return;
            }
            const auto rectification = m_rectification;
            if (auto* worker = guardedWarp.data())
                QMetaObject::invokeMethod(worker, [worker, rectification, frame = std::move(frame)]() mutable {
                    cv::Mat result;
                    if (ImageRectification::warp(frame.image, rectification, result)) {
                        frame.image = std::move(result);
                        emit worker->FrameImage(std::move(frame));
                    } else {
                        emit worker->FrameStageFailed(std::move(frame), tr("Perspective correction failed"));
                    }
                }, Qt::QueuedConnection);
            return;
        }
        // Order each frame after any queued update to the perspective matrix.
        if (perspective)
            QMetaObject::invokeMethod(perspective, [guardedWarp, frame = std::move(frame)]() mutable {
                enqueueFrame(guardedWarp.data(), std::move(frame));
            }, Qt::QueuedConnection);
        else
            enqueueFrame(guardedWarp.data(), std::move(frame));
    });
    connect(warp, &TaskNode::FrameImage, this, [this](VisionFrame frame) {
        if (isActive(frame))
            enqueueFrame(m_cropImageNode, std::move(frame));
    });
    connect(m_cropImageNode, &TaskNode::FrameImage, this, &ImagePipelineController::acceptProcessedImage);
    connect(m_colorFilterNode, &TaskNode::FrameImage, this, [this](VisionFrame frame) {
        if (isActive(frame))
            enqueueFrame(m_algorithmName == "Find Circles" ? m_findCirclesNode : m_getObjectsNode,
                         std::move(frame));
    });
    connect(m_getObjectsNode, &TaskNode::FrameObjects, this, &ImagePipelineController::acceptLocalObjects);
    connect(m_findCirclesNode, &TaskNode::FrameObjects, this, &ImagePipelineController::acceptLocalObjects);
    if (m_mappingMatrixNode)
        connect(m_mappingMatrixNode, qOverload<QMatrix>(&TaskNode::HadOutput),
                this, &ImagePipelineController::inputMappingMatrix);
}

QPolygonF ImagePipelineController::pickRoiPixels(QRectF bounds) const
{
    if (!bounds.isValid() || !m_mappingValid) return {};
    bool ok = false;
    const auto inverse = m_pickTransform.inverted(&ok);
    if (!ok) return {};
    QPolygonF pixels;
    double firstDivisor = 0;
    for (auto p : {bounds.topLeft(), bounds.topRight(), bounds.bottomRight(), bounds.bottomLeft()}) {
        const double divisor = inverse.m13()*p.x() + inverse.m23()*p.y() + inverse.m33();
        if (pixels.isEmpty()) firstDivisor = divisor;
        if (!std::isfinite(divisor) || firstDivisor * divisor <= 0) return {};
        auto pixel = inverse.map(p);
        if (!std::isfinite(pixel.x()) || !std::isfinite(pixel.y()) ||
            std::abs(pixel.x()) > 1e6 || std::abs(pixel.y()) > 1e6) return {};
        if (m_mappingNegativeY) pixel.setY(-pixel.y());
        pixels << pixel;
    }
    return pixels;
}

void ImagePipelineController::configureTools(QVector<DetectorTools::Tool> tools, QRectF pickRoi)
{
    m_tools = std::move(tools);
    m_pickRoi = pickRoi;
    m_toolIssue.clear();
    resetFrameJobs(tr("Detector tools changed"));
}

bool ImagePipelineController::prepareDetectionRequest(quint64 requestId)
{
    if (!requestId || m_waitingDetectionRequests.size() >= m_maxPendingFrames) return false;
    m_waitingDetectionRequests.insert(requestId, m_revision);
    QTimer::singleShot(6500, this, [this, requestId] {
        failDetectionRequest(requestId, tr("No detector frame received"));
    });
    return true;
}

void ImagePipelineController::failDetectionRequest(quint64 requestId, const QString& reason)
{
    if (m_waitingDetectionRequests.remove(requestId))
        emit detectionListReady(requestId, 0, {{"Error", reason}});
}

void ImagePipelineController::configureWarpCrop(bool warpEnabled, bool cropEnabled)
{
    setPassThrough(m_warpImageNode, !warpEnabled);
    setPassThrough(m_cropImageNode, !cropEnabled);
    if (m_warpEnabled == warpEnabled && m_cropEnabled == cropEnabled)
        return;
    m_warpEnabled = warpEnabled;
    m_cropEnabled = cropEnabled;
    invalidateMapping(tr("Warp/crop configuration changed"));
}

void ImagePipelineController::setRectification(const ImageRectification::Transform& transform)
{
    if (m_rectification.isValid() == transform.isValid() &&
        m_rectification.settings.corners == transform.settings.corners &&
        m_rectification.settings.aspect == transform.settings.aspect &&
        m_rectification.settings.inputSize == transform.settings.inputSize &&
        m_rectification.settings.rawSize == transform.settings.rawSize &&
        m_rectification.settings.lensRevision == transform.settings.lensRevision &&
        m_rectification.settings.framing == transform.settings.framing)
        return;
    m_rectification = transform;
    if (m_warpEnabled)
        invalidateMapping(tr("Perspective changed. Recalibrate the detector input."));
}

void ImagePipelineController::configureAutoResize(bool enabled)
{
    setPassThrough(m_resizeImageNode, !enabled);
    if (m_resizeEnabled != enabled) {
        m_resizeEnabled = enabled;
        m_perspectiveFrame = {};
        invalidateMapping(tr("Resize configuration changed"));
    }
}

void ImagePipelineController::setYoloPickRules(const QJsonObject& rules)
{
    if (m_yoloPickRules == rules)
        return;
    m_yoloPickRules = rules;
    resetFrameJobs(tr("Pick rules changed"));
}

void ImagePipelineController::configureAlgorithm(const QString& name, SocketConnectionManager* manager)
{
    if (name != m_algorithmName) {
        resetFrameJobs(tr("Detector algorithm changed"));
        m_toolIssue.clear();
    }
    m_algorithmName = name;
    disconnect(m_externalDetections);
    disconnect(m_externalFailure);
    disconnect(m_externalStatus);
    if (usesExternalVision(name) && manager) {
        m_externalDetections = connect(manager, &SocketConnectionManager::externalDetectionsReceived,
                                       this, &ImagePipelineController::inputExternalDetections);
        m_externalFailure = connect(manager, &SocketConnectionManager::externalVisionFrameFailed,
                                    this, &ImagePipelineController::inputExternalFailure);
        m_externalStatus = connect(manager, &SocketConnectionManager::externalVisionStatusChanged,
                                   this, &ImagePipelineController::inputExternalStatus);
    }
}

void ImagePipelineController::inputResize(cv::Size size)
{
    if (m_resizeTargetSet && size == m_resizeTarget)
        return;
    m_resizeTarget = size;
    m_resizeTargetSet = true;
    if (m_resizeImageNode)
        QMetaObject::invokeMethod(m_resizeImageNode, [node = m_resizeImageNode, size] {
            node->Input(size);
        }, Qt::QueuedConnection);
    if (m_resizeEnabled) {
        m_perspectiveFrame = {};
        invalidateMapping(tr("Image resize changed"));
    }
}

void ImagePipelineController::inputCropArea(QRectF rect)
{
    if (m_cropRect == rect)
        return;
    m_cropRect = rect;
    if (m_cropImageNode)
        QMetaObject::invokeMethod(m_cropImageNode, [node = m_cropImageNode, rect] {
            node->Input(rect);
        }, Qt::QueuedConnection);
    if (m_cropEnabled)
        invalidateMapping(tr("Crop area changed"));
}

void ImagePipelineController::inputPerspectiveQuadrangle(QPolygonF quad)
{
    if (m_perspectiveQuad == quad)
        return;
    m_perspectiveQuad = quad;
    if (auto* perspective = node("GetPerspectiveNode"))
        QMetaObject::invokeMethod(perspective, [perspective, quad] { perspective->Input(quad); },
                                  Qt::QueuedConnection);
    if (m_warpEnabled && !m_rectification.isValid())
        invalidateMapping(tr("Perspective transform changed"));
}

void ImagePipelineController::inputMappingPolygon(QPolygonF poly)
{
    if (m_mappingMatrixNode)
        QMetaObject::invokeMethod(m_mappingMatrixNode, [node = m_mappingMatrixNode, poly] {
            node->Input(poly);
        }, Qt::QueuedConnection);
}

void ImagePipelineController::inputMappingMatrix(QMatrix matrix)
{
    const QTransform transform(matrix);
    if (!transform.isAffine() || CellCalibration::footprint(transform, QSize(2, 2), true).isEmpty()) {
        invalidateMapping(tr("Mapping matrix is singular or contains invalid values"));
        return;
    }
    resetFrameJobs(tr("Camera mapping changed"));
    m_latestMappingMatrix = matrix;
    m_pickTransform = transform;
    m_mappingNegativeY = true;
    m_mappingValid = true;
    m_mappingInvalidReason.clear();
    emit mappingMatrixUpdated(matrix);
    emit mappingValidityChanged(true, {});
}

bool ImagePipelineController::setProjectiveMapping(const QTransform& matrix, bool negativeY, QSize imageSize)
{
    if (CellCalibration::footprint(matrix, imageSize, negativeY).isEmpty())
        return false;
    resetFrameJobs(tr("Camera mapping changed"));
    m_pickTransform = matrix;
    m_mappingNegativeY = negativeY;
    m_mappingValid = true;
    m_mappingInvalidReason.clear();
    emit mappingValidityChanged(true, {});
    return true;
}

bool ImagePipelineController::mapImagePoint(QPointF pixel, QPointF& result) const
{
    if (!m_mappingValid)
        return false;
    ObjectInfo point;
    point.center = QVector3D(pixel.x(), pixel.y(), 0);
    if (!DetectorMapping::map(m_pickTransform, m_mappingNegativeY, point))
        return false;
    result = QPointF(point.center.x(), point.center.y());
    return true;
}

void ImagePipelineController::invalidateMapping(QString reason)
{
    m_mappingValid = false;
    m_mappingInvalidReason = reason.isEmpty() ? tr("Camera mapping is invalid") : reason;
    resetFrameJobs(m_mappingInvalidReason);
    emit mappingValidityChanged(false, m_mappingInvalidReason);
}

void ImagePipelineController::resetFrameJobs(QString reason)
{
    ++m_revision;
    const auto waiting = std::exchange(m_waitingDetectionRequests, QHash<quint64, quint64>());
    for (auto it = waiting.cbegin(); it != waiting.cend(); ++it)
        emit detectionListReady(it.key(), 0, {{"Error", reason}});
    m_processedDetectorImage = {};
    while (!m_pendingFrames.isEmpty()) {
        auto frame = m_pendingFrames.dequeue();
        rejectFrame(frame, reason);
        emit frameFinished(std::move(frame));
    }
    if (m_frameInFlight) {
        rejectFrame(m_activeFrame, reason);
        finishActiveFrame();
    }
    emit detectorOverlayReady({});
    emit detectorViewInvalidated();
}

void ImagePipelineController::cancelPreview()
{
    if (m_frameInFlight && !m_activeFrame.feedsTracking() && m_activeFrame.periodicGeneration) {
        m_processedDetectorImage = {};
        finishActiveFrame();
    }
}

void ImagePipelineController::updateFrameSize(cv::Mat mat)
{
    m_frameSnapshot.width = mat.cols;
    m_frameSnapshot.height = mat.rows;
    emit frameSizeUpdated(mat.cols, mat.rows);
}

void ImagePipelineController::requestFrameSize()
{
    emit frameSizeUpdated(m_frameSnapshot.width, m_frameSnapshot.height);
}

void ImagePipelineController::requestColorFilterInput()
{
    if (m_colorFilterNode)
        emit colorFilterInputReady(m_colorFilterNode->GetInputImage());
}

void ImagePipelineController::inputImage(cv::Mat mat)
{
    // Legacy image display never feeds live tracking.
    if (!mat.empty()) {
        updateFrameSize(mat);
        const QPixmap image = ImageTool::cvMatToQPixmap(mat);
        emit detectorImageReady(image);
        emit detectorViewReady({image, {}, {}});
    }
}

void ImagePipelineController::inputFrame(VisionFrame frame)
{
    auto reject = [&](const QString& reason) {
        rejectFrame(frame, reason);
        emit frameFinished(frame);
    };
    if (frame.isDetectionRequest() && m_waitingDetectionRequests.take(frame.requestId) != m_revision) {
        reject(tr("Detector setup changed or the request expired"));
        return;
    }
    if (frame.inputEpoch != m_inputEpoch) {
        reject(tr("Camera input changed"));
        return;
    }
    if (!frame.isValid() || !m_getImageNode) {
        reject(tr("Invalid or empty camera frame"));
        return;
    }
    if ((m_frameInFlight || !m_pendingFrames.isEmpty()) && frame.requestId == 0) {
        reject(tr("Periodic frame dropped by vision backpressure"));
        return;
    }
    if (m_pendingFrames.size() >= m_maxPendingFrames) {
        reject(tr("Vision request queue is full"));
        return;
    }

    frame.detectorRevision = m_revision;
    m_pendingFrames.enqueue(std::move(frame));
    startNextFrame();
}

void ImagePipelineController::setInputEpoch(quint64 epoch)
{
    m_inputEpoch = epoch;
    m_frameSnapshot = FrameSnapshot();
    m_perspectiveFrame = {};
    resetFrameJobs(tr("Camera input changed"));
}

void ImagePipelineController::setIntrinsicCalibration(CameraCalibration::Profile profile)
{
    if (profile.isValid) {
        m_intrinsicCalibration = std::move(profile);
        m_perspectiveFrame = {};
        invalidateMapping(tr("Lens calibration changed. Recalibrate the detector input."));
    }
}

void ImagePipelineController::clearIntrinsicCalibration()
{
    if (m_intrinsicCalibration.isValid) {
        m_intrinsicCalibration = CameraCalibration::Profile();
        m_perspectiveFrame = {};
        invalidateMapping(tr("Lens calibration disabled. Recalibrate the detector input."));
    }
}

void ImagePipelineController::inputColorFilterValues(QList<int> values)
{
    resetFrameJobs(tr("Color filter changed"));
    if (m_colorFilterNode)
        QMetaObject::invokeMethod(m_colorFilterNode, [node = m_colorFilterNode, values] {
            node->Input(values);
        }, Qt::QueuedConnection);
}

void ImagePipelineController::configureColorFilter(QList<int> values, bool inverted, int blur,
                                                   ColorMask::ObjectSize size)
{
    resetFrameJobs(tr("Object filter changed"));
    if (m_colorFilterNode)
        QMetaObject::invokeMethod(m_colorFilterNode,
            [node = m_colorFilterNode, values = std::move(values), inverted, blur, size]() mutable {
                node->SetColorFilter(std::move(values), inverted, blur, size);
            }, Qt::QueuedConnection);
    for (auto* node : {m_getObjectsNode, m_findCirclesNode})
        if (node)
            QMetaObject::invokeMethod(node, [node, size] { node->SetSampledObjectSize(size); },
                                      Qt::QueuedConnection);
}

void ImagePipelineController::inputColorFilterBlur(int blur)
{
    resetFrameJobs(tr("Color filter changed"));
    if (m_colorFilterNode)
        QMetaObject::invokeMethod(m_colorFilterNode, [node = m_colorFilterNode, blur] {
            node->Input(blur);
        }, Qt::QueuedConnection);
}

void ImagePipelineController::inputColorFilterInvert(bool inverted)
{
    resetFrameJobs(tr("Color filter changed"));
    if (m_colorFilterNode)
        QMetaObject::invokeMethod(m_colorFilterNode, [node = m_colorFilterNode, inverted] {
            node->Input(inverted);
        }, Qt::QueuedConnection);
}

void ImagePipelineController::inputVisibleObjects(QVector<Object> objects)
{
    // Uncorrelated legacy image detections may update a preview, not tracking.
    if (usesExternalVision(m_algorithmName) && !m_frameInFlight) {
        QList<QPolygonF> overlay;
        for (auto& object : objects)
            overlay.append(object.ToPolygon());
        emit detectorOverlayReady(overlay);
        emit legacyDetectorOverlayReady(overlay);
    }
}

void ImagePipelineController::inputObjectFilter(Object filter)
{
    resetFrameJobs(tr("Object filter changed"));
    if (m_getObjectsNode)
        QMetaObject::invokeMethod(m_getObjectsNode, [node = m_getObjectsNode, filter] {
            node->Input(filter);
        }, Qt::QueuedConnection);
}

void ImagePipelineController::inputCircleParameters(int edge, int center, int minRadius, int maxRadius)
{
    resetFrameJobs(tr("Circle settings changed"));
    if (m_findCirclesNode)
        QMetaObject::invokeMethod(m_findCirclesNode, [node = m_findCirclesNode, edge, center, minRadius, maxRadius] {
            node->Input(edge, center, minRadius, maxRadius);
        }, Qt::QueuedConnection);
}

void ImagePipelineController::setPassThrough(TaskNode* node, bool passThrough)
{
    if (node)
        QMetaObject::invokeMethod(node, [node, passThrough] { node->SetPassThrough(passThrough); },
                                  Qt::QueuedConnection);
}

void ImagePipelineController::startNextFrame()
{
    if (m_frameInFlight || m_pendingFrames.isEmpty())
        return;
    auto frame = m_pendingFrames.dequeue();
    m_activeFrame = frame;
    m_activeFrame.image.release();
    m_frameInFlight = true;
    m_frameTimeout.start();
    updateFrameSize(frame.image);
    if (!isActive(frame))
        return;
    // Lens correction runs off the UI thread and uses the snapshot belonging to this frame.
    const auto calibration = m_intrinsicCalibration;
    auto* input = m_getImageNode;
    QMetaObject::invokeMethod(input, [input, calibration, frame = std::move(frame)]() mutable {
        if (calibration.isValid) {
            cv::Mat corrected;
            QString error;
            if (!CameraCalibration::undistort(calibration, frame.image, corrected, &error)) {
                emit input->FrameStageFailed(frame, error);
                return;
            }
            frame.image = std::move(corrected);
        }
        input->InputFrame(std::move(frame));
    }, Qt::QueuedConnection);
}

bool ImagePipelineController::isActive(const VisionFrame& frame) const
{
    return m_frameInFlight && m_activeFrame.sameJob(frame) &&
           frame.inputEpoch == m_inputEpoch && frame.detectorRevision == m_revision;
}

void ImagePipelineController::rejectFrame(const VisionFrame& frame, const QString& reason)
{
    if (frame.isCalibrationSnapshot())
        emit calibrationImageFailed(frame.requestId, reason);
    else if (frame.isDetectionRequest())
        emit detectionListReady(frame.requestId, 0, {{QStringLiteral("Error"), reason}});
    else if (frame.feedsTracking())
        emit frameRejected(frame.trackingId, frame.frameId, frame.requestId, reason);
    else if (isActive(frame))
        emit previewFailed(reason);
}

void ImagePipelineController::finishActiveFrame()
{
    auto frame = std::exchange(m_activeFrame, VisionFrame{});
    auto display = std::exchange(m_processedDetectorImage, QPixmap{});
    m_frameTimeout.stop();
    m_frameInFlight = false;
    if (std::exchange(m_awaitingExternal, false))
        emit externalFrameFinished(frame.frameId, frame.requestId, frame.trackingId);
    if (!display.isNull())
        emit detectorViewReady({std::move(display), {}, {}});
    emit frameFinished(frame);
    QTimer::singleShot(0, this, &ImagePipelineController::startNextFrame);
}

void ImagePipelineController::acceptProcessedImage(VisionFrame frame)
{
    if (!isActive(frame))
        return;
    const QPixmap image = ImageTool::cvMatToQPixmap(frame.image);
    if (image.isNull()) {
        rejectFrame(frame, tr("Unsupported camera image format"));
        finishActiveFrame();
        return;
    }
    if (frame.isCalibrationSnapshot()) {
        // Calibration uses detector image geometry, but must not run the
        // detector, send this frame to an external client, or update tracking.
        emit calibrationImageReady(frame.requestId, image);
        if (isActive(frame))
            finishActiveFrame();
        return;
    }
    emit detectorOverlayReady({});
    emit detectorImageReady(image);
    // Display listeners may invalidate calibration when the processed size changes.
    if (!isActive(frame))
        return;
    m_processedDetectorImage = image;
    if (usesExternalVision(m_algorithmName)) {
        m_awaitingExternal = true;
        emit externalFrameReady(frame, m_algorithmName == "YOLO" ? m_yoloConfidencePercent : -1, m_yoloPickRules);
    } else if (m_algorithmName == QLatin1String(DetectorTools::Mode)) {
        if (!frame.feedsTracking() && !frame.isDetectionRequest() &&
            std::none_of(m_tools.cbegin(), m_tools.cend(), [](const auto& tool) { return tool.enabled; })) {
            // An unconfigured profile can still show a live camera image.
            finishActiveFrame();
            return;
        }
        if (m_toolsInFlight) {
            rejectFrame(frame, tr("Detector tools are still processing the previous frame"));
            finishActiveFrame();
            return;
        }
        const auto region = pickRoiPixels(m_pickRoi);
        if (!m_pickRoi.isNull()) {
            if (region.isEmpty()) {
                rejectFrame(frame, tr("Calibrate XY to enable the pick ROI"));
                finishActiveFrame();
                return;
            }
            QPainter painter(&m_processedDetectorImage);
            painter.setPen(QPen(QColor("#23c9c0"), 2, Qt::DashLine));
            painter.drawPolygon(region);
        }
        m_toolsInFlight = true;
        auto* worker = new QFutureWatcher<DetectorTools::Result>(this);
        connect(worker, &QFutureWatcherBase::finished, this, [this, worker, frame] {
            m_toolsInFlight = false;
            worker->deleteLater();
            if (!isActive(frame)) return;
            auto result = worker->result();
            m_toolIssue = result.error;
            if (!result.error.isEmpty()) {
                // A tool that does not fit the image is a Parts problem, not a camera
                // fault: the preview keeps showing the image and the issue is read
                // through detectorToolIssue().
                if (frame.isDetectionRequest() || frame.feedsTracking())
                    rejectFrame(frame, result.error);
                finishActiveFrame();
                return;
            }
            VisionDetections detections;
            detections.frameId = frame.frameId;
            detections.requestId = frame.requestId;
            detections.trackingId = frame.trackingId;
            detections.coordinateSpace = QStringLiteral("image");
            detections.objects = std::move(result.objects);
            completeDetections(std::move(detections), std::move(result.outlines));
        });
        worker->setFuture(QtConcurrent::run([image = frame.image, tools = m_tools, region] {
            return DetectorTools::run(image, tools, region);
        }));
    } else {
        enqueueFrame(m_colorFilterNode, std::move(frame));
    }
}

void ImagePipelineController::acceptLocalObjects(VisionFrame frame, QVector<Object> objects,
                                                 QList<QPolygonF> overlay)
{
    if (!isActive(frame) || m_awaitingExternal || usesExternalVision(m_algorithmName))
        return;
    emit detectorOverlayReady(overlay);
    VisionDetections result;
    result.frameId = frame.frameId;
    result.requestId = frame.requestId;
    result.trackingId = frame.trackingId;
    result.coordinateSpace = QStringLiteral("image");
    result.objects.reserve(objects.size());
    for (const auto& object : objects) {
        result.objects.append(ObjectInfo(-1, typeId(object.Type),
            QVector3D(object.X.Image, object.Y.Image, 0),
            object.Width.Image, object.Length.Image, object.Angle.Image));
        result.objects.last().angleKnown = m_algorithmName != QStringLiteral("Find Circles");
    }
    completeDetections(std::move(result), std::move(overlay));
}

void ImagePipelineController::inputExternalDetections(VisionDetections detections)
{
    if (!m_awaitingExternal || !isActive(m_activeFrame))
        return;
    if (detections.frameId != m_activeFrame.frameId ||
        detections.requestId != m_activeFrame.requestId || detections.trackingId != m_activeFrame.trackingId) {
        emit externalResponseIgnored(detections.frameId, detections.requestId, detections.trackingId,
                                     tr("External detector response does not match the active frame"));
        return;
    }
    QList<QPolygonF> overlay;
    QList<DetectionBoxOverlay> labels;
    if (detections.coordinateSpace.trimmed().toLower() == "image") {
        const auto appendBox = [&](const ObjectInfo& object, bool rejected) {
            QPolygonF outline = object.imageCorners;
            if (outline.isEmpty()) {
                cv::Point2f corners[4];
                cv::RotatedRect(cv::Point2f(object.center.x(), object.center.y()),
                                cv::Size2f(float(object.height), float(object.width)),
                                float(object.angleDirected ? 0.0 : object.angle)).points(corners);
                for (auto corner : corners)
                    outline << QPointF(corner.x, corner.y);
            }
            if (!rejected)
                overlay.append(outline);
            if (m_algorithmName == "YOLO")
                labels.append({outline, object.label.isEmpty() ? tr("Class %1").arg(object.type)
                                                               : object.label,
                               object.confidence, rejected, object.angleDirected, object.imageHeading,
                               rejected ? std::nullopt : std::optional<QPointF>(object.center.toPointF()),
                               object.rejectionReason});
        };
        for (const auto& object : detections.objects)
            appendBox(object, false);
        for (const auto& object : detections.previewRejected)
            appendBox(object, true);
        emit detectorOverlayReady(overlay);
    }
    detections.previewRejected.clear();
    completeDetections(std::move(detections), std::move(overlay), std::move(labels));
}

void ImagePipelineController::completeDetections(VisionDetections detections, QList<QPolygonF> outlines,
                            QList<DetectionBoxOverlay> boxLabels)
{
    const auto frame = m_activeFrame;
    // The operator sees a frame and its image-space observations together.
    // The tracking route below owns the conversion to conveyor coordinates.
    emit detectorViewReady({std::exchange(m_processedDetectorImage, QPixmap{}),
                            detections, std::move(outlines), std::move(boxLabels)});
    if (!isActive(frame))
        return;
    if (frame.isDetectionRequest()) {
        const auto space = detections.coordinateSpace.trimmed().toLower();
        // The legacy external "conveyor" route has tracking semantics, not a
        // calibrated robot XY frame. For lists require image observations.
        if (space != "image" || !m_mappingValid) {
            rejectFrame(frame, space == "image" ? m_mappingInvalidReason :
                        tr("Detection lists require image-space results for calibrated XY mapping"));
            finishActiveFrame();
            return;
        }
        QVariantMap list;
        int count = 0, ambiguous = 0;
        for (auto object : detections.objects) {
            if (object.type < 0) { ++ambiguous; continue; }
            const QPointF pixel(object.center.x(), object.center.y());
            if (!DetectorMapping::map(m_pickTransform, m_mappingNegativeY, object)) {
                rejectFrame(frame, tr("Detection is outside the valid calibration plane"));
                finishActiveFrame();
                return;
            }
            const QString key = QString::number(count++) + '.';
            list.insert(key + "X", object.center.x());
            list.insert(key + "Y", object.center.y());
            list.insert(key + "U", pixel.x());
            list.insert(key + "V", pixel.y());
            list.insert(key + "W", object.width);
            list.insert(key + "L", object.height);
            list.insert(key + "Type", object.type);
            list.insert(key + "Label", object.label.isNull() ? QStringLiteral("") : object.label);
            list.insert(key + "AngleKnown", object.angleKnown);
            list.insert(key + "AngleDirected", object.angleDirected);
            if (object.angleKnown) list.insert(key + "A", object.angle);
            list.insert(key + "Ignored", false);
        }
        const bool hasRoi = m_algorithmName == QLatin1String(DetectorTools::Mode) && m_pickRoi.isValid();
        list.insert("PickRoi", hasRoi);
        if (hasRoi) {
            list.insert("MinX", m_pickRoi.left()); list.insert("MaxX", m_pickRoi.right());
            list.insert("MinY", m_pickRoi.top()); list.insert("MaxY", m_pickRoi.bottom());
        }
        list.insert("Count", count);
        list.insert("Ambiguous", ambiguous);
        list.insert("Frame", QStringLiteral("CalibratedXY"));
        list.insert("CaptureNs", QVariant::fromValue(frame.capturedAtMonotonicNs));
        list.insert("Revision", QVariant::fromValue(frame.detectorRevision));
        list.insert("TestMedia", frame.source == "Images" || frame.source == "Video");
        emit detectionListReady(frame.requestId, frame.frameId, list);
    } else if (frame.feedsTracking()) {
        if (m_algorithmName == QLatin1String(DetectorTools::Mode))
            detections.objects.erase(std::remove_if(detections.objects.begin(), detections.objects.end(),
                [](const ObjectInfo& object) { return object.type < 0; }), detections.objects.end());
        const auto space = detections.coordinateSpace.trimmed().toLower();
        if (space == "image") {
            if (!m_mappingValid) {
                rejectFrame(m_activeFrame, m_mappingInvalidReason);
                finishActiveFrame();
                return;
            }
            for (auto& object : detections.objects) {
                if (!DetectorMapping::map(m_pickTransform, m_mappingNegativeY, object)) {
                    rejectFrame(m_activeFrame, tr("Detection is outside the valid calibration plane"));
                    finishActiveFrame();
                    return;
                }
            }
        } else if (space != "conveyor" && space != "world") {
            rejectFrame(m_activeFrame, tr("Unsupported detector coordinate space"));
            finishActiveFrame();
            return;
        }
        detections.capturedAtMonotonicNs = frame.capturedAtMonotonicNs;
        detections.inputEpoch = frame.inputEpoch;
        detections.detectorRevision = frame.detectorRevision;
        detections.coordinateSpace = QStringLiteral("conveyor");
        emit detectionsReady(std::move(detections));
    }
    finishActiveFrame();
}

void ImagePipelineController::inputExternalFailure(int trackingId, quint64 frameId,
                                                   quint64 requestId, QString reason)
{
    if (!m_awaitingExternal || !isActive(m_activeFrame) || trackingId != m_activeFrame.trackingId ||
        frameId != m_activeFrame.frameId || requestId != m_activeFrame.requestId)
        return;
    rejectFrame(m_activeFrame, reason);
    finishActiveFrame();
}

void ImagePipelineController::inputExternalStatus(bool connected, QString peer)
{
    if (!connected && m_awaitingExternal && isActive(m_activeFrame)) {
        rejectFrame(m_activeFrame, tr("External detector disconnected: %1").arg(peer));
        finishActiveFrame();
    }
}
