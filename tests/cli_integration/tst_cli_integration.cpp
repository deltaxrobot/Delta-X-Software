#include "UiTheme.h"
#include <QtTest>
#include <QTemporaryDir>
#include <QLocalSocket>
#include <QUuid>
#include <QScopeGuard>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <memory>
#include <QDialogButtonBox>
#include <QMessageBox>
#include <QTabBar>
#include <stdexcept>
#include "RobotWindow.h"
#include "MainWindow.h"
#include "SettingsManager.h"
#include <QInputDialog>
#include <QMenu>
#include <QStandardPaths>
#include <QToolButton>
#include "ImageViewer.h"
#include "UpdateNotice.h"
#include <QScrollBar>
#include "ProjectManager.h"
#include "GScriptCliBridge.h"
#include "CliProtocol.h"
#include "McpStdio.h"
#include "ui_RobotWindow.h"
#include "PluginExtensionRegistry.h"
#include "DeltaXGScriptProvider.h"
#include "VariableManager.h"
#include "DeviceCommandBroker.h"
#include "CellSupervisor.h"
#include "CellScene.h"
#include "SerialPortIdentity.h"

class FailingCliPrimitive final : public QObject, public DeltaXGScriptProvider
{
public:
    QVariantList gscriptPrimitives() const override
    {
        return {QVariantMap{{"name", "clitestfailure"}, {"signature", "M98 PcliTestFailure()"},
                             {"description", "Integration failure fixture"},
                             {"minArgs", 0}, {"maxArgs", 0}}};
    }
    bool executeGScriptPrimitive(const QString&, const QVariantList&, QVariant*, QString* error) override
    {
        calledOnOwnerThread = QThread::currentThread() == thread();
        if (throwException) throw std::runtime_error("integration provider exception");
        if (error) *error = "integration provider rejection";
        return false;
    }
    bool throwException = false;
    bool calledOnOwnerThread = false;
};

static void closeTestNetworkListeners(RobotWindow& window)
{
    auto* connections = window.ConnectionManager;
    QMetaObject::invokeMethod(connections, [connections] {
        if (connections->Server) connections->Server->close();
        if (connections->WebServer) connections->WebServer->close();
        if (connections->BlocklyServer) connections->BlocklyServer->close();
    }, Qt::BlockingQueuedConnection);
}

// Each TCP peer acts as one robot. Holding its acknowledgement gives the test
// precise control of which move is in flight when the operator switches tabs.
static void verifyProjectRunStop(QTabWidget* tabs, RobotWindow* a, RobotWindow* b,
                                 int tabA, int tabB, ProjectManager* cliProjects)
{
    QTcpServer controllerA, controllerB;
    QVERIFY(controllerA.listen(QHostAddress::LocalHost));
    QVERIFY(controllerB.listen(QHostAddress::LocalHost));
    const auto connectRobot = [](RobotWindow* project, int id, QTcpServer& controller, QTcpSocket*& peer) {
        project->ui->cbSelectedRobot->setCurrentIndex(id);
        const QString device = QString("robot%1").arg(id);
        emit project->ChangeDeviceState(device, true, QString("127.0.0.1:%1").arg(controller.serverPort()), 115200);
        QTRY_VERIFY(controller.hasPendingConnections());
        peer = controller.nextPendingConnection();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("Position"));
        peer->write("0,0,-300\n");
        QTRY_COMPARE(project->ui->leZ->text().toDouble(), -300.0);
    };
    QTcpSocket *peerA = nullptr, *peerB = nullptr;
    connectRobot(a, 0, controllerA, peerA);
    connectRobot(b, 1, controllerB, peerB);
    QVERIFY(!QTest::currentTestFailed());
    b->ui->cbSelectedRobot->setCurrentIndex(0); // Inspect a different device from B's saved target.
    b->ui->cbProgramThreadID->setCurrentIndex(0);
    auto* runA = a->ui->pbExecuteGcodes;
    auto* runB = b->ui->pbExecuteGcodes;
    QCOMPARE(runA->text(), QString("Run"));
    QCOMPARE(runB->text(), QString("Run"));
    QVERIFY(!a->GcodeScripts.first()->IsRunning() && !b->GcodeScripts.first()->IsRunning());
    QVERIFY(!peerA->canReadLine() && !peerB->canReadLine());

    tabs->setCurrentIndex(tabB);
    runB->click();
    QTRY_VERIFY(peerB->canReadLine());
    QCOMPARE(peerB->readLine().trimmed(), QByteArray("G01 X21"));
    tabs->setCurrentIndex(tabA);
    QCOMPARE(runA->text(), QString("Run"));
    runA->click();
    QTRY_VERIFY(peerA->canReadLine());
    QCOMPARE(peerA->readLine().trimmed(), QByteArray("G01 X11"));
    tabs->setCurrentIndex(tabB);
    QCOMPARE(runB->text(), QString("Stop"));
    runB->click();
    // Flush the queued stop before returning the simulated motion-complete reply.
    QVERIFY(QMetaObject::invokeMethod(b->GcodeScripts.first(), [] {}, Qt::BlockingQueuedConnection));
    peerB->write("Ok\n");
    QTRY_COMPARE(runB->text(), QString("Run"));
    QVERIFY(!b->GcodeScripts.first()->IsRunning());
    QCOMPARE(runA->text(), QString("Stop"));
    QVERIFY(a->GcodeScripts.first()->IsRunning());
    peerA->write("Ok\n");
    QTRY_VERIFY(peerA->canReadLine());
    QCOMPARE(peerA->readLine().trimmed(), QByteArray("G01 X12"));
    peerA->write("Ok\n");
    QTRY_COMPARE(runA->text(), QString("Run"));
    QVERIFY(!peerB->canReadLine()); // B's second move was never sent.

    if (cliProjects) {
        tabs->setCurrentIndex(tabA);
        const QString endpoint = "deltax-route-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        GScriptCliBridge bridge(cliProjects, nullptr, endpoint);
        QLocalSocket cli;
        cli.connectToServer(endpoint);
        QVERIFY(cli.waitForConnected(1000));
        cli.write(CliProtocol::encode({{"version", 1}, {"command", "run"}, {"project", b->ProjectName},
                                       {"thread", 0}, {"source", "G01 X31"}}));
        QTRY_VERIFY(cli.canReadLine());
        QCOMPARE(QJsonDocument::fromJson(cli.readLine()).object().value("event").toString(), QString("accepted"));
        QTRY_VERIFY(peerB->canReadLine());
        QCOMPARE(peerB->readLine().trimmed(), QByteArray("G01 X31"));
        peerB->write("Ok\n");
        QTRY_COMPARE(runB->text(), QString("Run"));
        QTRY_COMPARE(cli.state(), QLocalSocket::UnconnectedState);
        QJsonObject last;
        while (cli.canReadLine())
            last = QJsonDocument::fromJson(cli.readLine()).object();
        QCOMPARE(last.value("event").toString(), QString("finished"));
        QVERIFY(last.value("success").toBool());
    }
}

class CliIntegrationTest : public QObject
{
    Q_OBJECT
private slots:
    void projectStorageLifecycle()
    {
        const QString phase = qEnvironmentVariable("DELTAX_TEST_PROJECT_PHASE");
        if (phase.isEmpty()) {
            QTemporaryDir dir;
            QVERIFY(dir.isValid());
            const auto identity = QStringLiteral("DeltaXStorageTest-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
            QStandardPaths::setTestModeEnabled(true);
            const auto originalName = QCoreApplication::applicationName();
            QCoreApplication::setApplicationName(identity);
            const auto testData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
            QCoreApplication::setApplicationName(originalName);
            const auto cleanup = qScopeGuard([testData, identity] {
                if (QFileInfo(testData).fileName() == identity)
                    QDir(testData).removeRecursively();
                QStandardPaths::setTestModeEnabled(false);
            });
            for (const auto& part : {QString("create"), QString("reopen")}) {
                QProcess child;
                auto env = QProcessEnvironment::systemEnvironment();
                env.insert("DELTAX_TEST_PROJECT_PHASE", part);
                env.insert("DELTAX_TEST_PROJECT_DIR", dir.path());
                env.insert("DELTAX_TEST_PROJECT_IDENTITY", identity);
                child.setProcessEnvironment(env);
                const auto reportPath = dir.filePath(part + ".txt");
                child.start(QCoreApplication::applicationFilePath(),
                            {"projectStorageLifecycle", "-o", reportPath + ",txt"});
                QVERIFY2(child.waitForStarted(), qPrintable(child.errorString()));
                QVERIFY2(child.waitForFinished(90000), qPrintable(part + ": " + child.errorString()));
                QFile report(reportPath);
                const auto output = (report.open(QIODevice::ReadOnly) ? report.readAll() : QByteArray{})
                                  + child.readAllStandardOutput() + child.readAllStandardError();
                const int failure = output.indexOf("FAIL!");
                const auto diagnostic = part.toUtf8() + " exit " + QByteArray::number(child.exitCode()) + ": "
                    + (failure >= 0 ? output.mid(failure, 1800) : output.right(1800));
                QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0, diagnostic.constData());
            }
            return;
        }

        const QString testDir = qEnvironmentVariable("DELTAX_TEST_PROJECT_DIR");
        const auto identity = qEnvironmentVariable("DELTAX_TEST_PROJECT_IDENTITY");
        QVERIFY(identity.startsWith("DeltaXStorageTest-"));
        QVERIFY(QFileInfo(testDir).isDir());
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setApplicationName(identity);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, testDir);
        auto& settings = SettingsManager::instance();
        auto preferences = settings.getGeneralSettings();
        preferences.checkUpdates = false;
        preferences.theme = "Dark";
        settings.setGeneralSettings(preferences);

        MainWindow window;
        window.show();
        auto* tabs = window.findChild<QTabWidget*>("twProjectManager");
        auto* open = window.findChild<QToolButton*>("tbOpenProject");
        auto* save = window.findChild<QToolButton*>("tbSaveProject");
        QVERIFY(tabs && open && open->menu() && save);
        auto& vars = VariableManager::instance();
        const auto current = [tabs] {
            auto* stack = qobject_cast<QStackedWidget*>(tabs->currentWidget());
            return stack ? qobject_cast<RobotWindow*>(stack->currentWidget()) : nullptr;
        };
        const auto source = [](int index) {
            QString script = QString("#Test.Project = %1\n").arg(100 + index);
            if (index < 2)
                script += QString("G01 X%1\nG01 X%2\n").arg(index * 10 + 11).arg(index * 10 + 12);
            return script;
        };
        const auto mapping = [](int index) { return QTransform::fromTranslate(11 * index, -7 * index); };
        const auto filePath = [testDir](int index) {
            return QDir(testDir).filePath(QString("job-%1.gscript").arg(index));
        };
        const auto name = [](int index) { return QString(QChar('A' + index)); };
        const auto names = [tabs] {
            QStringList result;
            for (int i = 0; i < tabs->count() - 1; ++i)
                result.append(tabs->tabText(i));
            return result;
        };
        const auto create = [&](int index) {
            const auto add = tabs->tabBar()->tabRect(tabs->count() - 1).center();
            QTest::mouseClick(tabs->tabBar(), Qt::LeftButton, Qt::NoModifier, add);
            auto* project = current();
            QVERIFY(project);
            QCOMPARE(project->window(), static_cast<QWidget*>(&window));
            QVERIFY(project->isVisibleTo(tabs));
            QCOMPARE(project->ProjectName, QString("project%1").arg(index));
            QTimer::singleShot(0, &window, [label = name(index)] {
                auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
                if (dialog) {
                    dialog->setTextValue(label);
                    dialog->accept();
                }
            });
            QVERIFY(QMetaObject::invokeMethod(tabs->tabBar(), "tabBarDoubleClicked", Qt::DirectConnection,
                                              Q_ARG(int, tabs->currentIndex())));
            QCOMPARE(tabs->tabText(tabs->currentIndex()), name(index));
            if (index < 2) {
                if (index == 1) {
                    auto* addDevice = project->findChild<QToolButton*>("addDevicePill");
                    QVERIFY(addDevice && addDevice->menu());
                    QAction* addRobot = nullptr;
                    for (auto* action : addDevice->menu()->actions())
                        if (action->text() == "Robot") addRobot = action;
                    QVERIFY(addRobot);
                    addRobot->trigger();
                }
                auto* target = project->findChild<QComboBox*>("programDefaultRobot");
                QVERIFY(target);
                const int item = target->findData(QString("robot%1").arg(index));
                QVERIFY(item >= 0);
                target->setCurrentIndex(item);
                emit target->activated(item);
            }
            QFile file(filePath(index));
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::NewOnly));
            QVERIFY(file.write("; original\n") > 0);
            file.close();
            QVERIFY(QMetaObject::invokeMethod(project, "LoadGcode", Qt::DirectConnection,
                                              Q_ARG(QString, filePath(index))));
            auto* editor = project->findChild<QTextEdit*>("pteGcodeArea");
            QVERIFY(editor);
            editor->setPlainText(source(index));
            vars.updateVarScoped(project->ProjectName, "Cell.Vision.detect0.camera0.Mapping", mapping(index));
            vars.updateBatchScoped(project->ProjectName, {
                {"Cell.Vision.detect0.camera0.MappingValid", true},
                {"Cell.Vision.detect0.camera0.MappingKind", "similarity"},
                {"Cell.Vision.detect0.camera0.Size", QVariantList{640, 480}}
            });
            save->click();
            QCOMPARE(window.statusBar()->currentMessage(), QString("Project saved"));
            if (index != 1)
                return;
            const auto workerFile = QDir(testDir).filePath("job-1-worker-2.gscript");
            QFile extra(workerFile);
            QVERIFY(extra.open(QIODevice::WriteOnly | QIODevice::NewOnly));
            QVERIFY(extra.write("#Test.SecondWorker = 42\n") > 0);
            extra.close();
            auto* workers = project->findChild<QComboBox*>("cbProgramThreadID");
            QVERIFY(workers);
            workers->setCurrentIndex(1);
            QCOMPARE(project->GcodeScripts.size(), 2);
            QVERIFY(QMetaObject::invokeMethod(project, "LoadGcode", Qt::DirectConnection, Q_ARG(QString, workerFile)));
            save->click();
            QCOMPARE(project->GcodeScripts.at(1)->GetProgramPath(), workerFile);
        };

        const auto exerciseRunStop = [&](bool afterRestart) {
            const int tabA = names().indexOf("A");
            const int tabB = names().indexOf("B");
            tabs->setCurrentIndex(tabA);
            auto* a = current();
            tabs->setCurrentIndex(tabB);
            auto* b = current();
            QVERIFY(a && b);
            verifyProjectRunStop(tabs, a, b, tabA, tabB, afterRestart ? window.SoftwareProjectManager : nullptr);
        };
        if (phase == "create") {
            QCOMPARE(names(), QStringList{});
            create(0);
            create(1);
            create(2);
            exerciseRunStop(false);
            QVERIFY(!QTest::currentTestFailed());
            vars.updateVarScoped("project1", "Test.Runtime", 1, VariableManager::Persistence::Runtime);
            vars.updateVarScoped("project2", "Test.Runtime", 2, VariableManager::Persistence::Runtime);
            QVERIFY(QMetaObject::invokeMethod(tabs, "tabCloseRequested", Qt::DirectConnection, Q_ARG(int, 1)));
            QCOMPARE(names(), (QStringList{"A", "C"}));
            QVERIFY(!vars.getVarScoped("project1", "Test.Runtime").isValid());
            QCOMPARE(vars.getVarScoped("project2", "Test.Runtime").toInt(), 2);
            create(3);
            QCOMPARE(names(), (QStringList{"A", "C", "D"}));
            QTimer::singleShot(0, &window, [&window] {
                for (auto* prompt : window.findChildren<QMessageBox*>())
                    if (prompt->isVisible() && prompt->button(QMessageBox::Yes))
                        prompt->button(QMessageBox::Yes)->click();
            });
            QVERIFY(window.close());
            return;
        }

        QCOMPARE(phase, QString("reopen"));
        QCOMPARE(names(), (QStringList{"A", "C", "D"}));
        QVERIFY(QMetaObject::invokeMethod(open->menu(), "aboutToShow", Qt::DirectConnection));
        QAction* closed = nullptr;
        for (auto* action : open->menu()->actions())
            if (action->data().toString() == "project1")
                closed = action;
        QVERIFY(closed);
        QCOMPARE(closed->text(), QString("B"));
        closed->trigger();
        QCOMPARE(names(), (QStringList{"A", "C", "D", "B"}));

        QString error;
        const auto backup = QDir(testDir).filePath("preferences.ini");
        QVERIFY2(settings.backupSettings(backup, &error), qPrintable(error));
        QVERIFY(!settings.backupSettings(QDir(backup).filePath("impossible.ini"), &error));
        const auto invalid = QDir(testDir).filePath("broken.ini");
        QFile broken(invalid);
        QVERIFY(broken.open(QIODevice::WriteOnly));
        QVERIFY(broken.write("[General\n") > 0);
        broken.close();
        QFile live(vars.getSettings()->fileName());
        QVERIFY(live.open(QIODevice::ReadOnly));
        const auto before = live.readAll();
        live.close();
        QVERIFY(!settings.restoreSettings(invalid, &error));
        QVERIFY(live.open(QIODevice::ReadOnly));
        QCOMPARE(live.readAll(), before);
        live.close();
        QSettings backupFile(backup, QSettings::IniFormat);
        QVERIFY(!backupFile.contains("project1.Cell.Vision.detect0.camera0.Mapping"));
        const auto legacy = QDir(testDir).filePath("legacy.json");
        QSettings legacyFile(legacy, QSettings::IniFormat);
        legacyFile.setValue("General/theme", "Light");
        legacyFile.setValue("project1.Cell.Vision.detect0.camera0.MappingValid", false);
        legacyFile.sync();
        QVERIFY2(settings.restoreSettings(legacy, &error), qPrintable(error));
        QCOMPARE(settings.getGeneralSettings().theme, QString("Light"));
        QVERIFY2(settings.restoreSettings(backup, &error), qPrintable(error));
        QCOMPARE(settings.getGeneralSettings().theme, preferences.theme);

        for (int index = 0; index < 4; ++index) {
            tabs->setCurrentIndex(names().indexOf(name(index)));
            auto* project = current();
            QVERIFY(project);
            QCOMPARE(project->ProjectName, QString("project%1").arg(index));
            for (auto* worker : project->GcodeScripts)
                QVERIFY(!worker->IsRunning());
            if (index < 2) {
                auto* target = project->findChild<QComboBox*>("programDefaultRobot");
                QVERIFY(target);
                QCOMPARE(target->currentData().toString(), QString("robot%1").arg(index));
            }
            QCOMPARE(project->GcodeScripts.first()->GetProgramPath(), filePath(index));
            auto* editor = project->findChild<QTextEdit*>("pteGcodeArea");
            QVERIFY(editor);
            QCOMPARE(editor->toPlainText(), source(index));
            if (index == 1) {
                QCOMPARE(project->GcodeScripts.size(), 2);
                QCOMPARE(project->GcodeScripts.at(1)->GetGcodeScript(), QString("#Test.SecondWorker = 42\n"));
                QCOMPARE(project->GcodeScripts.at(1)->GetProgramPath(), QDir(testDir).filePath("job-1-worker-2.gscript"));
            }
            QCOMPARE(vars.getVarScoped(project->ProjectName, "Cell.Vision.detect0.camera0.Mapping").value<QTransform>(), mapping(index));
            QVERIFY(vars.getVarScoped(project->ProjectName, "Cell.Vision.detect0.camera0.MappingValid").toBool());
        }
        QSettings disk(vars.getSettings()->fileName(), QSettings::IniFormat);
        QVERIFY(disk.contains("project1.Cell.Vision.detect0.camera0.Mapping"));
        exerciseRunStop(true);
    }

    void devicePillsSwitchControls()
    {
        QTemporaryDir settings;
        QVERIFY(settings.isValid());
        const auto previous = QDir::currentPath();
        QVERIFY(QDir::setCurrent(settings.path()));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QTextEdit log;
        teSoftwareLog = &log;
        const auto restore = qScopeGuard([&] {
            teSoftwareLog = nullptr;
            QDir::setCurrent(previous);
        });
        const QString project = "device_pill_test";
        VariableManager::instance().updateVarScoped(project, "Devices.Inventory",
                                                    QStringList{"robot0", "conveyor0"});
        const QString camera = CellScene::rememberCamera(project, "webcam:fixture", "Fixture");
        RobotWindow window(nullptr, project);
        closeTestNetworkListeners(window);
        window.resize(1550, 900);
        window.show();
        auto* pills = window.findChild<QTabBar*>("devicePills");
        auto* add = window.findChild<QToolButton*>("addDevicePill");
        auto* cameraPage = window.findChild<QWidget*>("cameraDevicePage");
        QVERIFY(pills && add && cameraPage);
        QTRY_VERIFY(pills->isVisible() && add->isVisible());
        for (const QString& id : QStringList{"robot0", "conveyor0", camera, "robot0"}) {
            int index = 0;
            while (index < pills->count() && pills->tabData(index).toString() != id)
                ++index;
            QVERIFY(index < pills->count());
            pills->setFocus();
            while (pills->currentIndex() < index - 1)
                QTest::keyClick(pills, Qt::Key_Right);
            while (pills->currentIndex() > index + 1)
                QTest::keyClick(pills, Qt::Key_Left);
            if (pills->visibleRegion().contains(pills->tabRect(index).center()) &&
                !pills->childAt(pills->tabRect(index).center()))
                QTest::mouseClick(pills, Qt::LeftButton, Qt::NoModifier, pills->tabRect(index).center());
            else
                QTest::keyClick(pills, pills->currentIndex() < index ? Qt::Key_Right : Qt::Key_Left);
            QCOMPARE(pills->tabData(pills->currentIndex()).toString(), id);
            QCOMPARE(cameraPage->isVisible(), id == camera);
            if (id == "robot0") QCOMPARE(window.ui->twDevices->currentWidget(), window.ui->tRobot);
            if (id == "conveyor0") QVERIFY(window.ui->pbConveyorConnect->isVisible());
            QVERIFY(add->isVisible());
        }
    }

    void deviceControlsFitDock()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString previous = QDir::currentPath();
        QVERIFY(QDir::setCurrent(dir.path()));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
        QTextEdit log;
        teSoftwareLog = &log;
        const auto restore = qScopeGuard([&] { teSoftwareLog = nullptr; QDir::setCurrent(previous); });
        const QString project = "device_layout";
        const QStringList devices{"robot0", "conveyor0", "encoder0", "slider0", "device0"};
        VariableManager::instance().updateVarScoped(project, "Devices.Inventory", devices);
        VariableManager::instance().updateBatchScoped(project, {
            {"encoder0.COM.Name", QStringLiteral("/dev/cu.fixture-encoder")},
            {"encoder0.COM.Baudrate", 57600},
            {"slider0.COM.Name", QStringLiteral("tcp://127.0.0.1:9900")}
        });
        CellScene::rememberCamera(project, "phone:station", "Phone camera");
        CellScene::rememberCamera(project, "webcam:fixture", "USB camera");
        const QString plugin = qEnvironmentVariable("DELTA_X_INDUSTRIAL_PLUGIN");
        if (!plugin.isEmpty()) {
            QSettings().setValue("PluginSystem/AdditionalDirectories", QStringList{QFileInfo(plugin).absolutePath()});
            CellScene::rememberCamera(project, "industrial:Fixture", "Fixture");
        }
        UiTheme::apply(*qApp, "Dark");
        RobotWindow window(nullptr, project);
        closeTestNetworkListeners(window);
        auto& ui = *window.ui;
        auto* dock = ui.DeviceTabManagerWidget;
        auto* pills = dock->findChild<QTabBar*>("devicePills");
        auto* robotTabs = ui.tRobot->findChild<QTabWidget*>("robotControlTabs");
        QVERIFY(pills && robotTabs);
        window.resize(1550, 620);
        window.show();
        QStringList pillIds;
        for (int i = 0; i < pills->count(); ++i) pillIds << pills->tabData(i).toString();
        for (const auto& id : devices + QStringList{"camera0", "camera1"}) QVERIFY(pillIds.contains(id));
        if (!plugin.isEmpty()) QVERIFY(pillIds.contains("camera2"));
        QStringList issues;
        auto check = [&](const QString& mode) {
            QTest::qWait(15);
            for (auto* scroll : dock->findChildren<QScrollArea*>()) {
                if (!scroll->isVisible()) continue;
                if (scroll->horizontalScrollBar()->maximum() > 0)
                    issues << mode + QString(" needs %1 px horizontal scroll (%2)").arg(scroll->horizontalScrollBar()->maximum()).arg(scroll->objectName());
            }
            for (auto* w : dock->findChildren<QWidget*>()) {
                if (!w->isVisible() || w->objectName().isEmpty() || w->objectName().startsWith("qt_") ||
                    (!qobject_cast<QAbstractButton*>(w) && !qobject_cast<QComboBox*>(w) &&
                     !qobject_cast<QLineEdit*>(w) && !qobject_cast<QAbstractSpinBox*>(w))) continue;
                // A scrolled page may put a control below the fold, but it must
                // be possible to see its entire rectangle by scrolling to it.
                for (auto* p = w->parentWidget(); p && p != dock; p = p->parentWidget())
                    if (auto* scroller = qobject_cast<QScrollArea*>(p)) {
                        const auto corner = w->mapTo(scroller->widget(), QPoint());
                        scroller->ensureVisible(corner.x(), corner.y(), 1, 1);
                        scroller->ensureVisible(corner.x() + w->width() - 1, corner.y() + w->height() - 1, 1, 1);
                    }
                QRect bounds = w->rect();
                for (auto* p = w->parentWidget(); p; p = p->parentWidget()) {
                    bounds = bounds.intersected(QRect(w->mapFrom(p, QPoint()), p->size()));
                    if (p == dock) break;
                }
                if (bounds.width() + 1 < w->width() || bounds.height() + 1 < w->height())
                    issues << mode + " clips " + w->objectName() + QString(" (%1 × %2 of %3 × %4)").arg(bounds.width()).arg(bounds.height()).arg(w->width()).arg(w->height());
            }
        };
        for (int width : {420, 500, 640}) {
            dock->setFixedWidth(width);
            QCoreApplication::processEvents();
            QCOMPARE(dock->width(), width);
            for (int i = 0; i < pills->count(); ++i) {
                pills->setCurrentIndex(i);
                const auto id = pills->tabData(i).toString();
                const QString label = QString::number(width) + " " + id;
                const auto typeIndex = devices.indexOf(id);
                if (typeIndex >= 0) {
                    QCoreApplication::processEvents();
                    const QList<QWidget*> headers{ui.frame_12, ui.frame_38, ui.frame_40, ui.frame_45, ui.frame_49};
                    const auto* header = headers.at(typeIndex);
                    if (header->isVisible()) {
                        QVERIFY2(header->height() <= 44, qPrintable(label + " connection header is too tall"));
                    }
                }
                if (id == "encoder0") {
                    QVERIFY(ui.lbEncoderCOMname->text().contains("57600"));
                    QVERIFY(ui.lbEncoderCOMname->toolTip().contains("/dev/cu.fixture-encoder"));
                }
                if (id == "slider0") {
                    QVERIFY(ui.lbSliderCOMName->text().contains("127.0.0.1:9900"));
                    QVERIFY(!ui.lbSliderCOMName->text().contains("baud"));
                }
                if (id == "robot0") {
                    for (int n = 0; n < robotTabs->count(); ++n) {
                        robotTabs->setCurrentIndex(n);
                        check(label + " " + robotTabs->tabText(n));
                    }
                } else if (id == "conveyor0" || id == "encoder0") {
                    auto* types = id == "conveyor0" ? ui.cbConveyorType : ui.cbEncoderType;
                    for (int n = 0; n < types->count(); ++n) {
                        types->setCurrentIndex(n);
                        const auto type = label + " " + types->currentText();
                        if (id == "conveyor0" && ui.cbConveyorMode->isVisible()) {
                            for (int mode = 0; mode < ui.cbConveyorMode->count(); ++mode) {
                                ui.cbConveyorMode->setCurrentIndex(mode);
                                check(type + " " + ui.cbConveyorMode->currentText());
                            }
                        } else check(type);
                    }
                } else check(label);
            }
        }
        issues.removeDuplicates();
        QVERIFY2(issues.isEmpty(), qPrintable(issues.join("\n")));
    }

    void industrialCameraPageInTwoProjects()
    {
        const QString plugin = qEnvironmentVariable("DELTA_X_INDUSTRIAL_PLUGIN");
        if (plugin.isEmpty())
            QSKIP("Set DELTA_X_INDUSTRIAL_PLUGIN to exercise the camera module");
        QVERIFY(QFileInfo::exists(plugin));
        QTemporaryDir settings;
        QVERIFY(settings.isValid());
        const QString previousDirectory = QDir::currentPath();
        QVERIFY(QDir::setCurrent(settings.path()));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QSettings().setValue("PluginSystem/AdditionalDirectories",
                             QStringList{QFileInfo(plugin).absolutePath()});
        QTextEdit log;
        teSoftwareLog = &log;
        const auto restore = qScopeGuard([&] {
            teSoftwareLog = nullptr;
            QDir::setCurrent(previousDirectory);
        });
        auto first = std::make_unique<RobotWindow>(nullptr, "camera_panel_one");
        closeTestNetworkListeners(*first);
        RobotWindow second(nullptr, "camera_panel_two");
        closeTestNetworkListeners(second);
        for (auto* window : {first.get(), &second}) {
            const auto actions = window->findChildren<QAction*>();
            const auto action = std::find_if(actions.begin(), actions.end(), [](QAction* item) {
                return item->text() == QStringLiteral("GigE / USB3 Vision camera");
            });
            QVERIFY(action != actions.end());
            window->resize(1440, 850);
            window->show();
            (*action)->trigger();
            QCoreApplication::processEvents();
            auto* refresh = window->findChild<QPushButton*>("pbRefresh");
            QVERIFY(refresh && refresh->isVisible());
            auto* page = window->findChild<QWidget*>("cameraDevicePage");
            QVERIFY(page && page->isAncestorOf(refresh));
            QCOMPARE(page->findChildren<QScrollArea*>().size(), 1);
        }
        first.reset();
        auto* refresh = second.findChild<QPushButton*>("pbRefresh");
        QVERIFY(refresh && refresh->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(refresh->isEnabled(), 10000);
        refresh->click();
        QTRY_VERIFY_WITH_TIMEOUT(refresh->isEnabled(), 10000);
    }

    void robotRecoveryReopensTransportAndVerifiesPosition()
    {
        QTemporaryDir settings;
        QVERIFY(settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        const auto originalDirectory = QDir::currentPath();
        QVERIFY(QDir::setCurrent(settings.path()));
        QTextEdit log;
        teSoftwareLog = &log;
        const auto restore = qScopeGuard([&] {
            teSoftwareLog = nullptr;
            QDir::setCurrent(originalDirectory);
        });
        RobotWindow window(nullptr, "robot_recovery_test");
        closeTestNetworkListeners(window);
        QTcpServer simulator;
        QVERIFY(simulator.listen(QHostAddress::LocalHost));
        auto* broker = window.findChild<DeviceCommandBroker*>();
        auto* supervisor = window.findChild<CellSupervisor*>();
        auto* deviceRecover = window.findChild<QPushButton*>("deviceRobotRecovery");
        auto* programRecover = window.findChild<QPushButton*>("cellResetButton");
        QVERIFY(broker && supervisor && deviceRecover && programRecover);
        QSignalSpy dispatched(broker, &DeviceCommandBroker::CommandDispatched);

        emit window.ChangeDeviceState("robot0", true, QString("127.0.0.1:%1").arg(simulator.serverPort()), 115200);
        QTRY_VERIFY(simulator.hasPendingConnections());
        auto* first = simulator.nextPendingConnection();
        QTRY_VERIFY(first->canReadLine());
        QCOMPARE(first->readLine().trimmed(), QByteArray("Position"));
        first->write("0,0,-300\n");
        QTRY_VERIFY(!broker->hasActiveCommand("robot0"));

        first->write("Delta:Stop\n");
        QTRY_COMPARE(window.cellStateName(), QString("Faulted"));
        QVERIFY(broker->needsReconnect("robot0"));
        QVERIFY(!deviceRecover->isHidden());
        QCOMPARE(programRecover->text(), QString("Recover robot"));
        QVERIFY(!window.ui->pbHome->isEnabled());

        const auto confirm = [&](QPushButton* button) {
            QTimer::singleShot(0, &window, [] {
                if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                    dialog->button(QMessageBox::Ok)->click();
            });
            button->click();
        };

        dispatched.clear();
        confirm(deviceRecover);
        QTRY_VERIFY(simulator.hasPendingConnections());
        auto* failed = simulator.nextPendingConnection();
        QTRY_VERIFY(failed->canReadLine());
        QCOMPARE(failed->readLine().trimmed(), QByteArray("Position"));
        failed->write("error: simulated controller fault\n");
        QTRY_VERIFY(deviceRecover->isEnabled());
        QCOMPARE(window.cellStateName(), QString("Faulted"));
        QVERIFY(broker->needsReconnect("robot0"));

        confirm(programRecover);
        QTRY_VERIFY(simulator.hasPendingConnections());
        auto* recovered = simulator.nextPendingConnection();
        QTRY_VERIFY(recovered->canReadLine());
        QCOMPARE(recovered->readLine().trimmed(), QByteArray("Position"));
        recovered->write("Ok\n");
        QTest::qWait(50);
        QVERIFY(!window.ui->pbHome->isEnabled());
        QCOMPARE(window.cellStateName(), QString("Faulted"));
        recovered->write("10,20,-300\n");
        QTRY_COMPARE(window.cellStateName(), QString("Ready"));
        QTRY_VERIFY(window.ui->pbHome->isEnabled());
        QVERIFY(!broker->needsReconnect("robot0"));
        QVERIFY(deviceRecover->isHidden());
        QCOMPARE(dispatched.size(), 2);
        for (const auto& event : dispatched)
            QCOMPARE(event[3].toString(), QString("Position"));
    }

    void gscriptZoomSetsTheEditorFontAndPreservesSource()
    {
        QTemporaryDir settings;
        QVERIFY(settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        const auto originalDirectory = QDir::currentPath();
        QVERIFY(QDir::setCurrent(settings.path()));
        QTextEdit log;
        teSoftwareLog = &log;
        const auto restore = qScopeGuard([&] {
            teSoftwareLog = nullptr;
            QDir::setCurrent(originalDirectory);
        });
        UiTheme::apply(*qApp, "Dark");
        RobotWindow window(nullptr, "editor_zoom_test");
        closeTestNetworkListeners(window);
        auto* editor = window.ui->pteGcodeArea;
        auto* zoom = window.ui->cbGScriptEditorZoom;
        auto* workspace = window.findChild<QWidget*>("programEditorWorkspace");
        QVERIFY(workspace);
        auto* pages = qobject_cast<QStackedWidget*>(workspace->parentWidget());
        QVERIFY(pages);
        pages->setCurrentWidget(workspace);
        for (int index = 0; index < window.ui->twModule->count(); ++index)
            if (window.ui->twModule->tabText(index) == "Program")
                window.ui->twModule->setCurrentIndex(index);
        window.resize(1400, 780);
        window.show();
        QTRY_VERIFY(editor->isVisible());
        QCOMPARE(zoom->currentText(), QString("100%"));
#ifdef Q_OS_MACOS
        QCOMPARE(editor->document()->defaultFont().pointSizeF(), qreal(14));
#else
        QCOMPARE(editor->document()->defaultFont().pointSizeF(), qreal(12));
#endif
        const qreal base = editor->font().pointSizeF();
        const QString source = "G01 X10 F40";
        const auto checkRenderedFont = [editor] {
            QApplication::processEvents();
            const auto block = editor->document()->firstBlock();
            const auto ranges = block.layout()->formats();
            QVERIFY(!ranges.isEmpty());
            const qreal expected = editor->font().pointSizeF();
            int covered = 0;
            for (const auto& range : ranges) {
                QCOMPARE(range.start, covered);
                QCOMPARE(range.format.fontPointSize(), expected);
                covered += range.length;
            }
            QCOMPARE(covered, block.text().size());
        };
        editor->setPlainText(source);
        checkRenderedFont();
        editor->setHtml("<span style='font-size:8pt'>G01 X10 F40</span>");
        checkRenderedFont();
        zoom->setCurrentIndex(zoom->findText("125%"));
        QCOMPARE(editor->font().pointSizeF(), base * 1.25);
        QCOMPARE(editor->document()->defaultFont().pointSizeF(), base * 1.25);
        QCOMPARE(editor->toPlainText(), source);
        checkRenderedFont();
        QVERIFY(!editor->document()->isUndoAvailable());
    }

    void updateNoticeStaysUntilInstalledOrHidden()
    {
        UpdateNotice notice;
        QVERIFY(notice.isHidden());
        QSignalSpy install(&notice, &UpdateNotice::installRequested);
        notice.showReady(QStringLiteral("2.2.1"));
        QVERIFY(!notice.isHidden());
        QCOMPARE(notice.version(), QStringLiteral("2.2.1"));
        auto* text = notice.findChild<QLabel*>(QStringLiteral("updateNoticeText"));
        QVERIFY(text && text->text().contains(QStringLiteral("2.2.1")));
        notice.findChild<QPushButton*>(QStringLiteral("updateNoticeInstall"))->click();
        QCOMPARE(install.count(), 1);
        QVERIFY(!notice.isHidden());
        notice.findChild<QToolButton*>(QStringLiteral("updateNoticeDismiss"))->click();
        QVERIFY(notice.isHidden());
        QCOMPARE(install.count(), 1);

        // Closing with an idle cell offers the install as the default choice.
        std::unique_ptr<QMessageBox> idle(UpdateNotice::createCloseQuestion(nullptr, QStringLiteral("2.2.1"), true));
        auto* installButton = UpdateNotice::installButton(idle.get());
        QVERIFY(installButton);
        QVERIFY(idle->defaultButton() == installButton);
        QVERIFY(idle->findChild<QPushButton*>(QStringLiteral("updateCloseOnly")));
        QVERIFY(idle->button(QMessageBox::Cancel));
        QVERIFY(idle->informativeText().contains(QStringLiteral("2.2.1")));
        // With programs running or devices connected it only explains, and
        // Close does not install.
        std::unique_ptr<QMessageBox> busy(UpdateNotice::createCloseQuestion(nullptr, QStringLiteral("2.2.1"), false));
        QVERIFY(!UpdateNotice::installButton(busy.get()));
        QVERIFY(busy->defaultButton() == busy->button(QMessageBox::Cancel));
        QVERIFY(busy->informativeText().contains(QStringLiteral("disconnect")));
    }

    void fittedImageSettlesWithoutScrollBars()
    {
        ImageViewer viewer;
        viewer.resize(640, 400);
        viewer.show();
        QPixmap image(1920, 1200);
        image.fill(Qt::gray);
        viewer.SetImage(image);
        // An overlay a little larger than the image. With scroll bars shown as
        // needed, fitting then alternated with showing and hiding them.
        viewer.scene()->addRect(-40, -30, 2000, 1260);
        viewer.FitImage();
        QSignalSpy zoomed(&viewer, &ImageViewer::zoomChanged);
        QStringList unsettled;
        for (int width = 480; width <= 900; width += 3) {
            viewer.resize(width, 200 + width / 2);
            for (int round = 0; round < 10; ++round)
                QCoreApplication::processEvents();
            zoomed.clear();
            for (int round = 0; round < 10; ++round)
                QCoreApplication::processEvents();
            if (!zoomed.isEmpty())
                unsettled << QString::number(width);
        }
        QVERIFY2(unsettled.isEmpty(), qPrintable(QStringLiteral("Zoom kept changing at widths ")
                                                 + unsettled.join(QStringLiteral(", "))));
        QCOMPARE(viewer.horizontalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
        QCOMPARE(viewer.verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
        viewer.ZoomIn(1.25);
        QCOMPARE(viewer.horizontalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
        QCOMPARE(viewer.verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
        viewer.FitImage();
        QCOMPARE(viewer.horizontalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
    }

    void manualSerialPickerShowsTheLastSuccessfulDevice()
    {
        const auto ports = SerialPorts::available();
        if (ports.isEmpty())
            QSKIP("No enumerated serial ports are available.");
        const auto port = ports.first();
        QTemporaryDir settings;
        QVERIFY(settings.isValid());
        QCoreApplication::setOrganizationName("DeltaXSerialTest");
        QCoreApplication::setApplicationName("SerialHistory");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        const auto originalDirectory = QDir::currentPath();
        QVERIFY(QDir::setCurrent(settings.path()));
        QTextEdit log;
        teSoftwareLog = &log;
        const auto restoreGlobals = qScopeGuard([&] {
            teSoftwareLog = nullptr;
            QDir::setCurrent(originalDirectory);
        });
        RobotWindow window(nullptr, "serial_history_test");
        closeTestNetworkListeners(window);
        const auto report = [&window, &port](int id, const QString& state) {
            const QJsonObject info{{"id", id}, {"device", "device"}, {"state", state},
                {"com_name", port.portName()}, {"baudrate", 115200}, {"gcode", "connect"},
                {"serial_identity", SerialPorts::identity(port)}};
            window.GetDeviceInfo(QString::fromUtf8(QJsonDocument(info).toJson(QJsonDocument::Compact)));
        };
        report(0, "open");
        report(1, "close");
        const auto history = QSettings().value("Devices/SerialPortHistory").toMap();
        QCOMPARE(history.value(SerialPorts::pathKey(port.portName())).toMap().value("device").toString(),
                 QString("device0"));

        window.ui->cbConveyorType->setCurrentIndex(window.ui->cbConveyorType->findText("X Conveyor"));
        QVERIFY(!window.ui->cbAutoScanConveyor->isHidden());
        QVERIFY(!window.ui->cbAutoScanConveyor->isChecked());
        QStringList choices;
        QStringList serialPorts;
        QTimer::singleShot(0, &window, [&] {
            if (auto* choice = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                choices = choice->comboBoxItems();
                choice->setTextValue("Serial");
                choice->accept();
                QTimer::singleShot(0, &window, [&] {
                    if (auto* picker = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                        serialPorts = picker->comboBoxItems();
                        picker->reject();
                    }
                });
            }
        });
        window.ui->pbConveyorConnect->click();
        QCOMPARE(choices, (QStringList{"Serial", "Socket"}));
        QVERIFY(serialPorts.contains(port.portName() + QStringLiteral("  —  Last used: External device 1")));

        // Deliberately use a missing USB identity so this never probes a real port.
        VariableManager::instance().updateVarScoped("serial_history_test", "conveyor0.COM.SerialIdentity",
            QStringLiteral("test-absent-") + QUuid::createUuid().toString());
        window.ui->cbAutoScanConveyor->setChecked(true);
        QTimer::singleShot(0, &window, [] {
            if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        window.ui->pbConveyorConnect->click();
        QCOMPARE(window.ui->pbConveyorConnect->text(), QString("Cancel Scan"));
        QTRY_COMPARE(window.ui->pbConveyorConnect->text(), QString("Connect"));
    }

    void xConveyorPanelUsesConfirmedControllerMode()
    {
        QTemporaryDir settings;
        QVERIFY(settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        const auto originalDirectory = QDir::currentPath();
        QVERIFY(QDir::setCurrent(settings.path()));
        QTextEdit log;
        teSoftwareLog = &log;
        const auto restoreGlobals = qScopeGuard([&] {
            teSoftwareLog = nullptr;
            QDir::setCurrent(originalDirectory);
        });

        QTcpServer controller;
        QVERIFY(controller.listen(QHostAddress::LocalHost));
        RobotWindow window(nullptr, "x_conveyor_test");
        closeTestNetworkListeners(window);
        auto* ui = window.ui;
        ui->cbConveyorType->setCurrentIndex(ui->cbConveyorType->findText("X Conveyor"));
        emit window.ChangeDeviceState("conveyor0", true,
                                      QStringLiteral("127.0.0.1:%1").arg(controller.serverPort()));
        QTRY_VERIFY(controller.hasPendingConnections());
        auto* peer = controller.nextPendingConnection();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M315"));
        peer->write("M:3 S:31.83 R:0\n");
        QTRY_COMPARE(ui->cbConveyorMode->currentText(), QString("Potentiometer"));
        QTRY_VERIFY(ui->pbSetConveyorMode->isEnabled());
        QVERIFY(ui->pbForwardConveyor->isHidden());

        ui->cbConveyorMode->setCurrentIndex(ui->cbConveyorMode->findText("Velocity Control"));
        QVERIFY(!ui->pbSetConveyorSpeed->isEnabled());
        QTest::qWait(30);
        QVERIFY(!peer->canReadLine());
        ui->pbSetConveyorMode->click();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M310 2"));
        peer->write("Ok\n");
        QTRY_VERIFY(ui->pbSetConveyorSpeed->isEnabled());
        ui->leConveyorXSpeed->setText("60");
        ui->pbSetConveyorSpeed->click();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed().simplified(), QByteArray("M311 60.000000"));
        ui->pbStopConveyor->click();
        peer->write("P0:10.00\nOk\n");
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M311 0"));
        peer->write("Ok\n");
        QTRY_VERIFY(ui->pbSetConveyorSpeed->isEnabled());
        QCOMPARE(ui->leConveyorXSpeed->text(), QString("60"));

        ui->cbConveyorMode->setCurrentIndex(ui->cbConveyorMode->findText("Position Control"));
        ui->pbSetConveyorMode->click();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M310 1"));
        peer->write("Ok\n");
        QTRY_VERIFY(ui->pbMoveConveyorPosition->isEnabled());
        QVERIFY(ui->pbMoveConveyorByDistance->isHidden());
        ui->leConveyorXAbsolutePosition->setText("45");
        ui->pbMoveConveyorPosition->click();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M312 45.000000"));
        QVERIFY(ui->pbStopConveyor->isEnabled());
        ui->pbStopConveyor->click();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M315 P"));
        peer->write("Ok\n");
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M315"));
        QVERIFY(!ui->pbResetConveyorOrigin->isEnabled());
        peer->write("M:1 S:31.83 R:0\n");
        QTRY_VERIFY(ui->pbResetConveyorOrigin->isEnabled());
        QVERIFY(!ui->pbMoveConveyorPosition->isEnabled());
        QVERIFY(!ui->pbResetConveyorOrigin->isHidden());
        ui->pbResetConveyorOrigin->click();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M310 2"));
        QVERIFY(!ui->pbResetConveyorOrigin->isEnabled());
        QVERIFY(!ui->pbMoveConveyorPosition->isEnabled());
        QTest::qWait(30);
        QVERIFY(!peer->canReadLine());
        peer->write("Ok\n");
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M310 1"));
        QVERIFY(!ui->pbMoveConveyorPosition->isEnabled());
        peer->write("Ok\n");
        QTRY_VERIFY(ui->pbMoveConveyorPosition->isEnabled());
        QVERIFY(ui->pbResetConveyorOrigin->isHidden());
        QVERIFY(ui->leConveyorXAbsolutePosition->text().isEmpty());
        QCOMPARE(ui->leConveyorXSpeed->text(), QString("60"));
        QVERIFY(!peer->canReadLine());
        ui->leConveyorXAbsolutePosition->setText("20");
        ui->pbMoveConveyorPosition->click();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M312 20.000000"));
        peer->write("Ok\n");
        QTRY_VERIFY(ui->pbMoveConveyorPosition->isEnabled());
    }

    void mcpDiscoversAndExecutesTools()
    {
        QTemporaryDir settings;
        QVERIFY(settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QCoreApplication::setOrganizationName("DeltaXCliTest");
        QCoreApplication::setApplicationName("cli-integration");
        const auto originalDirectory = QDir::currentPath();
        QVERIFY(QDir::setCurrent(settings.path()));
        QTextEdit log;
        teSoftwareLog = &log;
        const auto restoreGlobals = qScopeGuard([&]() {
            teSoftwareLog = nullptr;
            QDir::setCurrent(originalDirectory);
        });
        ProjectManager projects;
        RobotWindow window(nullptr, "mcp_test");
        closeTestNetworkListeners(window);
        projects.RobotWindows.append(&window);
        const auto removeProject = qScopeGuard([&] { projects.RobotWindows.clear(); });
        auto* worker = window.GcodeScripts.first();
        QSignalSpy hardware(worker, &GcodeScript::SendGcodeToDevice);

        const auto mcpEndpoint = "deltax-test-mcp-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QProcess mcp;
        mcp.start(QCoreApplication::applicationFilePath(), {"--test-mcp", mcpEndpoint});
        QVERIFY(mcp.waitForStarted());
        const auto sendMcp = [](QProcess& client, const QString& method, int id, const QJsonObject& params = {}) {
            QJsonObject message{{"jsonrpc", "2.0"}, {"method", method}, {"params", params}};
            if (id >= 0)
                message.insert("id", id);
            client.write(CliProtocol::encode(message));
        };
        const auto receiveMcp = [](QProcess& client, int id, const QString& notification = {}) {
            QElapsedTimer wait;
            wait.start();
            while (wait.elapsed() < 8000) {
                if (client.canReadLine()) {
                    const auto message = QJsonDocument::fromJson(client.readLine()).object();
                    if ((id >= 0 && message.value("id").toInt(-1) == id) ||
                        (id < 0 && message.value("method").toString() == notification))
                        return message;
                } else {
                    QTest::qWait(5);
                }
            }
            return QJsonObject{};
        };
        sendMcp(mcp, "initialize", 1, {{"protocolVersion", "2025-11-25"}});
        QCOMPARE(receiveMcp(mcp, 1).value("result").toObject().value("protocolVersion").toString(),
                 QString("2025-11-25"));
        sendMcp(mcp, "notifications/initialized", -1);
        sendMcp(mcp, "tools/list", 2);
        const auto offline = receiveMcp(mcp, 2).value("result").toObject();
        QVERIFY(offline.value("tools").isArray());
        QVERIFY(offline.value("tools").toArray().isEmpty());

        auto mcpBridge = std::make_unique<GScriptCliBridge>(&projects, nullptr, mcpEndpoint);
        QVERIFY(!receiveMcp(mcp, -1, "notifications/tools/list_changed").isEmpty());
        sendMcp(mcp, "tools/list", 3);
        const auto readTools = receiveMcp(mcp, 3).value("result").toObject().value("tools").toArray();
        const auto names = [](const QJsonArray& items) {
            QStringList out;
            for (const auto& item : items) out.append(item.toObject().value("name").toString());
            return out;
        };
        QVERIFY(names(readTools).contains("get_devices"));
        for (const auto& item : readTools)
            QVERIFY(item.toObject().value("annotations").toObject().value("readOnlyHint").toBool());
        sendMcp(mcp, "tools/call", 4, {{"name", "get_status"}});
        const auto status = receiveMcp(mcp, 4).value("result").toObject().value("structuredContent").toObject();
        QCOMPARE(status.value("projects").toArray().at(0).toObject().value("project").toString(), QString("mcp_test"));
        sendMcp(mcp, "tools/call", 5, {{"name", "validate_gscript"},
            {"arguments", QJsonObject{{"source", "WHILE 1\n#CliTest.Mcp = 42"}}}});
        const auto analysis = receiveMcp(mcp, 5).value("result").toObject().value("structuredContent").toObject();
        QVERIFY(analysis.value("valid").isBool());
        QVERIFY(!analysis.value("valid").toBool());
        QVERIFY(analysis.value("errorCount").toInt() > 0);
        const QJsonObject program{{"project", "mcp_test"}, {"thread", 0}, {"source", "#CliTest.Mcp = 42"}};
        sendMcp(mcp, "tools/call", 6, {{"name", "run_gscript"}, {"arguments", program}});
        QVERIFY(receiveMcp(mcp, 6).value("result").toObject().value("isError").toBool());
        QVERIFY(!VariableManager::instance().containsFullKeyScoped("mcp_test", "CliTest.Mcp"));

        QProcess control;
        control.start(QCoreApplication::applicationFilePath(), {"--test-mcp", mcpEndpoint, "--control"});
        QVERIFY(control.waitForStarted());
        sendMcp(control, "initialize", 1, {{"protocolVersion", "2025-11-25"}});
        QVERIFY(receiveMcp(control, 1).contains("result"));
        sendMcp(control, "notifications/initialized", -1);
        sendMcp(control, "tools/list", 2);
        const auto controlNames = names(receiveMcp(control, 2).value("result").toObject().value("tools").toArray());
        QVERIFY(controlNames.contains("create_project"));
        QVERIFY(controlNames.contains("manage_device"));
        QVERIFY(!names(readTools).contains("manage_device"));
        sendMcp(control,"tools/call",12,{{"name","not_a_tool"}});
        QCOMPARE(receiveMcp(control,12).value("error").toObject().value("code").toInt(),-32602);
        int nextId = 30;
        const auto call = [&](QProcess& client, const QString& name, QJsonObject args) {
            const int id = nextId++;
            sendMcp(client,"tools/call",id,{{"name",name},{"arguments",args}});
            return receiveMcp(client,id).value("result").toObject().value("structuredContent").toObject();
        };
        const QJsonObject project{{"project","mcp_test"}};
        QVERIFY(!call(mcp,"get_reference",{}).value("primitives").toArray().isEmpty());
        QVERIFY(call(mcp,"get_devices",project).value("devices").isArray());
        QVERIFY(call(mcp,"get_vision",project).value("tracking").isBool());
        auto add = project;
        add.insert("device","slider7");
        add.insert("action","add");
        QCOMPARE(call(mcp,"manage_device",add).value("event").toString(),"error");
        QCOMPARE(call(control,"manage_device",add).value("event").toString(),"device-requested");
        const auto devices = call(mcp,"get_devices",project).value("devices").toArray();
        QVERIFY(std::any_of(devices.begin(), devices.end(), [](const QJsonValue& d) {
            return d.toObject().value("id") == "slider7";
        }));
        auto command = project;
        command.insert("device","slider7");
        command.insert("gcode","G28");
        command.insert("commandId","mcp-test-offline");
        QCOMPARE(call(control,"send_device_command",command).value("event").toString(),"error");
        add.insert("action","remove");
        QCOMPARE(call(control,"manage_device",add).value("event").toString(),"device-requested");
        QCOMPARE(call(control,"manage_device",add).value("event").toString(),"error");
        auto input = project;
        input.insert("source","media");
        QCOMPARE(call(control,"set_vision_source",input).value("source").toString(),"media");
        const QString media = settings.filePath("input.png");
        QImage frame(24,24,QImage::Format_RGB32);
        frame.fill(Qt::white);
        QVERIFY(frame.save(media));
        input = project;
        input.insert("path",media);
        QVERIFY(call(control,"open_vision_media",input).value("preview").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(call(mcp,"get_vision_frame",project).value("event").toString(),
                                  QStringLiteral("vision-frame"),5000);
        sendMcp(mcp,"tools/call",20,{{"name","get_vision_frame"},{"arguments",project}});
        const auto frameReply = receiveMcp(mcp,20).value("result").toObject();
        const auto picture = frameReply.value("content").toArray().last().toObject();
        QCOMPARE(picture.value("mimeType").toString(),"image/jpeg");
        QVERIFY(!QImage::fromData(QByteArray::fromBase64(picture.value("data").toString().toLatin1())).isNull());
        QVERIFY(!frameReply.value("structuredContent").toObject().contains("jpeg"));
        input = project;
        input.insert("mode","stopped");
        QCOMPARE(call(control,"set_vision_mode",input).value("preview"),QJsonValue(false));
        input.insert("mode","tracking");
        QCOMPARE(call(control,"set_vision_mode",input).value("event").toString(),"error");
        auto bypass = program;
        bypass.insert("allowUnhomed", true);
        sendMcp(control, "tools/call", 3, {{"name", "run_gscript"}, {"arguments", bypass}});
        QVERIFY(receiveMcp(control, 3).value("result").toObject().value("isError").toBool());
        sendMcp(control, "tools/call", 4, {{"name", "run_gscript"}, {"arguments", program}});
        const auto ran = receiveMcp(control, 4).value("result").toObject().value("structuredContent").toObject();
        QVERIFY(ran.value("success").toBool());
        QCOMPARE(VariableManager::instance().getVarScoped("mcp_test", "CliTest.Mcp").toInt(), 42);
        auto variable = project;
        variable.insert("key","CliTest.Mcp");
        QCOMPARE(call(mcp,"get_variable",variable).value("value").toVariant().toInt(),42);
        auto keys = project;
        keys.insert("prefix","CliTest");
        QVERIFY(call(mcp,"list_variables",keys).value("keys").toArray().contains("CliTest.Mcp"));
        variable.insert("expected",42);
        variable.insert("value",43);
        QCOMPARE(call(control,"set_numeric_variable",variable).value("value").toVariant().toInt(),43);
        QCOMPARE(call(control,"set_numeric_variable",variable).value("event").toString(),"error");
        variable.insert("key","Cell.ActiveWorkerCount");
        variable.insert("expected",0);
        QCOMPARE(call(control,"set_numeric_variable",variable).value("event").toString(),"error");
        QCOMPARE(call(control,"add_worker",project).value("thread").toInt(-1),1);
        auto draft = project;
        draft.insert("thread",1);
        const auto original = call(mcp,"get_program",draft);
        draft.insert("revision",original.value("revision"));
        draft.insert("source","#Mcp.New = 1");
        const auto edited = call(control,"edit_program",draft);
        QVERIFY(edited.value("dirty").toBool());
        QCOMPARE(call(control,"edit_program",draft).value("event").toString(),"error");
        draft.remove("revision");
        QCOMPARE(call(control,"run_gscript",draft).value("event").toString(),"error");
        draft.remove("source");
        draft.insert("revision",edited.value("revision"));
        draft.insert("path",settings.filePath("reviewed.gcode"));
        const auto saved = call(control,"save_program",draft);
        QCOMPARE(saved.value("dirty"),QJsonValue(false));
        QFile reviewed(draft.value("path").toString());
        QVERIFY(reviewed.open(QIODevice::ReadOnly));
        QCOMPARE(reviewed.readAll(),QByteArray("#Mcp.New = 1"));
        reviewed.close();
        draft.insert("revision",saved.value("revision"));
        QCOMPARE(call(control,"save_program",draft).value("event").toString(),"error");
        auto tracking = project;
        tracking.insert("tracking",0);
        QVERIFY(call(mcp,"get_tracking",tracking).value("objects").isArray());
        auto pose = project;
        pose.insert("device","robot0");
        for (const auto* axis : {"x","y","z","roll","pitch","yaw"}) pose.insert(axis,0.0);
        QCOMPARE(call(control,"set_scene_pose",pose).value("event").toString(),"pose-applied");
        pose.insert("pitch",181);
        QCOMPARE(call(control,"set_scene_pose",pose).value("event").toString(),"error");
        auto camera = project;
        camera.insert("action","connect");
        camera.insert("camera","missing");
        QCOMPARE(call(control,"manage_usb_camera",camera).value("event").toString(),"error");
        auto drawing = project;
        drawing.insert("changes",QJsonObject{{"leADrawingPoint","0,0,-250"},{"leBDrawingPoint","10,0,-250"},
            {"leCDrawingPoint","0,10,-250"},{"leSafeZHeight","-240"}});
        QCOMPARE(call(control,"set_drawing_settings",drawing).value("event").toString(),"drawing-settings");
        QFile svg(settings.filePath("sample.svg"));
        QVERIFY(svg.open(QIODevice::WriteOnly));
        svg.write("<svg xmlns='http://www.w3.org/2000/svg' width='10mm' height='10mm' viewBox='0 0 10 10'>"
                  "<line x1='0' y1='0' x2='10' y2='10'/></svg>");
        svg.close();
        drawing.remove("changes");
        drawing.insert("path",svg.fileName());
        QCOMPARE(call(control,"import_drawing",drawing).value("event").toString(),"drawing-imported");
        QVERIFY(call(mcp,"generate_drawing_program",project).value("source").toString().contains("G90"));
        auto slow = program;
        slow.insert("source", "M98 Pdelay(10000)\n#CliTest.McpAfterCancel = 1");
        sendMcp(control, "tools/call", 5, {{"name", "run_gscript"}, {"arguments", slow}});
        QTRY_COMPARE(worker->State(), GcodeScript::ExecutionState::WaitingForTimer);
        sendMcp(control, "tools/call", 6, {{"name", "get_status"}});
        const auto active = receiveMcp(control, 6).value("result").toObject().value("structuredContent").toObject();
        const auto workers = active.value("projects").toArray().at(0).toObject().value("workers").toArray();
        QVERIFY(!workers.at(0).toObject().value("runId").toString().isEmpty());
        sendMcp(control, "notifications/cancelled", -1, {{"requestId", 5}});
        QTRY_VERIFY(!worker->IsRunning());
        QVERIFY(!VariableManager::instance().containsFullKeyScoped("mcp_test", "CliTest.McpAfterCancel"));
        QCOMPARE(hardware.count(), 0);
        mcpBridge.reset();
        QVERIFY(!receiveMcp(mcp, -1, "notifications/tools/list_changed").isEmpty());
        mcp.closeWriteChannel();
        control.closeWriteChannel();
        QTRY_COMPARE(mcp.state(), QProcess::NotRunning);
        QTRY_COMPARE(control.state(), QProcess::NotRunning);
        QCOMPARE(mcp.exitCode(), 0);
        QCOMPARE(control.exitCode(), 0);
    }

    void realEditorRuntimeAndCli()
    {
        QTemporaryDir settings;
        QVERIFY(settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QCoreApplication::setOrganizationName("DeltaXCliTest");
        QCoreApplication::setApplicationName("cli-integration");
        const auto originalDirectory = QDir::currentPath();
        QVERIFY(QDir::setCurrent(settings.path()));
        // MainWindow normally supplies the shared software log widget.
        QTextEdit log;
        teSoftwareLog = &log;
        const auto restoreGlobals = qScopeGuard([&]() {
            teSoftwareLog = nullptr;
            QDir::setCurrent(originalDirectory);
        });
        ProjectManager projects;
        const QString missingPort = QStringLiteral("__deltax_missing_startup_port__");
        auto& variables = VariableManager::instance();
        const QString cameraId = CellScene::rememberCamera(
            "cli_test", "webcam:__deltax_saved_usb_test__", "Saved USB camera");
        variables.updateBatchScoped("cli_test", {
            {"robot0.COM.Name", missingPort},
            {"robot0.COM.State", QStringLiteral("open")},
            {"Camera.DetectorProfile", QStringLiteral("detect1")},
            {"Camera.LastOpenUsb", QString()},
            {"detect1.CameraSourceId", cameraId},
            {"detect1.ResizeWidth", 320},
            {"detect1.ResizeHeight", 240},
            {cameraId + ".Capture.Width", 1280},
            {cameraId + ".Capture.Height", 720},
            {cameraId + ".Capture.Fps", 20.0}
        });
        RobotWindow window(nullptr, "cli_test");
        closeTestNetworkListeners(window);
        auto* savedCameraSelector = window.findChild<QComboBox*>("detectorCamera");
        QVERIFY(savedCameraSelector);
        QCOMPARE(window.ui->cbSelectedDetecting->currentText(), QStringLiteral("detect1"));
        QCOMPARE(savedCameraSelector->currentData().toString(), cameraId);
        QCOMPARE(window.ui->leCaptureInterval->text(), QStringLiteral("50"));
        QCOMPARE(window.ui->leImageWidth->text(), QStringLiteral("320"));
        QCOMPARE(window.ui->leImageHeight->text(), QStringLiteral("240"));
        auto* inventory = window.findChild<QTabBar*>("devicePills");
        QVERIFY(inventory);
        int savedCamera = -1;
        for (int i = 0; i < inventory->count(); ++i)
            if (inventory->tabData(i).toString() == cameraId)
                savedCamera = i;
        QVERIFY(savedCamera >= 0);
        inventory->setCurrentIndex(savedCamera);
        QCOMPARE(window.findChild<QSpinBox*>("cameraCaptureWidth")->value(), 1280);
        QCOMPARE(window.findChild<QSpinBox*>("cameraCaptureHeight")->value(), 720);
        QCOMPARE(window.findChild<QDoubleSpinBox*>("cameraCaptureFps")->value(), 20.0);
        window.restoreLastUsbCamera(); // An explicit disconnect survives restart.
        QVERIFY(!window.isCameraOpenPending && !window.CameraTimer.isActive());
        variables.updateBatchScoped("cli_test", {
            {"Camera.LastOpenUsb", cameraId}, {cameraId + ".ReopenAtStartup", false}
        });
        window.restoreLastUsbCamera();
        QVERIFY(!window.isCameraOpenPending && !window.CameraTimer.isActive());
        window.ui->cbSelectedDetecting->setCurrentText(QStringLiteral("detect0"));
        QVERIFY(log.toPlainText().contains(
            QStringLiteral("Saved serial port %1 is unavailable").arg(missingPort)));
        QVERIFY(!log.toPlainText().contains(QStringLiteral("Camera mapping invalidated:")));
        auto* detectorSettings = window.findChild<QTabWidget*>(QStringLiteral("detectorSettingsTabs"));
        auto* detectorToggle = window.findChild<QToolButton*>(QStringLiteral("detectorSettingsToggle"));
        QVERIFY(detectorSettings);
        QVERIFY(detectorToggle);
        QVERIFY(detectorSettings->isAncestorOf(window.ui->gbCameraVariable));
        QVERIFY(detectorSettings->isAncestorOf(window.ui->saObjectDetecting));
        QVERIFY(!detectorSettings->isAncestorOf(window.ui->gvImageViewer));
        QVERIFY(!window.ui->saObjectDetecting->isAncestorOf(window.ui->gvImageViewer));
        detectorToggle->click();
        QVERIFY(window.ui->fObjectDetectingTool->isHidden());
        QVERIFY(!window.ui->gbImageViewer->isHidden());
        detectorToggle->click();
        auto* objectsScroll = detectorSettings->findChild<QScrollArea*>(QStringLiteral("detectorObjectsScroll"));
        auto* conveyorMap = window.ui->wConveyorCanvas->findChild<QWidget*>(QStringLiteral("detectorConveyorMap"));
        QVERIFY(objectsScroll);
        QVERIFY(conveyorMap);
        QVERIFY(objectsScroll->isAncestorOf(conveyorMap));
        // The step bar replaces the settings tabs and picks the tools above the image.
        const auto steps = window.findChildren<QPushButton*>(QStringLiteral("visionStep"));
        QCOMPARE(steps.size(), 5);
        QVERIFY(detectorSettings->tabBar()->isHidden());
        QCOMPARE(detectorSettings->count(), 5);
        QCOMPARE(detectorSettings->currentIndex(), 0);
        QVERIFY(steps.at(0)->isChecked());
        QVERIFY(detectorSettings->widget(0) == window.ui->saObjectDetecting);
        QVERIFY(detectorSettings->widget(4) == objectsScroll);
        QVERIFY(!window.ui->pbCropTool->isHidden() && !window.ui->pbWarpTool->isHidden());
        QVERIFY(window.ui->pbFilterTool->isHidden() && window.ui->pbCalibrateImageMapping->isHidden() &&
                window.ui->pbMappingPointTool->isHidden());
        steps.at(1)->click();
        QCOMPARE(detectorSettings->currentIndex(), 1);
        QVERIFY(!window.ui->pbFilterTool->isHidden() && window.ui->pbCropTool->isHidden());
        // Choosing a step brings back a hidden settings panel.
        detectorToggle->click();
        QVERIFY(window.ui->fObjectDetectingTool->isHidden());
        steps.at(4)->click();
        QVERIFY(!window.ui->fObjectDetectingTool->isHidden());
        QVERIFY(detectorSettings->currentWidget() == objectsScroll);
        QVERIFY(steps.at(4)->isChecked() && !steps.at(1)->isChecked());
        QVERIFY(!window.ui->pbMappingPointTool->isHidden() && window.ui->pbFilterTool->isHidden());
        // The job selector sits in the toolbar next to the camera.
        QVERIFY(window.findChild<QWidget*>(QStringLiteral("detectorToolbar"))
                    ->isAncestorOf(window.ui->cbSelectedDetecting));
        QCOMPARE(window.ui->label_191->text(), QStringLiteral("Job"));
        steps.at(0)->click();
        auto* trackedTools = window.findChild<QWidget*>("trackedTools");
        auto* trackedToolsToggle = window.findChild<QToolButton*>("trackedToolsToggle");
        QVERIFY(trackedTools && trackedToolsToggle && trackedTools->isHidden());
        QVERIFY(!window.ui->lblObjectCount->isHidden());
        trackedToolsToggle->click();
        QVERIFY(!trackedTools->isHidden());
        trackedToolsToggle->click();
        for (int column = 0; column < window.ui->tvObjectTable->model()->columnCount(); ++column) {
            const bool visible = column == ObjectInfoModel::Uid || column == ObjectInfoModel::X ||
                                 column == ObjectInfoModel::Y || column == ObjectInfoModel::State;
            QCOMPARE(window.ui->tvObjectTable->isColumnHidden(column), !visible);
        }

        ObjectInfoModel liveRows;
        ObjectInfo firstObject(1, 0, {}, 10, 10, 0), selectedObject(2, 0, {}, 10, 10, 0);
        selectedObject.confirmed = true;
        liveRows.setObjectInfoList({firstObject, selectedObject});
        const QPersistentModelIndex selectedRow(liveRows.index(1, ObjectInfoModel::Uid));
        QCOMPARE(liveRows.index(1, ObjectInfoModel::State).data().toString(), QStringLiteral("Ready"));
        selectedObject.center.setX(1.23);
        selectedObject.claimOwner = QStringLiteral("robot0");
        liveRows.setObjectInfoList({selectedObject, ObjectInfo(3, 0, {}, 10, 10, 0)});
        QVERIFY(selectedRow.isValid());
        QCOMPARE(selectedRow.row(), 0);
        QCOMPARE(selectedRow.data().toInt(), 2);
        QCOMPARE(liveRows.index(0, ObjectInfoModel::State).data().toString(), QStringLiteral("Claimed"));
        // Reserve space for the margins and vertical scrollbar in the settings column.
        QVERIFY(window.ui->wConveyorCanvas->minimumWidth() <= 200);
        QVERIFY(conveyorMap->minimumWidth() <= 200);
        QSignalSpy connectionRequests(&window, &RobotWindow::ChangeDeviceState);
        window.LoadGeneralSettings();
        QCOMPARE(connectionRequests.count(), 0);
        QCOMPARE(variables.getVarScoped("cli_test", "robot0.COM.Name").toString(), missingPort);
        projects.RobotWindows.append(&window);
        const QString endpoint = "deltax-test-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        GScriptCliBridge bridge(&projects, nullptr, endpoint);
        auto* worker = window.GcodeScripts.first();
        QVERIFY(worker->thread() != QThread::currentThread());
        QSignalSpy hardware(worker, &GcodeScript::SendGcodeToDevice);
        const auto readEvent = [](QLocalSocket& client) {
            QElapsedTimer wait;
            wait.start();
            while (!client.canReadLine() && wait.elapsed() < 5000) QTest::qWait(5);
            return QJsonDocument::fromJson(client.readLine()).object();
        };
        const auto request = [&](QLocalSocket& client, QJsonObject message) {
            client.connectToServer(endpoint);
            QVERIFY(client.waitForConnected(1000));
            message.insert("version", 1);
            client.write(CliProtocol::encode(message));
        };
        const auto runRequest = [](const QString& source) {
            return QJsonObject{{"command", "run"}, {"project", "cli_test"},
                               {"thread", 0}, {"source", source}};
        };
        QLocalSocket run;
        request(run, runRequest("#CliTest.Value = 6 * 7\nM98 Pdelay(50)\nM98 Passert(#CliTest.Value == 42, \"calculation failed\")"));
        QCOMPARE(readEvent(run).value("event").toString(), "accepted");
        QJsonObject result;
        do { result = readEvent(run); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY2(result.value("success").toBool(), qPrintable(QJsonDocument(result).toJson()));
        QCOMPARE(hardware.count(), 0);

        // A real worker thread must yield even when there are no device/timer
        // waits, and old queued continuations must not advance the next run.
        QLocalSocket cpuLoop;
        request(cpuLoop, runRequest("WHILE 1\n#CliTest.Loop = 1\nENDWHILE"));
        const auto cpuAccepted = readEvent(cpuLoop);
        QCOMPARE(cpuAccepted.value("event").toString(), "accepted");
        QTRY_VERIFY(worker->IsRunning());
        QLocalSocket cpuStop;
        request(cpuStop, {{"command", "stop"}, {"runId", cpuAccepted.value("runId")}});
        QCOMPARE(readEvent(cpuStop).value("event").toString(), "stop-requested");
        do { result = readEvent(cpuLoop); } while (!result.isEmpty() && result.value("event") != "finished");
        QCOMPARE(result.value("event").toString(), "finished");
        QVERIFY(!result.value("success").toBool());
        QTRY_VERIFY(!worker->IsRunning());
        QLocalSocket afterCpu;
        request(afterCpu, runRequest("M98 Pdelay(150)\n#CliTest.AfterCpu = 1"));
        QCOMPARE(readEvent(afterCpu).value("event").toString(), "accepted");
        QTRY_COMPARE(worker->State(), GcodeScript::ExecutionState::WaitingForTimer);
        QTest::qWait(50);
        QVERIFY(worker->IsRunning());
        QVERIFY(!VariableManager::instance().containsFullKeyScoped("cli_test", "CliTest.AfterCpu"));
        do { result = readEvent(afterCpu); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());

        // Camera timer signals originate on the worker, but start/stop and UI
        // reads must run on the window thread. Use a synthetic detector frame.
        QCOMPARE(window.automationOperation("set_vision_source", {{"source", "media"}})
                     .value("source").toString(), QStringLiteral("media"));
        auto* detectorSource = window.findChild<QComboBox*>(QStringLiteral("detectorCamera"));
        QVERIFY(detectorSource);
        QCOMPARE(detectorSource->currentData().toString(), QStringLiteral("media"));
        auto* camera = window.CameraInstance;
        auto* pipeline = window.findChild<ImagePipelineController*>();
        auto* detected = window.findChild<QTableWidget*>(QStringLiteral("detectedObjectsTable"));
        auto* modes = window.findChild<QTabBar*>(QStringLiteral("detectorObjectModes"));
        auto* liveView = window.findChild<QToolButton*>(QStringLiteral("resumeDetectedView"));
        QVERIFY(pipeline && detected && modes && liveView);
        pipeline->configureAutoResize(false);
        pipeline->configureWarpCrop(false, false);
        // Initialize the viewer's geometry before applying the test detector limits.
        window.ui->gvImageViewer->SetImage(QPixmap(200, 120));
        pipeline->configureColorFilter({128}, false, 0);
        Object filter;
        filter.Type = QStringLiteral("7");
        filter.RangeWidth.Min.Image = filter.RangeLength.Min.Image = 5;
        filter.RangeWidth.Max.Image = filter.RangeLength.Max.Image = 60;
        pipeline->inputObjectFilter(filter);
        const auto makeFrame = [](int count) {
            cv::Mat frame = cv::Mat::zeros(120, 200, CV_8UC3);
            for (int index = 0; index < count; ++index)
                cv::rectangle(frame, cv::Rect(20 + 60 * index, 30, 26, 18),
                              cv::Scalar(255, 255, 255), cv::FILLED);
            return frame;
        };
        const auto firstFrame = makeFrame(3);
        const auto nextFrame = makeFrame(1);
        QVERIFY(QMetaObject::invokeMethod(camera, [camera, firstFrame, nextFrame] {
            camera->SetImages({firstFrame, nextFrame});
        }, Qt::BlockingQueuedConnection));
        QVERIFY(QMetaObject::invokeMethod(camera, &Camera::GeneralCapture, Qt::QueuedConnection));
        QTRY_COMPARE(detected->rowCount(), 3);
        QCOMPARE(window.ui->tvObjectTable->model()->rowCount(), 0);
        detected->selectRow(1);
        QVERIFY(!liveView->isHidden());
        QSignalSpy views(pipeline, &ImagePipelineController::detectorViewReady);
        QVERIFY(QMetaObject::invokeMethod(camera, &Camera::GeneralCapture, Qt::QueuedConnection));
        QTRY_COMPARE(views.size(), 1);
        QCOMPARE(detected->rowCount(), 3);
        liveView->click();
        QCOMPARE(detected->rowCount(), 1);

        modes->setCurrentIndex(1);
        auto* target = window.TrackingManagerInstance->Trackings.first();
        QVERIFY(QMetaObject::invokeMethod(target, [target] {
            target->AddObjectDirectly(ObjectInfo(-1, 9, QVector3D(25, 35, 0), 20, 10, 0));
        }, Qt::QueuedConnection));
        QTRY_COMPARE(window.ui->tvObjectTable->model()->rowCount(), 1);
        QCOMPARE(detected->rowCount(), 1);
        QVERIFY(QMetaObject::invokeMethod(target, &Tracking::ClearTrackedObjects, Qt::QueuedConnection));
        QTRY_COMPARE(window.ui->tvObjectTable->model()->rowCount(), 0);
        pipeline->resetFrameJobs(QStringLiteral("Detector changed"));
        QCOMPARE(detected->rowCount(), 0);
        window.ui->leCaptureInterval->setText("5000");
        QSignalSpy resumed(worker, &GcodeScript::ResumeCamera);
        QLocalSocket resumeCamera;
        request(resumeCamera, runRequest("M98 PresumeCamera()\nM98 Pdelay(50)"));
        QCOMPARE(readEvent(resumeCamera).value("event").toString(), "accepted");
        do { result = readEvent(resumeCamera); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        QCOMPARE(resumed.size(), 1);
        QTRY_VERIFY(window.CameraTimer.isActive());
        QCOMPARE(modes->currentIndex(), 0);
        QLocalSocket pauseCamera;
        request(pauseCamera, runRequest("M98 PpauseCamera()"));
        QCOMPARE(readEvent(pauseCamera).value("event").toString(), "accepted");
        do { result = readEvent(pauseCamera); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        QTRY_VERIFY(!window.CameraTimer.isActive());

        // Read XY uses the displayed image and keeps the readout stable after pinning.
        auto* viewer = window.ui->gvImageViewer;
        auto* readXY = window.ui->pbMappingPointTool;
        auto* coordinates = window.findChild<QLabel*>("detectorReadXYReadout");
        auto* preview = window.findChild<QWidget*>("detectorPreview");
        QVERIFY(coordinates && preview && preview->isAncestorOf(coordinates));
        QVERIFY(coordinates->parentWidget()->testAttribute(Qt::WA_TransparentForMouseEvents));
        window.resize(1100, 720);
        window.ui->twModule->setCurrentWidget(window.ui->tObjectDetecting);
        // Calibrate XY and Read XY are the tools of the Calibration step.
        steps.at(2)->click();
        window.show();
        QVERIFY(pipeline->setProjectiveMapping(QTransform(.5, 0, 0, .5, -100, 20), false, QSize(200, 120)));
        QVERIFY(!readXY->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(camera, [camera, nextFrame] {
            camera->SetImages({nextFrame});
        }, Qt::BlockingQueuedConnection));
        QVERIFY(QMetaObject::invokeMethod(camera, &Camera::GeneralCapture, Qt::QueuedConnection));
        QTRY_VERIFY(readXY->isEnabled());
        const auto previewSize = preview->size();
        QVERIFY(coordinates->isHidden());
        QVERIFY(readXY->geometry().left() >= window.ui->pbCalibrateImageMapping->geometry().right());
        readXY->click();
        QVERIFY(coordinates->isVisible());
        QCoreApplication::processEvents();
        QCOMPARE(preview->size(), previewSize);
        viewer->FitImage();
        const QPoint aim = viewer->mapFromScene(QPointF(60, 40));
        QVERIFY(viewer->viewport()->rect().contains(aim));
        QPointF expectedXY;
        QVERIFY(pipeline->mapImagePoint(viewer->mapToScene(aim), expectedXY));
        const QString x = QString::number(expectedXY.x(), 'f', 2);
        const QString y = QString::number(expectedXY.y(), 'f', 2);
        const QString pinnedText = QStringLiteral("X %1 Y %2 mm").arg(x, y);
        const QString clipboardBeforeHover = QApplication::clipboard()->text();
        QTest::mouseMove(viewer->viewport(), aim);
        QTRY_COMPARE(coordinates->text().simplified(), pinnedText);
        QCOMPARE(QApplication::clipboard()->text(), clipboardBeforeHover);
        QTest::mouseClick(viewer->viewport(), Qt::LeftButton, Qt::NoModifier, aim);
        QTest::mouseMove(viewer->viewport(), viewer->mapFromScene(QPointF(125, 80)));
        QCOMPARE(coordinates->text().simplified(), pinnedText);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("%1, %2, 0").arg(x, y));
        viewer->ZoomOut(2.0);
        QTest::mouseClick(viewer->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(1, 1));
        QCOMPARE(coordinates->text().simplified(), pinnedText);
        QTest::mouseClick(viewer->viewport(), Qt::RightButton, Qt::NoModifier, QPoint(1, 1));
        QVERIFY(readXY->isChecked());
        QCOMPARE(coordinates->text().simplified(), QStringLiteral("X — Y — mm"));
        pipeline->invalidateMapping(QStringLiteral("Test mapping removed"));
        QVERIFY(!readXY->isEnabled());
        QVERIFY(coordinates->isHidden());
        window.hide();

        // Calibrate from measured XYZ and raw encoder readings without opening hardware.
        auto* calibrateBelt = window.findChild<QPushButton*>(QStringLiteral("detectorCalibrateBelt"));
        QVERIFY(calibrateBelt && calibrateBelt->isEnabled());
        QTimer::singleShot(0, &window, [&] {
            auto* dialog = window.findChild<QDialog*>(QStringLiteral("beltCalibrationDialog"));
            if (!dialog)
                return;
            const auto put = [dialog](const char* name, const char* value) {
                dialog->findChild<QLineEdit*>(QString::fromLatin1(name))->setText(QString::fromLatin1(value));
            };
            dialog->findChild<QCheckBox*>("beltCalibrateEncoderScale")->setChecked(true);
            auto* save = dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save);
            put("beltAX", "20");
            put("beltAY", "30");
            put("beltBX", "80");
            put("beltBY", "110");
            put("beltRawA", "1500");
            if (save->isEnabled()) {
                dialog->reject();
                return;
            }
            put("beltRawB", "1000");
            put("beltCheckX", "110");
            put("beltCheckY", "150");
            put("beltRawCheck", "750");
            if (save->isEnabled() && dialog->findChild<QLabel*>("beltMeasurement")->text().contains("Check error: 0.00 mm"))
                save->click();
            else
                dialog->reject();
        });
        calibrateBelt->click();
        QCOMPARE(variables.getVarScoped("cli_test", "tracking0.CellConveyor").toString(), QStringLiteral("measured"));
        QCOMPARE(variables.getVarScoped("cli_test", "encoder0.Calibration.Scale").toDouble(), 0.2);
        QTRY_COMPARE(target->RealtimeSnapshot().value("Belt.DirectionX").toFloat(), 0.6f);
        QTRY_COMPARE(target->RealtimeSnapshot().value("Belt.DirectionY").toFloat(), 0.8f);
        auto* manager = window.TrackingManagerInstance;
        QMetaObject::invokeMethod(manager, "SetEncoderPosition", Qt::QueuedConnection, Q_ARG(int, 0), Q_ARG(float, 1500));
        QTRY_COMPARE(target->RealtimeSnapshot().value("EncoderSamples").toInt(), 1);
        QMetaObject::invokeMethod(target, [target] {
            target->AddObjectDirectly(ObjectInfo(-1, 9, QVector3D(20, 30, 0), 20, 10, 35));
        }, Qt::QueuedConnection);
        QTRY_COMPARE(window.ui->tvObjectTable->model()->rowCount(), 1);
        QMetaObject::invokeMethod(manager, "SetEncoderPosition", Qt::QueuedConnection, Q_ARG(int, 0), Q_ARG(float, 1000));
        QTRY_COMPARE(variables.getVarScoped("cli_test", "#Objects.0.Y").toFloat(), 110.f);
        QCOMPARE(target->getTrackedObjectsCopy().first().center, QVector3D(80, 110, 0));
        QLocalSocket processPart;
        request(processPart, runRequest(
            "objectsInArea(0, #Zone, 75, 90, 100, 120, 9)\n"
            "assert(#Zone.Status == \"READY\")\n"
            "assert(#Zone.Count == 1)\n"
            "claimObject(0, #Target, \"test-owner\", 75, 90, 100, 120, 9)\n"
            "assert(#Target.Found)\n"
            "assert(#Target.Found == 1 AND #Target.Found == \"true\")\n"
            "setObjectOffset(0, #Target.UID, \"test-owner\", 3, 0, -2, 5)\n"
            "claimObject(0, #Target, \"test-owner\", 75, 90, 100, 120, 9)\n"
            "assert(#Target.X == 83)\n"
            "assert(#Target.Z == -2)\n"
            "removeObject(0, #Target.UID, \"test-owner\")\n"
            "objectsInArea(0, #Zone, 75, 90, 100, 120, 9)\n"
            "assert(#Zone.Count == 0)\n"));
        QCOMPARE(readEvent(processPart).value("event").toString(), "accepted");
        do { result = readEvent(processPart); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY2(result.value("success").toBool(), qPrintable(QString::fromUtf8(QJsonDocument(result).toJson())));
        QTRY_COMPARE(window.ui->tvObjectTable->model()->rowCount(), 0);
        QVERIFY(QMetaObject::invokeMethod(target, &Tracking::ClearTrackedObjects, Qt::QueuedConnection));
        QTRY_COMPARE(window.ui->tvObjectTable->model()->rowCount(), 0);
        // Restore the legacy direction and encoder scale for the existing CLI fixtures below.
        variables.updateVarScoped("cli_test", "encoder0.Calibration.IsValid", false);
        QMetaObject::invokeMethod(manager, "ReloadEncoderCalibration", Qt::QueuedConnection, Q_ARG(int, 0));
        auto* directionSource = window.findChild<QComboBox*>("trackingSceneConveyor");
        const int legacyDirection = directionSource->findData(QStringLiteral("manual"));
        QVERIFY(legacyDirection >= 0);
        directionSource->setCurrentIndex(legacyDirection);
        emit directionSource->activated(legacyDirection);

        // Two real workers communicate through project-scoped variables. A
        // similarly named variable from another project must remain untouched.
        window.AddScriptThread();
        auto* secondWorker = window.GcodeScripts.at(1);
        QVERIFY(secondWorker->thread() != worker->thread());
        VariableManager::instance().updateVarScoped("cli_test", "CliTest.Shared", 0);
        VariableManager::instance().updateVarScoped("other_project", "CliTest.Shared", 99);
        QLocalSocket reader;
        auto readerRequest = runRequest("M98 PwaitUntil(#CliTest.Shared == 42, 2000, 10, \"shared timeout\")\n#CliTest.Reader = 1");
        readerRequest.insert("thread", 1);
        request(reader, readerRequest);
        QCOMPARE(readEvent(reader).value("event").toString(), "accepted");
        QTRY_COMPARE(secondWorker->State(), GcodeScript::ExecutionState::WaitingForCondition);
        QLocalSocket writer;
        request(writer, runRequest("#CliTest.Shared = 42"));
        QCOMPARE(readEvent(writer).value("event").toString(), "accepted");
        do { result = readEvent(writer); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        do { result = readEvent(reader); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        QCOMPARE(VariableManager::instance().getVarScoped("cli_test", "CliTest.Reader").toInt(), 1);
        QCOMPARE(VariableManager::instance().getVarScoped("other_project", "CliTest.Shared").toInt(), 99);

        // Model delayed camera callbacks without opening a physical camera.
        // A result from the stopped run must not finish the restarted run.
        disconnect(worker, &GcodeScript::CaptureAndDetectRequest,
                   window.CameraInstance, &Camera::CaptureAndDetect);
        QSignalSpy captures(worker, &GcodeScript::CaptureAndDetectRequest);
        QLocalSocket oldVision;
        request(oldVision, runRequest("M98 PcaptureAndDetect(0)"));
        const auto oldVisionAccepted = readEvent(oldVision);
        QCOMPARE(oldVisionAccepted.value("event").toString(), "accepted");
        QTRY_COMPARE(captures.size(), 1);
        const quint64 oldVisionId = captures.first().at(0).toULongLong();
        QLocalSocket stopVision;
        request(stopVision, {{"command", "stop"}, {"runId", oldVisionAccepted.value("runId")}});
        QCOMPARE(readEvent(stopVision).value("event").toString(), "stop-requested");
        do { result = readEvent(oldVision); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(!result.value("success").toBool());
        QLocalSocket freshVision;
        request(freshVision, runRequest("M98 PcaptureAndDetect(0)\n#CliTest.FreshVision = 1"));
        QCOMPARE(readEvent(freshVision).value("event").toString(), "accepted");
        QTRY_COMPARE(captures.size(), 2);
        const quint64 freshVisionId = captures.last().at(0).toULongLong();
        QVERIFY(freshVisionId != oldVisionId);
        QMetaObject::invokeMethod(worker, "GetResponse", Qt::QueuedConnection,
                                  Q_ARG(QString, QStringLiteral("vision0")),
                                  Q_ARG(QString, QString("FrameReady:%1").arg(oldVisionId)));
        QTest::qWait(50);
        QVERIFY(worker->IsRunning());
        QVERIFY(!VariableManager::instance().containsFullKeyScoped("cli_test", "CliTest.FreshVision"));
        QMetaObject::invokeMethod(worker, "GetResponse", Qt::QueuedConnection,
                                  Q_ARG(QString, QStringLiteral("vision0")),
                                  Q_ARG(QString, QString("FrameReady:%1").arg(freshVisionId)));
        do { result = readEvent(freshVision); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        QCOMPARE(VariableManager::instance().getVarScoped("cli_test", "CliTest.FreshVision").toInt(), 1);

        disconnect(worker, &GcodeScript::ClaimObjectCorrelatedRequest,
                   window.TrackingManagerInstance, &TrackingManager::ClaimObjectCorrelated);
        QSignalSpy claims(worker, &GcodeScript::ClaimObjectCorrelatedRequest);
        const QString claimSource = "M98 PclaimObject(0, #CliTest.Target, \"robot0\", -100, 100, -100, 100)";
        VariableManager::instance().updateVarScoped("cli_test", "CliTest.Target.UID", 999);
        QLocalSocket oldClaim;
        request(oldClaim, runRequest(claimSource));
        const auto oldClaimAccepted = readEvent(oldClaim);
        QCOMPARE(oldClaimAccepted.value("event").toString(), "accepted");
        QTRY_COMPARE(claims.size(), 1);
        const quint64 oldClaimId = claims.first().at(0).toULongLong();
        QLocalSocket stopClaim;
        request(stopClaim, {{"command", "stop"}, {"runId", oldClaimAccepted.value("runId")}});
        QCOMPARE(readEvent(stopClaim).value("event").toString(), "stop-requested");
        do { result = readEvent(oldClaim); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(!result.value("success").toBool());
        QLocalSocket freshClaim;
        request(freshClaim, runRequest(claimSource));
        QCOMPARE(readEvent(freshClaim).value("event").toString(), "accepted");
        QTRY_COMPARE(claims.size(), 2);
        const quint64 freshClaimId = claims.last().at(0).toULongLong();
        QVERIFY(freshClaimId != oldClaimId);
        const QVariantMap oldClaimResult{{"Found", true}, {"UID", 111}, {"ClaimOwner", "robot0"}};
        QMetaObject::invokeMethod(worker, "GetTrackingResponse", Qt::QueuedConnection,
                                  Q_ARG(quint64, oldClaimId), Q_ARG(QString, QStringLiteral("tracking0:robot0")),
                                  Q_ARG(QString, QStringLiteral("Claimed")), Q_ARG(QVariantMap, oldClaimResult));
        // Legacy broadcasts must also be ignored during a correlated wait.
        QMetaObject::invokeMethod(worker, "GetResponse", Qt::QueuedConnection,
                                  Q_ARG(QString, QStringLiteral("tracking0:robot0")),
                                  Q_ARG(QString, QStringLiteral("Claimed")));
        QTest::qWait(50);
        QVERIFY(worker->IsRunning());
        QCOMPARE(VariableManager::instance().getVarScoped("cli_test", "CliTest.Target.UID").toInt(), 999);
        const QVariantMap freshClaimResult{{"Found", true}, {"UID", 222}, {"ClaimOwner", "robot0"}};
        QMetaObject::invokeMethod(worker, "GetTrackingResponse", Qt::QueuedConnection,
                                  Q_ARG(quint64, freshClaimId), Q_ARG(QString, QStringLiteral("tracking0:robot0")),
                                  Q_ARG(QString, QStringLiteral("Claimed")), Q_ARG(QVariantMap, freshClaimResult));
        do { result = readEvent(freshClaim); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        QCOMPARE(VariableManager::instance().getVarScoped("cli_test", "CliTest.Target.UID").toInt(), 222);

        disconnect(worker, &GcodeScript::GetObjectsCorrelatedRequest,
                   window.TrackingManagerInstance, &TrackingManager::GetObjectsInAreaCorrelated);
        QSignalSpy areaQueries(worker, &GcodeScript::GetObjectsCorrelatedRequest);
        const QString areaSource = "#CliTest.Area = #GetObjectInArea(0, X_MIN=-100, X_MAX=100)";
        VariableManager::instance().updateVarScoped("cli_test", "CliTest.Area.Count", 999);
        VariableManager::instance().updateVarScoped("cli_test", "CliTest.Area.1.UID", 999);
        QLocalSocket oldArea;
        request(oldArea, runRequest(areaSource));
        const auto oldAreaAccepted = readEvent(oldArea);
        QCOMPARE(oldAreaAccepted.value("event").toString(), "accepted");
        QTRY_COMPARE(areaQueries.size(), 1);
        const quint64 oldAreaId = areaQueries.first().at(0).toULongLong();
        QLocalSocket stopArea;
        request(stopArea, {{"command", "stop"}, {"runId", oldAreaAccepted.value("runId")}});
        QCOMPARE(readEvent(stopArea).value("event").toString(), "stop-requested");
        do { result = readEvent(oldArea); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(!result.value("success").toBool());
        QLocalSocket freshArea;
        request(freshArea, runRequest(areaSource));
        QCOMPARE(readEvent(freshArea).value("event").toString(), "accepted");
        QTRY_COMPARE(areaQueries.size(), 2);
        const quint64 freshAreaId = areaQueries.last().at(0).toULongLong();
        QVERIFY(freshAreaId != oldAreaId);
        const QVariantMap oldAreaResult{{"Count", 1}, {"0.UID", 111},
            {"__Objects", QVariant::fromValue(QVector<ObjectInfo>{ObjectInfo(111, 1, QVector3D(), 1, 1, 0)})}};
        QMetaObject::invokeMethod(worker, "GetTrackingResponse", Qt::QueuedConnection,
                                  Q_ARG(quint64, oldAreaId), Q_ARG(QString, QStringLiteral("tracking0")),
                                  Q_ARG(QString, QStringLiteral("Done")), Q_ARG(QVariantMap, oldAreaResult));
        QTest::qWait(50);
        QVERIFY(worker->IsRunning());
        QCOMPARE(VariableManager::instance().getVarScoped("cli_test", "CliTest.Area.Count").toInt(), 999);
        const QVariantMap freshAreaResult{{"Count", 0}, {"__Objects", QVariant::fromValue(QVector<ObjectInfo>{})}};
        QMetaObject::invokeMethod(worker, "GetTrackingResponse", Qt::QueuedConnection,
                                  Q_ARG(quint64, freshAreaId), Q_ARG(QString, QStringLiteral("tracking0")),
                                  Q_ARG(QString, QStringLiteral("Done")), Q_ARG(QVariantMap, freshAreaResult));
        do { result = readEvent(freshArea); } while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());
        QCOMPARE(VariableManager::instance().getVarScoped("cli_test", "CliTest.Area.Count").toInt(), 0);
        QVERIFY(!VariableManager::instance().containsFullKeyScoped("cli_test", "CliTest.Area.1.UID"));
        QVERIFY(!VariableManager::instance().containsFullKeyScoped("cli_test", "CliTest.Area.__Objects"));

        // Execute the exact operator examples through the real CLI bridge and
        // editor/worker composition, not a duplicate source string.
        const QString tour = QFINDTESTDATA("../../script-example/gscript-command-tour");
        QVERIFY(!tour.isEmpty());
        for (const QString& name : {QString("00-language.gcode"), QString("01-math.gcode")}) {
            QFile file(tour + '/' + name);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QLocalSocket example;
            request(example, runRequest(QString::fromUtf8(file.readAll())));
            QCOMPARE(readEvent(example).value("event").toString(), "accepted");
            do { result = readEvent(example); } while (!result.isEmpty() && result.value("event") != "finished");
            QVERIFY2(result.value("success").toBool(), qPrintable(QJsonDocument(result).toJson()));
            QCOMPARE(hardware.count(), 0);
        }

        // Formatting alone must not block a second CLI run on the same editor.
        window.changeFontSize(2);
        QLocalSocket longRun;
        request(longRun, runRequest("M98 Pdelay(10000)"));
        const auto accepted = readEvent(longRun);
        QCOMPARE(accepted.value("event").toString(), "accepted");
        QLocalSocket duplicate;
        request(duplicate, runRequest("#CliTest.Value = 0"));
        QCOMPARE(readEvent(duplicate).value("event").toString(), "error");
        QLocalSocket stop;
        request(stop, {{"command", "stop"}, {"runId", accepted.value("runId")}});
        QCOMPARE(readEvent(stop).value("event").toString(), "stop-requested");
        do { result = readEvent(longRun); } while (!result.isEmpty() && result.value("event") != "finished");
        QCOMPARE(result.value("event").toString(), "finished");
        QVERIFY(!result.value("success").toBool());
        QTRY_VERIFY(!worker->IsRunning());

        // Losing the controlling connection stops only its own run.
        QLocalSocket lost;
        request(lost, runRequest("M98 Pdelay(10000)"));
        QCOMPARE(readEvent(lost).value("event").toString(), "accepted");
        QTRY_VERIFY(worker->IsRunning());
        lost.abort();
        QTRY_VERIFY(!worker->IsRunning());
        QTest::qWait(20);

        QLocalSocket invalid;
        request(invalid, runRequest("M98 PthisDoesNotExist()"));
        QCOMPARE(readEvent(invalid).value("event").toString(), "error");
        QCOMPARE(hardware.count(), 0);

        const QString clean = window.ui->pteGcodeArea->toPlainText();
        window.ui->pteGcodeArea->insertPlainText("; unsaved edit\n");
        const QString draft = window.ui->pteGcodeArea->toPlainText();
        QLocalSocket dirty;
        request(dirty, runRequest("#CliTest.Value = 0"));
        const auto rejected = readEvent(dirty);
        QCOMPARE(rejected.value("event").toString(), "error");
        QVERIFY(rejected.value("message").toString().contains("unsaved"));
        QCOMPARE(window.ui->pteGcodeArea->toPlainText(), draft);
        QCOMPARE(hardware.count(), 0);

        window.ui->pteGcodeArea->setPlainText(clean);
        QLocalSocket fault;
        request(fault, runRequest("M98 Passert(0, \"intentional test failure\")"));
        QCOMPARE(readEvent(fault).value("event").toString(), "accepted");
        do { result = readEvent(fault); } while (!result.isEmpty() && result.value("event") != "finished");
        QCOMPARE(result.value("event").toString(), "finished");
        QVERIFY(!result.value("success").toBool());
        QLocalSocket faultedCell;
        request(faultedCell, runRequest("#CliTest.Value = 0"));
        const auto blocked = readEvent(faultedCell);
        QCOMPARE(blocked.value("event").toString(), "error");
        QVERIFY(blocked.value("message").toString().contains("cell"));
        QCOMPARE(hardware.count(), 0);

        QLocalSocket unsafeReset;
        request(unsafeReset, {{"command", "reset-fault"}, {"project", "cli_test"}});
        const auto unsafeResetResult = readEvent(unsafeReset);
        QCOMPARE(unsafeResetResult.value("event").toString(), "error");
        QVERIFY(unsafeResetResult.value("message").toString().contains("confirm-safe"));

        QLocalSocket reset;
        request(reset, {{"command", "reset-fault"}, {"project", "cli_test"},
                        {"confirmSafe", true}});
        QCOMPARE(readEvent(reset).value("event").toString(), "fault-reset");
        QTRY_COMPARE(window.cellStateName(), QStringLiteral("Ready"));

        QLocalSocket recovered;
        request(recovered, runRequest("#CliTest.Recovered = 1"));
        QCOMPARE(readEvent(recovered).value("event").toString(), "accepted");
        do { result = readEvent(recovered); }
        while (!result.isEmpty() && result.value("event") != "finished");
        QVERIFY(result.value("success").toBool());

        FailingCliPrimitive provider;
        QString registrationError;
        QVERIFY2(PluginExtensionRegistry::instance().registerGScriptProvider(
                     "test.cli-failure", &provider, &provider, &registrationError), qPrintable(registrationError));
        const auto unregisterProvider = qScopeGuard([] {
            PluginExtensionRegistry::instance().unregisterPlugin("test.cli-failure");
        });
        for (const bool throwing : {false, true}) {
            provider.throwException = throwing;
            provider.calledOnOwnerThread = false;
            QLocalSocket pluginFailure;
            request(pluginFailure, runRequest("M98 PcliTestFailure()\n#CliTest.AfterFailure = 1"));
            QCOMPARE(readEvent(pluginFailure).value("event").toString(), "accepted");
            do { result = readEvent(pluginFailure); }
            while (!result.isEmpty() && result.value("event") != "finished");
            QCOMPARE(result.value("event").toString(), "finished");
            QVERIFY(!result.value("success").toBool());
            QVERIFY(result.value("message").toString().contains(
                throwing ? "integration provider exception" : "integration provider rejection"));
            QVERIFY(provider.calledOnOwnerThread);
            QVERIFY(!VariableManager::instance().containsFullKeyScoped("cli_test", "CliTest.AfterFailure"));
            QTRY_COMPARE(window.cellStateName(), QStringLiteral("Faulted"));
            QLocalSocket resetPluginFault;
            request(resetPluginFault, {{"command", "reset-fault"}, {"project", "cli_test"}, {"confirmSafe", true}});
            QCOMPARE(readEvent(resetPluginFault).value("event").toString(), "fault-reset");
            QTRY_COMPARE(window.cellStateName(), QStringLiteral("Ready"));
        }
        // A GetInfo refresh for an already open transport is not a reconnect.
        auto* broker = window.findChild<DeviceCommandBroker*>();
        QVERIFY(broker);
        const auto encoderInfo = [](const QString& state) {
            return QString::fromUtf8(QJsonDocument(QJsonObject{
                {"device", "encoder"}, {"id", 0}, {"state", state},
                {"com_name", "test-transport"}}).toJson(QJsonDocument::Compact));
        };
        window.GetDeviceInfo(encoderInfo("open"));
        broker->HandleDeviceUnavailable("encoder0", "test interrupted transport");
        window.GetDeviceInfo(encoderInfo("open"));
        QVERIFY(!broker->acquireManualControl("test/recovery", "encoder0"));
        window.GetDeviceInfo(encoderInfo("close"));
        window.GetDeviceInfo(encoderInfo("open"));
        QVERIFY(broker->acquireManualControl("test/recovery", "encoder0"));
        broker->releaseManualControl("test/recovery", "encoder0");
        // Simulate a transport closing while a request is in flight. Disconnect
        // the physical dispatch adapter: no serial port is used by this case.
        disconnect(broker, &DeviceCommandBroker::DispatchCommand, &window, nullptr);
        QVERIFY(broker->Submit("test/recovery", "encoder0", "M317",
                                DeviceCommandBroker::Origin::Tracking) > 0);
        QVERIFY(broker->hasActiveCommand("encoder0"));
        window.GetDeviceInfo(encoderInfo("close"));
        QCOMPARE(broker->pendingCommandCount("encoder0"), 0);
        broker->HandleDeviceResponse("encoder0", "999");
        window.GetDeviceInfo(encoderInfo("open"));
        QVERIFY(broker->acquireManualControl("test/recovery", "encoder0"));
        broker->releaseManualControl("test/recovery", "encoder0");
        projects.RobotWindows.clear();
        QVERIFY(QDir::setCurrent(originalDirectory));
    }
};
int main(int argc, char** argv)
{
    if (argc >= 3 && QByteArray(argv[1]) == "--test-mcp") {
        QCoreApplication app(argc, argv);
        return runMcpStdio(app, app.arguments().contains("--control"), app.arguments().at(2));
    }
    QApplication app(argc, argv);
    CliIntegrationTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_cli_integration.moc"
