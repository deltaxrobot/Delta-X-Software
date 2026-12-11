#ifndef IMAGEPIPELINECONTROLLER_H
#define IMAGEPIPELINECONTROLLER_H

#include <QObject>
#include <QJsonObject>
#include <QString>
#include "QtMatrixCompat.h"
#include <QRectF>
#include <QPolygonF>
#include <QPixmap>
#include <opencv2/core.hpp>
#include <QQueue>
#include <QTimer>
#include <QTransform>
#include "Object.h"
#include "ColorMask.h"
#include "VisionTypes.h"
#include "DetectionBoxOverlay.h"
#include "CameraCalibration.h"
#include "ImageRectification.h"
#include "DetectorTools.h"

struct PerspectiveFrame
{
    cv::Mat image;
    QSize rawSize;
    QString lensRevision;
};

Q_DECLARE_METATYPE(cv::Size)

struct FrameSnapshot
{
    int width = 0;
    int height = 0;
};

struct DetectorViewFrame
{
    QPixmap image;
    VisionDetections detections;
    QList<QPolygonF> outlines;
    QList<DetectionBoxOverlay> boxLabels;
};
Q_DECLARE_METATYPE(DetectorViewFrame)

class ImageProcessing;
class TaskNode;
class SocketConnectionManager;

/*
 * Lightweight controller to manage image-processing pipeline toggles without
 * spreading TaskNode wiring logic across the UI code.
 * It only adjusts node pass-through flags and connects/disconnects algorithm-specific
 * outputs; all heavy image work remains inside existing TaskNode implementations.
 */
class ImagePipelineController : public QObject
{
    Q_OBJECT
public:
    explicit ImagePipelineController(ImageProcessing* processing, QObject* parent = nullptr);

    // Enable/disable warp & crop steps (keeps existing behaviour of EditImage)
    void configureWarpCrop(bool warpEnabled, bool cropEnabled);
    bool warpEnabled() const { return m_warpEnabled; }
    void setRectification(const ImageRectification::Transform& transform);
    PerspectiveFrame perspectiveFrame() const { return m_perspectiveFrame; }

    // Toggle auto-resize step
    void configureAutoResize(bool autoResizeEnabled);

    // Switch algorithm wiring between blobs / circles / external script
    void setYoloPickRules(const QJsonObject& rules);
    void setYoloConfidence(int percent) { m_yoloConfidencePercent = qBound(0, percent, 100); }
    void configureAlgorithm(const QString& algorithmName, SocketConnectionManager* connectionManager);
    void configureTools(QVector<DetectorTools::Tool> tools, QRectF pickRoi = {});
    QPolygonF pickRoiPixels(QRectF workBounds) const;
    bool prepareDetectionRequest(quint64 requestId);
    void failDetectionRequest(quint64 requestId, const QString& reason);

public slots:
    void inputResize(cv::Size size);
    void inputCropArea(QRectF rect);
    void inputPerspectiveQuadrangle(QPolygonF quad);
    void inputMappingPolygon(QPolygonF poly);
    void inputMappingMatrix(QMatrix matrix);
    bool setProjectiveMapping(const QTransform& matrix, bool negativeY, QSize imageSize);
    void invalidateMapping(QString reason = QString());
    void resetFrameJobs(QString reason);
    void cancelPreview();
    void updateFrameSize(cv::Mat mat);
    void requestFrameSize();
    void requestColorFilterInput();
    void inputImage(cv::Mat mat);
    void inputFrame(VisionFrame frame);
    void setInputEpoch(quint64 epoch);
    void setIntrinsicCalibration(CameraCalibration::Profile profile);
    void clearIntrinsicCalibration();
    void inputColorFilterValues(QList<int> values);
    void configureColorFilter(QList<int> values, bool inverted, int blur, ColorMask::ObjectSize size = {});
    void inputColorFilterBlur(int blur);
    void inputColorFilterInvert(bool inverted);
    void inputVisibleObjects(QVector<Object> objects);
    void inputObjectFilter(Object obj);
    void inputCircleParameters(int edge, int center, int minRadius, int maxRadius);
    void inputExternalDetections(VisionDetections detections);
    void inputExternalFailure(int trackingId, quint64 frameId, quint64 requestId,
                              QString reason);
    void inputExternalStatus(bool connected, QString peer);

    // Latest mapping matrix (updated from MappingMatrixNode output)
    QMatrix currentMappingMatrix() const { return m_latestMappingMatrix; }
    bool hasValidMapping() const { return m_mappingValid; }
    // Why the Multi-Tool parts could not run on the latest frame; empty when they did.
    QString detectorToolIssue() const { return m_toolIssue; }
    bool mapImagePoint(QPointF pixel, QPointF& result) const;
    bool busy() const { return m_frameInFlight || !m_pendingFrames.isEmpty(); }
    quint64 revision() const { return m_revision; }
    FrameSnapshot currentFrameSnapshot() const { return m_frameSnapshot; }

signals:
    void mappingMatrixUpdated(QMatrix matrix);
    void detectorImageReady(QPixmap image);
    void calibrationImageReady(quint64 requestId, QPixmap image);
    void calibrationImageFailed(quint64 requestId, QString reason);
    void perspectiveFrameReady();
    void detectorOverlayReady(QList<QPolygonF> overlay);
    void detectorViewReady(const DetectorViewFrame& view);
    void detectorViewInvalidated();
    void legacyDetectorOverlayReady(const QList<QPolygonF>& overlay);
    void frameFinished(VisionFrame frame);
    void previewFailed(QString reason);
    void frameSizeUpdated(int width, int height);
    void colorFilterInputReady(cv::Mat image);
    void detectionsReady(VisionDetections detections);
    void detectionListReady(quint64 requestId, quint64 frameId, QVariantMap result);
    void frameRejected(int trackingId, quint64 frameId, quint64 requestId, QString reason);
    void externalFrameReady(VisionFrame frame, int yoloConfidencePercent, QJsonObject pickRules);
    void externalFrameFinished(quint64 frameId, quint64 requestId, int trackingId);
    void externalResponseIgnored(quint64 frameId, quint64 requestId, int trackingId,
                                 QString reason);
    void mappingValidityChanged(bool valid, QString reason);

private:
    TaskNode* node(const QString& name) const;
    void connectPipeline();
    void setPassThrough(TaskNode* taskNode, bool passThrough);
    void startNextFrame();
    void finishActiveFrame();
    bool isActive(const VisionFrame& frame) const;
    void rejectFrame(const VisionFrame& frame, const QString& reason);
    void acceptProcessedImage(VisionFrame frame);
    void acceptLocalObjects(VisionFrame frame, QVector<Object> objects, QList<QPolygonF> overlay);
    void completeDetections(VisionDetections detections, QList<QPolygonF> outlines,
                            QList<DetectionBoxOverlay> boxLabels = {});

private:

    ImageProcessing* m_processing;
    TaskNode* m_resizeImageNode = nullptr;
    TaskNode* m_warpImageNode = nullptr;
    TaskNode* m_cropImageNode = nullptr;
    TaskNode* m_colorFilterNode = nullptr;
    TaskNode* m_getObjectsNode = nullptr;
    TaskNode* m_findCirclesNode = nullptr;
    TaskNode* m_mappingMatrixNode = nullptr;
    TaskNode* m_getImageNode = nullptr;
    cv::Size m_resizeTarget;
    bool m_resizeTargetSet = false;

    FrameSnapshot m_frameSnapshot;
    QMatrix m_latestMappingMatrix;
    QTransform m_pickTransform;
    bool m_mappingNegativeY = true;
    bool m_warpEnabled = false;
    bool m_cropEnabled = false;
    bool m_resizeEnabled = false;
    QRectF m_cropRect;
    QPolygonF m_perspectiveQuad;
    PerspectiveFrame m_perspectiveFrame;
    ImageRectification::Transform m_rectification;
    bool m_mappingValid = false;
    QString m_mappingInvalidReason = QStringLiteral("Camera mapping has not been calibrated");
    QJsonObject m_yoloPickRules;
    int m_yoloConfidencePercent = 25;
    QString m_algorithmName = QStringLiteral("Find Blobs");
    QQueue<VisionFrame> m_pendingFrames;
    VisionFrame m_activeFrame;
    QPixmap m_processedDetectorImage;
    bool m_frameInFlight = false;
    quint64 m_inputEpoch = 0;
    quint64 m_revision = 1;
    bool m_awaitingExternal = false;
    bool m_toolsInFlight = false;
    QString m_toolIssue;
    QVector<DetectorTools::Tool> m_tools;
    QRectF m_pickRoi;
    QHash<quint64, quint64> m_waitingDetectionRequests;
    QMetaObject::Connection m_externalDetections;
    QMetaObject::Connection m_externalFailure;
    QMetaObject::Connection m_externalStatus;
    int m_maxPendingFrames = 8;
    QTimer m_frameTimeout;
    CameraCalibration::Profile m_intrinsicCalibration;
};

#endif // IMAGEPIPELINECONTROLLER_H
