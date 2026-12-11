#include "UiTheme.h"
#include "../common/MouseDrag.h"
#include <QtTest>
#include <QFileSystemModel>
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
#include <QPainter>
#include <QTabBar>
#include <stdexcept>
#include "RobotWindow.h"
#include "MainWindow.h"
#include "PluginManagerWidget.h"
#include "PluginSettingsPage.h"
#include "ActivityPanel.h"
#include <QTreeWidget>
#include "SettingsManager.h"
#include <QInputDialog>
#include <QMenu>
#include <QStandardPaths>
#include <QToolButton>
#include "ImageViewer.h"
#include "HomographyImageView.h"
#include "PointToolController.h"
#include "UpdateNotice.h"
#include "YoloTrainingKit.h"
#include "YoloDatasetDialog.h"
#include <QScrollBar>
#include <QSlider>
#include "ProjectManager.h"
#include "GScriptCliBridge.h"
#include "CliProtocol.h"
#include "McpStdio.h"
#include "ui_RobotWindow.h"
#include "VisionPage.h"
#include "ui_VisionPage.h"
#include "ProgramCodePage.h"
#include "ui_ProgramCodePage.h"
#include "EncoderPage.h"
#include "ui_EncoderPage.h"
#include "ConveyorPage.h"
#include "ui_ConveyorPage.h"
#include "RobotPage.h"
#include "ui_RobotPage.h"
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
        project->m_robotPage->ui->cbSelectedRobot->setCurrentIndex(id);
        const QString device = QString("robot%1").arg(id);
        emit project->ChangeDeviceState(device, true, QString("127.0.0.1:%1").arg(controller.serverPort()), 115200);
        QTRY_VERIFY(controller.hasPendingConnections());
        peer = controller.nextPendingConnection();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("Position"));
        peer->write("0,0,-300\n");
        QTRY_COMPARE(project->m_robotPage->ui->leZ->text().toDouble(), -300.0);
    };
    QTcpSocket *peerA = nullptr, *peerB = nullptr;
    connectRobot(a, 0, controllerA, peerA);
    connectRobot(b, 1, controllerB, peerB);
    QVERIFY(!QTest::currentTestFailed());
    b->m_robotPage->ui->cbSelectedRobot->setCurrentIndex(0); // Inspect a different device from B's saved target.
    b->m_programCodePage->ui->cbProgramThreadID->setCurrentIndex(0);
    auto* runA = a->m_programCodePage->ui->pbExecuteGcodes;
    auto* runB = b->m_programCodePage->ui->pbExecuteGcodes;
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
    void activityHistoryIsCompactAndBounded()
    {
        ActivityPanel panel(new QWidget);
        panel.resize(700, 400);
        panel.show();
        auto* toggle = panel.findChild<QToolButton*>("activityToggle");
        auto* summary = panel.findChild<QToolButton*>("activitySummary");
        auto* link = panel.findChild<QToolButton*>("activityAction");
        auto* history = panel.findChild<QWidget*>("activityHistory");
        auto* list = panel.findChild<QTreeWidget*>("activityEvents");
        QVERIFY(toggle && summary && link && history && list);
        panel.setProject("projectA");
        ActivityEntry fault{"Connection lost", "projectA", "robot0"};
        fault.error = true;
        emit ActivityLog::instance().recorded(fault);
        emit ActivityLog::instance().recorded(fault);
        emit ActivityLog::instance().recorded({"Camera ready"});
        QCOMPARE(list->topLevelItemCount(), 2);
        QVERIFY(summary->text().contains("Connection lost ×2"));
        QVERIFY(history->isHidden());
        QSignalSpy opened(&panel, &ActivityPanel::navigate);
        link->click();
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened.first().first().value<ActivityEntry>().device, QString("robot0"));
        emit ActivityLog::instance().resolved("projectA", "robot0", -1);
        QVERIFY(summary->text().contains("Camera ready"));
        summary->click();
        QVERIFY(history->isVisible());
        for (int i = 0; i < 502; ++i)
            emit ActivityLog::instance().recorded({QString::number(i)});
        QCOMPARE(list->topLevelItemCount(), 500);
        QCOMPARE(list->topLevelItem(0)->text(2), QString("2"));
        toggle->click();
        QVERIFY(history->isHidden());
    }

    void activityOpensTheFailedRuntimeLine()
    {
        RobotWindow project(nullptr, "activity_runtime_test");
        closeTestNetworkListeners(project);
        ActivityPanel panel(new QWidget);
        panel.setProject(project.ProjectName);
        auto* link = panel.findChild<QToolButton*>("activityAction");
        QVERIFY(link);
        QString navigationError;
        connect(&panel, &ActivityPanel::navigate, &project, [&](const ActivityEntry& event) {
            navigationError = project.openActivityTarget(event);
        });
        const QString source = "#Test.Value = 1\n#Test.Value = 2\nassert(0, \"Activity test\")";
        project.m_programCodePage->ui->pteGcodeArea->setPlainText(source);
        QString failure;
        QVERIFY2(project.startGScript(0, source, &failure, true), qPrintable(failure));
        QTRY_COMPARE_WITH_TIMEOUT(link->text(), QString("Go to line 3"), 5000);
        link->click();
        QVERIFY2(navigationError.isEmpty(), qPrintable(navigationError));
        QCOMPARE(project.m_programCodePage->ui->pteGcodeArea->textCursor().blockNumber(), 2);
        QCOMPARE(project.m_programCodePage->ui->pteGcodeArea->textCursor().block().text(), source.section('\n', 2, 2));
    }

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

        QSignalSpy preferenceSaves(&settings, &SettingsManager::settingsSaved);
        bool verifyCloseSaves = false;
        const auto verifyAfterDestruction = qScopeGuard([&] {
            if (verifyCloseSaves)
                QCOMPARE(preferenceSaves.count(), 1);
        });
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
            // Settings > Plugins shows the plugins of the selected project, and
            // the Modules tabs no longer carry a plugin manager.
            auto* plugins = window.findChild<PluginSettingsPage*>("tabPlugins");
            auto* categories = window.findChild<QTabWidget*>("twSettingsCategories");
            QVERIFY(plugins && categories);
            QCOMPARE(categories->tabText(categories->indexOf(plugins)), QString("Plugins"));
            tabs->setCurrentIndex(names().indexOf("A"));
            QPointer<PluginManagerWidget> shownForA = plugins->managerWidget();
            QVERIFY(shownForA);
            tabs->setCurrentIndex(names().indexOf("B"));
            QVERIFY(plugins->managerWidget());
            QVERIFY(shownForA.isNull()); // Each project has its own plugin manager.
            for (auto* project : window.SoftwareProjectManager->RobotWindows) {
                auto* modules = project->findChild<QTabWidget*>("twModule");
                QVERIFY(modules);
                for (int i = 0; i < modules->count(); ++i)
                    QVERIFY(modules->tabText(i) != "Plugins");
            }
            // The Setting button on the left bar opens the settings page.
            auto* settingButton = window.findChild<QToolButton*>("tbSetting");
            auto* settingPage = window.findChild<QWidget*>("pSetting");
            auto* projectButton = window.findChild<QToolButton*>("tbProject");
            QVERIFY(settingButton && settingPage && projectButton);
            QVERIFY(settingButton->isVisible());
            QVERIFY(!settingPage->isVisible());
            settingButton->click();
            QTRY_VERIFY(settingPage->isVisible());
            categories->setCurrentWidget(plugins);
            QVERIFY(plugins->managerWidget()->isVisible());
            // Only settings the application reads are offered: the theme and
            // the update check on General, and the plugins.
            QStringList categoryNames;
            for (int i = 0; i < categories->count(); ++i)
                categoryNames << categories->tabText(i);
            QCOMPARE(categoryNames, (QStringList{"General", "Plugins"}));
            auto* general = categories->widget(0);
            auto* theme = general->findChild<QComboBox*>("cbSettingsTheme");
            auto* updates = general->findChild<QCheckBox*>("chkSettingsCheckUpdates");
            auto* saveSettings = window.findChild<QPushButton*>("pbSaveSetting");
            QVERIFY(theme && updates && saveSettings);
            QCOMPARE(general->findChildren<QComboBox*>().size(), 1);
            QCOMPARE(general->findChildren<QCheckBox*>().size(), 1);
            QVERIFY(general->findChildren<QAbstractSpinBox*>().isEmpty());
            QVERIFY(general->findChildren<QLineEdit*>().isEmpty());
            QCOMPARE(theme->currentText(), QString("Dark"));
            QVERIFY(!updates->isChecked());
            categories->setCurrentWidget(general);
            theme->setCurrentText("Light");
            updates->setChecked(true);
            saveSettings->click();
            QCOMPARE(settings.getGeneralSettings().theme, QString("Light"));
            QVERIFY(settings.getGeneralSettings().checkUpdates);
            {
                QSettings stored(vars.getSettings()->fileName(), QSettings::IniFormat);
                QCOMPARE(stored.value("General/theme").toString(), QString("Light"));
                QVERIFY(stored.value("General/checkUpdates").toBool());
            }
            // Turn the update check off again before its first run starts.
            theme->setCurrentText("Dark");
            updates->setChecked(false);
            saveSettings->click();
            QCOMPARE(settings.getGeneralSettings().theme, QString("Dark"));
            QVERIFY(!settings.getGeneralSettings().checkUpdates);
            projectButton->click();
            QTRY_VERIFY(current()->isVisible());
            // A background worker failure must open its own project and source file.
            auto* b = window.SoftwareProjectManager->GetProject("project1");
            auto* history = window.findChild<QWidget*>("activityHistory");
            auto* scope = window.findChild<QComboBox*>("activityScope");
            auto* link = window.findChild<QToolButton*>("activityAction");
            QVERIFY(b && history && scope && link);
            scope->setCurrentIndex(1);
            b->m_programCodePage->ui->cbProgramThreadID->setCurrentIndex(0);
            GScriptDiagnostic diagnostic;
            diagnostic.severity = GScriptDiagnostic::Error;
            diagnostic.line = 1;
            diagnostic.message = "Worker input rejected";
            emit b->GcodeScripts.at(1)->DiagnosticsReady({diagnostic});
            QTRY_COMPARE(link->text(), QString("Go to line 1"));
            QVERIFY(history->isHidden());
            link->click();
            QCOMPARE(current(), b);
            QCOMPARE(b->m_programCodePage->ui->cbProgramThreadID->currentIndex(), 1);
            QCOMPARE(b->m_programCodePage->ui->pteGcodeArea->textCursor().blockNumber(), 0);
            QVERIFY(b->m_programCodePage->ui->pteGcodeArea->isVisibleTo(b));
            QVERIFY(b->m_programCodePage->ui->pteGcodeArea->toPlainText().contains("SecondWorker"));
            auto* a = window.SoftwareProjectManager->GetProject("project0");
            QVERIFY(a);
            a->GetDeviceInfo(R"({"device":"robot","id":0,"state":"open","com_name":"test"})");
            a->GetDeviceInfo(R"({"device":"robot","id":0,"state":"close","gcode":"disconnect","connection_error":"Cable unplugged"})");
            QTRY_COMPARE(link->text(), QString("Open device"));
            link->click();
            QCOMPARE(current(), a);
            auto* pills = a->findChild<QTabBar*>("devicePills");
            QVERIFY(pills && pills->isVisible());
            QCOMPARE(pills->tabData(pills->currentIndex()).toString(), QString("robot0"));
            scope->setCurrentIndex(0);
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
            preferenceSaves.clear();
            QVERIFY(window.close());
            verifyCloseSaves = true;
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
        // The backup holds only the preferences the application reads.
        auto backupKeys = backupFile.allKeys();
        backupKeys.sort();
        QCOMPARE(backupKeys, (QStringList{"General/checkUpdates", "General/theme"}));
        // Keys of the removed settings tabs are ignored on restore.
        const auto removedOnly = QDir(testDir).filePath("removed-tabs.ini");
        {
            QSettings removed(removedOnly, QSettings::IniFormat);
            removed.setValue("Authority/adminPassword", "secret");
            removed.setValue("Device/defaultBaudrate", 9600);
        }
        QVERIFY(!settings.restoreSettings(removedOnly, &error));
        QVERIFY(live.open(QIODevice::ReadOnly));
        QCOMPARE(live.readAll(), before);
        live.close();
        const auto legacy = QDir(testDir).filePath("legacy.json");
        QSettings legacyFile(legacy, QSettings::IniFormat);
        legacyFile.setValue("General/theme", "Light");
        legacyFile.setValue("General/checkUpdates", true);
        legacyFile.setValue("project1.Cell.Vision.detect0.camera0.MappingValid", false);
        legacyFile.sync();
        // Both restores run before the event loop, so the update check that
        // the first one turns on never starts.
        QVERIFY2(settings.restoreSettings(legacy, &error), qPrintable(error));
        QCOMPARE(settings.getGeneralSettings().theme, QString("Light"));
        QVERIFY(settings.getGeneralSettings().checkUpdates);
        QVERIFY2(settings.restoreSettings(backup, &error), qPrintable(error));
        QCOMPARE(settings.getGeneralSettings().theme, preferences.theme);
        QVERIFY(!settings.getGeneralSettings().checkUpdates);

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

    void externalDetectorFromProjectFolder_data()
    {
        QTest::addColumn<QString>("script");
        QTest::addColumn<QString>("python");
        QTest::addColumn<int>("expectedCount");
        auto python = QStandardPaths::findExecutable("python3");
        if (python.isEmpty())
            python = QStandardPaths::findExecutable("python");
        QTest::newRow("empty result") << QString("receive_image_json.py") << python << 0;
        const auto cvPython = qEnvironmentVariable("DELTAX_TEST_OPENCV_PYTHON");
        if (!cvPython.isEmpty())
            QTest::newRow("OpenCV parts") << QString("opencv_detect.py") << cvPython << 2;
    }

    void externalDetectorFromProjectFolder()
    {
        QFETCH(QString, script);
        QFETCH(QString, python);
        QFETCH(int, expectedCount);
        if (python.isEmpty())
            QSKIP("Python 3 is required to launch a detector");
        const auto sdk = QFINDTESTDATA("../../script-example/deltax_vision.py");
        QVERIFY(!sdk.isEmpty());
        const auto previousDir = QDir::currentPath();
        const auto restoreDir = qScopeGuard([previousDir] { QDir::setCurrent(previousDir); });
        auto scripts = QFileInfo(sdk).absoluteDir();
        QVERIFY(QDir::setCurrent(scripts.absoluteFilePath("..")));
        QTemporaryDir projectDir;
        const auto entry = projectDir.filePath("my detector.py");
        QVERIFY(QFile::copy(scripts.filePath(script), entry));
        QTextEdit log;
        teSoftwareLog = &log;
        const auto cleanup = qScopeGuard([] { teSoftwareLog = nullptr; });
        const auto project = "external_test_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        VariableManager::instance().updateVarScoped(project, "detect0.DetectAlgorithm", "External Script");
        RobotWindow window(nullptr, project);
        const auto closeListeners = qScopeGuard([&] { closeTestNetworkListeners(window); });
        QCOMPARE(window.m_visionPage->ui->cbDetectingAlgorithm->currentText(), QStringLiteral("External Script"));
        auto* panel = window.m_visionPage->ui->fExternalScriptPanel;
        auto* interpreter = panel->findChild<QLineEdit*>("externalDetectorPython");
        QVERIFY(interpreter && interpreter->isVisibleTo(panel));
        QVERIFY(window.m_visionPage->ui->cbImageSource->isHidden());
        interpreter->setText(python);
        window.m_visionPage->ui->lePythonUrl->setText(entry);
        window.m_visionPage->ui->pbRunExternalScript->click();
        QTRY_VERIFY_WITH_TIMEOUT(VariableManager::instance().getVarScoped(
            project, "ExternalVision.Connected").toBool(), 10000);
        auto* pipeline = window.findChild<ImagePipelineController*>();
        QVERIFY(pipeline);
        pipeline->setInputEpoch(42);
        pipeline->configureWarpCrop(false, false);
        pipeline->configureAutoResize(false);
        QSignalSpy views(pipeline, &ImagePipelineController::detectorViewReady);
        VisionFrame frame;
        frame.inputEpoch = 42;
        frame.frameId = 123;
        frame.trackingId = -1;
        frame.image = cv::Mat::zeros(100, 160, CV_8UC3);
        frame.image(cv::Rect(8, 20, 30, 12)).setTo(cv::Scalar::all(255));
        frame.image(cv::Rect(80, 40, 15, 24)).setTo(cv::Scalar::all(255));
        pipeline->inputFrame(frame);
        QTRY_COMPARE_WITH_TIMEOUT(views.size(), 1, 10000);
        const auto detected = views.first().first().value<DetectorViewFrame>().detections;
        QCOMPARE(detected.frameId, frame.frameId);
        QCOMPARE(detected.objects.size(), expectedCount);
        for (const auto& part : detected.objects) {
            QVERIFY(!part.angleKnown);
            QCOMPARE(part.type, 1);
            const bool left = part.center.x() < 50;
            QCOMPARE(part.width, left ? 12. : 24.);
            QCOMPARE(part.height, left ? 30. : 15.);
        }
        QCOMPARE(window.m_visionPage->ui->lbMatSize->text(), QStringLiteral("160 × 100"));
        pipeline->inputCropArea({4, 15, 50, 32});
        pipeline->configureWarpCrop(false, true);
        ++frame.frameId;
        pipeline->inputFrame(frame);
        QTRY_COMPARE_WITH_TIMEOUT(views.size(), 2, 10000);
        const auto cropped = views.last().first().value<DetectorViewFrame>();
        QCOMPARE(cropped.image.size(), QSize(50, 32));
        QCOMPARE(cropped.detections.objects.size(), expectedCount ? 1 : 0);
        QCOMPARE(window.m_visionPage->ui->lbMatSize->text(), QStringLiteral("50 × 32"));
        window.m_visionPage->ui->pbRunExternalScript->click();
        QTRY_VERIFY(window.m_visionPage->ui->pbRunExternalScript->isEnabled());
        QTRY_VERIFY(!VariableManager::instance().getVarScoped(project, "ExternalVision.Connected").toBool());
    }

    void yoloRestoresPerJobModelAndDoesNotFallBack()
    {
        QTextEdit log;
        teSoftwareLog = &log;
        const auto cleanup = qScopeGuard([] { teSoftwareLog = nullptr; });
        const auto project = "yolo_test_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        auto& vars = VariableManager::instance();
        vars.updateVarScoped(project, "detect0.DetectAlgorithm", "YOLO");
        vars.updateVarScoped(project, "detect0.YOLO.Model", "/missing/test model.pt");
        vars.updateVarScoped(project, "detect0.YOLO.ConfidencePercent", 67);
        RobotWindow window(nullptr, project);
        const auto closeListeners = qScopeGuard([&] { closeTestNetworkListeners(window); });
        QCOMPARE(window.m_visionPage->ui->cbDetectingAlgorithm->currentText(), QString("YOLO"));
        auto* load = window.findChild<QPushButton*>("loadYoloModel");
        auto* status = window.findChild<QLabel*>("yoloStatus");
        QVERIFY(load && status);
        auto* confidence = window.findChild<QSlider*>("yoloConfidenceSlider");
        auto* percent = window.findChild<QSpinBox*>("yoloConfidencePercent");
        QVERIFY(confidence && percent);
        QCOMPARE(confidence->value(), 67);
        QCOMPARE(percent->value(), 67);
        percent->setValue(0);
        QCOMPARE(confidence->value(), 0);
        QCOMPARE(vars.getVarScoped(project, "detect0.YOLO.ConfidencePercent").toInt(), 0);
        confidence->setValue(93);
        QCOMPARE(percent->value(), 93);
        QCOMPARE(vars.getVarScoped(project, "detect0.YOLO.ConfidencePercent").toInt(), 93);
        QCOMPARE(load->text(), QString("test model.pt"));
        QVERIFY(status->text().contains("unavailable"));
        QVERIFY(window.m_visionPage->ui->fExternalScriptPanel->isHidden());
        auto* manager = window.ConnectionManager;
        QTcpSocket other;
        other.connectToHost(QHostAddress::LocalHost, manager->Server->serverPort());
        QTRY_VERIFY(other.canReadLine());
        other.readLine();
        other.write("ExternalVision DXV2\n");
        QTRY_COMPARE(other.state(), QAbstractSocket::UnconnectedState);
        QVERIFY(!vars.getVarScoped(project, "ExternalVision.Connected").toBool());
        window.m_visionPage->ui->cbDetectingAlgorithm->setCurrentText("External Script");
        QVERIFY(!window.m_visionPage->ui->fExternalScriptPanel->isHidden());
        other.connectToHost(QHostAddress::LocalHost, manager->Server->serverPort());
        QTRY_VERIFY(other.canReadLine());
        other.readAll();
        other.write("ExternalVision DXV2\n");
        QTRY_VERIFY(vars.getVarScoped(project, "ExternalVision.Connected").toBool());
        window.m_visionPage->ui->cbDetectingAlgorithm->setCurrentText("YOLO");
        QTRY_COMPARE(other.state(), QAbstractSocket::UnconnectedState);
        QCOMPARE(load->text(), QString("test model.pt"));
    }

    void addCameraSelectsVisionSource_data()
    {
        QTest::addColumn<bool>("existingCamera");
        QTest::addColumn<QString>("source");
        QTest::addColumn<QString>("expected");
        QTest::newRow("first camera") << false << QString() << QString("camera0");
        QTest::newRow("existing camera source") << true << QString("camera0") << QString("camera0");
        QTest::newRow("media source") << false << QString("media") << QString("media");
        QTest::newRow("later camera with empty source") << true << QString() << QString();
    }

    void addCameraSelectsVisionSource()
    {
        QFETCH(bool, existingCamera);
        QFETCH(QString, source);
        QFETCH(QString, expected);
        QTextEdit log;
        teSoftwareLog = &log;
        const auto cleanup = qScopeGuard([] { teSoftwareLog = nullptr; });
        const auto project = "first_camera_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        auto& vars = VariableManager::instance();
        if (existingCamera)
            CellScene::rememberCamera(project, "webcam:fixture", "Fixture");
        vars.updateVarScoped(project, "detect0.CameraSourceId", source);
        RobotWindow window(nullptr, project);
        closeTestNetworkListeners(window);
        auto* add = window.findChild<QToolButton*>("addDevicePill");
        auto* selector = window.findChild<QComboBox*>("detectorCamera");
        QVERIFY(add && add->menu() && selector);
        QCOMPARE(selector->currentData().toString(), source);
        const auto actions = add->menu()->actions();
        const auto item = std::find_if(actions.begin(), actions.end(), [](QAction* action) {
            return action->text() == QStringLiteral("Phone camera");
        });
        QVERIFY(item != actions.end());
        (*item)->trigger();
        QCOMPARE(CellScene::cameras(project, {}).size(), existingCamera ? 2 : 1);
        QCOMPARE(selector->currentData().toString(), expected);
        QCOMPARE(vars.getVarScoped(project, "detect0.CameraSourceId").toString(), expected);
        QVERIFY(!window.CameraTimer.isActive());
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
        window.resize(1200, 800);
        window.show();
        auto* manual = window.findChild<QWidget*>("robotControlPage");
        QVERIFY(manual);
        QTRY_VERIFY(manual->isVisible());
        auto* start = window.findChild<QWidget*>("programStartPage");
        QVERIFY(start && start->isVisible());
        auto* create = start->findChild<QPushButton*>("programStartNew");
        QVERIFY(create && create->text() == "New program");
        QCOMPARE(create->property("controlRole").toString(), QString("primary"));
        create->click();
        auto* editorNew = window.findChild<QPushButton*>("programNew");
        QVERIFY(editorNew && editorNew->isVisible());
        QCOMPARE(editorNew->text(), create->text());
        QCOMPARE(editorNew->property("controlRole").toString(), QString("primary"));
        window.resize(1550, 900);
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
            if (id == "conveyor0") QVERIFY(window.m_conveyorPage->ui->pbConveyorConnect->isVisible());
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
        auto& robotPageUi = *window.m_robotPage->ui;
        auto& conveyorUi = *window.m_conveyorPage->ui;
        auto& encoderUi = *window.m_encoderPage->ui;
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
                    const QList<QWidget*> headers{robotPageUi.frame_12, conveyorUi.frame_38, encoderUi.frame_40,
                                                   window.findChild<QWidget*>("frame_45"),
                                                   window.findChild<QWidget*>("frame_49")};
                    const auto* header = headers.at(typeIndex);
                    if (header->isVisible()) {
                        QVERIFY2(header->height() <= 44, qPrintable(label + " connection header is too tall"));
                    }
                }
                if (id == "encoder0") {
                    QVERIFY(encoderUi.lbEncoderCOMname->text().contains("57600"));
                    QVERIFY(encoderUi.lbEncoderCOMname->toolTip().contains("/dev/cu.fixture-encoder"));
                }
                if (id == "slider0") {
                    const auto* sliderPort = window.findChild<QLabel*>("lbSliderCOMName");
                    QVERIFY(sliderPort->text().contains("127.0.0.1:9900"));
                    QVERIFY(!sliderPort->text().contains("baud"));
                }
                if (id == "robot0") {
                    for (int n = 0; n < robotTabs->count(); ++n) {
                        robotTabs->setCurrentIndex(n);
                        check(label + " " + robotTabs->tabText(n));
                    }
                } else if (id == "conveyor0" || id == "encoder0") {
                    auto* types = id == "conveyor0" ? conveyorUi.cbConveyorType : encoderUi.cbEncoderType;
                    for (int n = 0; n < types->count(); ++n) {
                        types->setCurrentIndex(n);
                        const auto type = label + " " + types->currentText();
                        if (id == "conveyor0" && conveyorUi.cbConveyorMode->isVisible()) {
                            for (int mode = 0; mode < conveyorUi.cbConveyorMode->count(); ++mode) {
                                conveyorUi.cbConveyorMode->setCurrentIndex(mode);
                                check(type + " " + conveyorUi.cbConveyorMode->currentText());
                            }
                        } else check(type);
                    }
                } else check(label);
            }
        }
        issues.removeDuplicates();
        QVERIFY2(issues.isEmpty(), qPrintable(issues.join("\n")));
    }

    void perspectiveAppliesWithoutPreview_data()
    {
        QTest::addColumn<bool>("detectBoard");
        QTest::newRow("manual corners") << false;
        QTest::newRow("detected chessboard") << true;
    }

    void perspectiveAppliesWithoutPreview()
    {
        QFETCH(bool, detectBoard);
        QTemporaryDir dir;
        QImage frame(400, 300, QImage::Format_RGB32);
        frame.fill(Qt::white);
        {
            QPainter painter(&frame);
            for (int row = 0; row < 7; ++row)
                for (int col = 0; col < 10; ++col)
                    if ((row + col) % 2 == 0)
                        painter.fillRect(60 + 24 * col, 50 + 24 * row, 24, 24, Qt::black);
        }
        const QString path = dir.filePath("board.png");
        QVERIFY(frame.save(path));
        QTextEdit log;
        teSoftwareLog = &log;
        const auto cleanup = qScopeGuard([] { teSoftwareLog = nullptr; });
        RobotWindow window(nullptr, "perspective_" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        closeTestNetworkListeners(window);
        window.automationOperation("set_vision_source", {{"source", "media"}});
        auto* pipeline = window.findChild<ImagePipelineController*>();
        QVERIFY(window.automationOperation("open_vision_media", {{"path", path}}).value("preview").toBool());
        QTRY_VERIFY(!pipeline->perspectiveFrame().image.empty());
        QTimer::singleShot(0, &window, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            const auto closeOnFailure = qScopeGuard([dialog] { if (dialog->isVisible()) dialog->reject(); });
            auto* apply = dialog->findChild<QPushButton*>("perspectiveApply");
            auto* image = dialog->findChild<HomographyImageView*>("perspectiveOriginal");
            auto* tabs = dialog->findChild<QTabWidget*>();
            QVERIFY(apply && image && tabs && image->hasFrame());
            QVERIFY(!apply->isEnabled());
            if (detectBoard) {
                dialog->findChild<QPushButton*>("perspectiveFindChessboard")->click();
                QTRY_VERIFY_WITH_TIMEOUT(apply->isEnabled(), 10000);
            } else {
                const QPointF points[] = {{60,50},{276,50},{276,194},{60,194}};
                for (int i = 0; i < 4; ++i) {
                    QVERIFY(!apply->isEnabled());
                    image->setReference(i, points[i]);
                    image->referencePicked(i, points[i]);
                }
                QVERIFY(apply->isEnabled());
                dialog->findChild<QDoubleSpinBox*>()->setValue(1.5);
            }
            QCOMPARE(tabs->currentIndex(), 0);
            QVERIFY(!tabs->isTabEnabled(1));
            apply->click();
            QCOMPARE(dialog->result(), int(QDialog::Accepted));
        });
        window.m_visionPage->ui->pbWarpTool->click();
        QVERIFY(pipeline->warpEnabled());
        auto& vars = VariableManager::instance();
        const QString key = "Cell.Vision.detect0.media.Perspective.";
        QCOMPARE(vars.getVarScoped(window.ProjectName, key + "Corners").value<QPolygonF>().size(), 4);
        QCOMPARE(vars.getVarScoped(window.ProjectName, key + "Aspect").toDouble(), detectBoard ? 8. / 5. : 1.5);
    }

    void pointToolFollowsCloudMappingUpdates()
    {
        // Every connection must exist: Qt only warns when a connect names a slot as a signal.
        // QTest::failOnWarning needs Qt 6.3, so the warnings are recorded here.
        static QStringList warnings;
        static QtMessageHandler previous = nullptr;
        warnings.clear();
        previous = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& context,
                                             const QString& message) {
            if (type == QtWarningMsg)
                warnings << message;
            if (previous)
                previous(type, context, message);
        });
        const auto restoreHandler = qScopeGuard([] { qInstallMessageHandler(previous); });
        PointToolController tool;
        auto* mapper = tool.getCloudPointController()->getMapper();
        QVERIFY(mapper);
        QVERIFY(!tool.cloudMappingEnabled());
        for (const QPointF point : {QPointF(0, 0), QPointF(100, 0), QPointF(100, 100),
                                    QPointF(0, 100), QPointF(50, 50)})
            mapper->addCalibrationPoint(QVector3D(point.x(), point.y(), 0),
                                        QVector3D(point.x(), point.y(), 0));
        QVERIFY(!tool.cloudMappingEnabled()); // Not validated yet.
        mapper->setDefaultInterpolationMethod(CloudPointMapper::LINEAR);
        QVERIFY(mapper->validateMapping(0.2f).isValid);
        QVERIFY(tool.cloudMappingEnabled());
        mapper->clearMapping();
        QVERIFY(!tool.cloudMappingEnabled());
        for (const QString& warning : warnings)
            QVERIFY2(!warning.contains(QStringLiteral("signal not found")), qPrintable(warning));
    }

    void geometryToolsReadAndWriteTheirPage()
    {
        RobotWindow window(nullptr, "geometry_page_" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        closeTestNetworkListeners(window);
        const auto field = [&window](const char* name) {
            auto* edit = window.findChild<QLineEdit*>(name);
            if (!edit) qWarning("missing %s", name);
            return edit;
        };
        const QList<QPair<const char*, QString>> inputs{
            {"leVectorPoint1X", "1"}, {"leVectorPoint1Y", "2"}, {"leVectorPoint1Z", "3"},
            {"leVectorPoint2X", "4"}, {"leVectorPoint2Y", "6"}, {"leVectorPoint2Z", "3"},
            {"leVectorValue", "10"}};
        for (const auto& [name, value] : inputs)
        {
            QVERIFY2(field(name), name);
            field(name)->setText(value);
        }
        auto* calculate = window.findChild<QPushButton*>("pbCalVector");
        QVERIFY(calculate);
        calculate->click();
        // (3, 4, 0) scaled to a length of 10.
        QCOMPARE(field("leVectorX")->text().toDouble(), 6.0);
        QCOMPARE(field("leVectorY")->text().toDouble(), 8.0);
        QCOMPARE(field("leVectorZ")->text().toDouble(), 0.0);
        QVERIFY(window.findChild<QPushButton*>("pbAddVector")->isEnabled());

        // Two references solve a similarity; Save is enabled only after that.
        const QList<QPair<const char*, QString>> references{
            {"leMappingSourcePoint1X", "0"}, {"leMappingSourcePoint1Y", "0"},
            {"leMappingSourcePoint2X", "10"}, {"leMappingSourcePoint2Y", "0"},
            {"leMappingDestinationPoint1X", "100"}, {"leMappingDestinationPoint1Y", "50"},
            {"leMappingDestinationPoint2X", "120"}, {"leMappingDestinationPoint2Y", "50"}};
        for (const auto& [name, value] : references)
        {
            QVERIFY2(field(name), name);
            field(name)->setText(value);
        }
        auto* save = window.findChild<QPushButton*>("pbAddMappingMatrix");
        save->setEnabled(false);
        window.findChild<QPushButton*>("pbCalculateMappingMatrixTool")->click();
        QVERIFY(save->isEnabled());
    }

    void sliderAndExternalDeviceFieldsSendCommands()
    {
        // No device is connected: the commands only reach the signal spy.
        RobotWindow window(nullptr, "device_pages_" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        closeTestNetworkListeners(window);
        QSignalSpy sent(&window, &RobotWindow::Send);
        const auto field = [&window](const char* name) { return window.findChild<QLineEdit*>(name); };
        const auto button = [&window](const char* name) { return window.findChild<QPushButton*>(name); };
        QVERIFY(field("leSlidingSpeed") && field("leSlidingPosition") && field("leTransmitToMCU"));
        QVERIFY(button("pbSlidingHome") && button("pbSlidingDisable"));
        QCOMPARE(field("leSlidingSpeed")->parentWidget()->window(), &window);

        field("leSlidingSpeed")->setText("40");
        QTest::keyClick(field("leSlidingSpeed"), Qt::Key_Return);
        field("leSlidingPosition")->setText("125.5");
        QTest::keyClick(field("leSlidingPosition"), Qt::Key_Return);
        button("pbSlidingHome")->click();
        button("pbSlidingDisable")->click();
        field("leTransmitToMCU")->setText("LED ON");
        QTest::keyClick(field("leTransmitToMCU"), Qt::Key_Return);

        const QList<QPair<int, QString>> expected{{DeviceManager::SLIDER, "M321 40"},
                                                  {DeviceManager::SLIDER, "M322 125.5"},
                                                  {DeviceManager::SLIDER, "M320"},
                                                  {DeviceManager::SLIDER, "M323"},
                                                  {DeviceManager::DEVICE, "LED ON"}};
        QCOMPARE(sent.size(), expected.size());
        for (int i = 0; i < expected.size(); ++i)
        {
            QCOMPARE(sent.at(i).at(0).toInt(), expected[i].first);
            QCOMPARE(sent.at(i).at(1).toString(), expected[i].second);
        }
        QVERIFY(field("leTransmitToMCU")->text().isEmpty());
    }

    void visionImageToolsUpdateTheirPage()
    {
        RobotWindow window(nullptr, "vision_page_" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        closeTestNetworkListeners(window);
        Ui::VisionPage* vision = window.m_visionPage->ui.get();
        QCOMPARE(vision->gvImageViewer->window(), &window);

        // A rectangle drawn on the image becomes the size filter of the detector.
        QSignalSpy filter(&window, &RobotWindow::GotOjectFilterInfo);
        vision->leMinLRec->setText("0.5");
        vision->leMaxLRec->setText("2");
        emit vision->gvImageViewer->changedRect(QRectF(0, 0, 40, 20));
        QCOMPARE(filter.size(), 1);
        QCOMPARE(vision->leWRec->text(), QString("40"));
        QCOMPARE(vision->leLRec->text(), QString("20"));

        // The image size and zoom follow the viewer.
        QPixmap image(320, 240);
        image.fill(Qt::gray);
        vision->gvImageViewer->SetImage(image);
        vision->lbMatSize->setText("stale");
        emit vision->gvImageViewer->zoomChanged();
        QCOMPARE(vision->lbMatSize->text(), QStringLiteral("320 × 240"));
        vision->lbMatSize->setText("stale");
        emit vision->gvImageViewer->imageAvailabilityChanged(true);
        QCOMPARE(vision->lbMatSize->text(), QStringLiteral("320 × 240"));
    }

    void encoderPageFollowsTypeAndReadings()
    {
        // No device is connected: type changes and readings stay in the window.
        RobotWindow window(nullptr, "encoder_page_" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        closeTestNetworkListeners(window);
        Ui::EncoderPage* encoder = window.m_encoderPage->ui.get();
        if (encoder->cbSelectedEncoder->findText("encoder0") < 0)
            encoder->cbSelectedEncoder->addItem("encoder0");
        encoder->cbSelectedEncoder->setCurrentText("encoder0");
        encoder->cbLinkToConveyorX->setChecked(false);

        encoder->cbEncoderType->setCurrentText("Virtual Encoder");
        QVERIFY(!encoder->pbSetEncoderVelocity->isHidden());
        QVERIFY(encoder->pbConnectEncoder->isHidden());
        encoder->cbEncoderType->setCurrentText("X Encoder");
        QVERIFY(encoder->pbSetEncoderVelocity->isHidden());
        QVERIFY(!encoder->pbConnectEncoder->isHidden());

        encoder->leEncoderVelocity->setText("unchanged");
        window.OnEncoderPositionReceived(0, 10.0f);
        QTest::qWait(100);
        window.OnEncoderPositionReceived(0, 30.0f);
        QVERIFY2(encoder->leEncoderVelocity->text().toDouble() > 0, qPrintable(encoder->leEncoderVelocity->text()));
    }

    void programExplorerAndTerminalUseTheirPage()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("programs/pick"));
        RobotWindow window(nullptr, "program_page_" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        closeTestNetworkListeners(window);
        Ui::ProgramCodePage* program = window.m_programCodePage->ui.get();
        auto* model = qobject_cast<QFileSystemModel*>(program->tvGcodeExplorer->model());
        QVERIFY(model);
        const auto shown = [&] { return QDir::cleanPath(model->filePath(program->tvGcodeExplorer->rootIndex())); };

        window.m_programCodePage->showFolder(dir.filePath("programs/pick"));
        program->tbBackGcodeFolder->click();
        QCOMPARE(shown(), QDir::cleanPath(dir.filePath("programs")));
        QCOMPARE(QDir::cleanPath(program->leGcodeExplorer->text()), QDir::cleanPath(dir.filePath("programs")));

        program->leGcodeExplorer->setText(dir.filePath("programs/pick"));
        program->tbRefreshExplorer->click();
        QCOMPARE(shown(), QDir::cleanPath(dir.filePath("programs/pick")));

        program->teDebug->clear();
        window.UpdateTermite(QStringLiteral("Ok\n"));
        QCOMPARE(program->teDebug->toPlainText(), QStringLiteral("Ok\n"));
    }

    void xyCalibrationReopens_data()
    {
        QTest::addColumn<int>("count");
        QTest::newRow("similarity") << 2;
        QTest::newRow("planar") << 4;
    }

    void xyCalibrationReopens()
    {
        QFETCH(int, count);
        QTemporaryDir dir;
        QImage frame(200, 160, QImage::Format_RGB32);
        frame.fill(Qt::white);
        const QString path = dir.filePath("calibration.png");
        QVERIFY(frame.save(path));
        QTextEdit log;
        teSoftwareLog = &log;
        const auto cleanup = qScopeGuard([] { teSoftwareLog = nullptr; });
        RobotWindow window(nullptr, "test_xy_" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        closeTestNetworkListeners(window);
        window.automationOperation("set_vision_source", {{"source", "media"}});
        QSignalSpy live(window.findChild<ImagePipelineController*>(), &ImagePipelineController::detectorViewReady);
        QVERIFY(window.automationOperation("open_vision_media", {{"path", path}}).value("preview").toBool());
        QTRY_VERIFY(live.count() >= 2);
        window.resize(1280, 800);
        window.ui->twModule->setCurrentWidget(window.ui->tObjectDetecting);
        window.show();
        QTcpServer simulator;
        QTcpSocket* peer = nullptr;
        if (count == 4) {
            QVERIFY(simulator.listen(QHostAddress::LocalHost));
            emit window.ChangeDeviceState("robot0", true, QString("127.0.0.1:%1").arg(simulator.serverPort()), 115200);
            QTRY_VERIFY(simulator.hasPendingConnections());
            peer = simulator.nextPendingConnection();
            QTRY_VERIFY(peer->canReadLine());
            QCOMPARE(peer->readLine().trimmed(), QByteArray("Position"));
            peer->write("2,3,-300\n");
            QTRY_COMPARE(window.m_robotPage->ui->leZ->text().toDouble(), -300.);
        }
        const QVector<QPointF> marks{{10,10}, {80,10}, {80,70}, {10,70}};
        auto& vars = VariableManager::instance();
        const QString inputsKey = "Cell.Vision.detect0.media.MappingInputs";
        QString checkX, checkY; // robot XY of the check mark, as picked in pass 0
        for (int pass = 0; pass < 5; ++pass) {
            if (pass == 3) {
                auto stored = vars.getVarScoped(window.ProjectName, inputsKey).toMap();
                QVERIFY(!stored.isEmpty());
                stored["width"] = 1;
                vars.updateVarScoped(window.ProjectName, inputsKey, stored);
            } else if (pass == 4)
                vars.removeVarScoped(window.ProjectName, inputsKey);
            window.m_visionPage->ui->pbCalibrateImageMapping->click();
            const auto exercisePage = [&] {
                auto* dialog = window.ui->tObjectDetecting->findChild<QWidget*>("detectorXYCalibration");
                QVERIFY(dialog && dialog->isVisible() && !dialog->isWindow());
                QVERIFY(!QApplication::activeModalWidget());
                QVERIFY(window.m_robotPage->ui->tbStepXPlus->isVisible());
                const auto close = qScopeGuard([&] {
                    if (dialog->isVisible())
                        dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Cancel)->click();
                });
                auto* record = dialog->findChild<QPushButton*>("recordCalibrationXY");
                QVERIFY(record);
                auto* image = dialog->findChild<HomographyImageView*>();
                auto* method = dialog->findChild<QComboBox*>("detectorXYMethod");
                auto* apply = dialog->findChild<QPushButton*>("detectorXYApplyMapping");
                auto* limit = dialog->findChild<QDoubleSpinBox*>();
                QVERIFY(image && method && apply && limit);
                QTRY_VERIFY2_WITH_TIMEOUT(image->hasFrame(),
                    qPrintable(dialog->findChild<QLabel*>("homographyStatus")->text()), 2500);
                const auto field = [&](QString name) -> QLineEdit* {
                    for (auto* edit : dialog->findChildren<QLineEdit*>())
                        if (edit->accessibleName() == name) return edit;
                    return nullptr;
                };
                if (pass == 0) method->setCurrentIndex(count == 2 ? 1 : 0);
                QCOMPARE(method->currentIndex(), count == 2 ? 1 : 0);
                if (pass >= 3) {
                    QVERIFY(!image->reference(0));
                    QVERIFY(!apply->isEnabled());
                    if (pass == 4) {
                        const auto labels = dialog->findChildren<QLabel*>();
                        QVERIFY(std::any_of(labels.cbegin(), labels.cend(), [](auto* label) {
                            return label->isVisible() && label->text().startsWith("Saved matrix:");
                        }));
                    }
                    return;
                }
                for (int i = 0; i < count; ++i) {
                    auto* x = field(QString("Reference %1 robot X in millimeters").arg(i + 1));
                    auto* y = field(QString("Reference %1 robot Y in millimeters").arg(i + 1));
                    QVERIFY(x && y);
                    if (pass == 0) {
                        image->setReference(i, marks[i]);
                        image->referencePicked(i, marks[i]);
                        const auto xx = QString::number(marks[i].x() - 17.25);
                        const auto yy = QString::number(marks[i].y() + 5);
                        if (peer) {
                            if (i == 0) {
                                window.m_robotPage->ui->tbStepXPlus->click();
                                QTRY_VERIFY(peer->canReadLine());
                                QVERIFY(peer->readLine().startsWith("G01 X"));
                                peer->write("Ok\n");
                                QTRY_VERIFY(record->isEnabled());
                                record->click();
                                QTRY_VERIFY(peer->canReadLine());
                                QCOMPARE(peer->readLine().trimmed(), QByteArray("PositionOffset"));
                                dialog->findChild<QToolButton*>("homographyReference2")->click();
                                peer->write("999,999,-300\n");
                                QTRY_VERIFY(!record->text().contains("Reading"));
                                QVERIFY(x->text().isEmpty());
                                QVERIFY(field("Reference 2 robot X in millimeters")->text().isEmpty());
                                dialog->findChild<QToolButton*>("homographyReference1")->click();
                            }
                            QVERIFY(record->isEnabled());
                            record->click();
                            QTRY_VERIFY(peer->canReadLine());
                            QCOMPARE(peer->readLine().trimmed(), QByteArray("PositionOffset"));
                            peer->write((xx + "," + yy + ",-300\n").toLatin1());
                            QTRY_COMPARE(x->text(), xx);
                            QCOMPARE(y->text(), yy);
                        } else {
                            QVERIFY(!record->isEnabled());
                            x->setText(xx);
                            y->setText(yy);
                        }
                    } else {
                        QVERIFY(image->reference(i).has_value());
                        QCOMPARE(*image->reference(i), marks[i]);
                        QCOMPARE(x->text().toDouble(), marks[i].x() - 17.25);
                        QCOMPARE(y->text().toDouble(), marks[i].y() + 5);
                    }
                }
                auto* mx = field("Independent point measured X (mm)");
                auto* my = field("Independent point measured Y (mm)");
                QVERIFY(mx && my);
                auto* verify = dialog->findChild<QToolButton*>("homographyVerify");
                QVERIFY(verify && verify->isEnabled());
                if (pass == 0) {
                    auto* hint = dialog->findChild<QLabel*>("homographyStatus");
                    QVERIFY(!verify->isChecked());
                    QVERIFY(apply->isEnabled());
                    verify->click();
                    QVERIFY(hint && hint->isVisible() && hint->parentWidget() == image->parentWidget());
                    QVERIFY(hint->text().contains("Click a different mark"));
                    QVERIFY(!record->isEnabled() && !apply->isEnabled());
                    QTest::mouseClick(image->viewport(), Qt::LeftButton, {}, image->mapFromScene(marks[0]));
                    QVERIFY(hint->text().contains("Invalid check point"));
                    QVERIFY(!mx->isEnabled() && !my->isEnabled() && !record->isEnabled());
                    // A click lands on a whole view pixel, so the picked image point depends on the
                    // view's scale. Derive the true robot XY from the point the view really picked.
                    const QPoint checkClick = image->mapFromScene(QPointF(40, 30));
                    const QPointF checkMark = image->mapToScene(checkClick);
                    checkX = QString::number(qRound((checkMark.x() - 17.25) * 1000.) / 1000.);
                    checkY = QString::number(qRound((checkMark.y() + 5) * 1000.) / 1000.);
                    QTest::mouseClick(image->viewport(), Qt::LeftButton, {}, checkClick);
                    QCOMPARE(*image->reference(0), marks[0]);
                    QVERIFY(mx->isEnabled() && my->isEnabled() && !apply->isEnabled());
                    QVERIFY(hint->text().contains(peer ? "Record XY" : "Enter the measured X and Y"));
                    mx->setText("999");
                    my->setText("999");
                    QVERIFY(!apply->isEnabled() && hint->text().contains("exceeds"));
                    if (peer) {
                        QVERIFY(record->isEnabled() && record->text().contains("Check"));
                        record->click();
                        QTRY_VERIFY(peer->canReadLine());
                        QCOMPARE(peer->readLine().trimmed(), QByteArray("PositionOffset"));
                        peer->write(QString("%1,%2,-300\n").arg(checkX, checkY).toLatin1());
                        QTRY_COMPARE(mx->text(), checkX);
                        QCOMPARE(my->text(), checkY);
                    } else {
                        mx->setText(checkX);
                        my->setText(checkY);
                    }
                    limit->setValue(0.45);
                    QVERIFY2(apply->isEnabled(), qPrintable(hint->text()));
                    QVERIFY(hint->text().contains("Click Apply mapping"));
                    QVERIFY(!vars.containsFullKeyScoped(window.ProjectName, inputsKey));
                    QVERIFY(!window.findChild<ImagePipelineController*>()->hasValidMapping());
                    apply->click();
                    QVERIFY(window.findChild<ImagePipelineController*>()->hasValidMapping());
                } else if (pass == 1) {
                    QCOMPARE(limit->value(), 0.45);
                    QCOMPARE(mx->text().toDouble(), checkX.toDouble());
                    QCOMPARE(my->text().toDouble(), checkY.toDouble());
                    QVERIFY(verify->isChecked());
                    QVERIFY(!apply->isEnabled());
                    verify->click();
                    QVERIFY(apply->isEnabled());
                    apply->click();
                    QVERIFY(!vars.getVarScoped(window.ProjectName, inputsKey).toMap().contains("verification"));
                    QVERIFY(!vars.containsFullKeyScoped(window.ProjectName,
                        "detect0.Calibration.Mapping.VerificationErrorMm"));
                } else {
                    QVERIFY(!verify->isChecked());
                    QVERIFY(mx->text().isEmpty() && my->text().isEmpty());
                    QVERIFY(apply->isEnabled());
                    auto* firstX = field("Reference 1 robot X in millimeters");
                    firstX->clear();
                    QVERIFY(!apply->isEnabled());
                    firstX->setText("-7.25");
                    QVERIFY(apply->isEnabled());
                    apply->click();
                    QVERIFY(window.findChild<ImagePipelineController*>()->hasValidMapping());
                }
            };
            exercisePage();
            QVERIFY(!QTest::currentTestFailed());
            QVERIFY(!window.ui->tObjectDetecting->findChild<QWidget*>("detectorXYCalibration"));
        }
    }

    void externalVisionProtocolErrorsHaveFaultStyling()
    {
        QTextEdit log;
        teSoftwareLog = &log;
        const auto cleanup = qScopeGuard([] { teSoftwareLog = nullptr; });
        RobotWindow window(nullptr, "vision_status_regression");
        closeTestNetworkListeners(window);
        auto* label = window.findChild<QLabel*>("externalVisionStatus");
        QVERIFY(label);
        emit window.ConnectionManager->externalVisionProtocolError("test camera", "Unexpected frame");
        QTRY_COMPARE(label->property("statusRole").toString(), QStringLiteral("danger"));
        QVERIFY(label->text().contains("Unexpected frame"));
    }

    void datasetSettingsFitShortWindows()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        YoloDatasetDialog dialog(directory.path());
        QVERIFY(dialog.isReady());
        dialog.resize(700, 460);
        dialog.showCollection();
        dialog.show();
        auto* settings = dialog.findChild<QPushButton*>("learnConveyorReference");
        QTRY_VERIFY(settings && settings->isVisible());
        QVERIFY(dialog.width() <= 700);
        QVERIFY(dialog.height() <= 460);
        auto* area = settings->parentWidget();
        while (area && !qobject_cast<QScrollArea*>(area)) area = area->parentWidget();
        QVERIFY(area);
        auto* scroll = qobject_cast<QScrollArea*>(area);
        scroll->ensureWidgetVisible(settings);
        QVERIFY(scroll->viewport()->rect().contains(settings->mapTo(scroll->viewport(), settings->rect().center())));
    }

    void liveViewFreezesIndependentlyOfTracking()
    {
        QTextEdit log;
        teSoftwareLog = &log;
        const auto cleanup = qScopeGuard([] { teSoftwareLog = nullptr; });
        const QString project = "vision_frame_test";
        const QString camera = CellScene::rememberCamera(project, "industrial:Mock", "Mock");
        VariableManager::instance().updateBatchScoped(project, {
            {"detect0.CameraSourceId", camera}, {"detect0.TrackingTarget", 0},
            {camera + ".Capture.Fps", 0.1}});
        RobotWindow window(nullptr, project);
        closeTestNetworkListeners(window);
        auto* freeze = window.findChild<QToolButton*>("visionFrameAction");
        auto* track = window.findChild<QPushButton*>("detectorTrackingAction");
        auto* state = window.findChild<QLabel*>("visionFrameState");
        auto* detected = window.findChild<QTableWidget*>("detectedObjectsTable");
        auto* pipeline = window.findChild<ImagePipelineController*>();
        QVERIFY(freeze && track && state && detected && pipeline);
        auto* viewer = window.m_visionPage->ui->fImageViewer;
        // Exercise the preview at exact widths independently of the desktop splitter.
        window.m_visionPage->ui->vlImageViewer->removeWidget(viewer);
        viewer->setParent(&window, Qt::Window);
        viewer->show();
        const auto bounds = [viewer](QWidget* widget) {
            return QRect(widget->mapTo(viewer, QPoint()), widget->size());
        };
        for (int width : {310, 610, 800}) {
            viewer->resize(width, 500);
            QCoreApplication::processEvents();
            QTRY_COMPARE(viewer->width() < 520, width < 520);
            const auto zoom = bounds(window.m_visionPage->ui->pbZoomInCameraView);
            const auto image = bounds(window.m_visionPage->ui->gvImageViewer);
            for (auto* control : QList<QWidget*>{state, freeze}) {
                const auto rect = bounds(control);
                QVERIFY(control->isVisibleTo(viewer));
                QVERIFY(viewer->rect().contains(rect));
                QVERIFY(rect.top() > image.bottom());
                QVERIFY(rect.top() <= zoom.center().y() && rect.bottom() >= zoom.center().y());
            }
            QCOMPARE(freeze->toolButtonStyle(), width < 520 ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
        }
        QVERIFY(!freeze->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(&window, "industrialSceneConnection",
            Q_ARG(bool, true), Q_ARG(QString, QString("Mock"))));
        QVERIFY(window.CameraTimer.isActive());
        const auto closePerspective = [&window] {
            QTimer::singleShot(0, &window, [] {
                if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
                    dialog->reject();
            });
            window.m_visionPage->ui->pbWarpTool->click();
        };
        closePerspective();
        QVERIFY(window.CameraTimer.isActive());
        window.StartContinuousCapture(false);
        closePerspective();
        QVERIFY(!window.CameraTimer.isActive());
        QCOMPARE(freeze->text(), QString("Start preview"));
        QVERIFY(freeze->isEnabled());
        freeze->click();
        QVERIFY(window.CameraTimer.isActive());
        DetectorViewFrame frame;
        frame.image = QPixmap(64, 64);
        frame.image.fill(Qt::white);
        pipeline->detectorViewReady(frame);
        QVERIFY(pipeline->setProjectiveMapping(QTransform(), false, QSize(64, 64)));
        frame.detections.objects.resize(1);
        pipeline->detectorViewReady(frame);
        QCOMPARE(state->text(), QString("Live"));
        freeze->click();
        QCOMPARE(state->text(), QString("Frozen"));
        track->click();
        QCOMPARE(track->text(), QString("Stop tracking"));
        frame.detections.objects.resize(2);
        pipeline->detectorViewReady(frame);
        QCOMPARE(detected->rowCount(), 1);
        freeze->click();
        QCOMPARE(detected->rowCount(), 2);
        QCOMPARE(track->text(), QString("Stop tracking"));
        QVERIFY(window.CameraTimer.isActive());
        freeze->click();
        track->click();
        QCOMPARE(track->text(), QString("Start tracking"));
        QVERIFY(window.CameraTimer.isActive());
        QCOMPARE(state->text(), QString("Frozen"));
        QVERIFY(QMetaObject::invokeMethod(&window, "industrialSceneConnection",
            Q_ARG(bool, false), Q_ARG(QString, QString("Mock"))));
        QVERIFY(!window.CameraTimer.isActive());
        QVERIFY(!freeze->isEnabled());
        QCOMPARE(detected->rowCount(), 0);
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
        // The robot is checked first; one halted by its firmware still needs a reconnect.
        QVERIFY(broker->isResyncing("robot0"));
        QByteArrayList stopLines;
        QTRY_VERIFY([&] {
            while (first->canReadLine())
                stopLines.append(first->readLine().trimmed());
            return stopLines.contains("DeltaState");
        }());
        first->write("Stop\n");
        QTRY_VERIFY(!broker->isResyncing("robot0"));
        QVERIFY(broker->needsReconnect("robot0"));
        QTRY_VERIFY(!deviceRecover->isHidden());
        QCOMPARE(programRecover->text(), QString("Recover robot"));
        QVERIFY(!window.m_robotPage->ui->pbHome->isEnabled());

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
        QVERIFY(!window.m_robotPage->ui->pbHome->isEnabled());
        QCOMPARE(window.cellStateName(), QString("Faulted"));
        recovered->write("10,20,-300\n");
        QTRY_COMPARE(window.cellStateName(), QString("Ready"));
        QTRY_VERIFY(window.m_robotPage->ui->pbHome->isEnabled());
        QVERIFY(!broker->needsReconnect("robot0"));
        QVERIFY(deviceRecover->isHidden());
        QCOMPARE(dispatched.size(), 2);
        for (const auto& event : dispatched)
            QCOMPARE(event[3].toString(), QString("Position"));
    }

    void robotResyncsAfterStopWithoutReconnect()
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
        RobotWindow window(nullptr, "robot_resync_test");
        closeTestNetworkListeners(window);
        QTcpServer simulator;
        QVERIFY(simulator.listen(QHostAddress::LocalHost));
        auto* broker = window.findChild<DeviceCommandBroker*>();
        auto* deviceRecover = window.findChild<QPushButton*>("deviceRobotRecovery");
        QVERIFY(broker && deviceRecover);

        emit window.ChangeDeviceState("robot0", true, QString("127.0.0.1:%1").arg(simulator.serverPort()), 115200);
        QTRY_VERIFY(simulator.hasPendingConnections());
        auto* robot = simulator.nextPendingConnection();
        QTRY_VERIFY(robot->canReadLine());
        QCOMPARE(robot->readLine().trimmed(), QByteArray("Position"));
        robot->write("0,0,-300\n");
        QTRY_VERIFY(!broker->hasActiveCommand("robot0"));
        QTRY_VERIFY(window.m_robotPage->ui->pbHome->isEnabled());

        QByteArrayList lines;
        const auto received = [robot, &lines](const QByteArray& line) {
            while (robot->canReadLine())
                lines.append(robot->readLine().trimmed());
            return lines.contains(line);
        };
        // A move is stopped before its Ok arrives.
        QVERIFY(broker->Submit("manual/ui", "robot0", "G01 X10", DeviceCommandBroker::Origin::Manual));
        QVERIFY(broker->hasActiveCommand("robot0"));
        QVERIFY(broker->Submit("manual/ui", "robot0", "M410", DeviceCommandBroker::Origin::Manual));
        QTRY_VERIFY(received("M410"));
        QVERIFY2(std::any_of(lines.cbegin(), lines.cend(), [](const QByteArray& line) {
            return line.startsWith("G01 X10");
        }), lines.join(" | ").constData());
        QVERIFY(broker->needsReconnect("robot0"));
        QVERIFY(!window.m_robotPage->ui->pbHome->isEnabled());
        QVERIFY(deviceRecover->isHidden()); // being checked, not offered yet

        robot->write("Ok\n"); // the stopped move's late reply
        QTRY_VERIFY(received("DeltaState"));
        robot->write("Free\n");
        QTRY_VERIFY(!broker->needsReconnect("robot0"));
        QTRY_VERIFY(window.m_robotPage->ui->pbHome->isEnabled());
        QVERIFY(deviceRecover->isHidden());
        QCOMPARE(window.cellStateName(), QString("Ready"));
        QVERIFY(!simulator.hasPendingConnections()); // never reconnected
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
        auto* editor = window.m_programCodePage->ui->pteGcodeArea;
        auto* zoom = window.m_programCodePage->ui->cbGScriptEditorZoom;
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

    void formatCodeRenumbersTheEditorAndKeepsJumps()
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
        RobotWindow window(nullptr, "format_code_test");
        closeTestNetworkListeners(window);
        auto* editor = window.m_programCodePage->ui->pteGcodeArea;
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
        const QFont font = editor->font();
        editor->setPlainText("N100 #count = #count + 1\n"
                             "IF [#count < 9] THEN GOTO 100\n"
                             "   M98   Pcheck(#count)");
        window.m_programCodePage->ui->pbFormat->click();
        QCOMPARE(editor->toPlainText(), QString("N0 #count = #count + 1\n"
                                                "IF [#count < 9] THEN GOTO 0\n"
                                                "N5 M98 Pcheck(#count)\n"));
        // The line numbers beside the text are drawn with the editor font.
        QCOMPARE(editor->font(), font);
        QCOMPARE(editor->document()->defaultFont().pointSizeF(), font.pointSizeF());
        QCOMPARE(editor->textCursor().position(), 0);
    }

    void updateNoticeStaysUntilInstalledOrHidden()
    {
        UpdateNotice notice;
        QVERIFY(notice.isHidden());
        QSignalSpy install(&notice, &UpdateNotice::installRequested);
        auto* action = notice.findChild<QPushButton*>(QStringLiteral("updateNoticeInstall"));
        auto* progress = notice.findChild<QLabel*>(QStringLiteral("updateNoticeText"));
        for (int percent : {0, 43, 100}) {
            notice.showDownload(QStringLiteral("2.2.1"), percent);
            QVERIFY(!notice.isHidden());
            QVERIFY(progress->text().contains(QString::number(percent) + '%'));
            QVERIFY(action->isHidden());
        }
        notice.showReady(QStringLiteral("2.2.1"), false);
        QVERIFY(!action->isHidden());
        QVERIFY(!action->isEnabled());
        QVERIFY(progress->text().contains(QStringLiteral("disconnect")));
        action->click();
        QCOMPARE(install.count(), 0);
        notice.setInstallAvailable(true);
        QCOMPARE(action->text(), QStringLiteral("Install and restart"));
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

    void poseKitContainsOnlyReviewedImagesAndTravelsAcrossDirectories()
    {
        QTemporaryDir source, destination;
        QVERIFY(source.isValid() && destination.isValid());
        QDir root(source.path());
        QVERIFY(root.mkdir("images"));
        QVERIFY(root.mkdir("labels"));
        auto put = [&](const QString& key, const QByteArray& content) {
            QFile f(root.filePath(key));
            return f.open(QIODevice::WriteOnly) && f.write(content) == content.size();
        };
        QVERIFY(put("classes.txt", "part\n"));
        const QByteArray label("0 0.5 0.5 0.8 0.8 0.8 0.5 2 0.2 0.5 2\n");
        QImage image(320, 200, QImage::Format_RGB32);
        image.fill(Qt::white);
        QVERIFY(image.save(root.filePath("images/first.png")));
        QVERIFY(image.save(root.filePath("images/second.jpg")));
        QVERIFY(image.save(root.filePath("images/background.png")));
        QVERIFY(image.save(root.filePath("images/unreviewed.png")));
        QVERIFY(put("labels/first.txt", label));
        QVERIFY(put("labels/second.txt", label));
        QVERIFY(put("labels/background.txt", {}));
        std::atomic_bool cancel{true};
        QVERIFY(YoloTrainingKit::exportTo(source.path(), destination.path(), cancel).directory.isEmpty());
        cancel = false;
        const auto kit = YoloTrainingKit::exportTo(source.path(), destination.path(), cancel);
        QVERIFY2(!kit.directory.isEmpty(), qPrintable(kit.error));
        QCOMPARE(kit.reviewed, 3);
        QCOMPARE(kit.unreviewed, 1);
        const QDir out(kit.directory);
        QVERIFY(!QFileInfo::exists(out.filePath("images/unreviewed.png")));
        QVERIFY(QFileInfo::exists(out.filePath("images/second.jpg")));
        QVERIFY(QFileInfo::exists(out.filePath("labels/background.txt")));
        for (const auto& name : {"README.md", "requirements.txt", "classes.txt", "train_pose.py"})
            QVERIFY(QFileInfo(out.filePath(name)).size() > 0);
        const QString python = QStandardPaths::findExecutable("python3");
        if (!python.isEmpty()) {
            QProcess check;
            check.setWorkingDirectory(source.path());
            check.start(python, {out.filePath("train_pose.py"), "--check"});
            QVERIFY(check.waitForFinished(15000));
            QVERIFY2(check.exitCode() == 0, check.readAllStandardError().constData());
        }
    }

    void automaticGalleryFilteringPreservesLabelsAndRestores()
    {
        QTemporaryDir source;
        QDir root(source.path());
        { YoloDatasetDialog init(source.path()); QVERIFY(init.isReady()); }
        QImage belt(180, 120, QImage::Format_RGB32);
        belt.fill(QColor(75, 80, 85));
        QVERIFY(belt.save(root.filePath(".empty-belt.png")));
        QVERIFY(belt.save(root.filePath("images/empty.png")));
        QVERIFY(belt.save(root.filePath("images/reviewed.png")));
        QFile reviewed(root.filePath("labels/reviewed.txt"));
        QVERIFY(reviewed.open(QIODevice::WriteOnly));
        reviewed.close();
        QImage head = belt;
        for (int y = 50; y < 65; ++y)
            for (int x = 77; x < 100; ++x)
                head.setPixelColor(x, y, x < 83 ? Qt::red : Qt::white);
        QVERIFY(head.save(root.filePath("images/a.png")));
        QImage near = head;
        near.setPixelColor(5,5, QColor(80,85,90));
        QVERIFY(near.save(root.filePath("images/b.png")));
        QVERIFY(head.mirrored(true, false).save(root.filePath("images/other-direction.png")));
        {
            YoloDatasetDialog dialog(source.path());
            dialog.showGallery();
            auto* images = dialog.findChild<QComboBox*>("datasetImages");
            QTRY_COMPARE(images->count(), 3);
            QVERIFY(images->findData("a.png") >= 0);
            QVERIFY(images->findData("other-direction.png") >= 0);
            QVERIFY(images->findData("reviewed.png") >= 0);
            dialog.findChild<QComboBox*>("galleryFilter")->setCurrentIndex(1);
            auto* grid = dialog.findChild<QListWidget*>("datasetGalleryGrid");
            QCOMPARE(grid->count(), 2);
            grid->selectAll();
            dialog.findChild<QPushButton*>("galleryExcludeRestore")->click();
            QCOMPARE(images->count(), 5);
        }
        QVERIFY(belt.save(root.filePath("images/another-empty.png")));
        YoloDatasetDialog reopened(source.path());
        reopened.showGallery();
        auto* images = reopened.findChild<QComboBox*>("datasetImages");
        QTRY_COMPARE(images->count(), 5);
        QVERIFY(images->findData("empty.png") >= 0);
        QVERIFY(images->findData("b.png") >= 0);
        QVERIFY(images->findData("another-empty.png") < 0);
        QVERIFY(QFileInfo::exists(root.filePath("images/another-empty.png")));
    }

    void gallerySeparatesBeltShadowFromPartAtImageEdge()
    {
        QTemporaryDir source;
        QDir root(source.path());
        { YoloDatasetDialog init(source.path()); QVERIFY(init.isReady()); }
        QImage belt(180, 120, QImage::Format_RGB32);
        belt.fill(QColor(110, 100, 90));
        QVERIFY(belt.save(root.filePath(".empty-belt.png")));
        QImage shadow = belt;
        for (int y = 0; y < belt.height(); ++y) {
            for (int x = 0; x < belt.width(); ++x) {
                const int shade = -32 + 64*x/(belt.width()-1);
                shadow.setPixelColor(x, y, QColor(110 + shade, 100 + shade, 90 + shade));
            }
        }
        QVERIFY(shadow.save(root.filePath("images/shadow.png")));
        for (int y = 0; y < 6; ++y)
            for (int x = 85; x < 96; ++x)
                shadow.setPixelColor(x, y, QColor(140, 135, 130));
        QVERIFY(shadow.save(root.filePath("images/edge-part.png")));
        YoloDatasetDialog dialog(source.path());
        dialog.showGallery();
        auto* images = dialog.findChild<QComboBox*>("datasetImages");
        QTRY_COMPARE(images->count(), 1);
        QCOMPARE(images->currentData().toString(), QString("edge-part.png"));
    }

    void datasetGalleryExcludesAndRestoresSelection()
    {
        QTemporaryDir source, destination;
        QDir root(source.path());
        QImage frame(160, 100, QImage::Format_RGB32);
        frame.fill(Qt::blue);
        const QByteArray pose("0 0.5 0.5 0.8 0.8 0.8 0.5 2 0.2 0.5 2\n");
        {
            YoloDatasetDialog create(source.path());
            QVERIFY(create.isReady());
        }
        for (int i = 0; i < 4; ++i) {
            QVERIFY(frame.save(root.filePath(QString("images/%1.png").arg(i))));
            QFile label(root.filePath(QString("labels/%1.txt").arg(i)));
            QVERIFY(label.open(QIODevice::WriteOnly));
            QCOMPARE(label.write(pose), pose.size());
        }
        {
            YoloDatasetDialog dialog(source.path());
            dialog.show();
            dialog.showGallery();
            auto* grid = dialog.findChild<QListWidget*>("datasetGalleryGrid");
            QVERIFY(grid && grid->isVisible());
            QCOMPARE(grid->count(), 4);
            grid->item(0)->setSelected(true);
            grid->item(1)->setSelected(true);
            dialog.findChild<QPushButton*>("galleryExcludeRestore")->click();
            QCOMPARE(grid->count(), 2);
            QCOMPARE(dialog.findChild<QComboBox*>("datasetImages")->count(), 2);
            const auto kit = YoloTrainingKit::exportTo(source.path(), destination.path(), false);
            QVERIFY2(!kit.directory.isEmpty(), qPrintable(kit.error));
            QCOMPARE(kit.reviewed, 2);
            QVERIFY(!QFileInfo::exists(QDir(kit.directory).filePath("images/0.png")));
            QVERIFY(!QFileInfo::exists(QDir(kit.directory).filePath("labels/0.txt")));
        }
        YoloDatasetDialog reopened(source.path());
        reopened.showGallery();
        reopened.findChild<QComboBox*>("galleryFilter")->setCurrentIndex(1);
        auto* grid = reopened.findChild<QListWidget*>("datasetGalleryGrid");
        QCOMPARE(grid->count(), 2);
        grid->selectAll();
        reopened.findChild<QPushButton*>("galleryExcludeRestore")->click();
        QCOMPARE(grid->count(), 0);
        QCOMPARE(reopened.findChild<QComboBox*>("datasetImages")->count(), 4);
        QFile label(root.filePath("labels/0.txt"));
        QVERIFY(label.open(QIODevice::ReadOnly));
        QCOMPARE(label.readAll(), pose);
    }

    void galleryTrashPersistsAndDeletesImageLabelPairs()
    {
        QTemporaryDir source, destination;
        const QDir root(source.path());
        {
            YoloDatasetDialog init(source.path());
            QVERIFY(init.isReady());
        }
        const QByteArray pose("0 0.5 0.5 0.8 0.8 0.8 0.5 2 0.2 0.5 2\n");
        QImage frame(80, 80, QImage::Format_RGB32);
        for (int i = 0; i < 4; ++i) {
            frame.fill(QColor::fromHsv(i * 65, 255, 200));
            QVERIFY(frame.save(root.filePath(QString("images/%1.png").arg(i))));
            QFile label(root.filePath(QString("labels/%1.txt").arg(i)));
            QVERIFY(label.open(QIODevice::WriteOnly));
            QCOMPARE(label.write(pose), pose.size());
        }
        const auto gridFor = [](YoloDatasetDialog& dialog) { return dialog.findChild<QListWidget*>("datasetGalleryGrid"); };
        const auto filterFor = [](YoloDatasetDialog& dialog) { return dialog.findChild<QComboBox*>("galleryFilter"); };
        const auto button = [](YoloDatasetDialog& dialog, const char* name) { return dialog.findChild<QPushButton*>(name); };
        {
            YoloDatasetDialog dialog(source.path());
            dialog.showGallery();
            dialog.show();
            auto* grid = gridFor(dialog);
            grid->setFocus();
            QTRY_VERIFY(grid->hasFocus());
            grid->item(1)->setSelected(true);
#ifdef Q_OS_MACOS
            QTest::keyClick(grid, Qt::Key_Backspace);
#else
            QTest::keyClick(grid, Qt::Key_Delete);
#endif
            QCOMPARE(grid->count(), 3);
            grid->item(0)->setSelected(true);
            button(dialog, "galleryExcludeRestore")->click();
            filterFor(dialog)->setCurrentIndex(1);
            button(dialog, "galleryBulkCleanup")->click();
            QCOMPARE(filterFor(dialog)->currentIndex(), 2);
            QCOMPARE(grid->count(), 2);
            QVERIFY(QFileInfo::exists(root.filePath("images/0.png")));
            QVERIFY(QFileInfo::exists(root.filePath("labels/0.txt")));
            const auto kit = YoloTrainingKit::exportTo(source.path(), destination.path(), false);
            QVERIFY2(!kit.directory.isEmpty(), qPrintable(kit.error));
            QCOMPARE(kit.reviewed, 2);
            QVERIFY(!QFileInfo::exists(QDir(kit.directory).filePath("images/1.png")));
        }
        YoloDatasetDialog dialog(source.path());
        dialog.showGallery();
        auto* grid = gridFor(dialog);
        filterFor(dialog)->setCurrentIndex(2);
        QCOMPARE(grid->count(), 2);
        grid->item(0)->setSelected(true);
        button(dialog, "galleryExcludeRestore")->click();
        QCOMPARE(grid->count(), 1);
        filterFor(dialog)->setCurrentIndex(1);
        QCOMPARE(grid->count(), 1);
        QCOMPARE(grid->item(0)->data(Qt::UserRole).toString(), QString("0.png"));
        filterFor(dialog)->setCurrentIndex(2);
        // The keyboard opens the same confirmation as the bulk button.
        dialog.show();
        grid->setFocus();
        QTRY_VERIFY(grid->hasFocus());
        grid->item(0)->setSelected(true);
        bool confirmationShown = false;
        QTimer::singleShot(0, &dialog, [&] {
            if (auto* box = dialog.findChild<QMessageBox*>("confirmGalleryDelete")) {
                confirmationShown = true;
                box->reject();
            }
        });
        QTest::keyClick(grid, Qt::Key_Delete);
        QVERIFY(confirmationShown);
        QVERIFY(QFileInfo::exists(root.filePath("images/1.png")));
        QTimer::singleShot(0, &dialog, [&dialog] {
            if (auto* box = dialog.findChild<QMessageBox*>("confirmGalleryDelete")) {
                for (auto* action : box->buttons())
                    if (box->buttonRole(action) == QMessageBox::DestructiveRole) action->click();
            }
        });
        button(dialog, "galleryBulkCleanup")->click();
        QCOMPARE(grid->count(), 0);
        QVERIFY(!QFileInfo::exists(root.filePath("images/1.png")));
        QVERIFY(!QFileInfo::exists(root.filePath("labels/1.txt")));
        QVERIFY(QFileInfo::exists(root.filePath("labels/0.txt")));
        QSet<QString> trash;
        QVERIFY(YoloTrainingKit::readTrash(root.path(), trash).isEmpty());
        QVERIFY(trash.isEmpty());
    }

    void nativeYoloDatasetLabelsSurviveReopen()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        const QDir directory(folder.path());
        QString labelsPath;
        {
            YoloDatasetDialog dialog(folder.path());
            QVERIFY2(dialog.isReady(), qPrintable(dialog.errorString()));
            dialog.show();
            QCoreApplication::processEvents();
            auto* capture = dialog.findChild<QPushButton*>("captureDatasetFrame");
            auto* exportKit = dialog.findChild<QPushButton*>("exportTrainingKit");
            auto* canvas = dialog.findChild<QWidget*>("datasetCanvas");
            auto* objects = dialog.findChild<QListWidget*>("datasetObjects");
            auto* images = dialog.findChild<QComboBox*>("datasetImages");
            QVERIFY(capture && exportKit && canvas && objects && images);
            QSignalSpy requested(&dialog, &YoloDatasetDialog::captureRequested);
            dialog.showCollection();
            QVERIFY(capture->isVisible());
            QVERIFY(!canvas->isVisible());
            capture->click();
            QCOMPARE(requested.count(), 1);
            QVERIFY(!exportKit->isEnabled());
            dialog.captureFailed("Camera unavailable");
            QVERIFY(capture->isEnabled());
            capture->click();
            QImage image(320, 240, QImage::Format_RGB32);
            image.fill(Qt::white);
            dialog.acceptCapture(image);
            QCOMPARE(images->count(), 1);
            QVERIFY(canvas->isVisible());
            QCOMPARE(images->currentText(), QString("Image 1 · Unlabeled"));
            QVERIFY(!exportKit->isEnabled());
            labelsPath = directory.filePath("labels/" +
                QFileInfo(images->currentData().toString()).completeBaseName() + ".txt");
            QVERIFY(!QFileInfo::exists(labelsPath));
            auto drawPart = [&](QPoint p) {
                const auto corner = QPoint(40, 30);
                QTest::mousePress(canvas, Qt::LeftButton, {}, p - corner);
                dragMouseTo(canvas, p + corner);
                QTest::mouseRelease(canvas, Qt::LeftButton, {}, p + corner);
                QVERIFY(!exportKit->isEnabled());
                QTest::mouseClick(canvas, Qt::LeftButton, {}, p + QPoint(20, 0)); // Head
                QTest::mouseClick(canvas, Qt::LeftButton, {}, p - QPoint(20, 0)); // Tail
                QVERIFY(exportKit->isEnabled());
            };
            const auto center = canvas->rect().center();
            drawPart(center);
            QCOMPARE(objects->count(), 1);
            dialog.findChild<QPushButton*>("datasetAddObject")->click();
            drawPart(center + QPoint(0, 70));
            QCOMPARE(objects->count(), 2);
            dialog.findChild<QPushButton*>("datasetSwapEndpoints")->click();
            QFile saved(labelsPath);
            QVERIFY(saved.open(QIODevice::ReadOnly));
            const auto lines = saved.readAll().trimmed().split('\n');
            QCOMPARE(lines.size(), 2);
            const auto right = lines[0].split(' ');
            const auto left = lines[1].split(' ');
            QCOMPARE(right.size(), 11);
            QCOMPARE(left.size(), 11);
            QVERIFY(right[5].toDouble() > right[8].toDouble());
            QVERIFY(left[5].toDouble() < left[8].toDouble());

            YoloDatasetDialog concurrent(folder.path());
            QVERIFY(!concurrent.isReady());
        }
        YoloDatasetDialog reopened(folder.path());
        QVERIFY(reopened.isReady());
        auto* objects = reopened.findChild<QListWidget*>("datasetObjects");
        QCOMPARE(objects->count(), 2);
        auto* remove = reopened.findChild<QPushButton*>("datasetRemoveObject");
        for (int i = 0; i < 2; ++i) {
            objects->setCurrentRow(0);
            remove->click();
        }
        QVERIFY(!QFileInfo::exists(labelsPath));
        reopened.findChild<QPushButton*>("datasetMarkBackground")->click();
        QVERIFY(QFileInfo::exists(labelsPath));
        QCOMPARE(QFileInfo(labelsPath).size(), 0);
    }

    void blobToolSampledOnAnotherImageIsAPartsIssue()
    {
        QTextEdit log;
        teSoftwareLog = &log;
        const auto cleanup = qScopeGuard([] { teSoftwareLog = nullptr; });
        const auto project = "parts_issue_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        DetectorTools::Tool orange;
        orange.id = 1; orange.label = "Orange"; orange.mask = {128};
        orange.size = {QSizeF(16, 26), QSize(238, 280), 25}; // another camera's image
        VariableManager::instance().updateBatchScoped(project, {
            {"detect0.DetectAlgorithm", QLatin1String(DetectorTools::Mode)},
            {"detect0.VisionTools", DetectorTools::save({orange})}});
        RobotWindow window(nullptr, project);
        const auto closeListeners = qScopeGuard([&] { closeTestNetworkListeners(window); });
        QCOMPARE(window.automationOperation("set_vision_source", {{"source", "media"}})
                     .value("source").toString(), QStringLiteral("media"));
        auto* camera = window.CameraInstance;
        const cv::Mat frame(176, 320, CV_8UC3, cv::Scalar(45, 45, 45));
        QVERIFY(QMetaObject::invokeMethod(camera, [camera, frame] { camera->SetImages({frame}); },
                                          Qt::BlockingQueuedConnection));
        window.StartContinuousCapture(true);
        // Each step button shows its summary as the tool tip.
        const auto steps = window.findChildren<QPushButton*>(QStringLiteral("visionStep"));
        QCOMPARE(steps.size(), 5);
        QTRY_VERIFY_WITH_TIMEOUT(steps.at(1)->toolTip().endsWith("Sample it again."), 10000);
        QVERIFY2(steps.at(1)->toolTip().startsWith("Orange was sampled on a 238 × 280 image"),
                 qPrintable(steps.at(1)->toolTip()));
        // The camera delivers frames, so the Image step does not report a camera fault.
        QCOMPARE(steps.at(0)->toolTip(), QStringLiteral("Test media · preview only"));
    }

    void conveyorDatasetCapturesOnlyUsefulPasses()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QTextEdit log;
        teSoftwareLog = &log;
        const auto cleanup = qScopeGuard([] { teSoftwareLog = nullptr; });
        const auto project = "belt_dataset_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        VariableManager::instance().updateVarScoped(project, "detect0.DetectAlgorithm", "YOLO");
        RobotWindow window(nullptr, project);
        const auto closeListeners = qScopeGuard([&] { closeTestNetworkListeners(window); });
        QCOMPARE(window.automationOperation("set_vision_source", {{"source", "media"}})
                     .value("source").toString(), QStringLiteral("media"));
        auto* pipeline = window.findChild<ImagePipelineController*>();
        QVERIFY(pipeline);
        auto* camera = window.CameraInstance;
        const QRect crop(32, 16, 256, 144);
        pipeline->configureAutoResize(false);
        pipeline->inputCropArea(crop);
        pipeline->configureWarpCrop(false, true);
        const cv::Mat empty(176, 320, CV_8UC3, cv::Scalar(45, 45, 45));
        auto setFrames = [&](const QList<cv::Mat>& frames) {
            return QMetaObject::invokeMethod(camera, [camera, frames] { camera->SetImages(frames); },
                                             Qt::BlockingQueuedConnection);
        };
        QVERIFY(setFrames({empty}));

        // Feed two separate passages. A fixed object across many camera ticks is still
        // the same part. Distinct colors let us check the saved pixels independently.
        QList<cv::Mat> frames;
        auto appendPart = [&](int x, cv::Scalar color) {
            auto image = empty.clone();
            const auto center = cv::Point(x, 85);
            cv::circle(image, center, 17, color, cv::FILLED);
            cv::circle(image, center, 6, cv::Scalar(240, 240, 240), cv::FILLED);
            frames.append(std::move(image));
        };
        for (const auto& color : {cv::Scalar(30, 75, 220), cv::Scalar(230, 125, 30)}) {
            for (int x = 16; x <= 304; x += 12) {
                appendPart(x, color);
                if (x == 160)
                    for (int hold = 0; hold < 20; ++hold) appendPart(x, color);
            }
            for (int tail = 0; tail < 10; ++tail) frames.append(empty);
        }
        int received = 0;
        connect(pipeline, &ImagePipelineController::calibrationImageReady, &window,
                [&](quint64, const QPixmap&) { ++received; });
        QSignalSpy sentToYolo(pipeline, &ImagePipelineController::externalFrameReady);
        bool stopped = false;
        QTimer::singleShot(0, &window, [&] {
            auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            const auto closeDialog = qScopeGuard([&] { if (modal) modal->reject(); });
            auto* dialog = qobject_cast<YoloDatasetDialog*>(modal);
            QVERIFY(dialog);
            auto* panel = dialog->findChild<QAbstractButton*>("openConveyorCapture");
            auto* learn = dialog->findChild<QAbstractButton*>("learnConveyorReference");
            auto* run = dialog->findChild<QAbstractButton*>("runConveyorCapture");
            auto* fps = dialog->findChild<QSpinBox*>("conveyorCaptureFps");
            QVERIFY(panel && learn && run && fps);
            QVERIFY(panel->isChecked());
            auto* labels = dialog->findChild<QPushButton*>("labelDatasetImages");
            QVERIFY(labels);
            QCOMPARE(fps->value(), 12);
            fps->setValue(30);
            QVERIFY(!run->isEnabled());
            learn->click();
            QTRY_VERIFY_WITH_TIMEOUT(run->text() == "Start" && run->isEnabled(), 8000);
            const QDir images(folder.filePath("images"));
            QCOMPARE(images.entryList({"*.png"}, QDir::Files).size(), 0);
            QVERIFY(setFrames(frames));
            received = 0;
            run->click();
            QVERIFY(!labels->isEnabled());
            dialog->showGallery();
            auto* gallery = dialog->findChild<QListWidget*>("datasetGalleryGrid");
            QVERIFY(gallery && gallery->isVisible());
            // Stop before the image source loops around to the first full object.
            // The 110 frames take about 7 s on an Apple M-series Mac and 16 s on a
            // GitHub macOS runner.
            QTRY_VERIFY_WITH_TIMEOUT(received >= frames.size() - 2, 60000);
            QCOMPARE(gallery->count(), 2);
            panel->click();
            QVERIFY(run->isVisible());
            run->click();
            QTRY_COMPARE_WITH_TIMEOUT(images.entryList({"*.png"}, QDir::Files).size(), 2, 3000);
            const int countAtStop = received;
            QTest::qWait(200);
            QVERIFY(received <= countAtStop + 1);
            QVERIFY(labels->isEnabled());
            labels->click();
            QVERIFY(dialog->findChild<QWidget*>("datasetCanvas")->isVisible());
            stopped = true;
        });
        window.editYoloDatasetAt(folder.path(), true);
        QVERIFY(stopped);
        QCOMPARE(sentToYolo.count(), 0);
        QCOMPARE(QDir(folder.filePath("labels")).entryList(QDir::Files).size(), 0);
        const QDir images(folder.filePath("images"));
        QSet<bool> colors;
        for (const auto& name : images.entryList({"*.png"}, QDir::Files)) {
            QImage saved(images.filePath(name));
            QCOMPARE(saved.size(), crop.size());
            int red = 0, blue = 0;
            for (int y = 0; y < saved.height(); ++y) {
                for (int x = 0; x < saved.width(); ++x) {
                    const auto c = saved.pixelColor(x, y);
                    if (c.red() - c.blue() > 80) ++red;
                    if (c.blue() - c.red() > 80) ++blue;
                }
            }
            QVERIFY(qMax(red, blue) > 700); // Most of a fully visible colored disc.
            colors.insert(red > blue);
        }
        QCOMPARE(colors.size(), 2);
    }

    void yoloBadgesStayInsideImageAndClearWithFrame()
    {
        ImageViewer viewer;
        viewer.resize(640, 400);
        viewer.show();
        QPixmap image(320, 200);
        image.fill(Qt::white);
        viewer.SetImage(image);
        viewer.FitImage();
        QCoreApplication::processEvents();
        const auto grab = [&viewer] { return viewer.viewport()->grab().toImage(); };
        const QImage before = grab();
        const QRectF edgeBox(307, 0, 12, 12);
        const QPoint topRight = viewer.mapFromScene(edgeBox.topRight());
        // Both labels must extend left of the box and downward from the top edge.
        const QRect sampleArea(topRight.x() - 65, topRight.y() + 2, 32, 14);
        const QRect physicalArea(sampleArea.topLeft() * before.devicePixelRatio(),
                                 sampleArea.size() * before.devicePixelRatio());
        const auto original = before.copy(physicalArea);
        auto label = DetectionBoxOverlay{QPolygonF(edgeBox), QStringLiteral("washer"), 0.76, false};
        viewer.setDetectionBoxes({label});
        const auto accepted = grab().copy(physicalArea);
        QVERIFY(accepted != original);
        label.belowThreshold = true;
        viewer.setDetectionBoxes({label});
        const auto rejected = grab().copy(physicalArea);
        QVERIFY(rejected != original);
        QVERIFY(rejected != accepted);
        viewer.DrawObjects({});
        QCOMPARE(grab().copy(physicalArea), original);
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

        window.m_conveyorPage->ui->cbConveyorType->setCurrentIndex(window.m_conveyorPage->ui->cbConveyorType->findText("X Conveyor"));
        QVERIFY(!window.m_conveyorPage->ui->cbAutoScanConveyor->isHidden());
        QVERIFY(!window.m_conveyorPage->ui->cbAutoScanConveyor->isChecked());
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
        window.m_conveyorPage->ui->pbConveyorConnect->click();
        QCOMPARE(choices, (QStringList{"Serial", "Socket"}));
        QVERIFY(serialPorts.contains(port.portName() + QStringLiteral("  —  Last used: External device 1")));

        // Deliberately use a missing USB identity so this never probes a real port.
        VariableManager::instance().updateVarScoped("serial_history_test", "conveyor0.COM.SerialIdentity",
            QStringLiteral("test-absent-") + QUuid::createUuid().toString());
        window.m_conveyorPage->ui->cbAutoScanConveyor->setChecked(true);
        QTimer::singleShot(0, &window, [] {
            if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        window.m_conveyorPage->ui->pbConveyorConnect->click();
        QCOMPARE(window.m_conveyorPage->ui->pbConveyorConnect->text(), QString("Cancel Scan"));
        QTRY_COMPARE(window.m_conveyorPage->ui->pbConveyorConnect->text(), QString("Connect"));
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
        auto* ui = window.m_conveyorPage->ui.get();
        ui->cbConveyorType->setCurrentIndex(ui->cbConveyorType->findText("X Conveyor"));
        emit window.ChangeDeviceState("conveyor0", true,
                                      QStringLiteral("127.0.0.1:%1").arg(controller.serverPort()));
        QTRY_VERIFY(controller.hasPendingConnections());
        auto* peer = controller.nextPendingConnection();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M315"));
        peer->write("M:3 S:31.83 R:0\n");
        QTRY_COMPARE(ui->cbConveyorMode->currentText(), QString("Input Control"));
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

        // Holding Forward runs the belt at the typed speed until it is let go.
        emit ui->pbForwardConveyor->pressed();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed().simplified(), QByteArray("M311 60.000000"));
        emit ui->pbForwardConveyor->released();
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

        // A custom command button sends its field through the broker.
        ui->pbStopCustomConveyor2Command->setText("conveyor0 M315");
        ui->pbStopCustomConveyor2->click();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M315"));
    }

    void linkedXEncoderConnectsItsXConveyorBoard()
    {
        // An X Conveyor and its X Encoder are one board. Connect on a linked
        // encoder opens the conveyor's connection, which carries both.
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
        RobotWindow window(nullptr, "shared_board_" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        closeTestNetworkListeners(window);
        auto* conveyor = window.m_conveyorPage->ui.get();
        auto* encoder = window.m_encoderPage->ui.get();
        conveyor->cbConveyorType->setCurrentIndex(conveyor->cbConveyorType->findText("X Conveyor"));
        QCOMPARE(conveyor->cbSelectedConveyor->currentText(), QString("conveyor0"));
        encoder->cbSelectedEncoder->setCurrentText("encoder0");
        encoder->cbEncoderType->setCurrentText("X Encoder");
        encoder->cbConveyorLinkToEncoder->setCurrentText("conveyor0");
        encoder->cbLinkToConveyorX->setChecked(true);
        QVERIFY(!encoder->pbConnectEncoder->isHidden());
        QCOMPARE(encoder->pbConnectEncoder->text(), QString("Connect"));
        QCOMPARE(encoder->lbEncoderCOMname->text(), QString("Via conveyor0"));

        const QString address = QStringLiteral("127.0.0.1:%1").arg(controller.serverPort());
        QStringList choices;
        QTimer::singleShot(0, &window, [&] {
            if (auto* choice = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                choices = choice->comboBoxItems();
                choice->setTextValue("Socket");
                choice->accept();
                QTimer::singleShot(0, &window, [&] {
                    if (auto* socket = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                        socket->setTextValue(address);
                        socket->accept();
                    }
                });
            }
        });
        encoder->pbConnectEncoder->click();
        QCOMPARE(choices, (QStringList{"Serial", "Socket"}));
        QTRY_VERIFY(controller.hasPendingConnections());
        auto* peer = controller.nextPendingConnection();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M315")); // The conveyor reads its mode.
        peer->write("M:2 S:31.83 R:0\n");
        QTRY_COMPARE(encoder->pbConnectEncoder->text(), QString("Disconnect"));
        QCOMPARE(conveyor->pbConveyorConnect->text(), QString("Disconnect"));
        QTRY_COMPARE(conveyor->cbConveyorMode->currentText(), QString("Velocity Control"));

        // Encoder and conveyor commands share the one connection.
        auto* broker = window.findChild<DeviceCommandBroker*>();
        QVERIFY(broker);
        QSignalSpy replies(broker, &DeviceCommandBroker::ResponseForOwner);
        QVERIFY(broker->Submit("test/encoder", "encoder0", "M317", DeviceCommandBroker::Origin::Manual, true, 2000));
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M317"));
        peer->write("P0:12.50\n");
        QTRY_COMPARE(replies.size(), 1);
        QCOMPARE(replies.first().at(0).toString(), QString("test/encoder"));
        QCOMPARE(replies.first().at(2).toString(), QString("P0:12.50"));
        QTRY_VERIFY(conveyor->pbSetConveyorSpeed->isEnabled());
        conveyor->leConveyorXSpeed->setText("40");
        conveyor->pbSetConveyorSpeed->click();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed().simplified(), QByteArray("M311 40.000000"));
        peer->write("Ok\n");
        QTRY_VERIFY(conveyor->pbStopConveyor->isEnabled());
        conveyor->pbStopConveyor->click();
        QTRY_VERIFY(peer->canReadLine());
        QCOMPARE(peer->readLine().trimmed(), QByteArray("M311 0"));
        peer->write("Ok\n");
        QTest::qWait(50);
        QVERIFY(!controller.hasPendingConnections()); // The encoder opened nothing of its own.

        encoder->pbConnectEncoder->click();
        QTRY_COMPARE(encoder->pbConnectEncoder->text(), QString("Connect"));
        QCOMPARE(conveyor->pbConveyorConnect->text(), QString("Connect"));

        // Unlinked, the encoder page shows the encoder's own connection again.
        encoder->cbLinkToConveyorX->setChecked(false);
        QVERIFY(encoder->lbEncoderCOMname->text() != QString("Via conveyor0"));
        QCOMPARE(encoder->pbConnectEncoder->text(), QString("Connect"));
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
        const QString freshCameraId = CellScene::rememberCamera(
            "cli_test", "webcam:__deltax_fresh_usb_test__", "Fresh USB camera");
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
        QCOMPARE(window.m_visionPage->ui->cbSelectedDetecting->currentText(), QStringLiteral("detect1"));
        QCOMPARE(savedCameraSelector->currentData().toString(), cameraId);
        QCOMPARE(window.m_visionPage->ui->leCaptureInterval->text(), QStringLiteral("50"));
        QCOMPARE(window.m_visionPage->ui->leImageWidth->text(), QStringLiteral("320"));
        QCOMPARE(window.m_visionPage->ui->leImageHeight->text(), QStringLiteral("240"));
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
        for (int i = 0; i < inventory->count(); ++i)
            if (inventory->tabData(i).toString() == freshCameraId)
                inventory->setCurrentIndex(i);
        QCOMPARE(inventory->tabData(inventory->currentIndex()).toString(), freshCameraId);
        // A camera without a saved rate starts at 10 FPS.
        QCOMPARE(window.findChild<QDoubleSpinBox*>("cameraCaptureFps")->value(), 10.0);
        inventory->setCurrentIndex(savedCamera);
        window.restoreLastUsbCamera(); // An explicit disconnect survives restart.
        QVERIFY(!window.isCameraOpenPending && !window.CameraTimer.isActive());
        variables.updateBatchScoped("cli_test", {
            {"Camera.LastOpenUsb", cameraId}, {cameraId + ".ReopenAtStartup", false}
        });
        window.restoreLastUsbCamera();
        QVERIFY(!window.isCameraOpenPending && !window.CameraTimer.isActive());
        window.m_visionPage->ui->cbSelectedDetecting->setCurrentText(QStringLiteral("detect0"));
        QVERIFY(log.toPlainText().contains(
            QStringLiteral("Saved serial port %1 is unavailable").arg(missingPort)));
        QVERIFY(!log.toPlainText().contains(QStringLiteral("Camera mapping invalidated:")));
        auto* detectorSettings = window.findChild<QTabWidget*>(QStringLiteral("detectorSettingsTabs"));
        auto* detectorToggle = window.findChild<QToolButton*>(QStringLiteral("detectorSettingsToggle"));
        QVERIFY(detectorSettings);
        QVERIFY(detectorToggle);
        QVERIFY(detectorSettings->isAncestorOf(window.m_visionPage->ui->gbCameraVariable));
        QVERIFY(detectorSettings->isAncestorOf(window.m_visionPage->ui->saObjectDetecting));
        QVERIFY(!detectorSettings->isAncestorOf(window.m_visionPage->ui->gvImageViewer));
        QVERIFY(!window.m_visionPage->ui->saObjectDetecting->isAncestorOf(window.m_visionPage->ui->gvImageViewer));
        detectorToggle->click();
        QVERIFY(window.m_visionPage->ui->fObjectDetectingTool->isHidden());
        QVERIFY(!window.m_visionPage->ui->gbImageViewer->isHidden());
        detectorToggle->click();
        auto* objectsScroll = detectorSettings->findChild<QScrollArea*>(QStringLiteral("detectorObjectsScroll"));
        auto* conveyorMap = window.m_visionPage->ui->wConveyorCanvas->findChild<QWidget*>(QStringLiteral("detectorConveyorMap"));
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
        QVERIFY(detectorSettings->widget(0) == window.m_visionPage->ui->saObjectDetecting);
        QVERIFY(detectorSettings->widget(4) == objectsScroll);
        QVERIFY(!window.m_visionPage->ui->pbCropTool->isHidden() && !window.m_visionPage->ui->pbWarpTool->isHidden());
        QVERIFY(window.m_visionPage->ui->pbFilterTool->isHidden() && window.m_visionPage->ui->pbCalibrateImageMapping->isHidden() &&
                window.m_visionPage->ui->pbMappingPointTool->isHidden());
        steps.at(1)->click();
        QCOMPARE(detectorSettings->currentIndex(), 1);
        QVERIFY(!window.m_visionPage->ui->pbFilterTool->isHidden() && window.m_visionPage->ui->pbCropTool->isHidden());
        // Choosing a step brings back a hidden settings panel.
        detectorToggle->click();
        QVERIFY(window.m_visionPage->ui->fObjectDetectingTool->isHidden());
        steps.at(4)->click();
        QVERIFY(!window.m_visionPage->ui->fObjectDetectingTool->isHidden());
        QVERIFY(detectorSettings->currentWidget() == objectsScroll);
        QVERIFY(steps.at(4)->isChecked() && !steps.at(1)->isChecked());
        QVERIFY(!window.m_visionPage->ui->pbMappingPointTool->isHidden() && window.m_visionPage->ui->pbFilterTool->isHidden());
        // The job selector sits in the toolbar next to the camera.
        QVERIFY(window.findChild<QWidget*>(QStringLiteral("detectorToolbar"))
                    ->isAncestorOf(window.m_visionPage->ui->cbSelectedDetecting));
        QCOMPARE(window.m_visionPage->ui->label_191->text(), QStringLiteral("Job"));
        steps.at(0)->click();
        auto* trackedTools = window.findChild<QWidget*>("trackedTools");
        auto* trackedToolsToggle = window.findChild<QToolButton*>("trackedToolsToggle");
        QVERIFY(trackedTools && trackedToolsToggle && trackedTools->isHidden());
        QVERIFY(!window.m_visionPage->ui->lblObjectCount->isHidden());
        trackedToolsToggle->click();
        QVERIFY(!trackedTools->isHidden());
        trackedToolsToggle->click();
        for (int column = 0; column < window.m_visionPage->ui->tvObjectTable->model()->columnCount(); ++column) {
            const bool visible = column == ObjectInfoModel::Uid || column == ObjectInfoModel::X ||
                                 column == ObjectInfoModel::Y || column == ObjectInfoModel::State;
            QCOMPARE(window.m_visionPage->ui->tvObjectTable->isColumnHidden(column), !visible);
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
        QVERIFY(window.m_visionPage->ui->wConveyorCanvas->minimumWidth() <= 200);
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
        auto* liveView = window.findChild<QToolButton*>(QStringLiteral("visionFrameAction"));
        QVERIFY(pipeline && detected && modes && liveView);
        pipeline->configureAutoResize(false);
        pipeline->configureWarpCrop(false, false);
        // Initialize the viewer's geometry before applying the test detector limits.
        window.m_visionPage->ui->gvImageViewer->SetImage(QPixmap(200, 120));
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
        QCOMPARE(window.m_visionPage->ui->tvObjectTable->model()->rowCount(), 0);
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
        QTRY_COMPARE(window.m_visionPage->ui->tvObjectTable->model()->rowCount(), 1);
        QCOMPARE(detected->rowCount(), 1);
        QVERIFY(QMetaObject::invokeMethod(target, &Tracking::ClearTrackedObjects, Qt::QueuedConnection));
        QTRY_COMPARE(window.m_visionPage->ui->tvObjectTable->model()->rowCount(), 0);
        pipeline->resetFrameJobs(QStringLiteral("Detector changed"));
        QCOMPARE(detected->rowCount(), 0);
        window.m_visionPage->ui->leCaptureInterval->setText("5000");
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
        auto* viewer = window.m_visionPage->ui->gvImageViewer;
        auto* readXY = window.m_visionPage->ui->pbMappingPointTool;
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
        QVERIFY(readXY->geometry().left() >= window.m_visionPage->ui->pbCalibrateImageMapping->geometry().right());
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
        QTRY_COMPARE(window.m_visionPage->ui->tvObjectTable->model()->rowCount(), 1);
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
        QTRY_COMPARE(window.m_visionPage->ui->tvObjectTable->model()->rowCount(), 0);
        QVERIFY(QMetaObject::invokeMethod(target, &Tracking::ClearTrackedObjects, Qt::QueuedConnection));
        QTRY_COMPARE(window.m_visionPage->ui->tvObjectTable->model()->rowCount(), 0);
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

        const QString clean = window.m_programCodePage->ui->pteGcodeArea->toPlainText();
        window.m_programCodePage->ui->pteGcodeArea->insertPlainText("; unsaved edit\n");
        const QString draft = window.m_programCodePage->ui->pteGcodeArea->toPlainText();
        QLocalSocket dirty;
        request(dirty, runRequest("#CliTest.Value = 0"));
        const auto rejected = readEvent(dirty);
        QCOMPARE(rejected.value("event").toString(), "error");
        QVERIFY(rejected.value("message").toString().contains("unsaved"));
        QCOMPARE(window.m_programCodePage->ui->pteGcodeArea->toPlainText(), draft);
        QCOMPARE(hardware.count(), 0);

        window.m_programCodePage->ui->pteGcodeArea->setPlainText(clean);
        QLocalSocket assertion;
        request(assertion, runRequest("M98 Passert(0, \"intentional test failure\")\n#CliTest.AfterAssertion = 1"));
        QCOMPARE(readEvent(assertion).value("event").toString(), "accepted");
        do { result = readEvent(assertion); }
        while (!result.isEmpty() && result.value("event") != "finished");
        QCOMPARE(result.value("event").toString(), "finished");
        QVERIFY(!result.value("success").toBool());
        QVERIFY(result.value("message").toString().contains("Line 1: intentional test failure"));
        QVERIFY(!VariableManager::instance().containsFullKeyScoped("cli_test", "CliTest.AfterAssertion"));
        QTRY_COMPARE(window.cellStateName(), QStringLiteral("Ready"));
        QCOMPARE(hardware.count(), 0);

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
            QLocalSocket blockedRun;
            request(blockedRun, runRequest("#CliTest.Value = 0"));
            const auto blocked = readEvent(blockedRun);
            QCOMPARE(blocked.value("event").toString(), "error");
            QVERIFY(blocked.value("message").toString().contains("cell"));
            QLocalSocket unsafeReset;
            request(unsafeReset, {{"command", "reset-fault"}, {"project", "cli_test"}});
            const auto unsafeResetResult = readEvent(unsafeReset);
            QCOMPARE(unsafeResetResult.value("event").toString(), "error");
            QVERIFY(unsafeResetResult.value("message").toString().contains("confirm-safe"));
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
