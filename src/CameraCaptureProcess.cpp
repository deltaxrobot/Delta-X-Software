#include "CameraCaptureProcess.h"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QCamera>
#include <QCameraDevice>
#include <QMediaDevices>
#include <QMediaCaptureSession>
#include <QVideoSink>
#include <QVideoFrame>
#include <QEventLoop>
#include <QImage>
#include <memory>
#include <QJsonDocument>
#include <QUrl>
#include <cstdio>
#include <cmath>
#include <limits>
#include <opencv2/imgproc.hpp>
#include <stdexcept>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/videoio.hpp>

namespace {
constexpr qsizetype MaxPacket = 32 * 1024 * 1024;
constexpr int MaxDimension = 4096;
QByteArray packet(const QJsonObject& object) { return QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n'; }
}
CameraCaptureProcess::CameraCaptureProcess(QObject* parent) : QObject(parent), m_deadline(new QTimer(this))
{
    m_program = QCoreApplication::applicationFilePath();
    m_arguments = {QStringLiteral("--camera-capture-helper")};
    m_deadline->setSingleShot(true);
    connect(m_deadline, &QTimer::timeout, this, [this] { fail("Camera " + m_operation + " timed out; capture process stopped"); });
}
CameraCaptureProcess::~CameraCaptureProcess() { stop(); }
void CameraCaptureProcess::setExecutable(const QString& program, const QStringList& arguments)
{
    stop(); m_program = program; m_arguments = arguments;
}
void CameraCaptureProcess::setTimeouts(int openMs, int readMs)
{
    m_openMs = qBound(10, openMs, 30000); m_readMs = qBound(10, readMs, 30000);
}
void CameraCaptureProcess::open(const QJsonObject& config)
{
    stop();
    auto* process = new QProcess(this);
    m_process = process;
    process->setProcessChannelMode(QProcess::SeparateChannels);
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        if (m_process == process) consume();
    });
    connect(process, &QProcess::readyReadStandardError, process, [process] { process->readAllStandardError(); });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError) {
        if (m_process == process) fail("Camera process error: " + process->errorString());
    });
    connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, process](int, QProcess::ExitStatus) {
                if (m_process == process) fail("Camera process exited unexpectedly");
            });
    connect(process, &QProcess::started, this, [this, process, config] {
        if (m_process == process) send(config, "open", m_openMs);
    });
    m_operation = "starting";
    m_deadline->start(m_openMs);
    process->start(m_program, m_arguments);
}
void CameraCaptureProcess::send(const QJsonObject& request, const QString& operation, int timeout)
{
    m_operation = operation;
    QJsonObject value = request; value["op"] = operation;
    if (!m_process || m_process->write(packet(value)) < 0) { fail("Cannot send camera request"); return; }
    m_deadline->start(timeout);
}
bool CameraCaptureProcess::requestFrame()
{
    if (!m_ready || pending()) return false;
    send({}, "read", m_readMs); return m_process && m_operation == "read";
}
void CameraCaptureProcess::stop()
{
    m_ready = false; m_operation.clear(); m_input.clear(); m_deadline->stop();
    if (!m_process) return;
    auto* process = m_process.data(); m_process.clear();
    disconnect(process, nullptr, this, nullptr);
    // Keep the QProcess owner alive until the OS confirms exit. No wait here.
    process->setParent(nullptr);
    connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), process, &QObject::deleteLater);
    if (process->state() == QProcess::NotRunning) process->deleteLater();
    else process->kill();
    if (auto* app = QCoreApplication::instance()) {
        if (process->thread() != app->thread()) process->moveToThread(app->thread());
        QMetaObject::invokeMethod(app, [process = QPointer<QProcess>(process), app] {
            if (!process) return;
            process->setParent(app);
            if (process->state() == QProcess::NotRunning) process->deleteLater();
        }, Qt::QueuedConnection);
    }
}
void CameraCaptureProcess::fail(const QString& reason) { stop(); emit failed(reason); }
void CameraCaptureProcess::consume()
{
    while (m_process && m_process->bytesAvailable() > 0) {
        const qsizetype available = MaxPacket + 1 - m_input.size();
        m_input += m_process->read(qMin<qint64>(65536, available));
        if (m_input.size() > MaxPacket) { fail("Camera packet exceeds size limit"); return; }
        const auto end = m_input.indexOf('\n');
        if (end < 0) continue;
        if (end != m_input.size() - 1 || m_process->bytesAvailable() > 0 || m_operation.isEmpty()) {
            fail("Unexpected camera packet"); return;
        }
        QJsonParseError error;
        const auto value = QJsonDocument::fromJson(m_input.left(end), &error).object();
        m_input.clear();
        if (error.error != QJsonParseError::NoError || value["op"].toString() != m_operation) {
            fail("Invalid camera protocol reply"); return;
        }
        const QString operation = m_operation;
        m_operation.clear(); m_deadline->stop();
        if (!value["error"].toString().isEmpty()) { fail(value["error"].toString()); return; }
        const int width = value["width"].toInt(), height = value["height"].toInt();
        if (width <= 0 || height <= 0 || width > MaxDimension || height > MaxDimension) {
            fail("Invalid camera frame dimensions"); return;
        }
        if (operation == "open") {
            m_ready = true;
            emit opened(width, height, qMax(0, value["frames"].toInt()), value["fps"].toDouble());
        } else {
            const auto encoded = QByteArray::fromBase64(value["png"].toString().toLatin1());
            // PNG dimensions must agree with the envelope before native decoding.
            if (encoded.size() < 24 || encoded.left(8) != QByteArray::fromHex("89504e470d0a1a0a")) {
                fail("Invalid camera PNG"); return;
            }
            auto dimension = [&](int at) { quint32 n = 0; for (int i = 0; i < 4; ++i) n = (n << 8) | uchar(encoded[at + i]); return n; };
            if (dimension(16) != quint32(width) || dimension(20) != quint32(height)) {
                fail("Camera PNG dimensions do not match"); return;
            }
            try {
                auto image = cv::imdecode(std::vector<uchar>(encoded.begin(), encoded.end()), cv::IMREAD_COLOR);
                if (image.empty() || image.cols != width || image.rows != height) { fail("Cannot decode camera frame"); return; }
                emit frameReady(image, value["frame"].toInt(-1), value["rewound"].toBool());
            } catch (const std::exception& e) { fail(QString::fromUtf8(e.what())); }
        }
    }
}

int runCameraCaptureHelper(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    QMediaCaptureSession session;
    QVideoSink sink;
    std::unique_ptr<QCamera> webcam;
    QImage latest;
    quint64 sequence=0;
    QString cameraError;
    QObject::connect(&sink,&QVideoSink::videoFrameChanged,&app,[&](const QVideoFrame& frame) {
        if (frame.isValid()) {
            auto image=frame.toImage();
            // Own the pixels before the camera reuses its native frame buffer.
            if(!image.isNull()){latest=image.copy();++sequence;}
        }
    });
    auto waitForImageAfter = [&](quint64 before, int timeout) {
        QEventLoop loop;
        QTimer deadline;
        deadline.setSingleShot(true);
        QObject::connect(&sink, &QVideoSink::videoFrameChanged, &loop, &QEventLoop::quit);
        QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(webcam.get(), &QCamera::errorOccurred, &loop, &QEventLoop::quit);
        deadline.start(timeout);
        while (sequence == before && cameraError.isEmpty() && deadline.isActive())
            loop.exec();
        if (!cameraError.isEmpty())
            throw std::runtime_error(cameraError.toStdString());
        return sequence != before && !latest.isNull();
    };
    cv::VideoCapture capture;
    bool loop = false, media = false;
    // stdin requests are tiny, bounded JSON lines; stdout contains only replies.
    char input[16384];
    while (std::fgets(input, sizeof(input), stdin)) {
        QByteArray bytes(input);
        if (!bytes.endsWith('\n')) return 2;
        QJsonParseError parse;
        const auto request = QJsonDocument::fromJson(bytes, &parse).object();
        if (parse.error != QJsonParseError::NoError) return 2;
        const QString op = request["op"].toString();
        QJsonObject reply{{"op", op}};
        try {
            if (op == "open") {
                const QString source = request["source"].toString();
                media = source == "Image / video";
                const QString address = request["address"].toString();
                loop = request["loop"].toBool();
                bool ok = false;
                if (source == "USB camera" && !request["deviceId"].toString().isEmpty()) {
                    const auto id=QByteArray::fromBase64(request["deviceId"].toString().toLatin1());
                    QCameraDevice selected;
                    for(const auto& d:QMediaDevices::videoInputs())if(d.id()==id){selected=d;break;}
                    if(selected.isNull()) throw std::runtime_error("Webcam unplugged. Reconnect it or choose another named webcam.");
                    webcam=std::make_unique<QCamera>(selected); session.setCamera(webcam.get()); session.setVideoSink(&sink);
                    QObject::connect(webcam.get(),&QCamera::errorOccurred,&app,[&](QCamera::Error,const QString& reason){cameraError=reason;});
                    const QSize size(request["width"].toInt(640),request["height"].toInt(480));
                    double best=std::numeric_limits<double>::max(); QCameraFormat format;
                    for(const auto& f:selected.videoFormats()) {
                        const double score=std::abs(f.resolution().width()-size.width())+std::abs(f.resolution().height()-size.height())+
                            std::abs(f.maxFrameRate()-request["fps"].toInt(15));
                        if(score<best){format=f;best=score;}
                    }
                    if(!format.isNull())webcam->setCameraFormat(format);
                    const auto beforeStart = sequence;
                    webcam->start();
                    if (!waitForImageAfter(beforeStart, 4500))
                        throw std::runtime_error("Webcam detected but sent no frames. Try a direct USB port or close other camera apps.");
                    ok = true;
                } else if (source == "USB camera") {
                    const int id = request["index"].toInt(-1);
                    if (id < 0 || id > 999) throw std::runtime_error("Invalid USB camera index");
#ifdef Q_OS_MACOS
                    ok = capture.open(id, cv::CAP_AVFOUNDATION);
#elif defined(Q_OS_WIN)
                    ok = capture.open(id, cv::CAP_MSMF);
                    if (!ok) ok = capture.open(id, cv::CAP_DSHOW);
#else
                    ok = capture.open(id);
#endif
                    if (ok) {
                        capture.set(cv::CAP_PROP_BUFFERSIZE, 1);
                        const int w = request["width"].toInt(640), h = request["height"].toInt(480);
                        if (w <= 0 || h <= 0 || w > MaxDimension || h > MaxDimension) throw std::runtime_error("Unsupported capture dimensions");
                        capture.set(cv::CAP_PROP_FRAME_WIDTH, w);
                        capture.set(cv::CAP_PROP_FRAME_HEIGHT, h);
                        capture.set(cv::CAP_PROP_FPS, qBound(1, request["fps"].toInt(15), 120));
                    }
                } else if (source == "Stream URL") {
                    const QUrl url(address);
                    if (!QStringList{"rtsp", "rtsps", "http", "https"}.contains(url.scheme()) || url.host().isEmpty()) throw std::runtime_error("Invalid stream URL");
                    ok = capture.open(address.toStdString(), cv::CAP_FFMPEG,
                        {cv::CAP_PROP_OPEN_TIMEOUT_MSEC, 4000, cv::CAP_PROP_READ_TIMEOUT_MSEC, 2000});
                } else if (source == "Image / video") ok = capture.open(address.toStdString());
                else throw std::runtime_error("Unsupported capture source");
                if (!ok) throw std::runtime_error("Cannot open camera source");
                reply["width"] = webcam ? latest.width() : int(capture.get(cv::CAP_PROP_FRAME_WIDTH));
                reply["height"] = webcam ? latest.height() : int(capture.get(cv::CAP_PROP_FRAME_HEIGHT));
                reply["frames"] = qMax(0, int(capture.get(cv::CAP_PROP_FRAME_COUNT)));
                const double fps = capture.get(cv::CAP_PROP_FPS);
                reply["fps"] = std::isfinite(fps) ? fps : 0;
            } else if (op == "read") {
                cv::Mat image;
                if(webcam) {
                    app.processEvents();
                    if (!waitForImageAfter(sequence, 2000))
                        throw std::runtime_error("Webcam stopped sending frames. Check the USB connection and restart the camera.");
                    const auto rgb = latest.convertToFormat(QImage::Format_RGB888);
                    cv::cvtColor(cv::Mat(rgb.height(),rgb.width(),CV_8UC3,const_cast<uchar*>(rgb.constBits()),rgb.bytesPerLine()),image,cv::COLOR_RGB2BGR);
                } else if (!capture.read(image) || image.empty()) {
                    if (!(loop && capture.set(cv::CAP_PROP_POS_FRAMES, 0) && capture.read(image) && !image.empty())) throw std::runtime_error("Camera stopped sending frames or end of video");
                    reply["rewound"] = true;
                }
                if (image.cols > MaxDimension || image.rows > MaxDimension) throw std::runtime_error("Capture dimensions exceed limit");
                std::vector<uchar> png;
                cv::imencode(".png", image, png, {cv::IMWRITE_PNG_COMPRESSION, 1});
                reply["png"] = QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(png.data()), int(png.size())).toBase64());
                reply["width"] = image.cols; reply["height"] = image.rows;
                reply["frame"] = media ?
                    qMax(0, int(capture.get(cv::CAP_PROP_POS_FRAMES)) - 1) : -1;
            } else return 2;
        } catch (const std::exception& e) { reply["error"] = QString::fromUtf8(e.what()); }
        auto output = packet(reply);
        if (output.size() > MaxPacket) output = packet({{"op", op}, {"error", "Camera packet exceeds size limit"}});
        if (std::fwrite(output.constData(), 1, size_t(output.size()), stdout) != size_t(output.size()) || std::fflush(stdout)) return 3;
        if (reply.contains("error")) return 1;
    }
    return 0;
}
