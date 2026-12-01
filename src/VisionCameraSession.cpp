#include "VisionCameraSession.h"
#include "ExternalDetector.h"
#include "CameraCaptureProcess.h"
#include "OrangePiCameraClient.h"
#include "VisionGeometry.h"
#include "CellSimulation.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QTimer>
#include <QCoreApplication>
#if QT_VERSION >= QT_VERSION_CHECK(6,5,0)
#include <QPermissions>
#endif
#include <QUrl>
#include <cmath>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

class VisionCameraWorker final : public QObject
{
    Q_OBJECT
  public:
    explicit VisionCameraWorker(std::shared_ptr<VisionFrameMailbox> mailbox,
                                std::shared_ptr<VisionFrameMailbox> current)
        : box(std::move(mailbox)), currentBox(std::move(current))
    {
    }
    void configure(const MultiVision::Config& next, quint64 generation, bool active, bool hold,
                   bool clearCounts)
    {
        const bool sourceChanged =
            c.source != next.source || c.address != next.address ||
            (c.cameraDeviceId.isEmpty() && next.cameraDeviceId.isEmpty() && c.cameraIndex != next.cameraIndex) || c.cameraDeviceId != next.cameraDeviceId || c.loopVideo != next.loopVideo ||
            c.geometry.value("width").toInt(640) != next.geometry.value("width").toInt(640) ||
            c.geometry.value("height").toInt(480) != next.geometry.value("height").toInt(480);
        if (sourceChanged || (!running && active) || clearCounts)
            engine.resetCounts();
        if (sourceChanged || !active || !running)
            closeSource();
        if (paused != hold)
            engine.resetTracks();
        paused = hold;
        c = next;
        revision = generation;
        running = active;
        waiting = false;
        engine.configure(c);
        delivered = false;
        // A frame may have been consumed immediately before this queued configuration
        // arrived. Re-evaluate the latest fresh feed with the new revision as well.
        if (!sourceChanged && active)
            lastSequence = 0;
        if (!timer)
        {
            timer = new QTimer(this);
            timer->setTimerType(Qt::PreciseTimer);
            connect(timer, &QTimer::timeout, this, &VisionCameraWorker::tick);
        }
        timer->setInterval(qMax(1, (1000 + c.fps - 1) / c.fps));
        if (!active)
        {
            timer->stop();
            emit state("Stopped", revision, false);
            return;
        }
        // Detector edits can arrive while the same capture process is opening.
        if (!opened && !captureProcess)
            openSource();
        if (running)
        {

            if (paused)
            {
                timer->stop();
                emit state("Review", revision, true);
                if(c.external.value("enabled").toBool())tick();else reprocess();
            }
            else
                timer->start();
        }
    }
    void step()
    {
        if (running && paused && !delivered)
        {
            tick();
        }
    }
    void reprocess()
    {
        if (!lastImage.empty() && running && paused && !delivered)
            deliver(lastImage, lastCaptured, false);
    }
    void externalResult(const QImage& image,const QVector<MultiVision::Object>& objects,quint64 frame,qint64 captured,quint64 rev,bool review)
    {
        if(!running || revision!=rev || paused!=review)return;
        QImage rgb=image.convertToFormat(QImage::Format_RGB888);cv::Mat bgr;
        cv::cvtColor(cv::Mat(rgb.height(),rgb.width(),CV_8UC3,rgb.bits(),rgb.bytesPerLine()),bgr,cv::COLOR_RGB2BGR);
        auto output=engine.process(bgr,frame,captured,review,&objects,true);output.revision=rev;
        delivered=true;emit result(output);
    }
    void externalInterrupted(QString reason,quint64 rev)
    {
        if(rev!=revision)return;delivered=false;engine.resetTracks();
        if(running)emit state(reason.isEmpty()?"Waiting for external detector":reason,rev,true);
    }
    void acknowledge(quint64 generation)
    {
        if (generation == revision)
            delivered = false;
    }
    void reset()
    {
        engine.resetTracks();
    }
    void shutdown()
    {
        running = false;
        if (timer)
            timer->stop();
        closeSource();
    }
  signals:
    void result(const MultiVision::Result&);
    void externalFrame(QImage image,quint64 frame,qint64 captured,quint64 revision,bool review);
    void state(const QString&, quint64, bool active);

  private:
    MultiVision::Config c;
    quint64 revision = 0, frameId = 0, lastSequence = 0;
    bool running = false, opened = false, delivered = false, waiting = false, paused = false;
    QTimer* timer = nullptr;
    OrangePiCameraClient* remote = nullptr;
    CameraCaptureProcess* captureProcess = nullptr;
    qint64 pendingCaptured = 0;
    cv::Mat still, lastImage;
    qint64 lastCaptured = 0;
    int mediaFrame = -1, mediaFrames = 0;
    MultiVision::Engine engine;
    std::shared_ptr<VisionFrameMailbox> box, currentBox;
    static qint64 now()
    {
        QElapsedTimer time;
        time.start();
        return time.msecsSinceReference();
    }
    void closeSource()
    {
        if (remote)
        {
            remote->stop();
            delete remote;
            remote = nullptr;
        }
        if (captureProcess) {
            disconnect(captureProcess, nullptr, this, nullptr);
            captureProcess->stop();
            captureProcess->deleteLater();
            captureProcess = nullptr;
        }
        still.release();
        lastImage.release();
        lastCaptured = 0;
        mediaFrame = -1;
        mediaFrames = 0;
        opened = false;
        lastSequence = 0;
        engine.resetTracks();
        {
            QMutexLocker lock(&box->mutex);
            box->image.release();
        }
        if (c.source == "Current camera")
        {
            QMutexLocker feedLock(&currentBox->mutex);
            lastSequence = currentBox->sequence;
        }
    }
    void fail(const QString& message)
    {
        running = false;
        if (timer)
            timer->stop();
        closeSource();
        emit state(message, revision, false);
    }
    void openSource()
    {
        emit state("Opening…", revision, true);
        try
        {
            if (c.source == "Current camera")
            {
                QMutexLocker lock(&currentBox->mutex);
                lastSequence = currentBox->sequence;
                opened = true;
                emit state("Waiting for current camera", revision, true);
                return;
            }
            if(c.source=="External") {opened=true;emit state("Waiting for external detector",revision,true);return;}
            if(c.source=="Simulation") {
                if(!CellSimulation::find(c.address)){fail("Simulation cell is unavailable");return;}
                opened=true;return;
            }
            if (c.source == "Orange Pi")
            {
                if (!OrangePiCameraClient::validEndpoint(QUrl(c.address)))
                {
                    fail("Enter an HTTP(S) Orange Pi endpoint");
                    return;
                }
                remote = new OrangePiCameraClient(this);
                connect(remote, &OrangePiCameraClient::frameReady, this,
                        [this](const QImage& image)
                        {
                            const QImage rgb = image.convertToFormat(QImage::Format_RGB888);
                            cv::Mat bgr;
                            cv::cvtColor(cv::Mat(rgb.height(), rgb.width(), CV_8UC3,
                                                 const_cast<uchar*>(rgb.constBits()),
                                                 rgb.bytesPerLine()),
                                         bgr, cv::COLOR_RGB2BGR);
                            QMutexLocker lock(&box->mutex);
                            box->image = bgr;
                            box->capturedMs = now();
                            ++box->sequence;
                        });
                connect(remote, &OrangePiCameraClient::failed, this,
                        [this](const QString& message)
                        {
                            // Defer deleting the sender until its signal has returned.
                            const auto generation = revision;
                            QTimer::singleShot(0, this,
                                               [this, message, generation]
                                               {
                                                   if (running && generation == revision)
                                                       fail(message);
                                               });
                        });
                remote->start(QUrl(c.address));
                opened = true;
                return;
            }
            if (c.source == "Image / video")
            {
                QFile file(c.address);
                if (file.open(QIODevice::ReadOnly))
                {
                    // Decode images without ASCII path restrictions. Do not read whole videos.
                    if (file.size() < 64 * 1024 * 1024)
                    {
                        const auto bytes = file.readAll();
                        still = cv::imdecode(std::vector<uchar>(bytes.begin(), bytes.end()),
                                             cv::IMREAD_COLOR);
                    }
                }
                if (!still.empty())
                {
                    opened = true;
                    return;
                }
            }
            if (QStringList{"Image / video", "USB camera", "Stream URL"}.contains(c.source))
            {
                captureProcess = new CameraCaptureProcess(this);
                const QPointer<CameraCaptureProcess> capture(captureProcess);
                connect(captureProcess, &CameraCaptureProcess::opened, this,
                        [this](int, int, int frames, double nativeFps) {
                    if (!running) return;
                    opened = true; mediaFrames = frames;
                    if (c.source == "Image / video" && nativeFps > 0 && nativeFps <= 1000)
                        timer->setInterval(qMax(timer->interval(), int(std::ceil(1000. / nativeFps))));
                    if (paused) tick(); else timer->start();
                });
                connect(captureProcess, &CameraCaptureProcess::frameReady, this,
                        [this](const cv::Mat& image, int frame, bool rewound) {
                    if (!running || delivered) return;
                    if (rewound) engine.resetTracks();
                    mediaFrame = frame;
                    deliver(image, pendingCaptured, true);
                });
                connect(captureProcess, &CameraCaptureProcess::failed, this,
                        [this, capture](const QString& reason) {
                    // The sender's callback must return before deleting it.
                    QTimer::singleShot(0, this, [this, capture, reason] {
                        if (running && capture && capture == captureProcess) fail(reason);
                    });
                });
                captureProcess->open({{"source", c.source}, {"address", c.address},
                    {"deviceId", c.cameraDeviceId}, {"index", c.cameraIndex}, {"width", c.geometry.value("width").toInt(640)},
                    {"height", c.geometry.value("height").toInt(480)}, {"fps", c.fps}, {"loop", c.loopVideo}});
                return;
            }
            else
            {
                fail("Unknown camera source");
                return;
            }
            if (!opened)
                fail("Cannot open this source. Check its address or whether another app is using "
                     "it.");
        }
        catch (const std::exception& e)
        {
            fail(QString::fromUtf8(e.what()));
        }
    }
    void deliver(const cv::Mat& image, qint64 captured, bool fresh)
    {
        if (fresh)
        {
            lastImage = image.clone();
            lastCaptured = captured;
            ++frameId;
        }
        if (paused)
            engine.resetTracks();
        if(c.external.value("enabled").toBool()) {
            try {
                auto prepared=MultiVision::Engine::prepareImage(image,c.geometry);cv::Mat rgb;cv::cvtColor(prepared,rgb,cv::COLOR_BGR2RGB);
                delivered=true;emit externalFrame(QImage(rgb.data,rgb.cols,rgb.rows,int(rgb.step),QImage::Format_RGB888).copy(),frameId,captured,revision,paused);
            } catch(const std::exception& e) {fail(QString::fromUtf8(e.what()));}
            return;
        }
        auto output = engine.process(image, frameId, captured, paused);
        output.revision = revision;
        output.review = paused;
        output.mediaFrame = mediaFrame;
        output.mediaFrames = mediaFrames;
        if (paused)
        {
            for (auto& object : output.detections)
            {
                object.uid = 0;
                object.confirmed = false;
                object.hits = 1;
            }
            output.tracks.clear();
        }
        delivered = true;
        emit result(output);
    }
    void tick()
    {
        if (!running || !opened || delivered || c.source=="External")
            return;
        cv::Mat image;
        qint64 captured = now();
        try
        {
            if(c.source=="Simulation") {
                const auto model=CellSimulation::find(c.address);
                if(!model){fail("Simulation cell closed");return;}
                image=model->cameraFrame();
                if(image.empty()){if(!waiting){waiting=true;engine.resetTracks();emit state("Simulated camera offline",revision,true);}return;}
                waiting=false;
            }
            else if (c.source == "Current camera" || remote)
            {
                if (remote)
                    remote->requestFrame();
                auto feed = c.source == "Current camera" ? currentBox : box;
                QMutexLocker lock(&feed->mutex);
                if (!feed->image.empty() && now() - feed->capturedMs > 1500)
                {
                    if (!waiting)
                    {
                        waiting = true;
                        engine.resetTracks();
                        emit state("Waiting for frames", revision, true);
                    }
                    return;
                }
                if (feed->image.empty() || feed->sequence == lastSequence)
                    return;
                waiting = false;
                image = feed->image;
                captured = feed->capturedMs;
                lastSequence = feed->sequence;
            }
            else if (!still.empty())
                image = still;
            else if (captureProcess)
            {
                if (!captureProcess->pending()) {
                    pendingCaptured = captured;
                    captureProcess->requestFrame();
                }
                return;
            }
            deliver(image, captured, true);
        }
        catch (const std::exception& e)
        {
            fail(QString::fromUtf8(e.what()));
        }
    }
};
VisionCameraSession::VisionCameraSession(const MultiVision::Config& config, QObject* parent,
                                         std::shared_ptr<VisionFrameMailbox> currentFeed)
    : QObject(parent), m_config(config), m_mailbox(std::make_shared<VisionFrameMailbox>()),
      m_thread(new QThread),
      m_worker(new VisionCameraWorker(m_mailbox, currentFeed ? currentFeed : m_mailbox)),
      m_external(new ExternalDetector(this))
{
    qRegisterMetaType<MultiVision::Config>();
    qRegisterMetaType<MultiVision::Result>();
    m_worker->moveToThread(m_thread);
    connect(m_worker,&VisionCameraWorker::externalFrame,m_external,&ExternalDetector::offer);
    connect(m_external,&ExternalDetector::accepted,m_worker,&VisionCameraWorker::externalResult);
    connect(m_external,&ExternalDetector::interrupted,m_worker,&VisionCameraWorker::externalInterrupted);
    connect(this,&VisionCameraSession::configureWorker,m_external,[this](const MultiVision::Config& c,quint64 rev,bool active,bool review,bool){m_external->configure(c,rev,active,review);});
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_thread, &QThread::finished, m_thread, &QObject::deleteLater);
    connect(m_thread, &QThread::finished, this, &VisionCameraSession::shutdownFinished);
    connect(this, &VisionCameraSession::configureWorker, m_worker, &VisionCameraWorker::configure);
    connect(this, &VisionCameraSession::stepWorker, m_worker, &VisionCameraWorker::step);
    connect(this, &VisionCameraSession::resetWorkerTracks, m_worker, &VisionCameraWorker::reset);
    connect(m_worker, &VisionCameraWorker::state, this,
            [this](const QString& state, quint64 rev, bool active)
            {
                if (rev != m_revision)
                    return;
                m_running = active;
                if (!active)
                    m_paused = false;
                emit stateChanged(state);
            });
    connect(m_worker, &VisionCameraWorker::result, this,
            [this](const MultiVision::Result& result)
            {
                if (m_running && result.revision == m_revision &&
                    (!m_config.external.value("enabled").toBool() || m_external->acceptsResult(result.frameId,result.revision))) {
                    m_external->processed(result.revision);
                    emit resultReady(result);
                }
                if (m_worker)
                    QMetaObject::invokeMethod(m_worker.data(), [worker = m_worker, rev = result.revision]
                    { if (worker) worker->acknowledge(rev); }, Qt::QueuedConnection);
            });
    m_thread->setObjectName(QStringLiteral("Vision-%1").arg(config.id));
    m_thread->start();
}
VisionCameraSession::~VisionCameraSession()
{
    // A driver may be blocked in a vendor call. Worker state and thread handles
    // outlive the UI and release themselves after that call returns.
    if (m_worker) disconnect(m_worker, nullptr, this, nullptr);
    requestShutdown();
}
void VisionCameraSession::requestShutdown()
{
    if (m_shutdownRequested) return;
    m_shutdownRequested = true;
    m_closing = true;
    m_running = false;
    m_paused = false;
    ++m_revision;
    m_external->configure(m_config,m_revision,false,false);
    if (!m_worker) return;
    QMetaObject::invokeMethod(m_worker.data(), [worker = m_worker] {
        if (worker) worker->shutdown();
        QThread::currentThread()->quit();
    }, Qt::QueuedConnection);
}
WorkerQuiescence::Task VisionCameraSession::shutdownTask()
{
    // Preflight prepares but does not quit: its ticket must execute even after
    // a pending removal. A finished worker needs no additional preparation.
    if (!m_worker || !m_thread || !m_thread->isRunning()) return {"Camera " + m_config.name, nullptr, {}};
    m_closing = true;
    stop();
    return {"Camera " + m_config.name, m_worker.data(), [worker = m_worker] { if (worker) worker->shutdown(); }};
}

void VisionCameraSession::offerFrame(const cv::Mat& image, qint64 captured)
{
    QMutexLocker lock(&m_mailbox->mutex);
    m_mailbox->image = image.clone();
    m_mailbox->capturedMs = captured;
    ++m_mailbox->sequence;
}
void VisionCameraSession::setConfig(const MultiVision::Config& config)
{
    if (m_closing) return;
    if (m_permissionPending) stop();
    auto next = config;
    if (m_config.source != next.source || m_config.address != next.address ||
        (m_config.cameraDeviceId.isEmpty() && next.cameraDeviceId.isEmpty() && m_config.cameraIndex != next.cameraIndex) || m_config.cameraDeviceId != next.cameraDeviceId ||
        m_config.geometry.value("width").toInt(640) != next.geometry.value("width").toInt(640) ||
        m_config.geometry.value("height").toInt(480) != next.geometry.value("height").toInt(480))
        m_paused = false;
    next.geometry = VisionGeometry::invalidate(m_config.geometry, next.geometry,
                                               m_config.source != next.source ||
                                                   m_config.address != next.address ||
                                                   (m_config.cameraDeviceId.isEmpty() && next.cameraDeviceId.isEmpty() && m_config.cameraIndex != next.cameraIndex) || m_config.cameraDeviceId != next.cameraDeviceId);
    m_config = next;
    ++m_revision;
    emit configureWorker(m_config, m_revision, m_running, m_paused, false);
}
void VisionCameraSession::start(bool requestPermission)
{
    if (m_closing || m_permissionPending) return;
#if QT_VERSION >= QT_VERSION_CHECK(6,5,0)
    if(m_config.source=="USB camera") {
        auto* app=QCoreApplication::instance(); QCameraPermission permission;
        const auto access=app->checkPermission(permission);
        if(access==Qt::PermissionStatus::Undetermined) {
            if (!requestPermission) {
                emit stateChanged("Camera access required · press Start to allow");
                return;
            }
            m_permissionPending=true;m_running=true; const auto revision=++m_revision;
            emit stateChanged("Allow camera access");
            app->requestPermission(permission,this,[this,revision](const QPermission& granted) {
                if(m_revision!=revision || !m_permissionPending)return;
                m_permissionPending=false;m_running=false;
                if(granted.status()==Qt::PermissionStatus::Granted)start();
                else emit stateChanged("Camera permission denied · allow access in system settings");
            });
            return;
        }
        if(access==Qt::PermissionStatus::Denied) {m_running=false;emit stateChanged("Camera permission denied · allow access in system settings");return;}
    }
#endif
    m_running = true;
    m_paused = false;
    ++m_revision;
    emit configureWorker(m_config, m_revision, true, false, false);
}
void VisionCameraSession::stop()
{
    m_permissionPending = false;
    m_running = false;
    m_paused = false;
    ++m_revision;
    emit configureWorker(m_config, m_revision, false, false, false);
    emit stateChanged("Stopped");
}
void VisionCameraSession::resetTracks()
{
    ++m_revision;
    emit configureWorker(m_config, m_revision, m_running, m_paused, false);
    emit resetWorkerTracks();
}
void VisionCameraSession::resetCounts()
{
    ++m_revision;
    emit configureWorker(m_config, m_revision, m_running, m_paused, true);
}
void VisionCameraSession::setPaused(bool paused)
{
    if (!m_running || m_paused == paused)
        return;
    m_paused = paused;
    ++m_revision;
    emit stateChanged(paused ? "Review" : "Opening…");
    emit configureWorker(m_config, m_revision, true, m_paused, false);
}
void VisionCameraSession::step()
{
    if (m_running && m_paused)
        emit stepWorker();
}
#include "VisionCameraSession.moc"
