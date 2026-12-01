#include "camera.h"
#include <vector>
#include <VariableManager.h>

Camera::Camera(QObject *parent) : QObject(parent)
{
    remoteCamera = new OrangePiCameraClient(this);
    connect(remoteCamera, &OrangePiCameraClient::frameReady, this, [this](const QImage& image) {
        if (Source != "Orange Pi Camera") return;
        Width = OriginWidth = image.width();
        Height = OriginHeight = image.height();
        if (remoteOpening) {
            remoteOpening = false;
            emit openedDimensions(Width, Height, remoteOpenRequestId);
            emit connectedResult(true, remoteOpenRequestId);
        }
        // Cached remote images must never create an encoder snapshot, detector
        // result or a locally timestamped VisionFrame.
        emit RemotePreviewReady(image, remoteOpenRequestId);
    });
    connect(remoteCamera, &OrangePiCameraClient::failed, this, [this](const QString& reason) {
        if (Source != "Orange Pi Camera") return;
        remoteOpening = false;
        emit RemoteCameraFailed(reason, remoteOpenRequestId);
    });
    phoneServer = new PhoneCameraServer(this);
    connect(phoneServer,&PhoneCameraServer::frameReady,this,[this](const QImage& image,quint64 request,int tracking){
        if(Source != "Phone Camera") return;
        const QImage rgb=image.convertToFormat(QImage::Format_RGB888);
        cv::Mat view(rgb.height(),rgb.width(),CV_8UC3,const_cast<uchar*>(rgb.constBits()),rgb.bytesPerLine());
        cv::Mat bgr;cv::cvtColor(view,bgr,cv::COLOR_RGB2BGR);
        Width=bgr.cols;Height=bgr.rows;
        publishFrame(bgr,request,tracking);
    });
    connect(phoneServer,&PhoneCameraServer::frameFailed,this,[this](quint64 request,int tracking,QString reason){failCapture(request,tracking,reason);});
    nativeCapture = new CameraCaptureProcess(this);
    connect(nativeCapture, &CameraCaptureProcess::opened, this,
            [this](int width, int height, int, double) {
        if (!nativeOpening) return;
        nativeOpening = false;
        Width = OriginWidth = width; Height = OriginHeight = height;
        emit openedDimensions(width, height, nativeOpenRequestId);
        emit connectedResult(true, nativeOpenRequestId);
    });
    connect(nativeCapture, &CameraCaptureProcess::frameReady, this,
            [this](const cv::Mat& image, int, bool) {
        if (!nativeCapturePending) return;
        nativeCapturePending = false;
        publishFrame(image, nativeRequestId, nativeTrackingId);
    });
    connect(nativeCapture, &CameraCaptureProcess::failed, this, [this](const QString& reason) {
        if (nativeOpening) { nativeOpening = false; emit connectedResult(false, nativeOpenRequestId); }
        if (nativeCapturePending) { nativeCapturePending = false; failCapture(nativeRequestId, nativeTrackingId, reason); }
        emit StopCameraRequest();
    });
    industrialCaptureTimeout = new QTimer(this);
    industrialCaptureTimeout->setSingleShot(true);
    industrialCaptureTimeout->setInterval(3500);
    connect(industrialCaptureTimeout, &QTimer::timeout, this, [this]() {
        OnExternalCaptureFailed(QStringLiteral("Industrial camera capture timed out"));
    });
    monotonicClock.start();
    qRegisterMetaType<VisionFrame>("VisionFrame");
}

Camera::~Camera()
{
    nativeCapture->stop();
}

void Camera::OpenRemoteCamera(QUrl endpoint, int requestId)
{
    ReleaseCamera();
    SetSource(QStringLiteral("Orange Pi Camera"));
    CaptureImage.release();
    remoteOpenRequestId = requestId;
    remoteOpening = true;
    remoteCamera->start(endpoint);
}

void Camera::openNative(QString source, QString address, int index, int width, int height, int requestId)
{
    ReleaseCamera();
    SetSource(source);
    RunningCamera = index;
    nativeOpening = true; nativeOpenRequestId = requestId;
    nativeCapture->open({{"source", source == "Webcam" ? "USB camera" : "Image / video"},
        {"address", address}, {"index", index}, {"width", width > 0 ? width : 1280},
        {"height", height > 0 ? height : 720}, {"fps", int(CameraFPS)}});
}
void Camera::OpenCamera(int id, int requestId)
{
    openNative("Webcam", {}, id, Width, Height, requestId);
}
void Camera::OpenCameraWithResolution(int id, int width, int height, int requestId)
{
    openNative("Webcam", {}, id, width, height, requestId);
}

void Camera::GetImageFromExternal(cv::Mat mat)
{
    if (Source != "Industrial Camera")
        return;

    if (!industrialCapturePending) {
        qWarning() << "Ignoring unsolicited industrial-camera frame";
        return;
    }

    const quint64 requestId = pendingIndustrialRequestId;
    const int trackingId = pendingIndustrialTrackingId;
    industrialCaptureTimeout->stop();
    industrialCapturePending = false;
    pendingIndustrialRequestId = 0;

    if (mat.empty()) {
        failCapture(requestId, trackingId, QStringLiteral("Industrial camera returned an empty frame"));
        return;
    }

    publishFrame(mat, requestId, trackingId);
}

void Camera::OnExternalCaptureFailed(QString reason)
{
    if (!industrialCapturePending)
        return;
    const quint64 requestId = pendingIndustrialRequestId;
    const int trackingId = pendingIndustrialTrackingId;
    industrialCaptureTimeout->stop();
    industrialCapturePending = false;
    pendingIndustrialRequestId = 0;
    failCapture(requestId, trackingId,
                reason.isEmpty() ? QStringLiteral("Industrial camera capture failed") : reason);
}

void Camera::GeneralCapture()
{
    capture(0, trackingThreadId);
}

void Camera::capture(quint64 requestId, int trackingId)
{
    if (Source == "Orange Pi Camera") {
        if (requestId != 0)
            failCapture(requestId, trackingId, QStringLiteral("Orange Pi Camera is view only; synchronized capture metadata is unavailable"));
        else
            remoteCamera->requestFrame();
        return;
    }
    if (Source == "Phone Camera") {
        // Timer-driven preview ticks may be faster than Wi-Fi. Coalesce them;
        // correlated G-Script requests still receive an explicit busy failure.
        if(requestId==0 && phoneServer->capturePending()) return;
        if (!phoneServer->requestFrame(requestId,trackingId))
            failCapture(requestId,trackingId,"Phone is disconnected or a previous capture is still pending");
        return;
    }
    if (Source == "Webcam" || Source == "Video")
    {
        if (nativeCapturePending) {
            if (requestId) failCapture(requestId, trackingId, "Camera capture is still pending");
            return;
        }
        if (!nativeCapture->ready()) {
            failCapture(requestId, trackingId, "Camera is not open");
            return;
        }
        nativeRequestId = requestId; nativeTrackingId = trackingId;
        nativeCapturePending = nativeCapture->requestFrame();
        return;
    }

    if (Source == "Images")
    {
        if (CaptureImages.isEmpty()) {
            failCapture(requestId, trackingId, QStringLiteral("No test image is loaded"));
            return;
        }
        if (FrameID < 0 || FrameID >= CaptureImages.count())
            FrameID = 0;
        const cv::Mat frame = CaptureImages.at(FrameID).clone();
        FrameID = (FrameID + 1) % CaptureImages.count();
        publishFrame(frame, requestId, trackingId);
        return;
    }

    if (Source == "Industrial Camera")
    {
        if (industrialCapturePending) {
            failCapture(requestId, trackingId, QStringLiteral("Industrial camera is still processing the previous frame"));
            return;
        }
        industrialCapturePending = true;
        pendingIndustrialRequestId = requestId;
        pendingIndustrialTrackingId = trackingId;
        industrialCaptureTimeout->start();
        emit RequestCapture();
        return;
    }

    failCapture(requestId, trackingId, QStringLiteral("Unsupported camera source: %1").arg(Source));
}

void Camera::CaptureAndDetect(quint64 requestId, int trackingId)
{
    if (Source == "Orange Pi Camera") {
        failCapture(requestId, trackingId, QStringLiteral("Orange Pi Camera is view only; CaptureAndDetect is unavailable"));
        return;
    }
    trackingThreadId = trackingId;
    capture(requestId, trackingId);
}

void Camera::SetTracking(int id)
{
    trackingThreadId = id;
}

void Camera::CaptureWebcam()
{
    capture(0, trackingThreadId);
}

void Camera::SetSource(QString source)
{
    if(Source == "Phone Camera" && source.trimmed() != Source) phoneServer->stop();
    if (Source == "Orange Pi Camera" && source.trimmed() != Source) {
        remoteCamera->stop();
        remoteOpening = false;
        CaptureImage.release();
    }
    if ((Source == "Webcam" || Source == "Video") && source.trimmed() != Source) {
        nativeCapture->stop(); nativeOpening = false; nativeCapturePending = false;
    }
    Source = source.trimmed();
}

void Camera::SetPaused(bool paused) { IsCameraPause = paused; }
void Camera::PreparePhoneCamera(int requestId)
{
    SetSource(QStringLiteral("Phone Camera"));
    emit connectedResult(true, requestId);
}
void Camera::OpenVideoAsync(QString path, int width, int height, int requestId)
{
    openNative("Video", path, -2, width, height, requestId);
}
void Camera::SetImages(QList<cv::Mat> images)
{
    SetSource(QStringLiteral("Images"));
    CaptureImages.clear();
    for (const cv::Mat& image : images) {
        if (!image.empty())
            CaptureImages.append(image.clone());
    }
    FrameID = CaptureImages.isEmpty() ? -1 : 0;
    CaptureImage = CaptureImages.isEmpty() ? cv::Mat() : CaptureImages.first().clone();
}

void Camera::publishFrame(const cv::Mat& image, quint64 requestId, int trackingId)
{
    if (image.empty()) {
        failCapture(requestId, trackingId, QStringLiteral("Capture produced an empty frame"));
        return;
    }

    VisionFrame frame;
    frame.frameId = nextFrameId++;
    frame.requestId = requestId;
    frame.trackingId = trackingId;
    frame.capturedAtMonotonicNs = monotonicClock.nsecsElapsed();
    frame.source = Source;
    frame.image = image.clone();

    CaptureImage = frame.image.clone();
    OriginWidth = frame.image.cols;
    OriginHeight = frame.image.rows;

    // The blocking receiver creates the matching encoder snapshot before any
    // detector can observe this exact frame.
    emit StartedCapture(trackingId, frame.frameId, requestId);
    emit FrameCaptured(frame);
    emit GotImage(frame.image);
}

void Camera::failCapture(quint64 requestId, int trackingId, const QString& reason)
{
    qWarning() << "Camera capture failed:" << reason
               << "tracking" << trackingId << "request" << requestId;
    emit CaptureFailed(trackingId, requestId, reason);
}

void Camera::ReleaseCamera()
{
    remoteOpening = false;
    remoteCamera->stop();
    phoneServer->stop();
    industrialCaptureTimeout->stop();
    industrialCapturePending = false;
    pendingIndustrialRequestId = 0;
    nativeCapture->stop();
    nativeOpening = false; nativeCapturePending = false;
    RunningCamera = -1;
    IsCameraPause = false;
    OriginWidth = OriginHeight = 0;
    CaptureImage.release();
}
