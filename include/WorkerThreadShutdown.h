#pragma once

class QObject;

// Stops the thread a worker object lives on and waits until it has finished.
//
// Workers are usually connected with QThread::finished -> deleteLater, so the
// worker can be deleted on its own thread as soon as quit() lets that thread
// end. The thread is therefore read from the worker once, before quit(), and
// the worker is never touched again. Calling worker->thread() a second time
// after quit() reads freed memory when the worker thread wins the race.
//
// A null worker, a worker without a thread and a worker on the calling thread
// are left alone: waiting on the calling thread would never return.
void stopWorkerThread(QObject* worker);
