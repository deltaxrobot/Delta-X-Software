#ifndef CAMERA_H
#define CAMERA_H

#include <QObject>
#include <opencv2/opencv.hpp>
#include <opencv2/highgui.hpp>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <QPushButton>
#include <QDateTime>

#include <QThread>
#include <QCoreApplication>
#include <QDebug>
#include <QTimer>

#include "VisionTypes.h"
#include "PhoneCameraServer.h"
#include <atomic>



class Camera : public QObject
{
    Q_OBJECT
public:
    // Capture rate of a camera that has no saved rate. 2 FPS looked jerky.
    static constexpr double DefaultCaptureFps = 10.;

    explicit Camera(QObject *parent = nullptr);
    ~Camera() override;
    // Called from the UI timer; at most one periodic call is queued to the worker.
    void queuePeriodicCapture(int trackingId, quint64 expectedInputEpoch);
    void cancelPeriodicCaptures() { ++m_periodicGeneration; }
    quint64 periodicGeneration() const { return m_periodicGeneration.load(); }

    int RunningCamera = -1;
    cv::VideoCapture* WebcamInstance;
    cv::Mat CaptureImage;
    QList<cv::Mat> CaptureImages;
    float CameraFPS = 2;
    float CameraTimerInterval = 500;
    int OriginWidth = 0;
    int OriginHeight = 0;
    int Width = 0;
    int Height = 0;
    QString Source = "Webcam";
    QString ProjectName = "project0";
    int FrameID = -1;
    PhoneCameraServer* phoneServer = nullptr;

signals:
    void StartedCapture(int tracking, quint64 frameId, quint64 requestId);
    void FrameCaptured(VisionFrame frame);
    void GotImage(cv::Mat);
    void RequestCapture();
    void StopCameraRequest();
    void connectedResult(bool isOpen, int requestId);
    void usbPreviewReady(int connectionId, QImage image);
    void CaptureFailed(int trackingId, quint64 requestId, QString reason);
    void VideoFinished(quint64 epoch);

public slots:
    void OpenCamera(int id, int requestId = 0);
    void OpenCameraWithResolution(int id, int width, int height, int requestId = 0);
    void OpenVerifiedUsbCamera(int id, int backend, QString nativeId, int width, int height,
                               int requestId);
    void readUsbPreview(int connectionId, QSize bounds, bool shareDetectorCapture);
    void GetImageFromExternal(cv::Mat mat);
    void OnExternalCaptureFailed(QString reason);
    void GeneralCapture();
    void CaptureCalibration(quint64 requestId);
    void CaptureDetection(quint64 requestId, quint64 expectedEpoch, bool allowTestMedia);
    void CaptureWebcam();
    void CaptureAndDetect(quint64 requestId, int trackingId);
    void SetSource(QString source);
    void SetDetectorInput(QString source, quint64 epoch);
    void ReleaseLocalDevices();
    void ApplyUsbResolution(int width, int height);
    void SetImages(QList<cv::Mat> images);
    bool OpenVideoFile(QString path, int requestedWidth, int requestedHeight);
    void ReleaseCamera();

 private:
    bool configureOpenedCameraResolution();
    cv::Size GetMaxResolution(cv::VideoCapture* cap);
    void capture(quint64 requestId, int trackingId);
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    struct MacUsbCamera;
    MacUsbCamera* m_macUsb = nullptr;
    void openMacUsbCamera(const QString& nativeId, int width, int height, int requestId);
    void closeMacUsbCamera();
    void failMacUsbCamera(const QString& reason);
#endif
    void publishFrame(const cv::Mat& image, quint64 requestId, int trackingId,
                      quint64 periodic = 0, qint64 captureNs = 0);
    void failCapture(quint64 requestId, int trackingId, const QString& reason);
    std::atomic_bool m_periodicQueued{false};
    std::atomic<quint64> m_periodicGeneration{1};
    quint64 activePeriodicGeneration = 0;
    quint64 phonePeriodicGeneration = 0;
    quint64 industrialPeriodicGeneration = 0;
    quint64 nextFrameId = 1;
    bool industrialCapturePending = false;
    bool industrialDraining = false;
    quint64 inputEpoch = 0;
    quint64 industrialEpoch = 0;
    quint64 phoneEpoch = 0;
    cv::VideoCapture videoFile;
    quint64 pendingIndustrialRequestId = 0;
    int pendingIndustrialTrackingId = 0;
    QTimer* industrialCaptureTimeout = nullptr;
};

#endif // CAMERA_H
