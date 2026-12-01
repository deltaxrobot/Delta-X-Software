#pragma once
#include <QDeadlineTimer>
#include <QEventLoop>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QHash>
#include <QStringList>
#include <atomic>
#include <functional>
#include <memory>
#include <exception>

// Close preflight. A deadline rejects destruction; it never kills a worker or
// frees data still in use. Timed-out requests remain valid for the next retry.
class WorkerQuiescence final
{
public:
    struct Task { QString name; QPointer<QObject> worker; std::function<void()> prepare; };
    bool wait(const QList<Task>& tasks, int timeoutMs, QString* error)
    {
        for (const auto& task : tasks) {
            if (!task.worker || tickets.contains(task.worker)) continue;
            auto ticket = std::make_shared<Ticket>();
            ticket->name = task.name;
            tickets.insert(task.worker, ticket);
            QObject::connect(task.worker, &QObject::destroyed, [ticket] {
                ticket->done.store(true, std::memory_order_release);
            });
            auto work = [ticket, prepare = task.prepare, worker = task.worker] {
                try {
                    if (prepare) prepare();
                    if (worker) for (auto* timer : worker->findChildren<QTimer*>())
                        if (timer->thread() == QThread::currentThread()) timer->stop();
                } catch (const std::exception& e) { ticket->error = QString::fromUtf8(e.what()); }
                catch (...) { ticket->error = "Worker cleanup failed"; }
                ticket->done.store(true, std::memory_order_release);
            };
            if (task.worker->thread() == QThread::currentThread()) {
                tickets.remove(task.worker);
                if (error) *error = "Shutdown tasks must belong to worker threads";
                return false;
            }
            if (!QMetaObject::invokeMethod(task.worker, std::move(work), Qt::QueuedConnection)) {
                tickets.remove(task.worker);
                if (error) *error = "Cannot contact " + task.name;
                return false;
            }
        }
        QDeadlineTimer deadline(qMax(0, timeoutMs));
        auto pending = [&] {
            QStringList names;
            for (const auto& task : tasks) {
                const auto ticket = tickets.value(task.worker);
                if (ticket && !ticket->done.load(std::memory_order_acquire)) names.append(ticket->name);
            }
            return names;
        };
        if (!pending().isEmpty() && !deadline.hasExpired()) {
            QEventLoop loop;
            QTimer poll;
            QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
                if (pending().isEmpty() || deadline.hasExpired()) loop.quit();
            });
            poll.start(10);
            loop.exec(QEventLoop::ExcludeUserInputEvents);
        }
        const auto names = pending();
        if (!names.isEmpty()) {
            if (error) *error = "Still stopping: " + names.join(", ") + ". The cell is retained. Retry closing when the worker responds.";
            return false;
        }
        for (const auto& task : tasks) {
            const auto ticket = tickets.value(task.worker);
            if (ticket && !ticket->error.isEmpty()) {
                if (error) *error = ticket->name + ": " + ticket->error;
                return false;
            }
        }
        return true;
    }
private:
    struct Ticket { QString name, error; std::atomic_bool done{false}; };
    QHash<QObject*, std::shared_ptr<Ticket>> tickets;
};
