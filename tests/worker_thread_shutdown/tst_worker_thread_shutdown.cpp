#include "WorkerThreadShutdown.h"

#include <QAtomicInt>
#include <QDeadlineTimer>
#include <QPointer>
#include <QThread>
#include <QtTest>

#include <memory>
#include <vector>

namespace
{
// A worker that records the thread it was destroyed on.
class Worker : public QObject
{
  public:
    explicit Worker(QAtomicPointer<QThread>* destroyedOn = nullptr) : m_destroyedOn(destroyedOn) {}
    ~Worker() override
    {
        if (m_destroyedOn)
            m_destroyedOn->storeRelease(QThread::currentThread());
    }

  private:
    QAtomicPointer<QThread>* m_destroyedOn;
};

// Starts a worker the way RobotWindow does: moved to its own thread and
// deleted on that thread when the thread finishes.
Worker* startWorker(QThread* thread, QAtomicPointer<QThread>* destroyedOn = nullptr)
{
    auto* worker = new Worker(destroyedOn);
    worker->moveToThread(thread);
    QObject::connect(thread, &QThread::finished, worker, &QObject::deleteLater);
    thread->start();
    return worker;
}

// Keeps every core busy so the thread that calls stopWorkerThread is often
// preempted right after quit(), which is when a second worker->thread() read
// would hit a worker its own thread has already deleted.
class CpuLoad
{
  public:
    CpuLoad()
    {
        const int count = qMax(2, QThread::idealThreadCount() * 2);
        for (int i = 0; i < count; ++i) {
            std::unique_ptr<QThread> spinner(QThread::create([this] {
                while (!m_stop.loadAcquire()) {
                }
            }));
            spinner->start();
            m_spinners.push_back(std::move(spinner));
        }
    }
    ~CpuLoad()
    {
        m_stop.storeRelease(1);
        for (auto& spinner : m_spinners)
            spinner->wait();
    }

  private:
    QAtomicInt m_stop;
    std::vector<std::unique_ptr<QThread>> m_spinners;
};
} // namespace

class WorkerThreadShutdownTest : public QObject
{
    Q_OBJECT

  private slots:
    void stopsTheThreadAndTheWorkerIsDeletedOnIt();
    void leavesNullAndThreadlessWorkersAlone();
    void doesNotWaitOnTheCallingThread();
    void survivesWorkersDeletedRightAfterQuit();
};

void WorkerThreadShutdownTest::stopsTheThreadAndTheWorkerIsDeletedOnIt()
{
    QThread thread;
    QAtomicPointer<QThread> destroyedOn;
    QPointer<Worker> worker = startWorker(&thread, &destroyedOn);
    QVERIFY(thread.isRunning());

    stopWorkerThread(worker);

    QVERIFY(thread.isFinished());
    QVERIFY(worker.isNull());
    QCOMPARE(destroyedOn.loadAcquire(), &thread);
}

void WorkerThreadShutdownTest::leavesNullAndThreadlessWorkersAlone()
{
    stopWorkerThread(nullptr);

    QObject threadless;
    threadless.moveToThread(nullptr);
    QCOMPARE(threadless.thread(), nullptr);
    stopWorkerThread(&threadless);
}

void WorkerThreadShutdownTest::doesNotWaitOnTheCallingThread()
{
    // Waiting on the calling thread would never return; the runner's timeout
    // would report it as a hang.
    QObject local;
    stopWorkerThread(&local);
    QCOMPARE(local.thread(), QThread::currentThread());
    QVERIFY(QThread::currentThread()->isRunning());
}

void WorkerThreadShutdownTest::survivesWorkersDeletedRightAfterQuit()
{
    // Regression for the crash in ~RobotWindow: obj->thread()->quit() followed
    // by obj->thread()->wait() read the worker again after its thread had
    // already deleted it, which crashed now and then under CPU load.
    //
    // On a Mac all 20000 shutdowns take under a second, and they caught the
    // old code in all of seven runs; 2000 caught it in one run of five. The
    // Linux CI runner takes about ten seconds. The Windows CI runner needs
    // more than 10 ms per shutdown under this load, because the spinners hold
    // every core for a whole time slice, so 20000 took over five minutes. The
    // loop therefore stops after a time budget. The helper is the same code on
    // every platform: the faster runners carry the regression check and the
    // Windows run is a smoke check.
    CpuLoad load;
    constexpr int kMaxWorkers = 20000;
    constexpr int kMinWorkers = 200;
    const QDeadlineTimer budget(30000);
    int stopped = 0;
    while (stopped < kMaxWorkers && (stopped < kMinWorkers || !budget.hasExpired())) {
        QThread thread;
        QAtomicPointer<QThread> destroyedOn;
        Worker* worker = startWorker(&thread, &destroyedOn);
        stopWorkerThread(worker);
        QVERIFY(thread.isFinished());
        QCOMPARE(destroyedOn.loadAcquire(), &thread);
        ++stopped;
    }
    qInfo("Stopped %d workers under load", stopped);
}

QTEST_GUILESS_MAIN(WorkerThreadShutdownTest)
#include "tst_worker_thread_shutdown.moc"
