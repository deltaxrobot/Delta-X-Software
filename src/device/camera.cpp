#include "camera.h"
#include <vector>
#include "MonotonicSampleClock.h"
#include <VariableManager.h>
#include "UsbCameraDiscovery.h"
#include "ImageUnity.h"
#include <algorithm>
#include <limits>
#include <utility>
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QCamera>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QVideoFrame>
#include <QVideoSink>
#include <optional>
#endif

namespace {
bool tryOpenBackend(cv::VideoCapture* capture, int id, int backend,
                    const char* backendName)
{
    try {
        if (!capture->open(id, backend))
            return false;
        capture->set(cv::CAP_PROP_BUFFERSIZE, 1);
        capture->set(cv::CAP_PROP_CONVERT_RGB, 1);
        qInfo() << "Opened USB/UVC camera" << id << "using" << backendName;
        return true;
    } catch (const cv::Exception& error) {
        qWarning() << "Cannot open camera" << id << "using" << backendName
                   << ":" << error.what();
        capture->release();
        return false;
    }
}

bool tryOpenCameraIndex(cv::VideoCapture *capture, int id)
{
    if (!capture)
        return false;

    capture->release();

#ifdef Q_OS_MACOS
    return tryOpenBackend(capture, id, cv::CAP_AVFOUNDATION, "AVFoundation");
#elif defined(Q_OS_WIN)
    // UVC cameras use the same path whether connected through USB 2 or USB 3.
    // MSMF is preferred for modern high-resolution devices; DirectShow is a
    // valuable fallback for older drivers and cameras exposing MJPEG modes.
    if (tryOpenBackend(capture, id, cv::CAP_MSMF, "Media Foundation"))
        return true;
    capture->release();
    if (tryOpenBackend(capture, id, cv::CAP_DSHOW, "DirectShow"))
        return true;
    capture->release();
#endif

#ifndef Q_OS_MACOS
    return tryOpenBackend(capture, id, cv::CAP_ANY, "OpenCV auto");
#endif
}

bool applyResolution(cv::VideoCapture *capture, int width, int height)
{
    if (!capture || !capture->isOpened() || width <= 0 || height <= 0)
        return false;

    try {
        capture->set(cv::CAP_PROP_FRAME_WIDTH, width);
        capture->set(cv::CAP_PROP_FRAME_HEIGHT, height);

        int actualWidth = capture->get(cv::CAP_PROP_FRAME_WIDTH);
        int actualHeight = capture->get(cv::CAP_PROP_FRAME_HEIGHT);

#ifdef Q_OS_WIN
        if (qAbs(actualWidth - width) > 10 || qAbs(actualHeight - height) > 10) {
            // Many USB3 UVC cameras expose their high-resolution modes only as
            // MJPEG. Retry that format while retaining the raw/YUYV fallback.
            capture->set(cv::CAP_PROP_FOURCC,
                         cv::VideoWriter::fourcc('M', 'J', 'P', 'G'));
            capture->set(cv::CAP_PROP_FRAME_WIDTH, width);
            capture->set(cv::CAP_PROP_FRAME_HEIGHT, height);
            actualWidth = capture->get(cv::CAP_PROP_FRAME_WIDTH);
            actualHeight = capture->get(cv::CAP_PROP_FRAME_HEIGHT);
        }
#endif

        qDebug() << "Requested resolution:" << width << "x" << height
                 << "actual:" << actualWidth << "x" << actualHeight;

        return actualWidth > 0 && actualHeight > 0;
    } catch (const cv::Exception& error) {
        qWarning() << "Cannot configure USB/UVC resolution:" << error.what();
        return false;
    }
}
}

#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
struct Camera::MacUsbCamera : QObject
{
    struct CaptureRequest {
        quint64 id;
        int trackingId;
        quint64 generation;
    };

    MacUsbCamera(const QCameraDevice& device, int requestId, Camera* parent)
        : QObject(parent), identity(device.id()), camera(device), opening(requestId)
    {
        deadline.setSingleShot(true);
        session.setCamera(&camera);
        session.setVideoSink(&sink);
    }

    void setResolution(int width, int height)
    {
        const auto formats = camera.cameraDevice().videoFormats();
        if (width <= 0 || height <= 0 || formats.isEmpty()) {
            camera.setCameraFormat(QCameraFormat{});
            return;
        }
        const auto distance = [width, height](const QCameraFormat& format) {
            return qAbs(format.resolution().width() - width)
                 + qAbs(format.resolution().height() - height);
        };
        const auto preferred = std::min_element(
            formats.cbegin(), formats.cend(), [&](const QCameraFormat& a, const QCameraFormat& b) {
                return distance(a) < distance(b);
            });
        camera.setCameraFormat(*preferred);
    }

    qint64 captureTime(qint64 frameTimeUs, qint64 receivedNs)
    {
        // Preserve camera frame spacing independently of conversion and
        // delivery jitter. Backends without usable timestamps use arrival time.
        if (clockOriginUs >= 0 && frameTimeUs > lastFrameTimeUs) {
            const qint64 offsetUs = frameTimeUs - clockOriginUs;
            if (offsetUs <= std::numeric_limits<qint64>::max() / 2000) {
                const qint64 projected = clockOriginNs + offsetUs * 1000;
                if (projected > lastCaptureNs && qAbs(projected - receivedNs) <= 250000000) {
                    lastFrameTimeUs = frameTimeUs;
                    lastCaptureNs = projected;
                    return projected;
                }
            }
        }
        clockOriginUs = lastFrameTimeUs = frameTimeUs;
        clockOriginNs = lastCaptureNs = qMax(receivedNs, lastCaptureNs + 1);
        return lastCaptureNs;
    }

    const QByteArray identity;
    QMediaDevices devices;
    QCamera camera;
    QVideoSink sink;
    QMediaCaptureSession session;
    QTimer deadline;
    std::optional<int> opening;
    std::optional<CaptureRequest> pending;
    qint64 clockOriginUs = -1;
    qint64 clockOriginNs = 0;
    qint64 lastFrameTimeUs = -1;
    qint64 lastCaptureNs = 0;
};

void Camera::openMacUsbCamera(const QString& nativeId, int width, int height, int requestId)
{
    closeMacUsbCamera();
    const auto cameras = QMediaDevices::videoInputs();
    const auto identity = nativeId.toUtf8();
    const auto device = std::find_if(cameras.cbegin(), cameras.cend(),
                                    [&identity](const QCameraDevice& item) {
        return !identity.isEmpty() && item.id() == identity;
    });
    if (device == cameras.cend()) {
        qWarning() << "Selected macOS webcam not found:" << nativeId;
        emit connectedResult(false, requestId);
        return;
    }

    auto* capture = new MacUsbCamera(*device, requestId, this);
    m_macUsb = capture;
    connect(&capture->sink, &QVideoSink::videoFrameChanged, capture,
            [this, capture](const QVideoFrame& frame) {
        if (m_macUsb != capture || !frame.isValid() || (!capture->opening && !capture->pending))
            return;
        if (capture->camera.cameraDevice().id() != capture->identity) {
            failMacUsbCamera(tr("The selected camera is unavailable."));
            return;
        }
        const auto captureNs = capture->captureTime(frame.startTime(), monotonicSampleTimeNs());
        const QImage image = frame.toImage().convertToFormat(QImage::Format_BGR888);
        if (image.isNull())
            return;
        capture->deadline.stop();
        Width = image.width();
        Height = image.height();
        if (const auto openRequest = std::exchange(capture->opening, std::nullopt)) {
            if (!inputEpoch)
                Source = QStringLiteral("Webcam");
            qInfo() << "Opened macOS webcam" << capture->camera.cameraDevice().description()
                    << capture->identity << QSize(Width, Height);
            emit connectedResult(true, *openRequest);
            return;
        }
        const auto request = std::exchange(capture->pending, std::nullopt);
        const cv::Mat bgr(Height, Width, CV_8UC3, const_cast<uchar*>(image.constBits()),
                          image.bytesPerLine());
        publishFrame(bgr, request->id, request->trackingId, request->generation, captureNs);
    });
    connect(&capture->camera, &QCamera::errorOccurred, capture,
            [this, capture](QCamera::Error, const QString& reason) {
        if (m_macUsb == capture)
            failMacUsbCamera(reason);
    });
    connect(&capture->devices, &QMediaDevices::videoInputsChanged, capture, [this, capture] {
        if (m_macUsb != capture)
            return;
        const auto inputs = QMediaDevices::videoInputs();
        if (std::none_of(inputs.cbegin(), inputs.cend(), [capture](const QCameraDevice& item) {
            return item.id() == capture->identity;
        }))
            failMacUsbCamera(tr("The selected camera was disconnected."));
    });
    connect(&capture->deadline, &QTimer::timeout, capture, [this, capture] {
        if (m_macUsb != capture)
            return;
        if (capture->opening) {
            failMacUsbCamera(tr("The selected camera did not send a frame."));
        } else if (const auto request = std::exchange(capture->pending, std::nullopt)) {
            failCapture(request->id, request->trackingId, tr("Timed out waiting for a webcam frame."));
        }
    });
    capture->setResolution(width, height);
    if (m_macUsb != capture)
        return;
    capture->deadline.start(5000);
    capture->camera.start();
}

void Camera::closeMacUsbCamera()
{
    if (auto* capture = std::exchange(m_macUsb, nullptr)) {
        capture->deadline.stop();
        capture->camera.stop();
        capture->deleteLater();
    }
}

void Camera::failMacUsbCamera(const QString& reason)
{
    const auto opening = m_macUsb->opening;
    const auto pending = m_macUsb->pending;
    closeMacUsbCamera();
    if (opening) {
        qWarning() << "Unable to open the selected macOS webcam:" << reason;
        emit connectedResult(false, *opening);
    } else {
        if (pending)
            failCapture(pending->id, pending->trackingId, reason);
        emit StopCameraRequest();
    }
}
#endif

Camera::Camera(QObject *parent) : QObject(parent)
{
    phoneServer = new PhoneCameraServer(this);
    connect(phoneServer,&PhoneCameraServer::frameReady,this,[this](const QImage& image,quint64 request,int tracking){
        if(Source != "Phone Camera" || phoneEpoch != inputEpoch) {
            failCapture(request,tracking,QStringLiteral("Camera input changed"));
            return;
        }
        if (request == 0 && tracking >= 0 && phonePeriodicGeneration != m_periodicGeneration.load())
            return;
        const QImage rgb=image.convertToFormat(QImage::Format_RGB888);
        cv::Mat view(rgb.height(),rgb.width(),CV_8UC3,const_cast<uchar*>(rgb.constBits()),rgb.bytesPerLine());
        cv::Mat bgr;cv::cvtColor(view,bgr,cv::COLOR_RGB2BGR);
        Width=bgr.cols;Height=bgr.rows;
        publishFrame(bgr, request, tracking, phonePeriodicGeneration);
    });
    connect(phoneServer,&PhoneCameraServer::frameFailed,this,[this](quint64 request,int tracking,QString reason){failCapture(request,tracking,reason);});
    WebcamInstance = new cv::VideoCapture();
    industrialCaptureTimeout = new QTimer(this);
    industrialCaptureTimeout->setSingleShot(true);
    industrialCaptureTimeout->setInterval(3500);
    connect(industrialCaptureTimeout, &QTimer::timeout, this, [this]() {
        OnExternalCaptureFailed(QStringLiteral("Industrial camera capture timed out"));
        // The current plugin reports a bare image. Do not re-use its slot
        // until that outstanding invocation replies (success or failure).
        industrialDraining = true;
    });
    qRegisterMetaType<VisionFrame>("VisionFrame");
}

Camera::~Camera()
{
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    closeMacUsbCamera();
#endif
    if (WebcamInstance) {
        WebcamInstance->release();
        delete WebcamInstance;
        WebcamInstance = nullptr;
    }
}

void Camera::OpenCamera(int id, int requestId)
{
    if (tryOpenCameraIndex(WebcamInstance, id))
    {
        RunningCamera = id;

        configureOpenedCameraResolution();

        qDebug() << "Camera opened with resolution:" << Width << "x" << Height;
        qDebug() << "Using camera id:" << id;
        try {
            qDebug() << "OpenCV backend:"
                     << QString::fromStdString(WebcamInstance->getBackendName());
        } catch (const cv::Exception&) {
            qDebug() << "OpenCV backend name is unavailable";
        }
        if (!inputEpoch)
            Source = QStringLiteral("Webcam");
        emit connectedResult(true, requestId);
    }
    else
    {
        qDebug() << "Failed to open camera id" << id;
        emit connectedResult(false, requestId);
    }
}

void Camera::OpenCameraWithResolution(int id, int width, int height, int requestId)
{
    if (tryOpenCameraIndex(WebcamInstance, id))
    {
        RunningCamera = id;
        Width = width;
        Height = height;
        configureOpenedCameraResolution();

        qDebug() << "Camera opened with custom resolution:" << Width << "x" << Height;
        qDebug() << "Using camera id:" << id;
        try {
            qDebug() << "OpenCV backend:"
                     << QString::fromStdString(WebcamInstance->getBackendName());
        } catch (const cv::Exception&) {
            qDebug() << "OpenCV backend name is unavailable";
        }
        if (!inputEpoch)
            Source = QStringLiteral("Webcam");
        emit connectedResult(true, requestId);
    }
    else
    {
        qDebug() << "Failed to open camera id" << id << "with custom resolution";
        emit connectedResult(false, requestId);
    }
}

void Camera::OpenVerifiedUsbCamera(int id, int backend, QString nativeId, int width, int height,
                                   int requestId)
{
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    Q_UNUSED(id)
    Q_UNUSED(backend)
    WebcamInstance->release();
    RunningCamera = -1;
    openMacUsbCamera(nativeId, width, height, requestId);
#else
    auto open = [&](int index, int api, bool configure) {
        WebcamInstance->release();
        if (!tryOpenBackend(WebcamInstance, index, api, "selected backend"))
            return false;
        if (configure)
            applyResolution(WebcamInstance, width, height);

        cv::Mat frame;
        bool received = false;
        try {
            for (int attempt = 0; attempt < 3; ++attempt) {
                frame.release();
                if (WebcamInstance->read(frame) && !frame.empty()) {
                    received = true;
                    break;
                }
            }
        } catch (const cv::Exception& error) {
            qWarning() << "USB camera did not deliver a frame:" << error.what();
        }
        if (!received) {
            WebcamInstance->release();
            return false;
        }
        RunningCamera = index;
        Width = frame.cols;
        Height = frame.rows;
        qInfo() << "Verified USB camera frame" << Width << "x" << Height
                << "using" << QString::fromStdString(WebcamInstance->getBackendName());
        return true;
    };

    auto tryMode = [&](int index, int api) {
        const bool custom = width > 0 && height > 0;
        return open(index, api, custom) || (custom && open(index, api, false));
    };

    bool success = false;
#ifdef Q_OS_WIN
    if (!nativeId.isEmpty()) {
        // Backend indices are not interchangeable, and may shift after hotplug.
        const int alternatives[] = {backend, backend == cv::CAP_MSMF ? cv::CAP_DSHOW : cv::CAP_MSMF};
        for (const int api : alternatives) {
            const auto endpoints = UsbCameraDiscovery::enumerate(api);
            const auto endpoint = std::find_if(endpoints.cbegin(), endpoints.cend(),
                                               [&](const auto& item) {
                return UsbCameraDiscovery::sameIdentity(nativeId, item.nativeId);
            });
            if (endpoint != endpoints.cend() && tryMode(endpoint->index, api)) {
                success = true;
                break;
            }
        }
    } else {
        success = tryMode(id, backend);
    }
#else
    Q_UNUSED(nativeId)
    success = tryMode(id, backend);
#endif
    emit connectedResult(success, requestId);
#endif
}

void Camera::readUsbPreview(int connectionId, QSize bounds, bool shareDetectorCapture)
{
    QImage preview;
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    Q_UNUSED(shareDetectorCapture)
    if (m_macUsb && !m_macUsb->opening &&
        m_macUsb->camera.cameraDevice().id() == m_macUsb->identity) {
        const auto frame = m_macUsb->sink.videoFrame();
        if (frame.isValid())
            preview = frame.toImage().scaled(bounds, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
#else
    if (WebcamInstance && WebcamInstance->isOpened()) {
        try {
            cv::Mat frame;
            if (shareDetectorCapture && Source == QStringLiteral("Webcam"))
                frame = CaptureImage;
            else
                WebcamInstance->read(frame);
            if (!frame.empty()) {
                const QSize size = QSize(frame.cols, frame.rows).scaled(bounds, Qt::KeepAspectRatio);
                cv::Mat small;
                cv::resize(frame, small, cv::Size(size.width(), size.height()), 0, 0, cv::INTER_AREA);
                preview = ImageTool::cvMatToQImage(small).copy();
            }
        } catch (const cv::Exception& error) {
            qDebug() << "USB preview unavailable:" << error.what();
        }
    }
#endif
    emit usbPreviewReady(connectionId, preview);
}

void Camera::GetImageFromExternal(cv::Mat mat)
{
    if (industrialDraining) {
        industrialDraining = false;
        return;
    }
    if (!industrialCapturePending) {
        qWarning() << "Ignoring unsolicited industrial-camera frame";
        return;
    }

    const quint64 requestId = pendingIndustrialRequestId;
    const int trackingId = pendingIndustrialTrackingId;
    industrialCaptureTimeout->stop();
    industrialCapturePending = false;
    pendingIndustrialRequestId = 0;
    if (Source != "Industrial Camera" || industrialEpoch != inputEpoch) {
        failCapture(requestId, trackingId, QStringLiteral("Camera input changed"));
        return;
    }
    if (requestId == 0 && trackingId >= 0 &&
        industrialPeriodicGeneration != m_periodicGeneration.load())
        return;

    if (mat.empty()) {
        failCapture(requestId, trackingId, QStringLiteral("Industrial camera returned an empty frame"));
        return;
    }

    publishFrame(mat, requestId, trackingId, industrialPeriodicGeneration);
}

void Camera::OnExternalCaptureFailed(QString reason)
{
    if (industrialDraining) {
        industrialDraining = false;
        return;
    }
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
    capture(0, -1);
}

void Camera::CaptureCalibration(quint64 requestId)
{
    capture(requestId, VisionFrame::CalibrationSnapshot);
}

void Camera::CaptureDetection(quint64 requestId, quint64 expectedEpoch, bool allowTestMedia)
{
    if (!requestId) return;
    const int target = VisionFrame::DetectionRequest;
    if (expectedEpoch != inputEpoch)
        failCapture(requestId, target, tr("Camera input changed"));
    else if (!allowTestMedia && (Source == "Video" || Source == "Images"))
        failCapture(requestId, target, tr("Test media requires explicit opt-in"));
    else
        capture(requestId, target);
}

void Camera::queuePeriodicCapture(int trackingId, quint64 expectedInputEpoch)
{
    if (m_periodicQueued.exchange(true))
        return;
    const auto generation = m_periodicGeneration.load();
    if (!QMetaObject::invokeMethod(this, [this, trackingId, expectedInputEpoch, generation] {
            if (inputEpoch == expectedInputEpoch && generation == m_periodicGeneration.load()) {
                activePeriodicGeneration = generation;
                capture(0, trackingId);
                activePeriodicGeneration = 0;
            }
            m_periodicQueued = false;
        }, Qt::QueuedConnection))
        m_periodicQueued = false;
}

void Camera::capture(quint64 requestId, int trackingId)
{
    if (trackingId >= 0 && (Source == "Video" || Source == "Images")) {
        failCapture(requestId, trackingId, tr("Test media is preview only"));
        return;
    }
    if (Source == "Phone Camera") {
        // Timer-driven preview ticks may be faster than Wi-Fi. Coalesce them;
        // correlated G-Script requests still receive an explicit busy failure.
        if(requestId==0 && phoneServer->capturePending()) return;
        if (!phoneServer->requestFrame(requestId,trackingId))
            failCapture(requestId,trackingId,"Phone is disconnected or a previous capture is still pending");
        else {
            phoneEpoch = inputEpoch;
            phonePeriodicGeneration = activePeriodicGeneration;
        }
        return;
    }
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    if (Source == "Webcam" && m_macUsb) {
        const auto& pending = m_macUsb->pending;
        if (m_macUsb->opening || (pending && (pending->id || !requestId))) {
            if (requestId)
                failCapture(requestId, trackingId, tr("The webcam is busy."));
        } else {
            m_macUsb->pending = MacUsbCamera::CaptureRequest{
                requestId, trackingId, activePeriodicGeneration};
            m_macUsb->deadline.start(2500);
        }
        return;
    }
#endif
    if (Source == "Webcam" || Source == "Video")
    {
        auto* capture = Source == "Video" ? &videoFile : WebcamInstance;
        if (!capture || !capture->isOpened()) {
            failCapture(requestId, trackingId, QStringLiteral("Camera or video file is not open"));
            if (!inputEpoch || Source == "Webcam")
                emit StopCameraRequest();
            return;
        }

        cv::Mat frame;
        try {
            if (!capture->read(frame) || frame.empty()) {
                if (Source == "Video") {
                    emit VideoFinished(inputEpoch);
                    if (requestId)
                        failCapture(requestId, trackingId, tr("End of test video"));
                } else
                    failCapture(requestId, trackingId, tr("Failed to read a webcam frame"));
                return;
            }
        } catch (const cv::Exception& e) {
            failCapture(requestId, trackingId,
                        QStringLiteral("OpenCV capture error: %1").arg(QString::fromUtf8(e.what())));
            if (!inputEpoch || Source == "Webcam")
                emit StopCameraRequest();
            return;
        }
        publishFrame(frame, requestId, trackingId);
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
        if (industrialDraining) {
            failCapture(requestId, trackingId, tr("Waiting for the previous industrial camera request to finish"));
            return;
        }
        if (industrialCapturePending) {
            if (requestId == 0) return;
            failCapture(requestId, trackingId, QStringLiteral("Industrial camera is still processing the previous frame"));
            return;
        }
        industrialCapturePending = true;
        industrialEpoch = inputEpoch;
        industrialPeriodicGeneration = activePeriodicGeneration;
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
    if (!requestId || trackingId < 0) {
        failCapture(requestId, trackingId, tr("Invalid tracking capture request"));
        return;
    }
    capture(requestId, trackingId);
}

void Camera::CaptureWebcam()
{
    GeneralCapture();
}

void Camera::SetSource(QString source)
{
    if(Source == "Phone Camera" && source.trimmed() != Source) phoneServer->stop();
    Source = source.trimmed();
}

void Camera::SetDetectorInput(QString source, quint64 epoch)
{
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    if (m_macUsb && (epoch != inputEpoch || source != Source)) {
        if (const auto request = std::exchange(m_macUsb->pending, std::nullopt)) {
            m_macUsb->deadline.stop();
            if (request->id)
                failCapture(request->id, request->trackingId, tr("Camera input changed"));
        }
    }
#endif
    Source = std::move(source);
    inputEpoch = epoch;
    CaptureImage.release();
}

void Camera::ReleaseLocalDevices()
{
    phoneServer->stop();
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    closeMacUsbCamera();
#endif
    if (WebcamInstance && WebcamInstance->isOpened())
        WebcamInstance->release();
    RunningCamera = -1;
}

void Camera::ApplyUsbResolution(int width, int height)
{
#if defined(Q_OS_MACOS) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    if (m_macUsb) {
        m_macUsb->setResolution(width, height);
        return;
    }
#endif
    if (!WebcamInstance || !WebcamInstance->isOpened())
        return;
    Width = width;
    Height = height;
    configureOpenedCameraResolution();
}

void Camera::SetImages(QList<cv::Mat> images)
{
    CaptureImages.clear();
    for (const cv::Mat& image : images) {
        if (!image.empty())
            CaptureImages.append(image.clone());
    }
    FrameID = CaptureImages.isEmpty() ? -1 : 0;
    CaptureImage = CaptureImages.isEmpty() ? cv::Mat() : CaptureImages.first().clone();
    if (!inputEpoch)
        Source = QStringLiteral("Images");
}

bool Camera::OpenVideoFile(QString path, int requestedWidth, int requestedHeight)
{
    if (path.trimmed().isEmpty())
        return false;
    videoFile.release();
    if (!videoFile.open(path.toStdString()))
        return false;
    if (requestedWidth > 0)
        videoFile.set(cv::CAP_PROP_FRAME_WIDTH, requestedWidth);
    if (requestedHeight > 0)
        videoFile.set(cv::CAP_PROP_FRAME_HEIGHT, requestedHeight);
    if (!inputEpoch)
        Source = QStringLiteral("Video");
    return true;
}

void Camera::publishFrame(const cv::Mat& image, quint64 requestId, int trackingId,
                          quint64 periodic, qint64 captureNs)
{
    const auto generation = periodic ? periodic : activePeriodicGeneration;
    if (generation && generation != m_periodicGeneration.load())
        return;
    if (image.empty()) {
        failCapture(requestId, trackingId, QStringLiteral("Capture produced an empty frame"));
        return;
    }

    VisionFrame frame;
    frame.frameId = nextFrameId++;
    frame.requestId = requestId;
    frame.trackingId = trackingId;
    frame.capturedAtMonotonicNs = captureNs > 0 ? captureNs : monotonicSampleTimeNs();
    frame.source = Source;
    frame.inputEpoch = inputEpoch;
    frame.periodicGeneration = generation;
    frame.image = image.clone();

    CaptureImage = frame.image;
    OriginWidth = frame.image.cols;
    OriginHeight = frame.image.rows;

    // The blocking receiver creates the matching encoder snapshot before any
    // detector can observe this exact frame.
    if (frame.feedsTracking())
        emit StartedCapture(trackingId, frame.frameId, requestId);
    emit FrameCaptured(frame);
    if (!frame.isCalibrationSnapshot())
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
    ReleaseLocalDevices();
    videoFile.release();
    industrialCaptureTimeout->stop();
    industrialCapturePending = false;
    pendingIndustrialRequestId = 0;
}

bool Camera::configureOpenedCameraResolution()
{
    if (!WebcamInstance || !WebcamInstance->isOpened())
        return false;

    int targetWidth = Width;
    int targetHeight = Height;

#ifdef Q_OS_MACOS
    if (targetWidth <= 0 || targetHeight <= 0) {
        targetWidth = 1280;
        targetHeight = 720;
    }

    applyResolution(WebcamInstance, targetWidth, targetHeight);
#else
    if (targetWidth > 0 && targetHeight > 0) {
        applyResolution(WebcamInstance, targetWidth, targetHeight);
    } else {
        const cv::Size maxRes = GetMaxResolution(WebcamInstance);
        targetWidth = maxRes.width;
        targetHeight = maxRes.height;
        applyResolution(WebcamInstance, targetWidth, targetHeight);
    }
#endif

    Width = WebcamInstance->get(cv::CAP_PROP_FRAME_WIDTH);
    Height = WebcamInstance->get(cv::CAP_PROP_FRAME_HEIGHT);
    return Width > 0 && Height > 0;
}

cv::Size Camera::GetMaxResolution(cv::VideoCapture* cap)
{
    if (!cap || !cap->isOpened())
        return cv::Size(640, 480); // Default fallback
    
    // List of common resolutions from highest to lowest
    std::vector<cv::Size> resolutions = {
        cv::Size(3840, 2160), // 4K
        cv::Size(2560, 1440), // 1440p
        cv::Size(1920, 1080), // 1080p
        cv::Size(1280, 720),  // 720p
        cv::Size(800, 600),   // SVGA
        cv::Size(640, 480),   // VGA
        cv::Size(320, 240)    // QVGA
    };
    
    for (const auto& res : resolutions)
    {
        // Try to set the resolution
        cap->set(cv::CAP_PROP_FRAME_WIDTH, res.width);
        cap->set(cv::CAP_PROP_FRAME_HEIGHT, res.height);
        
        // Check if the resolution was accepted
        int actualWidth = cap->get(cv::CAP_PROP_FRAME_WIDTH);
        int actualHeight = cap->get(cv::CAP_PROP_FRAME_HEIGHT);
        
        // If the resolution matches or is close enough, use it
        if (abs(actualWidth - res.width) <= 10 && abs(actualHeight - res.height) <= 10)
        {
            qDebug() << "Maximum resolution found:" << actualWidth << "x" << actualHeight;
            return cv::Size(actualWidth, actualHeight);
        }
    }
    
    // If no resolution worked, return whatever the camera currently supports
    int currentWidth = cap->get(cv::CAP_PROP_FRAME_WIDTH);
    int currentHeight = cap->get(cv::CAP_PROP_FRAME_HEIGHT);
    
    qDebug() << "Using current resolution:" << currentWidth << "x" << currentHeight;
    return cv::Size(currentWidth, currentHeight);
}
