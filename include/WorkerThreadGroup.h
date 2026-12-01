#pragma once

#include <QList>
#include <QPointer>
#include <QThread>
#include "WorkerQuiescence.h"

// Owner-thread-only lifecycle registry. QThread objects remain owned by the
// composition root, independently of workers deleted by QThread::finished.
class WorkerThreadGroup final
{
public:
    enum class Stage { Scripts, Input, Camera, Processing, Coordinator, Tracking, Devices };

    WorkerThreadGroup() = default;
    WorkerThreadGroup(const WorkerThreadGroup&) = delete;
    WorkerThreadGroup& operator=(const WorkerThreadGroup&) = delete;
    ~WorkerThreadGroup() { stopAll(); }

    void add(QThread* thread, Stage stage, QObject* worker = nullptr, std::function<void()> prepare = {})
    {
        Q_ASSERT(thread && thread != QThread::currentThread());
        for (const auto& entry : m_entries)
            if (entry.thread == thread) return;
        m_entries.append({thread, stage, worker, std::move(prepare)});
    }

    QList<WorkerQuiescence::Task> tasks(Stage stage) const
    {
        QList<WorkerQuiescence::Task> result;
        for (const auto& entry : m_entries)
            if (entry.stage == stage && entry.worker && entry.thread && entry.thread->isRunning())
                result.append({entry.thread->objectName(), entry.worker.data(), entry.prepare});
        return result;
    }

    void stop(Stage stage)
    {
        for (const auto& entry : m_entries) {
            if (entry.stage != stage || !entry.thread) continue;
            // Never ask a worker for its thread after quit(): finished may
            // already have destroyed that worker on the other CPU.
            auto* thread = entry.thread.data();
            Q_ASSERT(thread != QThread::currentThread());
            thread->quit();
            thread->wait();
        }
    }

    void stopAll()
    {
        // Producers stop before services they can synchronously call.
        for (auto stage : {Stage::Scripts, Stage::Input, Stage::Camera,
                           Stage::Processing, Stage::Coordinator,
                           Stage::Tracking, Stage::Devices})
            stop(stage);
    }

private:
    struct Entry { QPointer<QThread> thread; Stage stage; QPointer<QObject> worker; std::function<void()> prepare; };
    QList<Entry> m_entries;
};
