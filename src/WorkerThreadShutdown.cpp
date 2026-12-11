#include "WorkerThreadShutdown.h"

#include <QObject>
#include <QThread>

void stopWorkerThread(QObject* worker)
{
    if (!worker)
        return;
    QThread* const thread = worker->thread();
    if (!thread || thread == QThread::currentThread())
        return;
    thread->quit();
    thread->wait();
}
