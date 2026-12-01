#pragma once
#include "MultiCameraVision.h"
#include "WorkerQuiescence.h"
#include <QMutex>
#include <QObject>
#include <QThread>
#include <QPointer>
#include <memory>

// A single-slot mailbox is shared only between the source and its camera worker.
struct VisionFrameMailbox
{
    QMutex mutex;
    cv::Mat image;
    quint64 sequence = 0;
    qint64 capturedMs = 0;
};
class VisionCameraWorker;
class ExternalDetector;
class VisionCameraSession final : public QObject
{
    Q_OBJECT
  public:
    explicit VisionCameraSession(const MultiVision::Config&, QObject* parent = nullptr,
                                 std::shared_ptr<VisionFrameMailbox> currentFeed = {});
    ~VisionCameraSession() override;
    MultiVision::Config config() const
    {
        return m_config;
    }
    bool running() const
    {
        return m_running;
    }
    bool paused() const
    {
        return m_paused;
    }
    void setPaused(bool paused);
    void step();
    quint64 revision() const
    {
        return m_revision;
    }
    // Thread safe; replaces rather than queues old frames. Images are detached here.
    void offerFrame(const cv::Mat& image, qint64 capturedMs);
    void setConfig(const MultiVision::Config&);
    void setStartOnStartup(bool enabled) { m_config.startOnStartup = enabled; }
    WorkerQuiescence::Task shutdownTask();
    void requestShutdown();
    void start(bool requestPermission = true);
    void stop();
    void resetTracks();
    void resetCounts();
    ExternalDetector* externalDetector() const { return m_external; }
  signals:
    void shutdownFinished();
    void resultReady(const MultiVision::Result&);
    void stateChanged(const QString& state);
    void configureWorker(const MultiVision::Config&, quint64 revision, bool running, bool paused,
                         bool clearCounts);
    void resetWorkerTracks();
    void stepWorker();

  private:
    MultiVision::Config m_config;
    bool m_closing = false;
    bool m_shutdownRequested = false;
    bool m_running = false, m_paused = false, m_permissionPending = false;
    quint64 m_revision = 0;
    std::shared_ptr<VisionFrameMailbox> m_mailbox;
    QPointer<QThread> m_thread;
    QPointer<VisionCameraWorker> m_worker;
    ExternalDetector* m_external;
};
