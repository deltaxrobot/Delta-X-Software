#include "ExternalVisionProcess.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace
{
QString pythonExecutable()
{
    for (const char* name : {"python3", "python"})
    {
        const QString path = QStandardPaths::findExecutable(QString::fromLatin1(name));
        if (!path.isEmpty())
            return path;
    }
    return {};
}

void writeFile(const QString& path, const QByteArray& text)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(text);
}

ExternalVisionProcess::Launch launchFor(const QString& script)
{
    ExternalVisionProcess::Launch launch;
    launch.script = script;
    launch.python = pythonExecutable();
    launch.host = QStringLiteral("127.0.0.1");
    launch.port = 8844;
    launch.project = QStringLiteral("project7");
    launch.objectWidth = QStringLiteral("40");
    launch.objectHeight = QStringLiteral("25");
    return launch;
}
} // namespace

class ExternalVisionProcessTest : public QObject
{
    Q_OBJECT

private slots:
    void resolvesBundledFilesFromTheApplicationFolder();
    void buildsTheDetectorCommandLine();
    void environmentNamesTheProjectAndKeepsTheSystemSettings();
    void runsTheScriptAndReportsItsOutputAndExit();
    void stopEndsTheScriptAsRequested();
    void reportsAPythonThatCannotStart();
    void shutdownWaitsAndStaysSilent();
};

void ExternalVisionProcessTest::resolvesBundledFilesFromTheApplicationFolder()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    // macOS bundle: Contents/MacOS/<app> with files in Contents/Resources.
    const QString app = root.filePath(QStringLiteral("App.app/Contents/MacOS"));
    QDir().mkpath(app);
    writeFile(root.filePath(QStringLiteral("App.app/Contents/Resources/script-example/a.py")), "");
    writeFile(root.filePath(QStringLiteral("script-example/b.py")), ""); // Source tree.

    QCOMPARE(ExternalVisionProcess::resolveFile(QStringLiteral("script-example/a.py"), app),
             QFileInfo(root.filePath("App.app/Contents/Resources/script-example/a.py"))
                 .absoluteFilePath());
    QCOMPARE(ExternalVisionProcess::resolveFile(QStringLiteral("script-example/b.py"), app),
             QFileInfo(root.filePath("script-example/b.py")).absoluteFilePath());
    QVERIFY(ExternalVisionProcess::resolveFile(QStringLiteral("script-example/none.py"), app)
                .isEmpty());
    const QString absolute = root.filePath(QStringLiteral("script-example/b.py"));
    QCOMPARE(ExternalVisionProcess::resolveFile(absolute, app), QFileInfo(absolute).absoluteFilePath());
}

void ExternalVisionProcessTest::buildsTheDetectorCommandLine()
{
    QTemporaryDir root;
    const QString script = root.filePath(QStringLiteral("detector.py"));
    QCOMPARE(ExternalVisionProcess::arguments(launchFor(script)),
             QStringList({"-B", QFileInfo(script).absoluteFilePath(), "--host", "127.0.0.1",
                          "--port", "8844"}));
}

void ExternalVisionProcessTest::environmentNamesTheProjectAndKeepsTheSystemSettings()
{
    auto launch = launchFor(QStringLiteral("/tmp/detector.py"));
    launch.sdkDirectory = QStringLiteral("/sdk");
    launch.modelPath = QStringLiteral("/models/best.pt");

    QProcessEnvironment system;
    system.insert(QStringLiteral("PYTHONPATH"), QStringLiteral("/site"));
    system.insert(QStringLiteral("HOME"), QStringLiteral("/home/operator"));
    auto environment = ExternalVisionProcess::environment(launch, system);
    QCOMPARE(environment.value("DELTAX_PROJECT"), QString("project7"));
    QCOMPARE(environment.value("DELTAX_IMAGE_SOURCE"), QString("Processed Image"));
    QCOMPARE(environment.value("PYTHONPATH"), QString("/sdk") + QDir::listSeparator() + "/site");
    QCOMPARE(environment.value("DELTAX_MODEL_PATH"), QString("/models/best.pt"));
    QCOMPARE(environment.value("DELTAX_OBJECT_WIDTH"), QString("40"));
    QCOMPARE(environment.value("DELTAX_OBJECT_HEIGHT"), QString("25"));
    QCOMPARE(environment.value("HOME"), QString("/home/operator"));

    // A model chosen in the system environment wins; no SDK leaves PYTHONPATH alone.
    system.insert(QStringLiteral("DELTAX_MODEL_PATH"), QStringLiteral("/mine.pt"));
    launch.sdkDirectory.clear();
    environment = ExternalVisionProcess::environment(launch, system);
    QCOMPARE(environment.value("DELTAX_MODEL_PATH"), QString("/mine.pt"));
    QCOMPARE(environment.value("PYTHONPATH"), QString("/site"));
    launch.modelPath.clear();
    QVERIFY(!ExternalVisionProcess::environment(launch, {}).contains("DELTAX_MODEL_PATH"));
}

void ExternalVisionProcessTest::runsTheScriptAndReportsItsOutputAndExit()
{
    if (pythonExecutable().isEmpty())
        QSKIP("Python is not installed");
    QTemporaryDir root;
    const QString script = root.filePath(QStringLiteral("detector.py"));
    writeFile(script, "import os, sys\n"
                      "print(os.environ['DELTAX_PROJECT'], ' '.join(sys.argv[1:]), os.getcwd())\n"
                      "sys.stdout.flush()\n"
                      "print('model missing', file=sys.stderr)\n"
                      "sys.exit(3)\n");
    ExternalVisionProcess process;
    QSignalSpy started(&process, &ExternalVisionProcess::started);
    QSignalSpy output(&process, &ExternalVisionProcess::outputReceived);
    QSignalSpy finished(&process, &ExternalVisionProcess::finished);
    QVERIFY(process.start(launchFor(script)));
    QVERIFY(!process.start(launchFor(script))); // One script at a time.
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 15000);
    QCOMPARE(started.size(), 1);
    QCOMPARE(finished.first().at(0).toInt(), 3);
    QCOMPARE(finished.first().at(1).value<QProcess::ExitStatus>(), QProcess::NormalExit);
    QCOMPARE(finished.first().at(2).toBool(), false);
    QVERIFY(!process.isRunning());

    QString standardOutput, standardError;
    for (const auto& event : output)
        (event.at(1).toBool() ? standardError : standardOutput) += event.at(0).toString();
    QVERIFY2(standardOutput.startsWith(QStringLiteral("project7 --host 127.0.0.1 --port 8844")),
             qPrintable(standardOutput));
    QVERIFY2(standardOutput.endsWith(QFileInfo(root.path()).canonicalFilePath()) ||
                 standardOutput.endsWith(QDir::toNativeSeparators(root.path())),
             qPrintable(standardOutput)); // The script runs in its own folder.
    QCOMPARE(standardError, QString("model missing"));
}

void ExternalVisionProcessTest::stopEndsTheScriptAsRequested()
{
    if (pythonExecutable().isEmpty())
        QSKIP("Python is not installed");
    QTemporaryDir root;
    const QString script = root.filePath(QStringLiteral("detector.py"));
    writeFile(script, "import sys, time\nprint('ready')\nsys.stdout.flush()\ntime.sleep(60)\n");
    ExternalVisionProcess process;
    QSignalSpy output(&process, &ExternalVisionProcess::outputReceived);
    QSignalSpy finished(&process, &ExternalVisionProcess::finished);
    process.stop(); // Nothing running: no effect.
    QVERIFY(process.start(launchFor(script)));
    QTRY_COMPARE_WITH_TIMEOUT(output.size(), 1, 15000);
    QVERIFY(process.isRunning());
    process.stop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 10000);
    QCOMPARE(finished.first().at(2).toBool(), true);
    QVERIFY(!process.isRunning());
#ifndef Q_OS_WIN // Windows console programs ignore terminate(); stop() kills them.
    // The next run starts clean, and terminate() is not a requested stop.
    const auto outputBefore = output.size();
    QVERIFY(process.start(launchFor(script)));
    QVERIFY(process.isRunning());
    // Wait for the script itself. A signal sent between fork and exec reaches
    // a copy of this test, whose QtTest handler then reports a fatal error.
    QTRY_VERIFY_WITH_TIMEOUT(output.size() > outputBefore, 15000);
    process.terminate();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 10000);
    QCOMPARE(finished.last().at(2).toBool(), false);
#endif
}

void ExternalVisionProcessTest::reportsAPythonThatCannotStart()
{
    QTemporaryDir root;
    auto launch = launchFor(root.filePath(QStringLiteral("detector.py")));
    launch.python = root.filePath(QStringLiteral("no-such-python"));
    ExternalVisionProcess process;
    QSignalSpy errors(&process, &ExternalVisionProcess::errorOccurred);
    QVERIFY(process.start(launch));
    QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 1, 10000);
    QCOMPARE(errors.first().at(0).value<QProcess::ProcessError>(), QProcess::FailedToStart);
    QVERIFY(!errors.first().at(1).toString().isEmpty());
    QVERIFY(!process.isRunning());
    QVERIFY(process.start(launch)); // A new attempt is allowed.
    QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 2, 10000);
}

void ExternalVisionProcessTest::shutdownWaitsAndStaysSilent()
{
    if (pythonExecutable().isEmpty())
        QSKIP("Python is not installed");
    QTemporaryDir root;
    const QString script = root.filePath(QStringLiteral("detector.py"));
    writeFile(script, "import sys, time\nprint('ready')\nsys.stdout.flush()\ntime.sleep(60)\n");
    ExternalVisionProcess process;
    QSignalSpy output(&process, &ExternalVisionProcess::outputReceived);
    QSignalSpy finished(&process, &ExternalVisionProcess::finished);
    QVERIFY(process.start(launchFor(script)));
    QTRY_COMPARE_WITH_TIMEOUT(output.size(), 1, 15000);
    QElapsedTimer clock;
    clock.start();
    process.shutdown();
    QVERIFY(!process.isRunning());
    QVERIFY(clock.elapsed() < 5000);
    QCoreApplication::processEvents();
    QCOMPARE(finished.size(), 0);
}

QTEST_MAIN(ExternalVisionProcessTest)
#include "tst_external_vision_process.moc"
