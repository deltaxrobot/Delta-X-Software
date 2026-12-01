#include "ImageProcessing.h"
#include <QRegularExpression>

namespace {
int objectTypeId(const QString& typeName)
{
    bool ok = false;
    const int numeric = typeName.trimmed().toInt(&ok);
    if (ok)
        return numeric;
    const QRegularExpressionMatch match =
        QRegularExpression(QStringLiteral("(\\d+)\\s*$")).match(typeName);
    return match.hasMatch() ? match.captured(1).toInt() : 0;
}
}


ImageProcessing::ImageProcessing()
{

}

ImageProcessing::~ImageProcessing() { shutdown(); }

void ImageProcessing::shutdown()
{
    // Destroy every QObject in its owning worker thread before stopping that
    // event loop. Deleting it later from ImageProcessing's thread violates Qt
    // affinity and can leave queued cv::Mat deliveries touching freed memory.
    for (TaskNode* node : taskNodeList) {
        if (!node)
            continue;
        QThread* owner = node->thread();
        if (owner && owner->isRunning() && owner != QThread::currentThread()) {
            QMetaObject::invokeMethod(node, [node]() { delete node; },
                                      Qt::BlockingQueuedConnection);
        } else {
            delete node;
        }
    }
    taskNodeList.clear();

    for (QThread* thread : taskThreads) {
        if (!thread)
            continue;
        thread->quit();
        // Preflight runs on this worker and vetoes GUI destruction on timeout.
        // Never delete a QThread that may still be executing.
        thread->wait();
    }
    qDeleteAll(taskThreads);
    taskThreads.clear();
}

TaskNode *ImageProcessing::CreateTaskNode(QString name, int type, QString previousTasks)
{
    TaskNode* taskNode = new TaskNode(name, type);

    QThread* taskThread = new QThread;

    taskNode->moveToThread(taskThread);

    // Track threads for explicit cleanup
    taskThreads.append(taskThread);

    taskThread->start();

    taskNode->ProjectName = ProjectName;
    taskNodeList.insert(name, taskNode);

    if (previousTasks != "")
    {
        QStringList previousTaskList = previousTasks.split("|");
        foreach(QString previousTask, previousTaskList)
        {
            taskNodeList.value(previousTask)->SetNextNode(taskNode);
        }
    }

    return taskNode;
}

TaskNode *ImageProcessing::GetNode(QString name)
{
    if (!taskNodeList.contains(name))
    {
        qDebug() << "Warning: TaskNode with name" << name << "not found!";
        return nullptr;
    }
    return taskNodeList.value(name);
}

void ImageProcessing::SetObjectsName(QString name)
{
    name = name.trimmed();
    if (name.isEmpty())
        return;
    QMutexLocker locker(&configurationMutex);
    objectsName = name;
}

void ImageProcessing::GotVisibleObjects(QVector<Object> objects)
{
    objectInfos.clear();
    for(const Object& visibleObject : objects)
    {
        QVector3D position(visibleObject.X.Real, visibleObject.Y.Real, 0);
        objectInfos.append(ObjectInfo(-1, objectTypeId(visibleObject.Type), position,
                                      visibleObject.Width.Real, visibleObject.Length.Real,
                                      visibleObject.Angle.Real));
    }

    QString outputName;
    {
        QMutexLocker locker(&configurationMutex);
        outputName = objectsName;
    }
    emit mappedDetectedObjects(objectInfos, outputName);
}

void ImageProcessing::GotImage(cv::Mat image)
{
    // Validate input image
    if (image.empty())
    {
        qDebug() << "Warning: Received empty image in ImageProcessing::GotImage";
        return;
    }

    cv::Mat mat = image.clone();
//    qDebug() << "Image Thread id: " << QThread::currentThreadId();

    qDebug() << "In thread start: " << QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz");

    try {
        if (resizeValue != cv::Size(0, 0))
        {
            resizeValue.height = resizeValue.width * ((float)mat.rows / mat.cols);
            cv::resize(mat, mat, resizeValue, cv::INTER_NEAREST);
        }

        if (!perspectiveMatrix.empty())
        {
            cv::warpPerspective(mat, mat, perspectiveMatrix, mat.size(), cv::INTER_NEAREST);
        }
    }
    catch (const cv::Exception& e)
    {
        qDebug() << "OpenCV error in ImageProcessing::GotImage:" << e.what();
        return;
    }

    // Remove blocking sleep - replaced with debug timing only
    qDebug() << "In thread end: " << QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz");
}

void ImageProcessing::GotResizeValue(cv::Size size)
{
    resizeValue = size;
}

void ImageProcessing::GotPerspectiveMatrix(cv::Mat matrix)
{
    perspectiveMatrix = matrix.clone();
}
