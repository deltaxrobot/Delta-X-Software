#include "ExternalVisionProcess.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QTimer>

ExternalVisionProcess::ExternalVisionProcess(QObject* parent) : QObject(parent) {}

ExternalVisionProcess::~ExternalVisionProcess()
{
    shutdown();
}

QString ExternalVisionProcess::resolveFile(const QString& relativePath)
{
    return resolveFile(relativePath, QCoreApplication::applicationDirPath());
}

QString ExternalVisionProcess::resolveFile(const QString& relativePath,
                                           const QString& applicationDirectory)
{
    const QFileInfo provided(relativePath);
    if (provided.isAbsolute() && provided.exists())
        return provided.absoluteFilePath();

    const QDir app(applicationDirectory);
    const QStringList candidates = {
        QDir::current().absoluteFilePath(relativePath),
        app.absoluteFilePath(relativePath),
        app.absoluteFilePath(QStringLiteral("../") + relativePath),
        app.absoluteFilePath(QStringLiteral("../Resources/") + relativePath), // macOS bundle
        app.absoluteFilePath(QStringLiteral("../../") + relativePath),
        app.absoluteFilePath(QStringLiteral("../../../") + relativePath),
    };
    for (const QString& candidate : candidates)
    {
        const QFileInfo info(QDir::cleanPath(candidate));
        if (info.exists())
            return info.absoluteFilePath();
    }
    return QString();
}

QString ExternalVisionProcess::defaultModelPath()
{
    const QString saved = QSettings().value(QStringLiteral("ExternalScript/ModelPath")).toString();
    if (QFileInfo(saved).isFile())
        return QFileInfo(saved).absoluteFilePath();
    for (const auto* path : {"models/best.pt", "models/yolov8n.pt", "models/model.pt",
                             "script-example/best.pt", "script-example/yolov8n.pt", "best.pt"})
    {
        const QString model = resolveFile(QString::fromLatin1(path));
        if (QFileInfo(model).isFile())
            return model;
    }
    return {};
}

QStringList ExternalVisionProcess::arguments(const Launch& launch)
{
    return {
        QStringLiteral("-B"), // Bundled detector modules live inside the signed application.
        QFileInfo(launch.script).absoluteFilePath(),
        QStringLiteral("--host"),
        launch.host,
        QStringLiteral("--port"),
        QString::number(launch.port),
    };
}

QProcessEnvironment ExternalVisionProcess::environment(const Launch& launch,
                                                       QProcessEnvironment base)
{
    base.insert(QStringLiteral("DELTAX_PROJECT"), launch.project);
    base.insert(QStringLiteral("DELTAX_IMAGE_SOURCE"), QStringLiteral("Processed Image"));
    if (!launch.sdkDirectory.isEmpty())
    {
        QString modulePath = launch.sdkDirectory;
        const QString existing = base.value(QStringLiteral("PYTHONPATH"));
        if (!existing.isEmpty())
            modulePath += QDir::listSeparator() + existing;
        base.insert(QStringLiteral("PYTHONPATH"), modulePath);
    }
    if (base.value(QStringLiteral("DELTAX_MODEL_PATH")).isEmpty() && !launch.modelPath.isEmpty())
        base.insert(QStringLiteral("DELTAX_MODEL_PATH"), launch.modelPath);
    base.insert(QStringLiteral("DELTAX_OBJECT_WIDTH"), launch.objectWidth);
    base.insert(QStringLiteral("DELTAX_OBJECT_HEIGHT"), launch.objectHeight);
    return base;
}

bool ExternalVisionProcess::isRunning() const
{
    return m_process && m_process->state() != QProcess::NotRunning;
}

bool ExternalVisionProcess::start(const Launch& launch)
{
    if (isRunning())
        return false;
    m_stopRequested = false;
    auto* child = new QProcess(this);
    m_process = child;
    child->setWorkingDirectory(QFileInfo(launch.script).absolutePath());
    child->setProcessEnvironment(environment(launch, QProcessEnvironment::systemEnvironment()));

    connect(child, &QProcess::started, this, &ExternalVisionProcess::started);
    connect(child, &QProcess::readyReadStandardOutput, this, [this, child] {
        const QString text = QString::fromUtf8(child->readAllStandardOutput()).trimmed();
        if (!text.isEmpty())
            emit outputReceived(text, false);
    });
    connect(child, &QProcess::readyReadStandardError, this, [this, child] {
        const QString text = QString::fromUtf8(child->readAllStandardError()).trimmed();
        if (!text.isEmpty())
            emit outputReceived(text, true);
    });
    connect(child, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, child](int exitCode, QProcess::ExitStatus exitStatus) {
                const bool requested = m_stopRequested;
                release(child);
                emit finished(exitCode, exitStatus, requested);
            });
    connect(child, &QProcess::errorOccurred, this, [this, child](QProcess::ProcessError error) {
        const bool requested = m_stopRequested;
        const QString message = child->errorString();
        if (error == QProcess::FailedToStart)
            release(child);
        emit errorOccurred(error, message, requested);
    });

    child->start(launch.python, arguments(launch));
    return true;
}

void ExternalVisionProcess::stop()
{
    if (!isRunning())
        return;
    m_stopRequested = true;
    m_process->terminate();
    // A console program on Windows ignores terminate().
    QTimer::singleShot(3000, m_process, [child = m_process] {
        if (child->state() != QProcess::NotRunning)
            child->kill();
    });
}

void ExternalVisionProcess::terminate()
{
    if (isRunning())
        m_process->terminate();
}

void ExternalVisionProcess::shutdown()
{
    if (!isRunning())
        return;
    QProcess* child = m_process;
    disconnect(child, nullptr, this, nullptr);
    child->terminate();
    if (!child->waitForFinished(2000))
    {
        child->kill();
        child->waitForFinished(1000);
    }
    release(child);
}

void ExternalVisionProcess::release(QProcess* child)
{
    if (m_process == child)
    {
        m_process = nullptr;
        m_stopRequested = false;
    }
    child->deleteLater();
}
