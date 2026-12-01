#include "CameraCaptureProcess.h"
#include "RobotWindow.h"
#include "MainWindow.h"
#include <QApplication>
#include <QCursor>
#include "SettingsManager.h"
#include "UiTheme.h"
#include "RunJournal.h"
#include <QTemporaryDir>
#include <QStandardPaths>
#include <QPushButton>
#include "WorkcellScene.h"
#include <QUuid>
#include <QTimer>
#include <cstdio>
#include <cstring>
#include <memory>
#include <QElapsedTimer>
#include <opencv2/opencv.hpp>
#include <QFile>
#include <QScreen>
#include <QtDebug>
#include "sdk/DeltaXVersion.h"

#define NEW_WINDOW
#define JOY_STICK

using namespace std;
using namespace cv;

namespace {

constexpr int kComfortableWindowMaxWidth = 1920;
constexpr int kWindowMargin = 24;

void showMainWindow(QWidget& window)
{
    // Maximizing across an ultrawide display stretches the workspaces far
    // beyond their useful reading distance. Keep normal displays maximized,
    // while presenting a centered, near-full-height window on wider screens.
    window.setMaximumWidth(kComfortableWindowMaxWidth);

    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen)
        screen = QGuiApplication::primaryScreen();

    if (!screen) {
        window.resize(1200, 700);
        window.show();
        return;
    }

    const QRect available = screen->availableGeometry();
    // Position the native window on the chosen screen before maximizing it.
    window.move(available.topLeft());
    if (available.width() <= kComfortableWindowMaxWidth) {
        window.showMaximized();
        return;
    }

    const int targetHeight = qMax(1, available.height() - (2 * kWindowMargin) - 40);
    const QRect targetGeometry(
        available.x() + ((available.width() - kComfortableWindowMaxWidth) / 2),
        available.y() + ((available.height() - targetHeight) / 2),
        kComfortableWindowMaxWidth,
        targetHeight);

    window.setGeometry(targetGeometry);
    window.show();
    // Center the decorated frame, not just the client area. This keeps the
    // title bar reachable when Windows adds its non-client margins.
    QRect frame = window.frameGeometry();
    frame.moveCenter(available.center());
    window.move(frame.topLeft());
}

} // namespace

void myMessageOutput(QtMsgType type, const QMessageLogContext &context, const QString &msg)
{
    Q_UNUSED(context);
    const QStringList levels = {"debug", "warning", "critical", "fatal", "info"};
    RunJournal::append("application", "qt.message", {{"level", levels.value(int(type), "unknown")}, {"message", msg.left(6000)}});
    if (type == QtFatalMsg) abort();
}

int main(int argc, char *argv[])
{
#ifdef Q_OS_MACOS
    // Use AVFoundation for local cameras; Qt's FFmpeg backend can conflict with
    // the separate OpenCV runtime's codec dependencies in developer installs.
    if (qEnvironmentVariableIsEmpty("QT_MEDIA_BACKEND"))
        qputenv("QT_MEDIA_BACKEND", "darwin");
#endif
    if (argc == 2 && std::strcmp(argv[1], "--camera-capture-helper") == 0)
        return runCameraCaptureHelper(argc, argv);
    QCoreApplication::addLibraryPath("./");
    // QApplication::setAttribute(Qt::AA_DisableHighDpiScaling);

    QCoreApplication::setOrganizationName(QStringLiteral("DeltaXRobotics"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("deltaxrobotics.com"));
    QCoreApplication::setApplicationName(QStringLiteral("DeltaRobotSoftware"));
    QCoreApplication::setApplicationVersion(
        QString::fromLatin1(DeltaXVersion::Application));

    bool deploymentCheck = false, training = false, inclinedDemo = false, continuousDemo = false, orientedDemo = false;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--deployment-check") == 0) deploymentCheck = true;
        if (std::strcmp(argv[i], "--oriented-pick-demo") == 0) orientedDemo = training = true;
        if (std::strcmp(argv[i], "--continuous-pick-demo") == 0) continuousDemo = training = true;
        if (std::strcmp(argv[i], "--inclined-pick-demo") == 0) inclinedDemo = training = true;
        if (std::strcmp(argv[i], "--training") == 0) training = true;
    }
    if(training) QCoreApplication::setApplicationName("DeltaXTraining");
    if (inclinedDemo) QCoreApplication::setApplicationName("DeltaXPickDemo");
    if (continuousDemo) QCoreApplication::setApplicationName("DeltaXContinuousPickDemo");
    if (orientedDemo) QCoreApplication::setApplicationName("DeltaXOrientedPickDemo");
    QTemporaryDir checkSettings;
    if (deploymentCheck) {
        if (!checkSettings.isValid()) return 2;
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setApplicationName("DeltaXDeploymentCheck_" + QUuid::createUuid().toString(QUuid::Id128));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, checkSettings.path());
    }
    QApplication a(argc, argv);
    a.setProperty("deltaTraining",training);
    a.setProperty("deltaDeploymentCheck",deploymentCheck);
    SettingsManager& settings = SettingsManager::instance();
    UiTheme::apply(a, settings.getGeneralSettings().theme);
    QObject::connect(&settings, &SettingsManager::settingsChanged,
                     &a, [&a, &settings](const QString& category, const QString&) {
        if (category == QStringLiteral("General"))
            UiTheme::apply(a, settings.getGeneralSettings().theme);
    });
    QObject::connect(&settings, &SettingsManager::settingsLoaded,
                     &a, [&a, &settings]() {
        UiTheme::apply(a, settings.getGeneralSettings().theme);
    });
    QObject::connect(&a, &QGuiApplication::lastWindowClosed, []() {
        qDebug() << "QGuiApplication::lastWindowClosed emitted";
    });
    QObject::connect(&a, &QCoreApplication::aboutToQuit, []() {
        qDebug() << "QCoreApplication::aboutToQuit emitted";
    });
    QObject::connect(&a, &QGuiApplication::applicationStateChanged, [](Qt::ApplicationState state) {
        qDebug() << "Application state changed to" << state;
    });
#ifdef QT_DEBUG

#else
    qInstallMessageHandler(myMessageOutput);
#endif

    int result = 0;
    const QString checkData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    {
    #ifdef NEW_WINDOW
        MainWindow w;

    #else
        RobotWindow w;
    #endif
    qDebug() << "About to show main window";
    if (!deploymentCheck) showMainWindow(w);
#ifdef NEW_WINDOW
    if (inclinedDemo || continuousDemo || orientedDemo) {
        const auto layout = orientedDemo ? WorkcellScene::orientedStarter() : continuousDemo ? WorkcellScene::diagonalStarter() : WorkcellScene::inclinedStarter();
        auto* cell=w.createLayoutCell(layout,nullptr,false,true);
        if (!cell) return 3;
        auto* run=cell->findChild<QPushButton*>("runInclinedPick");
        if (!run) return 3;
        w.raise(); w.activateWindow();
        QTimer::singleShot(1200,run,&QPushButton::click);
    }
#endif
    qDebug() << "Main window shown. Visible =" << w.isVisible();

    if (deploymentCheck) {
#ifdef NEW_WINDOW
        auto* cell = w.AddNewProjectAndRobot(0);
#else
        auto* cell = &w;
#endif
        auto* worker = cell->GcodeScripts.first();
        auto finished = std::make_shared<bool>(false);
        QObject::connect(worker, &GcodeScript::ExecutionFinished, &a,
            [&a, cell, finished](bool success, const QString&) {
                *finished = true;
                const bool valid = success && VariableManager::instance().getVarScoped(cell->ProjectName, "DeploymentCheck").toInt() == 42;
                std::fprintf(stdout, "{\"deploymentCheck\":%s,\"hardwareCommands\":0}\n", valid ? "true" : "false");
                std::fflush(stdout);
                QTimer::singleShot(100, &a, [&a, valid] { a.exit(valid ? 0 : 1); });
            });
        QObject::connect(worker, &GcodeScript::SendGcodeToDevice, &a, [&a](const QString&, const QString&) { a.exit(1); });
        QMetaObject::invokeMethod(worker, "ExecuteGcode", Qt::QueuedConnection,
            Q_ARG(QString, QString("#DeploymentCheck = 6 * 7\nM98 Passert(#DeploymentCheck == 42, \"check failed\")")), Q_ARG(int, GcodeScript::BEGIN));
        QTimer::singleShot(5000, &a, [&a, finished] { if (!*finished) a.exit(1); });
    }
    result = a.exec();
    }
    if (deploymentCheck) QDir(checkData).removeRecursively();
    return result;
}
