#ifndef EXTERNALVISIONPROCESS_H
#define EXTERNALVISIONPROCESS_H

#include <QObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

// Runs the External Vision detector: a Python script that connects back to the
// project socket server. One script runs at a time.
class ExternalVisionProcess final : public QObject
{
    Q_OBJECT

public:
    struct Launch
    {
        QString script;      // Absolute path of the detector script.
        QString python;      // Python executable.
        QString host;        // Project socket server address.
        quint16 port = 0;
        QString project;     // DELTAX_PROJECT.
        QString sdkDirectory; // Prepended to PYTHONPATH; empty to leave it.
        QString modelPath;   // DELTAX_MODEL_PATH unless the system sets it.
        QString objectWidth;
        QString objectHeight;
    };

    explicit ExternalVisionProcess(QObject* parent = nullptr);
    ~ExternalVisionProcess() override;

    // Finds a bundled file next to the application, in its bundle resources
    // or in the source tree above a build folder. Empty when none exists.
    static QString resolveFile(const QString& relativePath);
    static QString resolveFile(const QString& relativePath, const QString& applicationDirectory);
    // The model saved under ExternalScript/ModelPath, else a bundled one.
    static QString defaultModelPath();

    static QStringList arguments(const Launch& launch);
    static QProcessEnvironment environment(const Launch& launch, QProcessEnvironment base);

    bool isRunning() const;
    // Starts the script. Returns false when one is already running.
    bool start(const Launch& launch);
    // Asks the script to end, and kills it if it is still running 3 s later.
    void stop();
    // Ends the script without marking the stop as requested.
    void terminate();
    // Ends the script before the owner is destroyed: waits for it, emits nothing.
    void shutdown();

signals:
    void started();
    void outputReceived(const QString& text, bool fromStandardError);
    // stopRequested is true when stop() ended the script.
    void finished(int exitCode, QProcess::ExitStatus exitStatus, bool stopRequested);
    void errorOccurred(QProcess::ProcessError error, const QString& message, bool stopRequested);

private:
    void release(QProcess* child);

    QProcess* m_process = nullptr;
    bool m_stopRequested = false;
};

#endif // EXTERNALVISIONPROCESS_H
