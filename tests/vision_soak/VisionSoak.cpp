#include "ImagePipelineController.h"
#include "RobotWindow.h"
#include "RotatingMessageLog.h"
#include <QApplication>
#include <QComboBox>
#include <QJsonDocument>
#include <QLineEdit>
#include <QSaveFile>
#include <QStandardItemModel>
#include <QUuid>

// This entry point is built only in a dedicated diagnostics build.
int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    if (app.arguments().size() != 3 || qEnvironmentVariableIsEmpty("DELTAX_VISION_SESSION"))
        return 2;
    const QString image = app.arguments().at(1);
    const int interval = app.arguments().at(2).toInt();
    if (!QFileInfo(image).isFile() || interval < 10 || interval > 10000 ||
        QFileInfo::exists(QCoreApplication::applicationDirPath() + "/settings.ini"))
        return 2;
    QCoreApplication::setApplicationName("VisionSoak-" + QUuid::createUuid().toString(QUuid::Id128));
    qInstallMessageHandler([](QtMsgType level, const QMessageLogContext&, const QString& message) {
        static RotatingMessageLog log(QDir::current().filePath("mylog.txt"));
        log.append(level, message);
    });
    const QString project = "visionSoak";
    QSettings().setValue("Network/Projects/visionSoak/FirstPort", 41840);
    QStandardItemModel variables;
    VariableManager::instance().addItemModel(&variables);
    RobotWindow window(nullptr, project);
    window.show();
    auto* pipeline = window.findChild<ImagePipelineController*>();
    auto* algorithm = window.findChild<QComboBox*>("cbDetectingAlgorithm");
    auto* period = window.findChild<QLineEdit*>("leCaptureInterval");
    auto* socket = window.ConnectionManager;
    if (!pipeline || !algorithm || !period || !socket)
        return 3;
    if (window.automationOperation("set_vision_source", {{"source", "media"}}).value("source") != "media" ||
        window.automationOperation("open_vision_media", {{"path", image}}).value("event") != "vision")
        return 4;
    window.StartContinuousCapture(false);
    algorithm->setCurrentText("YOLO");
    if (algorithm->currentText() != "YOLO")
        return 5;
    period->setText(QString::number(interval));

    quint16 port = 0;
    const auto token = qgetenv("DELTAX_VISION_SESSION");
    QMetaObject::invokeMethod(socket, [&] {
        socket->setVisionSession(token);
        if (socket->Server && socket->Server->serverAddress().isLoopback())
            port = socket->Server->serverPort();
    }, Qt::BlockingQueuedConnection);
    if (!port)
        return 6;

    qint64 frames = 0, objects = 0, rejected = 0;
    bool connected = false;
    QObject::connect(socket, &SocketConnectionManager::externalVisionStatusChanged, &window,
                     [&](bool ready, const QString&) {
                         connected = ready;
                         window.StartContinuousCapture(ready);
                     });
    QObject::connect(pipeline, &ImagePipelineController::detectorViewReady, &window,
                     [&](const DetectorViewFrame& view) {
                         if (connected && view.detections.frameId && !view.image.isNull()) {
                             ++frames;
                             objects += view.detections.objects.size();
                         }
                     });
    QObject::connect(pipeline, &ImagePipelineController::previewFailed, &window,
                     [&](const QString&) { if (connected) ++rejected; });
    const auto heartbeat = [&] {
        QSaveFile file("frame-state.json");
        QJsonObject state{{"port", port}, {"connected", connected}, {"frames", frames},
                          {"objects", objects}, {"rejected", rejected}};
        const auto data = QJsonDocument(state).toJson(QJsonDocument::Compact);
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
            QCoreApplication::exit(7);
    };
    QTimer tick;
    QObject::connect(&tick, &QTimer::timeout, &app, [&] {
        heartbeat();
        if (QFileInfo::exists("stop"))
            QCoreApplication::exit(0);
    });
    tick.start(1000);
    heartbeat();
    return app.exec();
}
