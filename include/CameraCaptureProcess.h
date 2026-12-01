#pragma once
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QJsonObject>
#include <QPointer>
#include <opencv2/core.hpp>

// Native capture lives in a child process. Exactly one request may be in flight;
// an open/read timeout kills that process, never a thread in the application.
class CameraCaptureProcess final : public QObject
{
    Q_OBJECT
public:
    explicit CameraCaptureProcess(QObject* parent = nullptr);
    ~CameraCaptureProcess() override;
    void open(const QJsonObject& config);
    bool requestFrame();
    void stop();
    bool pending() const { return !m_operation.isEmpty(); }
    bool ready() const { return m_ready; }
    // Injectable executable enables real crash/hang/protocol tests without cameras.
    void setExecutable(const QString& program, const QStringList& arguments);
    void setTimeouts(int openMs, int readMs);
signals:
    void opened(int width, int height, int frames, double fps);
    void frameReady(cv::Mat image, int mediaFrame, bool rewound);
    void failed(QString reason);
private:
    void send(const QJsonObject& request, const QString& operation, int timeout);
    void consume();
    void fail(const QString& reason);
    QPointer<QProcess> m_process;
    QTimer* m_deadline;
    QByteArray m_input;
    QString m_operation, m_program;
    QStringList m_arguments;
    bool m_ready = false;
    int m_openMs = 6000, m_readMs = 3000;
};
// Entry point selected before creating any desktop UI. No robot/device services.
int runCameraCaptureHelper(int argc, char** argv);
