#pragma once
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QRectF>
#include <QStringList>
#include <QVector>
#include <memory>
#include <opencv2/core.hpp>

namespace MultiVision
{
QString variablePrefix(const QString& cameraId);
struct Template
{
    QString name, path;
    bool enabled = true;
};
struct Config
{
    QString id, name;
    QJsonObject geometry, segmentation, inspection, counting, external;
    bool loopVideo = false;
    bool startOnStartup = false;
    bool beltMarkers = false;
    int beltTracking = 0;
    double beltLaneY = 0, beltLaneWidth = 40;
    int beltTrackingId() const { return beltMarkers ? beltTracking : -1; }
    bool canReadBeltMarkers() const;
    bool hasStartupSource() const;
    QString sourceIssue(bool allowLegacyWebcam = false) const;
    QString source = QStringLiteral("Current camera");
    QString address, cameraDeviceId;
    int cameraIndex = 0, fps = 15;
    bool blobs = false, circles = false, templates = false, yolo = false;
    bool qr = false, orientation = false;
    int threshold = 128, minArea = 100, maxArea = 100000;
    bool invert = false;
    double confidence = 0.6;
    QString modelPath;
    QStringList labels;
    QList<int> classes; // Empty means all model classes.
    QString invalidClassFilter;
    QString classFilterText() const;
    void setClassFilterText(const QString& text);
    bool detectorEnabled(const QString& algorithm = {}) const;
    int inputSize = 640;
    QVector<Template> patterns;
    bool tracking = true;
    bool predictMotion = true;
    int confirmFrames = 2;
    double matchDistance = 60;
    int maxMisses = 5;
    QJsonObject toJson() const;
    static Config fromJson(const QJsonObject& value);
};
struct Object
{
    QRectF box;
    QString label, algorithm;
    int classId = 0;
    double confidence = 1;
    quint64 uid = 0;
    int hits = 1, missed = 0;
    bool confirmed = false;
    QPointF worldCenter = {};
    bool worldValid = false;
    double areaPx = 0, pixelAngle = 0, worldAngle = 0;
    bool pixelAngleValid = false, worldAngleValid = false, angleAxial = true;
    QPointF pickupPixel;
    bool pickupPixelValid = false;
    QString code; // Decoded UTF-8 QR payload belonging to this object UID.
};
struct BeltMarker
{
    QString code;
    QPointF beltMm;
    QRectF box;
};
struct Result
{
    QString cameraId;
    quint64 revision = 0, frameId = 0;
    qint64 capturedMs = 0;
    QImage image, rawImage, maskImage;
    bool review = false;
    int mediaFrame = -1, mediaFrames = 0;
    QString verdict = "Off";
    int inspectionCount = 0;
    QString countingState = "Off", countEpoch;
    quint64 forwardCount = 0, reverseCount = 0;
    QJsonArray crossings; // Last 100 events; deduplicate by cameraId + epoch + sequence.
    QString coordinateTarget;
    QVector<Object> detections, tracks;
    QVector<BeltMarker> beltMarks;
    QStringList errors;
    double processingMs = 0;
};
class Engine
{
  public:
    Engine();
    ~Engine();
    void configure(const Config& config);
    void resetTracks();
    void resetCounts();
    Result process(const cv::Mat& image, quint64 frameId, qint64 capturedMs, bool review = false,
                   const QVector<Object>* externalObjects = nullptr, bool processedImage = false);
    static cv::Mat prepareImage(const cv::Mat&, const QJsonObject& geometry);
    // YOLOv8/11 raw detection output: [1,4+classes,anchors], batch=1.
    static QVector<Object> decodeYolo(const cv::Mat& output, QSize original, int inputSize,
                                      double confidence, const QStringList& labels,
                                      const QList<int>& classes, QString* error);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace MultiVision
Q_DECLARE_METATYPE(MultiVision::Config)
Q_DECLARE_METATYPE(MultiVision::Result)
