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
#include <QElapsedTimer>
#include <QTimer>

#include "VisionTypes.h"
#include "CameraCaptureProcess.h"
#include "PhoneCameraServer.h"
#include "OrangePiCameraClient.h"



class Camera : public QObject
{
    Q_OBJECT
public:
    explicit Camera(QObject *parent = nullptr);
    ~Camera() override;

private:
    int RunningCamera = -1;
    bool IsCameraPause = false;
    CameraCaptureProcess* nativeCapture = nullptr;
    int nativeOpenRequestId = 0;
    bool nativeOpening = false, nativeCapturePending = false;
    quint64 nativeRequestId = 0;
    int nativeTrackingId = 0;
    cv::Mat CaptureImage;
    QList<cv::Mat> CaptureImages;
    float CameraFPS = 2;
    float CameraTimerInterval = 500;
    int OriginWidth = 0;
    int OriginHeight = 0;
    int Width = 0;
    int Height = 0;
    QString Source = "Webcam";
public:
    QString ProjectName = "project0";
private:
    int FrameID = -1;
public:
    PhoneCameraServer* phoneServer = nullptr;

signals:
    void RemotePreviewReady(QImage image, int requestId);
    void RemoteCameraFailed(QString reason, int requestId);
    void StartedCapture(int tracking, quint64 frameId, quint64 requestId);
    void FrameCaptured(VisionFrame frame);
    void GotImage(cv::Mat);
    void RequestCapture();
    void StopCameraRequest();
    void connectedResult(bool isOpen, int requestId);
    void openedDimensions(int width, int height, int requestId);
    void CaptureFailed(int trackingId, quint64 requestId, QString reason);

public slots:
    void OpenRemoteCamera(QUrl endpoint, int requestId);
    void OpenCamera(int id, int requestId = 0);
    void OpenCameraWithResolution(int id, int width, int height, int requestId = 0);
    void GetImageFromExternal(cv::Mat mat);
    void OnExternalCaptureFailed(QString reason);
    void GeneralCapture();
    void CaptureWebcam();
    void CaptureAndDetect(quint64 requestId, int trackingId);
    void SetTracking(int id);
    void SetSource(QString source);
    void SetPaused(bool paused);
    void PreparePhoneCamera(int requestId);
    void OpenVideoAsync(QString path, int width, int height, int requestId);
    void SetImages(QList<cv::Mat> images);
    void ReleaseCamera();

 private:
    void openNative(QString source, QString address, int index, int width, int height, int requestId);
    void capture(quint64 requestId, int trackingId);
    void publishFrame(const cv::Mat& image, quint64 requestId, int trackingId);
    void failCapture(quint64 requestId, int trackingId, const QString& reason);
    OrangePiCameraClient* remoteCamera = nullptr;
    int remoteOpenRequestId = 0;
    bool remoteOpening = false;
    int trackingThreadId = 0;
    quint64 nextFrameId = 1;
    bool industrialCapturePending = false;
    quint64 pendingIndustrialRequestId = 0;
    int pendingIndustrialTrackingId = 0;
    QTimer* industrialCaptureTimeout = nullptr;
    QElapsedTimer monotonicClock;
};

#endif // CAMERA_H
