#include <cstdio>
#include "CameraCaptureProcess.h"
#include "CameraSetupPanel.h"
#include "UsbCameraPicker.h"
#include "CellSimulation.h"
#include "MultiCameraVision.h"
#include "MultiCameraVisionWorkspace.h"
#include "UiTheme.h"
#include "VariableManager.h"
#include "VisionCameraSession.h"
#include "ExternalDetector.h"
#include <QBuffer>
#include "VisionGeometry.h"
#include "VisionObjectTracker.h"
#include "VisionRecipe.h"
#include "VisionScriptBridge.h"
#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QtTest>
#include <QSemaphore>
#include <QScopeGuard>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>
#include <opencv2/videoio.hpp>
using namespace MultiVision;
namespace
{
cv::Mat image(int x = 30)
{
    cv::Mat m(160, 240, CV_8UC3, cv::Scalar());
    cv::rectangle(m, {x, 40, 25, 20}, {255, 255, 255}, -1);
    return m;
}
Config config(QString id = "a")
{
    Config c;
    c.id = id;
    c.name = id;
    c.blobs = true;
    c.minArea = 50;
    c.fps = 30;
    return c;
}
qint64 now()
{
    QElapsedTimer timer;
    timer.start();
    return timer.msecsSinceReference();
}
Result latest(QSignalSpy& spy)
{
    return qvariant_cast<Result>(spy.last().first());
}
} // namespace
class Test final : public QObject
{
    Q_OBJECT
  private slots:
    void webcamPickerKeepsIdentityAcrossReorderAndUnplug()
    {
        UsbCameraPicker picker;
        picker.setDevices({{"one","Webcam",0},{"two","Webcam",1}});
        picker.setSelection("two",1); QVERIFY(picker.available());
        picker.setDevices({{"two","Webcam",0},{"one","Webcam",1}});
        QCOMPARE(picker.deviceId(),QString("two"));QCOMPARE(picker.index(),0);
        picker.setDevices({{"one","Webcam",0}});
        QCOMPARE(picker.deviceId(),QString("two"));QVERIFY(!picker.available());
        QVERIFY(picker.combo->currentText().contains("unplugged"));
        picker.setDevices({{"one","Webcam",0},{"two","Webcam",1}});
        QVERIFY(picker.available());QCOMPARE(picker.deviceId(),QString("two"));
    }
    void webcamIdentityPersistsAndInvalidatesMapping()
    {
        auto c=config();c.source="USB camera";c.cameraDeviceId="first";
        QCOMPARE(Config::fromJson(c.toJson()).cameraDeviceId,QString("first"));
        c.geometry["mapping"]=QJsonObject{{"matrix",QJsonArray{1,0,0,0,1,0,0,0,1}},{"width",240},{"height",160}};
        VisionCameraSession session(c);c.cameraIndex=2;session.setConfig(c);
        QVERIFY(session.config().geometry.contains("mapping")); // Enumeration order is not identity.
        c.cameraDeviceId="second";session.setConfig(c);
        QVERIFY(!session.config().geometry.contains("mapping"));QVERIFY(!session.running());
        MultiCameraVisionWorkspace workspace("usb-identity-test");
        workspace.setCameraConfiguration(c);
        const auto before=workspace.calibrationContext();
        c.cameraIndex=5;workspace.setCameraConfiguration(c);
        QCOMPARE(workspace.calibrationContext(),before);
        VariableManager::instance().removeVarScoped("usb-identity-test");
    }
    void setupStartAppliesNamedWebcamInOneStep()
    {
        CameraSetupPanel panel;auto c=config();panel.setCameras({c},c.id);
        auto* source=panel.findChild<QComboBox*>("setupSource");source->setCurrentText("USB camera");
        auto* picker=dynamic_cast<UsbCameraPicker*>(panel.findChild<QWidget*>("setupUsbCamera"));QVERIFY(picker);
        picker->setDevices({{"one","USB webcam",0},{"two","USB webcam",1}});picker->setSelection("two",1);
        Config applied;
        connect(&panel,&CameraSetupPanel::applyRequested,&panel,[&](const Config& value){applied=value;panel.configCommitted(value);});
        QSignalSpy run(&panel,&CameraSetupPanel::runRequested);
        panel.findChild<QPushButton*>("setupRun")->click();
        QCOMPARE(applied.source,QString("USB camera"));QCOMPARE(applied.cameraDeviceId,QString("two"));
        QCOMPARE(run.size(),1);QVERIFY(!panel.findChild<QPushButton*>("setupApply")->isEnabled());
    }
    void reusingCameraSlotRefreshesSetupBeforeApplyingImageChanges()
    {
        const auto scope = "camera-source-update-" + QUuid::createUuid().toString();
        const auto cleanup = qScopeGuard([&] { VariableManager::instance().removeVarScoped(scope); });
        MultiCameraVisionWorkspace workspace(scope);
        auto* session = workspace.findChild<VisionCameraSession*>();
        auto* panel = workspace.setupWidget();
        auto* source = panel->findChild<QComboBox*>("setupSource");
        auto* name = panel->findChild<QLineEdit*>("setupName");
        auto* apply = panel->findChild<QPushButton*>("setupApply");
        auto config = session->config();
        QCOMPARE(source->currentText(), QString("Current camera"));
        config.name = "USB test webcam";
        config.source = "USB camera";
        config.cameraDeviceId = "test-camera";
        workspace.setCameraConfiguration(config);
        QCOMPARE(workspace.findChildren<VisionCameraSession*>().size(), 1);
        QCOMPARE(source->currentText(), config.source);
        QCOMPARE(name->text(), config.name);
        auto* width = panel->findChild<QSpinBox*>("setupWidth");
        QVERIFY(width);
        width->setValue(800);
        QVERIFY(apply->isEnabled());
        apply->click();
        QCOMPARE(session->config().cameraDeviceId, config.cameraDeviceId);
        QCOMPARE(session->config().source, config.source);
        QCOMPARE(session->config().geometry["width"].toInt(), 800);
    }
    void setupApplyAndStartRejectsInvalidSources()
    {
        CameraSetupPanel panel;
        const auto camera = config();
        panel.setCameras({camera}, camera.id);
        auto* source = panel.findChild<QComboBox*>("setupSource");
        auto* address = panel.findChild<QLineEdit*>("setupAddress");
        auto* apply = panel.findChild<QPushButton*>("setupApply");
        auto* run = panel.findChild<QPushButton*>("setupRun");
        QSignalSpy applied(&panel, &CameraSetupPanel::applyRequested);
        QSignalSpy started(&panel, &CameraSetupPanel::runRequested);
        source->setCurrentText("Stream URL");
        for (const auto& invalid : {QString(), QStringLiteral("file:///tmp/video.mp4")}) {
            address->clear();
            QTest::keyClicks(address, invalid);
            apply->click();
            run->click();
            QVERIFY(applied.isEmpty());
            QVERIFY(started.isEmpty());
            QVERIFY(apply->isEnabled());
        }
        address->clear();
        QTest::keyClicks(address, "rtsp://localhost/camera");
        connect(&panel, &CameraSetupPanel::applyRequested, &panel, &CameraSetupPanel::configCommitted);
        run->click();
        QCOMPARE(applied.size(), 1);
        QCOMPARE(started.size(), 1);
    }
    void namedWebcamReconnectsOnlyItsOwnTile()
    {
        const auto scope = "webcam-replug-" + QUuid::createUuid().toString();
        auto& variables = VariableManager::instance();
        const auto cleanup = qScopeGuard([&] { variables.removeVarScoped(scope); });
        auto camera = config("saved");
        camera.source = "USB camera";
        camera.cameraDeviceId = "test-saved-webcam";
        camera.startOnStartup = true;
        variables.updateVarScoped(scope, "Vision.Cameras", QString::fromUtf8(
            QJsonDocument(QJsonArray{camera.toJson()}).toJson(QJsonDocument::Compact)));
        MultiCameraVisionWorkspace workspace(scope);
        auto inventory = [&](const QList<UsbCameraPicker::Device>& devices) {
            return QMetaObject::invokeMethod(&workspace, "updateWebcamInventory", Qt::DirectConnection,
                Q_ARG(QList<UsbCameraPicker::Device>, devices), Q_ARG(bool, true));
        };
        auto* session = workspace.findChild<VisionCameraSession*>();
        auto* run = workspace.findChild<QToolButton*>("visionCameraRun");
        auto* status = workspace.findChild<QLabel*>("visionCameraStatus");
        QVERIFY(session && run && status);
        QSignalSpy states(session, &VisionCameraSession::stateChanged);
        QVERIFY(inventory({}));
        workspace.startConfiguredCameras();
        QCOMPARE(status->text(), QString("Offline"));
        QCOMPARE(run->text(), QString("Stop"));
        QVERIFY(states.isEmpty());
        QVERIFY(inventory({{"test-different-webcam", "Same name", 0}}));
        QVERIFY(states.isEmpty());
        QCOMPARE(session->config().cameraDeviceId, camera.cameraDeviceId);

        run->click(); // Explicit Stop cancels the pending reconnect.
        QCOMPARE(run->text(), QString("Start"));
        states.clear();
        const QList<UsbCameraPicker::Device> same{{camera.cameraDeviceId, "Same name", 4}};
        QVERIFY(inventory(same));
        QVERIFY(states.isEmpty());
        QVERIFY(inventory({}));
        run->click();
        QVERIFY(inventory(same));
        QTRY_VERIFY(!states.isEmpty()); // The saved endpoint gets a start attempt with no permission prompt.
        QCOMPARE(session->config().id, camera.id);
        QCOMPARE(session->config().cameraDeviceId, camera.cameraDeviceId);
        QCOMPARE(workspace.findChildren<VisionCameraSession*>().size(), 1);
    }
    void replaceWebcamKeepsSlotAndInvalidatesCalibration()
    {
        const auto scope = "webcam-replace-" + QUuid::createUuid().toString();
        auto& variables = VariableManager::instance();
        const auto cleanup = qScopeGuard([&] { variables.removeVarScoped(scope); });
        auto camera = config("saved");
        camera.source = "USB camera";
        camera.cameraDeviceId = "test-saved-webcam";
        camera.threshold = 42;
        camera.geometry = {{"lens", QJsonObject{{"samples", 12}}}, {"mapping", QJsonObject{{"width", 640}}}};
        auto occupied = camera;
        occupied.id = "other";
        occupied.cameraDeviceId = "test-other-webcam";
        variables.updateVarScoped(scope, "Vision.Cameras", QString::fromUtf8(
            QJsonDocument(QJsonArray{camera.toJson(), occupied.toJson()}).toJson(QJsonDocument::Compact)));
        MultiCameraVisionWorkspace workspace(scope);
        const QList<UsbCameraPicker::Device> devices{{occupied.cameraDeviceId, "In use", 0},
                                                     {"test-replacement", "Replacement", 1}};
        QVERIFY(QMetaObject::invokeMethod(&workspace, "updateWebcamInventory", Qt::DirectConnection,
            Q_ARG(QList<UsbCameraPicker::Device>, devices), Q_ARG(bool, true)));
        auto* replace = workspace.findChild<QToolButton*>("visionCameraReplace");
        QVERIFY(replace && !replace->isHidden());
        bool confirmationChecked = false;
        QTimer::singleShot(0, &workspace, [&] {
            auto* dialog = workspace.findChild<QDialog*>("visionReplaceCameraDialog");
            if (!dialog) {
                if (auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget())) modal->reject();
                return;
            }
            auto* choice = dialog->findChild<QComboBox*>("visionReplacementDevice");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            auto* confirm = buttons ? buttons->button(QDialogButtonBox::Ok) : nullptr;
            const auto warnings = dialog->findChildren<QLabel*>();
            confirmationChecked = choice && choice->count() == 1 && confirm && !confirm->isEnabled() &&
                std::any_of(warnings.begin(), warnings.end(), [](auto* label) {
                    return label->text().contains("calibration");
                });
            if (!confirmationChecked) { dialog->reject(); return; }
            choice->setCurrentIndex(0);
            confirm->click();
        });
        replace->click();
        QVERIFY(confirmationChecked);
        const auto sessions = workspace.findChildren<VisionCameraSession*>();
        QCOMPARE(sessions.size(), 2);
        const auto replaced = sessions.first()->config();
        QCOMPARE(replaced.id, camera.id);
        QCOMPARE(replaced.cameraDeviceId, QString("test-replacement"));
        QCOMPARE(replaced.threshold, camera.threshold);
        QVERIFY(!replaced.geometry.contains("lens"));
        QVERIFY(!replaced.geometry.contains("mapping"));
        QCOMPARE(sessions.last()->config().cameraDeviceId, occupied.cameraDeviceId);
        workspace.saveConfiguration();
        QCOMPARE(QJsonDocument::fromJson(variables.getVarScoped(scope, "Vision.Cameras").toString().toUtf8())
                     .array().first().toObject()["cameraDeviceId"].toString(), replaced.cameraDeviceId);
    }

    void externalEngineUsesMappingTrackingAndInspection()
    {
        auto c=config();c.external={{"enabled",true},{"mode","app"}};
        c.geometry={{"mapping",QJsonObject{{"width",240},{"height",160},{"target","robot0"},{"matrix",QJsonArray{2,0,0,0,3,0,0,0,1}}}}};
        c.inspection={{"enabled",true},{"algorithm","External"},{"minCount",1},{"maxCount",1},{"requireWorld",true}};
        c.confirmFrames=2;Engine engine;engine.configure(c);
        Object object{QRectF(30,40,24,20),"part","External",7,.95};object.pixelAngle=0;object.pixelAngleValid=true;object.angleAxial=false;
        QVector<Object> objects{object};auto r=engine.process(image(),1,now(),false,&objects,true);
        QCOMPARE(r.detections.size(),1);QCOMPARE(r.detections[0].algorithm,QString("External"));QVERIFY(r.detections[0].worldValid);
        QCOMPARE(r.detections[0].worldCenter,QPointF(84,150));QVERIFY(r.detections[0].worldAngleValid);QCOMPARE(r.verdict,QString("OK"));
        auto r2=engine.process(image(),2,r.capturedMs+50,false,&objects,true);QVERIFY(r2.tracks[0].confirmed);QCOMPARE(r2.tracks[0].uid,r.tracks[0].uid);
        auto review=engine.process(image(),3,r.capturedMs+100,true,&objects,true);QVERIFY(review.review);
        objects[0].confidence=.1;QCOMPARE(engine.process(image(),4,r.capturedMs+150,false,&objects,true).detections.size(),0);
        c.inspection = {{"enabled", true}, {"algorithm", "Blob"}, {"minCount", 0}, {"maxCount", 0}};
        c.counting = {{"enabled", true}, {"algorithm", "Blob"}};
        engine.configure(c);
        const auto inactive = engine.process(image(), 5, now(), false, &objects, true);
        QCOMPARE(inactive.verdict, QString("Error"));
        QCOMPARE(inactive.countingState, QString("Error"));
    }
    void externalChannelEnforcesOwnershipTicketsAndSchema()
    {
        ExternalDetector channel;auto c=config();c.external={{"enabled",true},{"mode","app"},{"timeoutMs",1000}};channel.configure(c,4,true,false);
        QString error;QVERIFY(!channel.request("one","bind",{{"mode","app"}},&error).isEmpty());QVERIFY(error.isEmpty());
        channel.request("two","bind",{{"mode","app"}},&error);QVERIFY(!error.isEmpty());
        auto image=QImage(240,160,QImage::Format_RGB888);image.fill(Qt::black);channel.offer(image,1,now(),4,false);
        auto frame=channel.request("one","next",{},&error);QVERIFY(error.isEmpty());QVERIFY(frame["available"].toBool());QVERIFY(!frame["payload"].toString().isEmpty());
        QVERIFY(!channel.request("one","next",{},&error)["available"].toBool());
        auto p=frame;p["objects"]=QJsonArray{QJsonObject{{"type",0},{"x",42},{"y",50},{"w",24},{"h",20},{"confidence",.95},{"angle",30},{"angleAxial",false}}};
        QSignalSpy accepted(&channel,&ExternalDetector::accepted);channel.request("two","submit",p,&error);QVERIFY(!error.isEmpty());QVERIFY(accepted.isEmpty());
        auto bad=p;bad["objects"]=QJsonArray{QJsonObject{{"type",0},{"x",900},{"y",50},{"w",24},{"h",20}}};channel.request("one","submit",bad,&error);QVERIFY(!error.isEmpty());QVERIFY(accepted.isEmpty());
        QVERIFY(channel.request("one","submit",p,&error)["accepted"].toBool());QVERIFY(error.isEmpty());QCOMPARE(accepted.size(),1);
        channel.request("one","submit",p,&error);QVERIFY(!error.isEmpty());QCOMPARE(accepted.size(),1);
        QVERIFY(channel.acceptsResult(frame["frameId"].toString().toULongLong(),4));
        channel.cancelOwner("one");QVERIFY(!channel.acceptsResult(frame["frameId"].toString().toULongLong(),4));
        channel.request("one","bind",{{"mode","app"}},&error);QVERIFY(error.isEmpty());
        channel.offer(image,2,now()-1001,4,false);QVERIFY(!channel.request("one","next",{},&error)["available"].toBool());
        channel.cancelOwner("one");QVERIFY(!channel.status()["connected"].toBool());
    }
    void externalOwnImagesAndReviewReachCameraWorker()
    {
        auto c=config();c.source="External";c.external={{"enabled",true},{"mode","own"}};c.geometry={{"width",240},{"height",160}};
        VisionCameraSession session(c);session.start();session.setPaused(true);auto* external=session.externalDetector();QString error;
        external->request("owner","bind",{{"mode","own"}},&error);QVERIFY(error.isEmpty());
        QTest::qWait(50);auto frame=external->request("owner","begin",{},&error);QVERIFY(error.isEmpty());
        QImage picture(240,160,QImage::Format_RGB888);picture.fill(Qt::black);QByteArray bytes;QBuffer buffer(&bytes);buffer.open(QIODevice::WriteOnly);QVERIFY(picture.save(&buffer,"JPG"));
        frame["payload"]=QString::fromLatin1(bytes.toBase64());frame["objects"]=QJsonArray{};
        QSignalSpy results(&session,&VisionCameraSession::resultReady);QVERIFY(external->request("owner","submit",frame,&error)["accepted"].toBool());QVERIFY(error.isEmpty());
        QVERIFY(!external->request("owner","begin",{},&error)["available"].toBool());QVERIFY(error.isEmpty());
        QTRY_COMPARE(results.size(),1);auto r=latest(results);QVERIFY(r.review);QVERIFY(r.tracks.isEmpty());QCOMPARE(r.image.size(),picture.size());
        auto oldFrame=external->request("owner","begin",{},&error);session.setConfig(c);external->request("owner","submit",oldFrame,&error);QVERIFY(!error.isEmpty());
        session.stop();QVERIFY(!external->status()["active"].toBool());
    }

    void captureProcessContainsFaults_data()
    {
        QTest::addColumn<QString>("mode");
        for (const auto& mode : {"open-hang", "read-hang", "crash", "bad-reply", "oversized"})
            QTest::newRow(mode) << QString(mode);
    }
    void captureProcessContainsFaults()
    {
        QFETCH(QString, mode);
        CameraCaptureProcess capture;
        capture.setExecutable(QCoreApplication::applicationFilePath(), {"--capture-fault-" + mode});
        capture.setTimeouts(2000, 150);
        QSignalSpy failed(&capture, &CameraCaptureProcess::failed);
        QSignalSpy opened(&capture, &CameraCaptureProcess::opened);
        int beats = 0;
        QTimer heartbeat; heartbeat.setInterval(10);
        connect(&heartbeat, &QTimer::timeout, &capture, [&] { ++beats; }); heartbeat.start();
        connect(&capture, &CameraCaptureProcess::opened, &capture, [&] {
            QVERIFY(capture.requestFrame());
            QVERIFY(!capture.requestFrame());
        });
        capture.open({{"source", "USB camera"}, {"index", 0}});
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 5000);
        QCOMPARE(opened.size(), mode == "read-hang" || mode == "crash" ? 1 : 0);
        QVERIFY(!capture.ready()); QVERIFY(!capture.pending());
        if (mode.endsWith("hang")) QVERIFY(beats >= 5);
        // Recovery is explicit and uses a fresh process, with no late reply.
        QTemporaryDir folder; QVERIFY(folder.isValid());
        const auto video = folder.filePath("reopen.avi");
        cv::VideoWriter writer(video.toStdString(), cv::VideoWriter::fourcc('M','J','P','G'), 15, {240,160});
        QVERIFY(writer.isOpened()); writer.write(image()); writer.release();
        capture.setExecutable(QCoreApplication::applicationFilePath(), {"--camera-capture-helper"});
        capture.setTimeouts(6000, 3000);
        int frames = 0;
        connect(&capture, &CameraCaptureProcess::frameReady, &capture,
            [&](const cv::Mat& frame, int, bool) { QCOMPARE(frame.cols, 240); QCOMPARE(frame.rows, 160); ++frames; });
        capture.open({{"source", "Image / video"}, {"address", video}});
        QTRY_COMPARE_WITH_TIMEOUT(frames, 1, 6000);
        QCOMPARE(failed.size(), 1);
        QElapsedTimer elapsed; elapsed.start(); capture.stop();
        QVERIFY(elapsed.elapsed() < 100);
        QVERIFY(!capture.ready());
    }
    void detectorEditKeepsPendingCameraOpen()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        const auto marker = folder.filePath("capture-attempts");
        QVERIFY(qputenv("DELTAX_TEST_CAPTURE_ATTEMPTS", QFile::encodeName(marker)));
        const auto restore = qScopeGuard([] { qunsetenv("DELTAX_TEST_CAPTURE_ATTEMPTS"); });
        auto c = config();
        c.source = "Image / video";
        c.address = folder.filePath("capture.avi");
        VisionCameraSession session(c);
        QSignalSpy states(&session, &VisionCameraSession::stateChanged);
        session.start();
        QTRY_COMPARE_WITH_TIMEOUT(QFileInfo(marker).size(), 1, 4000);

        c.minArea = 75;
        session.setConfig(c);

        QTRY_VERIFY_WITH_TIMEOUT(!session.running(), 4000);
        QCOMPARE(states.last().constFirst().toString(), QString("Test camera sent no frames"));
        QCOMPARE(QFileInfo(marker).size(), 1);
    }
    void manyCameraWorkersCoalesceAndKeepIndependentTracking()
    {
        QList<VisionCameraSession*> sessions;
        QList<QSignalSpy*> results;
        QObject owner;
        for (int i = 0; i < 8; ++i) {
            auto c = config(QString("load-%1").arg(i));
            auto* session = new VisionCameraSession(c, &owner);
            sessions.append(session);
            results.append(new QSignalSpy(session, &VisionCameraSession::resultReady));
            session->start();
        }
        // Flood each single-slot mailbox. Worker input cannot queue 200 frames.
        for (int pass = 0; pass < 20; ++pass) {
            for (int i = 0; i < sessions.size(); ++i)
                for (int frame = 0; frame < 200; ++frame)
                    sessions[i]->offerFrame(image(20 + (frame % 100)), now());
            for (auto* result : results) QTRY_VERIFY_WITH_TIMEOUT(!result->isEmpty(), 3000);
            for (int i = 0; i < sessions.size(); ++i) {
                QCOMPARE(latest(*results[i]).cameraId, QString("load-%1").arg(i));
                QVERIFY(latest(*results[i]).errors.isEmpty());
                results[i]->clear();
            }
        }
        WorkerQuiescence quiescence;
        QList<WorkerQuiescence::Task> tasks;
        for (auto* session : sessions) tasks.append(session->shutdownTask());
        QString error;
        QVERIFY2(quiescence.wait(tasks, 3000, &error), qPrintable(error));
        for (auto* session : sessions) session->requestShutdown();
        qDeleteAll(results);
    }
    void removingStalledCameraKeepsGuiResponsiveAndRetainsWorker()
    {
        const QString scope = "camera-removal-" + QUuid::createUuid().toString(QUuid::Id128);
        MultiCameraVisionWorkspace workspace(scope);
        QPointer<VisionCameraSession> session = workspace.findChild<VisionCameraSession*>();
        QVERIFY(session);
        const auto task = session->shutdownTask();
        QSemaphore entered, release;
        QPointer<QThread> workerThread = task.worker->thread();
        const auto cleanup = qScopeGuard([&] {
            release.release();
            if (workerThread) { workerThread->quit(); workerThread->wait(5000); }
        });
        QMetaObject::invokeMethod(task.worker, [&] { entered.release(); release.acquire(); }, Qt::QueuedConnection);
        QVERIFY(entered.tryAcquire(1, 2000));
        auto* remove = workspace.findChild<QAction*>("visionCameraRemove");
        QVERIFY(remove);
        QElapsedTimer elapsed; elapsed.start();
        remove->trigger();
        QVERIFY(elapsed.elapsed() < 250);
        QVERIFY(session); // Ownership remains while the acquisition call is blocked.
        QVERIFY(workspace.calibrationContext().isEmpty());
        WorkerQuiescence preflight; QString error;
        QVERIFY(!preflight.wait(workspace.shutdownTasks(), 50, &error));
        QVERIFY(error.contains("Camera"));
        int beats = 0; QTimer heartbeat;
        connect(&heartbeat, &QTimer::timeout, this, [&] { ++beats; }); heartbeat.start(5);
        QTest::qWait(40); QVERIFY(beats > 0);
        release.release();
        QTRY_VERIFY(session.isNull());
        QVERIFY(preflight.wait(workspace.shutdownTasks(), 50, &error));
        VariableManager::instance().removeVarScoped(scope);
    }
    void simulationRejectsUnsafeMovesAndPreservesHeldPart()
    {
        auto m=CellSimulation::create("simulation-motion-test");QString error;
        QVERIFY(m->command("robot1","G01 X0").startsWith("error:"));
        QVERIFY(m->command("robot0","G01 X200").startsWith("error:"));
        QCOMPARE(m->snapshot()["x"].toDouble(),0.);
        QCOMPARE(m->command("robot0","G01 X-105 Y-60 Z-200"),QString("Ok"));
        QCOMPARE(m->command("robot0","G01 Z-250"),QString("Ok"));
        QVERIFY(m->command("robot0","G01 X40").startsWith("error:"));
        QCOMPARE(m->command("robot0","M03 D0"),QString("Ok"));
        QVERIFY(m->snapshot()["held"].toBool());
        QVERIFY(!m->reset(&error));
        QVERIFY(m->command("robot0","M05 D0").startsWith("error:"));
        QVERIFY(m->snapshot()["held"].toBool());
        QCOMPARE(m->command("robot0","M205 S0"),QString("Ok"));
        QVERIFY(m->snapshot()["held"].toBool());
        QCOMPARE(m->command("robot0","G01 Z-200"),QString("Ok"));
        QCOMPARE(m->command("robot0","G01 X40 Y-30"),QString("Ok"));
        QCOMPARE(m->command("robot0","G01 Z-250"),QString("Ok"));
        QCOMPARE(m->command("robot0","M05 D0"),QString("Ok"));
        QCOMPARE(m->snapshot()["placed"].toInt(),1);
        Automation::Recipe r;r.destination={40,-30,-250,0,0,0};r.destinationGrid={2,3,1,30,30,10};r.source.z=-250;
        QVERIFY(m->configureTray(r,&error));QCOMPARE(m->snapshot()["placed"].toInt(),1);
        r.destination.x=50;QVERIFY(!m->configureTray(r,&error));
        QVERIFY(m->reset(&error));QCOMPARE(m->snapshot()["placed"].toInt(),0);
    }
    void simulationFaultsAndCellsAreIndependent()
    {
        auto m=CellSimulation::create("simulation-fault-test"),other=CellSimulation::create("simulation-independent");
        m->fault("camera");QVERIFY(m->cameraFrame().empty());QVERIFY(!other->cameraFrame().empty());
        m->fault("camera",false);QVERIFY(!m->cameraFrame().empty());
        m->fault("empty");m->fault("jam");m->command("robot0","M03 D1");
        QCOMPARE(m->snapshot()["remaining"].toInt(),0);QCOMPARE(other->snapshot()["remaining"].toInt(),6);
        m->fault("jam",false);m->command("robot0","M03 D1");QCOMPARE(m->snapshot()["remaining"].toInt(),6);
        m->command("robot0","M05 D1");QVERIFY(!m->snapshot()["vibrating"].toBool());
        m->fault("grip");m->command("robot0","G01 X-105 Y-60 Z-200");m->command("robot0","G01 Z-250");
        m->command("robot0","M03 D0");QVERIFY(!m->snapshot()["held"].toBool());
        m->command("robot0","M03 D0");QVERIFY(m->snapshot()["held"].toBool());
        m->fault("release");QVERIFY(!m->snapshot()["held"].toBool());QCOMPARE(m->snapshot()["remaining"].toInt(),6);
    }
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        UiTheme::apply(*qApp, "Dark");
    }
    void configRoundTrip()
    {
        auto c = config();
        c.templates = true;
        c.yolo = true;
        c.qr = true;
        c.orientation = true;
        // User-provided Unicode paths must round-trip without translation.
        c.patterns = {{"part", "/tmp/\u65e5\u672c.png", false}};
        c.labels = {"a", "b"};
        c.classes = {0, 2};
        c.source = "Orange Pi";
        c.address = "http://192.168.1.2:5000";
        c.predictMotion = false;
        c.confirmFrames = 4;
        c.counting = {
            {"enabled", true}, {"axis", "Horizontal"}, {"position", .35}, {"direction", "Reverse"}};
        QCOMPARE(Config::fromJson(c.toJson()).toJson(), c.toJson());
        auto invalid = c.toJson();
        invalid["fps"] = 0;
        invalid["inputSize"] = 639;
        invalid["minArea"] = 500;
        invalid["maxArea"] = 2;
        const auto normalized = Config::fromJson(invalid);
        QCOMPARE(normalized.fps, 1);
        QCOMPARE(normalized.inputSize, 608);
        QCOMPARE(normalized.maxArea, 500);
    }
    void geometryTransformsDoNotMutateSharedFrames()
    {
        auto input = image();
        const auto original = input.clone();
        auto output = VisionGeometry::transform(
            input, {{"rotation", 90}, {"flipX", true}, {"roi", QJsonArray{0., 0., .5, 1.}}});
        QCOMPARE(output.cols, 80);
        QCOMPARE(output.rows, 240);
        QCOMPARE(cv::norm(input, original, cv::NORM_INF), 0.);
        output.setTo(cv::Scalar(99, 99, 99));
        QCOMPARE(cv::norm(input, original, cv::NORM_INF), 0.);
    }
    void coordinateMappingAndInvalidation()
    {
        QString error;
        auto map = VisionGeometry::mapping({{0, 0}, {200, 0}, {200, 100}, {0, 100}},
                                           {{10, 20}, {110, 20}, {110, 70}, {10, 70}},
                                           QSize(240, 160), "robot0", &error);
        QVERIFY2(!map.isEmpty(), qPrintable(error));
        QPointF p;
        QVERIFY(VisionGeometry::mapPoint(map, QSize(240, 160), {100, 50}, &p));
        QVERIFY(QLineF(p, {60, 45}).length() < .0001);
        QVERIFY(!VisionGeometry::mapPoint(map, QSize(640, 480), {100, 50}, &p));
        QVERIFY(VisionGeometry::mapping({{0, 0}, {1, 0}, {2, 0}, {3, 0}},
                                        {{0, 0}, {1, 0}, {2, 0}, {3, 0}}, QSize(240, 160), "",
                                        &error)
                    .isEmpty());
        auto c = config();
        c.geometry = {{"mapping", map}};
        VisionCameraSession session(c);
        c.geometry["width"] = 640;
        c.geometry["height"] = 480;
        c.geometry["rotation"] = 0;
        c.geometry["flipX"] = false;
        session.setConfig(c);
        QVERIFY(session.config().geometry.contains("mapping"));
        Engine engine;
        engine.configure(session.config());
        auto result = engine.process(image(), 1, 1000);
        QVERIFY(result.detections.first().worldValid);
        QCOMPARE(result.coordinateTarget, QString("robot0"));
        QCOMPARE(Config::fromJson(c.toJson()).geometry, c.geometry);
        c.geometry["rotation"] = 90;
        session.setConfig(c);
        QVERIFY(!session.config().geometry.contains("mapping"));
        c = session.config();
        c.geometry["mapping"] = map;
        c.geometry["lens"] = QJsonObject{{"samples", 8}};
        session.setConfig(c);
        c = session.config();
        c.source = "USB camera";
        session.setConfig(c);
        QVERIFY(!session.config().geometry.contains("lens"));
        QVERIFY(!session.config().geometry.contains("mapping"));
    }
    void invalidLensPreventsDetections()
    {
        auto c = config();
        c.geometry["lens"] = QJsonObject{{"width", 999}, {"height", 999}};
        Engine engine;
        engine.configure(c);
        auto result = engine.process(image(), 1, 1000);
        QVERIFY(!result.errors.isEmpty());
        QVERIFY(result.detections.isEmpty());
        QVERIFY(!result.rawImage.isNull());
    }
    void setupDraftsAreIsolatedAndFreezeIsViewOnly()
    {
        CameraSetupPanel panel;
        auto a = config("a"), b = config("b");
        panel.setCameras({a, b}, "a");
        panel.resize(1100, 700);
        panel.show();
        auto name = panel.findChild<QLineEdit*>("setupName");
        auto apply = panel.findChild<QPushButton*>("setupApply");
        name->selectAll();
        QTest::keyClicks(name, "Overhead draft");
        QVERIFY(apply->isEnabled());
        panel.setCameras({a, b}, "b");
        QCOMPARE(name->text(), QString("b"));
        QVERIFY(!apply->isEnabled());
        panel.setCameras({a, b}, "a");
        QCOMPARE(name->text(), QString("Overhead draft"));
        QVERIFY(apply->isEnabled());
        Config committed;
        connect(&panel, &CameraSetupPanel::applyRequested, &panel,
                [&](const Config& c)
                {
                    committed = c;
                    panel.configCommitted(c);
                });
        apply->click();
        QCOMPARE(committed.id, QString("a"));
        QCOMPARE(committed.name, QString("Overhead draft"));
        QVERIFY(!apply->isEnabled());
        panel.setState("a", "Live", true);
        Engine engine;
        engine.configure(a);
        auto r = engine.process(image(), 1, 1000);
        panel.setFrame(r);
        QSignalSpy run(&panel, &CameraSetupPanel::runRequested);
        auto canvas = panel.findChild<QWidget*>("setupCanvas");
        auto freeze = panel.findChild<QPushButton*>("setupFreeze");
        freeze->click();
        auto before = canvas->grab().toImage();
        panel.setFrame(engine.process(image(100), 2, 1030));
        QCOMPARE(canvas->grab().toImage(), before);
        QCOMPARE(run.size(), 0);
        freeze->click();
        QVERIFY(canvas->grab().toImage() != before);
        auto region = panel.findChild<QPushButton*>("setupRegion");
        region->click();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier,
                          QPoint(canvas->width() / 3, canvas->height() / 3));
        QTest::mouseMove(canvas, QPoint(canvas->width() * 2 / 3, canvas->height() * 2 / 3));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier,
                            QPoint(canvas->width() * 2 / 3, canvas->height() * 2 / 3));
        QVERIFY(apply->isEnabled());
        QTest::keyClick(canvas, Qt::Key_Escape);
        apply->click();
        QVERIFY(!committed.geometry.contains("roi"));
        region->click();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier,
                          QPoint(canvas->width() / 3, canvas->height() / 3));
        QTest::mouseMove(canvas, QPoint(canvas->width() * 2 / 3, canvas->height() * 2 / 3));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier,
                            QPoint(canvas->width() * 2 / 3, canvas->height() * 2 / 3));
        apply->click();
        QVERIFY(committed.geometry.contains("roi"));
    }
    void coordinatesRequireFrameAndRecalculateAfterPointEdits()
    {
        CameraSetupPanel panel;
        const auto c = config();
        panel.setCameras({c}, c.id);
        panel.enableRobotPositionRead();
        panel.resize(1100, 700);
        panel.show();
        auto* tabs = panel.findChild<QTabWidget*>("setupSections");
        tabs->setCurrentIndex(3);
        auto* canvas = panel.findChild<QWidget*>("setupCanvas");
        auto* table = panel.findChild<QTableWidget*>("setupMappingPoints");
        auto* pick = panel.findChild<QPushButton*>("setupPickPoint");
        auto* read = panel.findChild<QPushButton*>("setupReadRobotXY");
        auto* solve = panel.findChild<QPushButton*>("setupCalculateMapping");
        auto* test = panel.findChild<QPushButton*>("setupTestPoint");
        auto* apply = panel.findChild<QPushButton*>("setupApply");
        auto* discard = panel.findChild<QPushButton*>("setupDiscard");
        QVERIFY(!pick->isEnabled() && !solve->isEnabled() && !test->isEnabled());

        Engine engine;
        engine.configure(c);
        const auto frame = engine.process(image(), 1, now());
        panel.setFrame(frame);
        QVERIFY(pick->isEnabled());
        const auto center = canvas->rect().center();
        const auto choose = [&](QPoint offset) {
            pick->click();
            QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, center + offset);
        };
        choose({-60, -45});
        QCOMPARE(table->currentRow(), 0);
        QCOMPARE(table->currentColumn(), 2);
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, center);
        QCOMPARE(table->rowCount(), 1);
        QVERIFY(read->isEnabled());
        QSignalSpy readRequest(&panel, &CameraSetupPanel::robotPositionRequested);
        read->click();
        QCOMPARE(readRequest.size(), 1);
        const auto request = readRequest.first().first().toULongLong();
        panel.completeRobotPositionRead(request, "robot0", {10, 20});
        QCOMPARE(table->item(0, 2)->text(), QString("10"));
        QCOMPARE(table->item(0, 3)->text(), QString("20"));
        QCOMPARE(panel.findChild<QLineEdit*>("setupCoordinateTarget")->text(), QString("robot0"));

        choose({60, -45});
        choose({60, 45});
        choose({-60, 45});
        const QPointF measured[] = {{10, 20}, {40, 20}, {40, 50}, {10, 50}};
        for (int row = 1; row < 4; ++row) {
            table->item(row, 2)->setText(QString::number(measured[row].x()));
            table->item(row, 3)->setText(QString::number(measured[row].y()));
        }
        QVERIFY(solve->isEnabled() && !test->isEnabled() && !apply->isEnabled());
        solve->click();
        QVERIFY(test->isEnabled() && apply->isEnabled());
        test->click();
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, center);
        QVERIFY(panel.findChild<QLabel*>("setupNotice")->text().contains("25.00, 35.00 mm"));
        table->item(0, 2)->setText("11");
        QVERIFY(!test->isEnabled() && !apply->isEnabled());
        QVERIFY(discard->isEnabled());
        discard->click();
        QCOMPARE(table->rowCount(), 0);
        QVERIFY(!apply->isEnabled() && !discard->isEnabled());
    }

    void automationCalibrationUpdatesLiveCameraAndSavedProfile()
    {
        const QString scope="calibration-camera-test-"+QUuid::createUuid().toString();
        QString id; QJsonObject geometry;
        {
            MultiCameraVisionWorkspace w(scope);
            auto* session=w.findChild<VisionCameraSession*>(); QVERIFY(session);
            id=session->config().id; geometry=session->config().geometry;
            geometry["mapping"]=QJsonObject{{"matrix",QJsonArray{2,0,10,0,3,20,0,0,1}},
                                           {"width",640},{"height",480},{"target","robot2"},{"rmsMm",.05}};
            const auto revision=session->revision(); QString error;
            QVERIFY2(w.applyCalibrationGeometry(id,geometry,&error),qPrintable(error));
            QVERIFY(session->revision()>revision);
            QCOMPARE(session->config().geometry,geometry);
            auto context=w.calibrationContext()[id].toObject();
            QCOMPARE(context["geometry"].toObject(),geometry); QCOMPARE(context["width"].toInt(),640);
            QVERIFY(!w.applyCalibrationGeometry("missing",geometry,&error));
        }
        { MultiCameraVisionWorkspace restored(scope);
          QCOMPARE(restored.findChild<VisionCameraSession*>()->config().geometry,geometry); }
        VariableManager::instance().removeVarScoped(scope,"Vision");
    }
    void setupWorkspaceUsesOneConfig()
    {
        const auto scope = "setup-test-" + QUuid::createUuid().toString();
        {
            MultiCameraVisionWorkspace w(scope);
            auto session = w.findChild<VisionCameraSession*>();
            auto panel = qobject_cast<CameraSetupPanel*>(w.setupWidget());
            QVERIFY(panel);
            auto name = panel->findChild<QLineEdit*>("setupName");
            name->selectAll();
            QTest::keyClicks(name, "Renamed source");
            panel->findChild<QPushButton*>("setupApply")->click();
            QCOMPARE(session->config().name, QString("Renamed source"));
            auto source = panel->findChild<QComboBox*>("setupSource");
            source->setCurrentText("USB camera");
            auto* picker = dynamic_cast<UsbCameraPicker*>(panel->findChild<QWidget*>("setupUsbCamera"));
            QVERIFY(picker);
            picker->setDevices({{"test-webcam", "Test webcam", 0}});
            picker->setSelection("test-webcam", 0);
            panel->findChild<QSpinBox*>("setupWidth")->setValue(1280);
            panel->findChild<QPushButton*>("setupApply")->click();
            QCOMPARE(session->config().source, QString("USB camera"));
            QCOMPARE(session->config().geometry["width"].toInt(), 1280);
        }
        {
            MultiCameraVisionWorkspace restored(scope);
            auto c = restored.findChild<VisionCameraSession*>()->config();
            QCOMPARE(c.name, QString("Renamed source"));
            QCOMPARE(c.geometry["width"].toInt(), 1280);
        }
        VariableManager::instance().removeVarScoped(scope, "Vision");
    }
    void setupLayouts_data()
    {
        QTest::addColumn<QString>("theme");
        QTest::addColumn<int>("width");
        for (auto theme : {"Dark", "Light"})
            for (auto width : {860, 1100, 1440})
                QTest::newRow(qPrintable(QString("%1-%2").arg(theme).arg(width)))
                    << QString(theme) << width;
    }
    void setupLayouts()
    {
        QFETCH(QString, theme);
        QFETCH(int, width);
        UiTheme::apply(*qApp, theme);
        CameraSetupPanel panel;
        panel.setCameras({config()}, "a");
        panel.resize(width, 620);
        panel.show();
        QTest::qWait(10);
        QVERIFY(panel.width() <= width);
        auto tabs = panel.findChild<QTabWidget*>("setupSections");
        for (int i = 0; i < tabs->count(); ++i)
        {
            tabs->setCurrentIndex(i);
            QCoreApplication::processEvents();
            auto apply = panel.findChild<QPushButton*>("setupApply");
            QVERIFY(apply->isVisible());
            QVERIFY(panel.rect().contains(QRect(apply->mapTo(&panel, QPoint()), apply->size())));
        }
    }
    void scriptVariablePrefixesAreUnambiguous()
    {
        for (auto id : {QString("camera-a"), QString("camera_a"),
                        QUuid::createUuid().toString(QUuid::WithoutBraces)})
            QVERIFY(QRegularExpression("^[a-zA-Z_][a-zA-Z0-9_.]*$")
                        .match(MultiVision::variablePrefix(id))
                        .hasMatch());
        QVERIFY(MultiVision::variablePrefix("a-b") != MultiVision::variablePrefix("a_b"));
    }
    void colorMaskWrapsRedAndPreservesInput()
    {
        cv::Mat input(120, 200, CV_8UC3, cv::Scalar());
        cv::rectangle(input, {20, 30, 30, 30}, {0, 0, 255}, -1);
        cv::rectangle(input, {120, 30, 30, 30}, {255, 0, 0}, -1);
        auto original = input.clone();
        auto c = config();
        c.segmentation = {
            {"mode", "HSV"}, {"hMin", 170}, {"hMax", 10}, {"sMin", 100}, {"vMin", 100}};
        Engine engine;
        engine.configure(c);
        auto r = engine.process(input, 1, 1000);
        QCOMPARE(r.detections.size(), 1);
        QCOMPARE(r.detections.first().box.x(), 20.);
        QVERIFY(!r.maskImage.isNull());
        QCOMPARE(r.maskImage.pixelColor(25, 35), QColor(Qt::white));
        QCOMPARE(r.maskImage.pixelColor(125, 35), QColor(Qt::black));
        QCOMPARE(cv::norm(input, original, cv::NORM_INF), 0.);
        c.segmentation["blur"] = 9;
        engine.configure(c);
        r = engine.process(input, 2, 1030);
        QCOMPARE(r.image.pixelColor(20, 30), QColor(Qt::red));
    }
    void automaticThresholdAndMaskCleanup()
    {
        cv::Mat input(120, 200, CV_8UC3, cv::Scalar(30, 30, 30));
        cv::rectangle(input, {20, 30, 30, 30}, {90, 90, 90}, -1);
        cv::rectangle(input, {120, 30, 2, 2}, {90, 90, 90}, -1);
        auto c = config();
        c.minArea = 1;
        c.segmentation = {{"mode", "Otsu"}};
        Engine engine;
        engine.configure(c);
        auto r = engine.process(input, 1, 1000);
        QCOMPARE(r.detections.size(), 2);
        c.segmentation["morphology"] = "Open";
        c.segmentation["kernel"] = 5;
        engine.configure(c);
        r = engine.process(input, 2, 1030);
        QCOMPARE(r.detections.size(), 1);
        QVERIFY(r.detections.first().box.width() > 20);
        c.segmentation = {{"mode", "Adaptive"}, {"block", 20}, {"offset", 5}};
        engine.configure(c);
        r = engine.process(input, 3, 1060);
        QVERIFY(r.errors.isEmpty());
        QCOMPARE(r.maskImage.size(), QSize(200, 120));
    }
    void inspectionNeverPassesOnDetectorErrors()
    {
        auto c = config();
        c.inspection = {{"enabled", true}, {"algorithm", "Blob"}, {"minCount", 1}, {"maxCount", 1}};
        Engine engine;
        engine.configure(c);
        auto r = engine.process(image(), 1, 1000);
        QCOMPARE(r.verdict, QString("OK"));
        QCOMPARE(r.inspectionCount, 1);
        QCOMPARE(engine.process(cv::Mat::zeros(160, 240, CV_8UC3), 2, 1030).verdict, QString("NG"));
        c.inspection["label"] = "unknown";
        engine.configure(c);
        QCOMPARE(engine.process(image(), 3, 1060).verdict, QString("NG"));
        c.inspection["label"] = "";
        c.inspection["requireWorld"] = true;
        engine.configure(c);
        QCOMPARE(engine.process(image(), 4, 1090).verdict, QString("Error"));
        c.inspection["requireWorld"] = false;
        c.yolo = true;
        c.modelPath = "/nonexistent/model.onnx";
        engine.configure(c);
        QCOMPARE(engine.process(image(), 5, 1120).verdict, QString("Error"));
        c.yolo = false;
        c.blobs = false;
        c.inspection["minCount"] = 0;
        c.inspection["maxCount"] = 0;
        engine.configure(c);
        QCOMPARE(engine.process(image(), 6, 1150).verdict, QString("Error"));
        c.blobs = true;
        c.inspection["requireWorld"] = true;
        c.geometry["mapping"] = QJsonObject{{"width", 480}, {"height", 320},
                                           {"matrix", QJsonArray{1, 0, 0, 0, 1, 0, 0, 0, 1}}};
        const auto emptyFrame = cv::Mat::zeros(160, 240, CV_8UC3);
        engine.configure(c);
        QCOMPARE(engine.process(emptyFrame, 7, 1180).verdict, QString("Error"));
        auto mapping = c.geometry["mapping"].toObject();
        mapping["width"] = 240;
        mapping["height"] = 160;
        c.geometry["mapping"] = mapping;
        engine.configure(c);
        QCOMPARE(engine.process(emptyFrame, 8, 1210).verdict, QString("OK"));
        mapping["matrix"] = QJsonArray{1, 0, 0, 0, 0, 0, 0, 0, 1};
        c.geometry["mapping"] = mapping;
        engine.configure(c);
        QCOMPARE(engine.process(emptyFrame, 9, 1240).verdict, QString("Error"));
    }
    void reviewReprocessesOneFrameAndDoesNotConfirmTracks()
    {
        QTemporaryDir dir;
        auto path = dir.filePath("frame.png");
        QVERIFY(cv::imwrite(path.toStdString(), image()));
        auto c = config();
        c.source = "Image / video";
        c.address = path;
        VisionCameraSession session(c);
        QSignalSpy results(&session, &VisionCameraSession::resultReady);
        session.start();
        QTRY_VERIFY(results.size() >= 2);
        session.setPaused(true);
        QTRY_VERIFY(latest(results).review);
        const auto held = latest(results);
        QVERIFY(held.tracks.isEmpty());
        QVERIFY(!held.detections.first().confirmed);
        c.threshold = 255;
        session.setConfig(c);
        QTRY_COMPARE(latest(results).revision, session.revision());
        QCOMPARE(latest(results).frameId, held.frameId);
        QVERIFY(latest(results).detections.isEmpty());
        QVERIFY(latest(results).review);
        const int count = results.size();
        QTest::qWait(120);
        QCOMPARE(results.size(), count);
        session.setPaused(false);
        QTRY_VERIFY(!latest(results).review);
        QVERIFY(latest(results).frameId > held.frameId);
        session.stop();
    }
    void videoReviewStepsAndLoops()
    {
        QTemporaryDir dir;
        auto path = dir.filePath("frames.avi");
        cv::VideoWriter writer(path.toStdString(), cv::VideoWriter::fourcc('M', 'J', 'P', 'G'), 5,
                               {240, 160});
        QVERIFY(writer.isOpened());
        for (int i = 0; i < 6; ++i)
            writer.write(image(20 + i * 15));
        writer.release();
        auto c = config();
        c.source = "Image / video";
        c.address = path;
        c.fps = 5;
        VisionCameraSession session(c);
        QSignalSpy results(&session, &VisionCameraSession::resultReady);
        session.start();
        QTRY_VERIFY(!results.isEmpty());
        session.setPaused(true);
        QTRY_VERIFY(latest(results).review);
        const auto held = latest(results);
        QVERIFY(held.mediaFrames == 6);
        QVERIFY(held.mediaFrame < 5);
        session.step();
        QTRY_VERIFY(latest(results).mediaFrame > held.mediaFrame);
        QCOMPARE(latest(results).mediaFrame, held.mediaFrame + 1);
        QVERIFY(latest(results).review);
        c.loopVideo = true;
        session.setConfig(c);
        QTRY_COMPARE(latest(results).revision, session.revision());
        session.setPaused(false);
        QTRY_VERIFY_WITH_TIMEOUT(latest(results).frameId > 10, 5000);
        QVERIFY(session.running());
        session.stop();
    }
    void portableRecipePreservesCameraAndCalibration()
    {
        QTemporaryDir dir;
        const auto templatePath = dir.filePath("patch.png");
        QVERIFY(cv::imwrite(templatePath.toStdString(), image()(cv::Rect(25, 35, 35, 30))));
        auto c = config("source");
        c.cameraDeviceId = "recipe-source-device";
        c.startOnStartup = false;
        c.external = {{"enabled", true}, {"mode", "own"}, {"program", "/other-machine/detector"}};
        c.patterns = {{"part", templatePath, true}};
        c.templates = true;
        c.segmentation = {{"mode", "Otsu"}};
        c.inspection = {{"enabled", true}, {"minCount", 1}, {"maxCount", 3}};
        const auto path = dir.filePath("recipe.json");
        QString error;
        QVERIFY2(VisionRecipe::save(path, c, &error), qPrintable(error));
        QVERIFY(QFile::remove(templatePath));
        auto camera = config("target");
        camera.source = "USB camera";
        camera.cameraIndex = 7;
        camera.cameraDeviceId = "target-device";
        camera.startOnStartup = true;
        camera.external = {{"enabled", false}, {"program", "/this-machine/detector"}};
        camera.geometry = {{"rotation", 90}, {"mapping", QJsonObject{{"target", "robot1"}}}};
        Config loaded;
        QVERIFY2(VisionRecipe::load(path, camera, dir.filePath("assets"), &loaded, &error),
                 qPrintable(error));
        QCOMPARE(loaded.id, camera.id);
        QCOMPARE(loaded.source, camera.source);
        QCOMPARE(loaded.cameraIndex, 7);
        QCOMPARE(loaded.cameraDeviceId, camera.cameraDeviceId);
        QCOMPARE(loaded.startOnStartup, camera.startOnStartup);
        QCOMPARE(loaded.external["program"], camera.external["program"]);
        QVERIFY(!loaded.external["enabled"].toBool());
        QCOMPARE(loaded.geometry, camera.geometry);
        QCOMPARE(loaded.segmentation, c.segmentation);
        QVERIFY(QFileInfo::exists(loaded.patterns.first().path));
        auto runnable = loaded;
        runnable.geometry = {};
        Engine engine;
        engine.configure(runnable);
        auto result = engine.process(image(), 1, 1000);
        QVERIFY2(result.errors.isEmpty(), qPrintable(result.errors.join('\n')));
        QVERIFY(std::any_of(result.detections.begin(), result.detections.end(),
                            [](const Object& o) { return o.label == "part"; }));
        QFile bad(dir.filePath("bad.json"));
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("{\"format\":\"DeltaX.DetectorRecipe\",\"version\":999}");
        bad.close();
        auto before = loaded.toJson();
        QVERIFY(
            !VisionRecipe::load(bad.fileName(), camera, dir.filePath("assets"), &loaded, &error));
        QCOMPARE(loaded.toJson(), before);
    }
    void reviewAndStopClearRuntimePass()
    {
        QTemporaryDir dir;
        auto path = dir.filePath("frame.png");
        QVERIFY(cv::imwrite(path.toStdString(), image()));
        auto c = config("camera");
        c.source = "Image / video";
        c.address = path;
        c.inspection = {{"enabled", true}, {"minCount", 1}, {"maxCount", 1}};
        auto& vm = VariableManager::instance();
        const auto scope = "review-" + QUuid::createUuid().toString();
        vm.updateVarScoped(scope, "Vision.Cameras",
                           QString::fromUtf8(QJsonDocument(QJsonArray{c.toJson()}).toJson()));
        {
            MultiCameraVisionWorkspace w(scope);
            w.show();
            auto session = w.findChild<VisionCameraSession*>();
            session->start();
            QTRY_COMPARE(vm.getVarScoped(scope, "vision.camera.Pass").toInt(), 1);
            QCOMPARE(vm.getVarScoped(scope, "vision.camera.Ready").toInt(), 1);
            QCOMPARE(vm.getVarScoped(scope, MultiVision::variablePrefix(c.id) + ".Pass").toInt(),
                     1);
            w.findChild<QPushButton*>("visionReview")->click();
            QTRY_COMPARE(vm.getVarScoped(scope, "vision.camera.Pass").toInt(), 0);
            QCOMPARE(vm.getVarScoped(scope, "vision.camera.Ready").toInt(), 0);
            QTRY_VERIFY(QJsonDocument::fromJson(
                            vm.getVarScoped(scope, "vision.camera.Objects").toString().toUtf8())
                            .object()["review"]
                            .toBool());
            session->setPaused(false);
            QTRY_COMPARE(vm.getVarScoped(scope, "vision.camera.Pass").toInt(), 1);
            session->stop();
            QCOMPARE(vm.getVarScoped(scope, "vision.camera.Pass").toInt(), 0);
            QCOMPARE(vm.getVarScoped(scope, "vision.camera.Ready").toInt(), 0);
        }
        vm.removeVarScoped(scope, "Vision");
        vm.removeVarScoped(scope, "vision");
    }
    void globalAssociationPreservesBothTracks()
    {
        ObjectTracker tracker;
        auto c = config();
        c.matchDistance = 10;
        auto frame = [&](QList<double> xs, qint64 time)
        {
            Result r;
            r.capturedMs = time;
            for (auto x : xs)
            {
                Object o;
                o.algorithm = "Blob";
                o.label = "part";
                o.box = {x - 2, 20, 4, 4};
                r.detections.append(o);
            }
            tracker.update(c, r, {200, 100}, true);
            return r;
        };
        const auto initial = frame({10, 20}, 1000);
        const auto next = frame({16, 25}, 1030);
        QCOMPARE(next.detections[0].uid, initial.detections[0].uid);
        QCOMPARE(next.detections[1].uid, initial.detections[1].uid);
    }
    void motionPredictionSurvivesCrossingAndMissingFrame()
    {
        ObjectTracker tracker;
        auto c = config();
        c.matchDistance = 40;
        auto frame = [&](QList<double> xs, qint64 time)
        {
            Result r;
            r.capturedMs = time;
            for (auto x : xs)
            {
                Object o;
                o.algorithm = "Blob";
                o.box = {x - 2, 20, 4, 4};
                r.detections.append(o);
            }
            tracker.update(c, r, {200, 100}, true);
            return r;
        };
        const auto first = frame({30, 110}, 1000);
        frame({50, 90}, 1100);
        frame({}, 1200);
        const auto crossing = frame({90, 50}, 1300);
        QCOMPARE(crossing.detections[0].uid, first.detections[0].uid);
        QCOMPARE(crossing.detections[1].uid, first.detections[1].uid);
        QCOMPARE(crossing.tracks.size(), 2);
        QVERIFY(crossing.detections[0].confirmed);
        // Report observed centers, never predicted robot coordinates.
        QCOMPARE(crossing.detections[0].box.center().x(), 90.);
    }
    void crossingHysteresisDirectionsAndOncePerTrack()
    {
        ObjectTracker tracker;
        auto c = config();
        c.counting = {{"enabled", true},
                      {"axis", "Vertical"},
                      {"position", .5},
                      {"band", 3},
                      {"algorithm", "Blob"}};
        quint64 frameId = 0;
        auto frame = [&](double x, double y = 30)
        {
            Result r;
            r.frameId = ++frameId;
            r.capturedMs = 1000 + frameId * 40;
            Object o;
            o.algorithm = "Blob";
            o.label = "part";
            o.box = {x - 2, y - 2, 4, 4};
            r.detections.append(o);
            tracker.update(c, r, {200, 100}, true);
            return r;
        };
        frame(80);
        frame(90);
        QCOMPARE(frame(101).forwardCount, quint64(0));
        QCOMPARE(frame(99).forwardCount, quint64(0));
        const auto crossed = frame(106);
        QCOMPARE(crossed.forwardCount, quint64(1));
        QCOMPARE(crossed.crossings.size(), 1);
        frame(94);
        frame(106);
        QCOMPARE(frame(94).reverseCount, quint64(0));
        tracker.resetTracks();
        frame(120);
        frame(110);
        const auto reverse = frame(94);
        QCOMPARE(reverse.forwardCount, quint64(1));
        QCOMPARE(reverse.reverseCount, quint64(1));
        QCOMPARE(reverse.crossings.last().toObject()["direction"].toString(), QString("Reverse"));
        QCOMPARE(reverse.countEpoch, crossed.countEpoch);
        tracker.resetCounts();
        c.counting["axis"] = "Horizontal";
        c.counting["direction"] = "Forward";
        frame(60, 70);
        frame(60, 60);
        QCOMPARE(frame(60, 40).reverseCount, quint64(0));
        const auto down = frame(60, 60);
        QCOMPARE(down.forwardCount, quint64(1));
        QVERIFY(down.countEpoch != crossed.countEpoch);
    }
    void crossingErrorsReviewAndConfirmationDoNotCount()
    {
        ObjectTracker tracker;
        auto c = config();
        c.confirmFrames = 3;
        c.counting = {{"enabled", true}, {"algorithm", "Blob"}, {"label", "part"}};
        quint64 frameId = 0;
        auto frame = [&](double x, bool review = false, bool error = false, QString label = "part")
        {
            Result r;
            r.frameId = ++frameId;
            r.capturedMs = 1000 + frameId * 100;
            if (error)
                r.errors.append("Detector error");
            Object o;
            o.algorithm = "Blob";
            o.label = label;
            o.box = {x - 2, 20, 4, 4};
            r.detections.append(o);
            tracker.update(c, r, {200, 100}, !review);
            return r;
        };
        frame(80);
        QCOMPARE(frame(110).forwardCount, quint64(0));
        tracker.resetTracks();
        frame(70);
        frame(80);
        frame(90);
        QCOMPARE(frame(110, true).countingState, QString("Review"));
        QCOMPARE(frame(120).forwardCount, quint64(0));
        tracker.resetTracks();
        frame(70);
        frame(80);
        frame(90);
        QCOMPARE(frame(110, false, true).countingState, QString("Error"));
        QCOMPARE(frame(120).forwardCount, quint64(0));
        tracker.resetTracks();
        frame(70, false, false, "other");
        frame(80, false, false, "other");
        frame(90, false, false, "other");
        QCOMPARE(frame(110, false, false, "other").forwardCount, quint64(0));
        c.tracking = false;
        QCOMPARE(frame(120).countingState, QString("Error"));
    }
    void crossingHistoryIsBoundedAndIndependent()
    {
        ObjectTracker tracker, other;
        auto c = config();
        c.counting = {{"enabled", true}, {"algorithm", "Blob"}};
        quint64 id = 0;
        Result last;
        for (int item = 0; item < 120; ++item)
        {
            tracker.resetTracks();
            for (double x : {80., 90., 110.})
            {
                Result r;
                r.frameId = ++id;
                r.capturedMs = 1000 + id * 40;
                Object o;
                o.algorithm = "Blob";
                o.box = {x - 2, 20, 4, 4};
                r.detections.append(o);
                tracker.update(c, r, {200, 100}, true);
                last = r;
            }
        }
        QCOMPARE(last.forwardCount, quint64(120));
        QCOMPARE(last.crossings.size(), 100);
        QCOMPARE(last.crossings.first().toObject()["sequence"].toString(), QString("21"));
        QCOMPARE(last.crossings.last().toObject()["sequence"].toString(), QString("120"));
        Result empty;
        empty.capturedMs = 9000;
        other.update(c, empty, {200, 100}, true);
        QCOMPARE(empty.forwardCount, quint64(0));
        QVERIFY(empty.countEpoch != last.countEpoch);
        tracker.update(c, empty, {400, 100}, true);
        QCOMPARE(empty.forwardCount, quint64(0)); // Changing image geometry begins a new run.
    }
    void sessionCountingReviewResetAndRuntime()
    {
        const QString scope = "counter-test-" + QUuid::createUuid().toString();
        auto& vm = VariableManager::instance();
        auto c = config("count-camera");
        c.fps = 30;
        c.counting = {{"enabled", true}, {"algorithm", "Blob"}, {"position", .5}};
        vm.updateVarScoped(scope, "Vision.Cameras",
                           QString::fromUtf8(QJsonDocument(QJsonArray{c.toJson()}).toJson()));
        {
            MultiCameraVisionWorkspace w(scope);
            w.resize(1100, 760);
            w.show();
            auto session = w.findChild<VisionCameraSession*>();
            QVERIFY(session);
            QSignalSpy results(session, &VisionCameraSession::resultReady);
            session->start();
            QTest::qWait(50);
            for (int x : {60, 80, 115})
            {
                const int count = results.size();
                w.inputFrame(image(x), now());
                QTRY_VERIFY(results.size() > count);
            }
            QCOMPARE(latest(results).forwardCount, quint64(1));
            const auto prefix = variablePrefix(c.id);
            QTRY_COMPARE(vm.getVarScoped(scope, prefix + ".Crossed").toInt(), 1);
            QCOMPARE(vm.getVarScoped(scope, prefix + ".CountReady").toInt(), 1);
            const auto epoch = latest(results).countEpoch;
            w.findChild<QCheckBox*>("visionInspectionEnabled")->setChecked(true);
            QTRY_VERIFY(session->config().inspection.value("enabled").toBool());
            w.inputFrame(image(125), now());
            QTRY_COMPARE(latest(results).revision, session->revision());
            QCOMPARE(latest(results).countEpoch, epoch);
            QCOMPARE(latest(results).forwardCount, quint64(1));
            w.findChild<QPushButton*>("visionReview")->click();
            QTRY_VERIFY(latest(results).review);
            QCOMPARE(latest(results).forwardCount, quint64(1));
            QCOMPARE(latest(results).countEpoch, epoch);
            QTRY_COMPARE(vm.getVarScoped(scope, prefix + ".CountReady").toInt(), 0);
            session->resetCounts();
            QTRY_VERIFY(latest(results).countEpoch != epoch);
            QCOMPARE(latest(results).forwardCount, quint64(0));
            auto place = w.findChild<QPushButton*>("visionPlaceCountLine");
            QVERIFY(place);
            place->click();
            QWidget* preview = nullptr;
            for (auto widget : w.findChildren<QWidget*>())
                if (widget->accessibleName() == "Camera preview")
                    preview = widget;
            QVERIFY(preview);
            QSizeF fit(240, 160);
            fit.scale(preview->size(), Qt::KeepAspectRatio);
            QTest::mouseClick(
                preview, Qt::LeftButton, Qt::NoModifier,
                QPoint(qRound(preview->width() / 2. + fit.width() * .2), preview->height() / 2));
            QVERIFY(std::abs(session->config().counting.value("position").toDouble() - .7) < .005);
            session->stop();
        }
        vm.removeVarScoped(scope);
    }

    void sharedConveyorKeepsIdentityOutsideCameraAndTransformsEachRobot() {
        VisionScriptBridge b;auto c=config("shared");
        c.geometry["mapping"]=QJsonObject{{"target","conveyor0"},{"plane",QJsonArray{0,0,0}}};
        b.configure(c,1);b.registerEncoder(0);
        QSignalSpy replies(&b,&VisionScriptBridge::replied);
        auto call=[&](QString owner,QString action,QVariantMap args=QVariantMap{}) {b.request(1,owner,action,c.id,args);return replies.last()[2].toMap();};
        const auto time=now();b.encoderSample(0,0,time-100);b.encoderSample(0,0,time);
        const QJsonArray rotation{1,0,0,0,.8,-.6,0,.6,.8};
        for(int i=0;i<2;++i) {
            auto owner=QString::number(i);
            call(owner,"visionconveyor",{{"trackingId",0},{"directionX",0},{"directionY",1}});
            call(owner,"visionrobotframe",{{"robot","robot"+owner},{"transform",QJsonObject{{"rotation",rotation},{"origin",QJsonArray{10,-100*i,-250}}}.toVariantMap()}});
            QVERIFY2(replies.last()[3].toString().isEmpty(),qPrintable(replies.last()[3].toString()));
            call(owner,"visionqueue",{{"travelMm",1000},{"maxAgeMs",120000},{"mergeMm",3}});
            QVERIFY2(replies.last()[3].toString().isEmpty(),qPrintable(replies.last()[3].toString()));
        }
        Result r;r.cameraId=c.id;r.revision=1;r.frameId=1;r.capturedMs=time;r.coordinateTarget="conveyor0";r.image=QImage(10,10,QImage::Format_RGB888);
        Object a;a.uid=1;a.confirmed=a.worldValid=true;a.algorithm="Blob";a.worldCenter={20,10};
        auto z=a;z.uid=2;z.worldCenter={20,60};r.tracks=r.detections={a,z};b.update(r);
        QVariantMap zone{{"robot","robot0"},{"minX",0},{"maxX",50},{"minY",0},{"maxY",100}};
        const auto p0=call("0","visionpick",zone);QCOMPARE(p0["Found"].toInt(),1);QCOMPARE(p0["UID"].toString(),QString("2"));
        QCOMPARE(p0["X"].toDouble(),30.);QCOMPARE(p0["Y"].toDouble(),48.);QCOMPARE(p0["Z"].toDouble(),-214.);
        QCOMPARE(p0["NormalY"].toDouble(),-.6);QCOMPARE(p0["NormalZ"].toDouble(),.8);QCOMPARE(p0["CoordinateTarget"].toString(),QString("robot0"));
        zone["robot"]="robot1";zone["minY"]=-100;
        const auto p1=call("1","visionpick",zone);QCOMPARE(p1["Found"].toInt(),1);QCOMPARE(p1["UID"].toString(),QString("1"));
        QCOMPARE(p1["Y"].toDouble(),-92.);QCOMPARE(p1["Z"].toDouble(),-244.);
        call("1","visionrelease",{{"token",p1["Token"]}});
        // Neither object is in the camera anymore. The busy upstream worker holds UID 2;
        // robot1 can still take UID 1 from the shared encoder-backed queue.
        r.frameId++;r.tracks.clear();r.detections.clear();b.update(r);
        const auto offscreen=call("1","visionpick",zone);QCOMPARE(offscreen["UID"].toString(),QString("1"));
        call("0","visioncomplete",{{"token",p0["Token"]}});call("1","visioncomplete",{{"token",offscreen["Token"]}});
        // Tracker assigns a new ID to the same physical part. Encoder prediction
        // associates it with a consumed queue entry, so it cannot be picked again.
        z.uid=99;r.frameId++;r.tracks=r.detections={z};b.update(r);
        QCOMPARE(call("1","visionpick",zone)["Found"].toInt(),0);
        QCOMPARE(b.cameraStatus(c.id)["QueueCount"].toInt(),0);
        call("1","visionconveyor",{{"trackingId",0},{"directionX",1},{"directionY",0}});
        QVERIFY(!replies.last()[3].toString().isEmpty());
        b.invalidateEncoder(0);call("1","visionpick",zone);QVERIFY(replies.last()[3].toString().contains("Encoder"));
        call("1","visionqueuereset");QVERIFY(!replies.last()[3].toString().isEmpty());
        r.frameId++;r.tracks.clear();r.detections.clear();b.update(r);
        b.cancelOwner("0");
        call("1","visionqueuereset");QVERIFY(replies.last()[3].toString().isEmpty());
        QCOMPARE(b.cameraStatus(c.id)["QueueCount"].toInt(),0);
    }
    void webcamBeltFeedsSharedPickAndInvalidatesAfterMarkerLoss()
    {
        VisionScriptBridge bridge;
        auto camera = config("webcam");
        camera.source = "USB camera";
        camera.cameraDeviceId = "test-device";
        camera.beltMarkers = true;
        camera.geometry["mapping"] = QJsonObject{{"target","conveyor0"},{"plane",QJsonArray{0,0,0}}};
        QVERIFY(Config::fromJson(camera.toJson()).canReadBeltMarkers());
        bridge.configure(camera, 1);
        QSignalSpy replies(&bridge, &VisionScriptBridge::replied);
        QSignalSpy hardware(&bridge, &VisionScriptBridge::encoderRequested);
        auto request = [&](const QString& action, QVariantMap args = {}) {
            bridge.request(1, "worker", action, camera.id, args);
            return replies.last().at(2).toMap();
        };
        request("visionconveyor", {{"trackingId",0},{"directionX",1},{"directionY",0}});
        QVERIFY(replies.last().at(3).toString().isEmpty());
        const QJsonObject transform{{"rotation",QJsonArray{.8,-.6,0,.6,.8,0,0,0,1}},
                                    {"origin",QJsonArray{10,0,-250}}};
        request("visionrobotframe", {{"robot","robot0"},{"transform",transform.toVariantMap()}});
        QVERIFY(replies.last().at(3).toString().isEmpty());
        request("visionqueue", {{"travelMm",1000},{"maxAgeMs",10000},{"mergeMm",3}});
        QVERIFY(replies.last().at(3).toString().isEmpty());
        QVERIFY(hardware.isEmpty());

        Result frame;
        frame.cameraId = camera.id;
        frame.revision = 1;
        frame.coordinateTarget = "conveyor0";
        frame.image = QImage(40, 30, QImage::Format_RGB888);
        Object object;
        object.uid = 1;
        object.confirmed = object.worldValid = true;
        object.algorithm = "Blob";
        object.worldCenter = {50, 10};
        const auto begin = now() - 130;
        auto observe = [&](qint64 time, QVector<BeltMarker> marks, bool part = false) {
            ++frame.frameId;
            frame.capturedMs = time;
            frame.beltMarks = std::move(marks);
            frame.detections = frame.tracks = part ? QVector<Object>{object} : QVector<Object>{};
            bridge.update(frame);
        };
        observe(begin, {{"BELT-01",{10,1},{}}});
        observe(begin + 50, {{"BELT-01",{20,1},{}},{"BELT-02",{2,1},{}}}, true);
        observe(begin + 110, {{"BELT-02",{12,1},{}}});
        bridge.encoderSample(0, 9999, now());
        QCOMPARE(bridge.webcamBeltStatus(camera.id)["TravelMm"].toDouble(), 20.);
        QVERIFY(bridge.webcamBeltStatus(camera.id)["Ready"].toBool());
        const auto pick = request("visionpick", {{"robot","robot0"},{"minX",0},{"maxX",100},
                                                                          {"minY",0},{"maxY",100}});
        QCOMPARE(pick["Found"].toInt(), 1);
        QCOMPARE(pick["MotionSource"].toString(), QString("Webcam"));
        QCOMPARE(pick["CoordinateTarget"].toString(), QString("robot0"));
        QVERIFY(pick["ExtrapolatedMm"].toDouble() >= 10.);
        QVERIFY(pick["X"].toDouble() >= 52.);
        bridge.zeroWebcamDisplay(camera.id);
        QCOMPARE(bridge.webcamBeltStatus(camera.id)["TravelMm"].toDouble(), 0.);
        observe(begin + 120, {});
        QVERIFY(!bridge.webcamBeltStatus(camera.id)["Ready"].toBool());
        QVERIFY(bridge.cameraStatus(camera.id)["QueueFault"].toString().contains("Webcam"));
        request("visionrefresh", {{"token", pick["Token"]}});
        QVERIFY(!replies.last().at(3).toString().isEmpty());
    }
    void webcamBeltStopsAndDoesNotBridgeUnknownTravel()
    {
        VisionScriptBridge bridge;
        auto camera = config("webcam");
        camera.source = "USB camera";
        camera.cameraDeviceId = "test-device";
        camera.beltMarkers = true;
        camera.geometry["mapping"] = QJsonObject{{"target","conveyor0"}};
        bridge.configure(camera, 1);
        Result frame;
        frame.cameraId = camera.id;
        frame.revision = 1;
        const auto base = now() - 140;
        auto push = [&](int offset, const QString& code, double x) {
            frame.capturedMs = base + offset;
            frame.beltMarks = {{code, {x, 0}, {}}};
            bridge.update(frame);
        };
        push(0, "BELT-1", 13);
        push(50, "BELT-1", 13);
        QCOMPARE(bridge.webcamBeltStatus(camera.id)["SpeedMmS"].toDouble(), 0.);
        push(80, "BELT-2", 42); // No shared marker across the handoff.
        QVERIFY(!bridge.webcamBeltStatus(camera.id)["Ready"].toBool());
        push(110, "BELT-2", 43);
        QCOMPARE(bridge.webcamBeltStatus(camera.id)["TravelMm"].toDouble(), 1.);
        QTRY_VERIFY_WITH_TIMEOUT(!bridge.webcamBeltStatus(camera.id)["Ready"].toBool(), 500);

        auto other = camera;
        other.id = "other";
        bridge.configure(other, 1);
        QVERIFY(bridge.webcamTrackingBindings()["0"].toString().isEmpty());
        QVERIFY(bridge.webcamBeltStatus(camera.id)["State"].toString().contains("multiple"));
        bridge.remove(other.id);
        QCOMPARE(bridge.webcamTrackingBindings()["0"].toString(), camera.id);
        camera.geometry = {}; // An invalidated calibration still reserves the source.
        bridge.configure(camera, 2);
        QCOMPARE(bridge.webcamTrackingBindings()["0"].toString(), camera.id);
        QVERIFY(!bridge.webcamBeltStatus(camera.id)["Ready"].toBool());
    }
    void plannedMovingContactHonoursWindowAndLatestObservation()
    {
        VisionScriptBridge bridge;
        auto camera = config("planned");
        camera.geometry["mapping"] = QJsonObject{{"target","conveyor0"},{"plane",QJsonArray{0,0,0}}};
        bridge.configure(camera,1); bridge.registerEncoder(0); bridge.setEncoderEstimated(0,true);
        FirmwareMotion::State robot{FirmwareMotion::Model::X2,{{0,0,-238},0},FirmwareMotion::defaults(FirmwareMotion::Model::X2),true};
        bridge.setPickProviders([&](const QString&){return robot;},{});
        QSignalSpy replies(&bridge,&VisionScriptBridge::replied);
        auto call = [&](QString command, QVariantMap args) {
            bridge.request(1,"worker",command,camera.id,args);
            return replies.last()[2].toMap();
        };
        call("visionconveyor",{{"trackingId",0},{"directionX",1},{"directionY",0}});
        call("visionrobotframe",{{"robot","robot0"},{"transform",QVariantMap{{"rotation",QJsonArray{1,0,0,0,1,0,0,0,1}},{"origin",QJsonArray{0,0,-280}}}}});
        call("visionqueue",{{"travelMm",1000},{"maxAgeMs",10000},{"mergeMm",3}});
        call("visionroute",{{"robot","robot0"},{"Hover",10.},{"TravelFeed",100.},{"ContactFeed",80.},
                           {"W",45.},{"offsetX",0.},{"offsetY",0.},{"offsetZ",0.},{"Rotate",1}});
        QVERIFY2(replies.last()[3].toString().isEmpty(),qPrintable(replies.last()[3].toString()));
        const auto t=now();
        bridge.encoderSample(0,0,t-100); bridge.encoderSample(0,4,t);
        Result frame; frame.cameraId=camera.id;frame.frameId=1;frame.revision=1;frame.capturedMs=t;
        frame.coordinateTarget="conveyor0";frame.image=QImage(100,100,QImage::Format_RGB888);
        Object part;part.uid=1;part.confirmed=part.worldValid=true;part.algorithm="Blob";
        part.worldCenter={0,0};part.box={40,40,6,6};frame.tracks=frame.detections={part};bridge.update(frame);
        QVariantMap zone{{"robot","robot0"},{"minX",-10},{"maxX",3},{"minY",-10},{"maxY",10}};
        QCOMPARE(call("visionpick",zone)["Found"].toInt(),0);
        zone["maxX"]=90;
        const auto picked=call("visionpick",zone);
        QVERIFY2(picked["Found"].toBool(),qPrintable(picked["Reason"].toString()));
        QCOMPARE(picked["MotionSource"].toString(),"EstimatedSpeed");
        QTest::qWait(10);
        frame.capturedMs=now();frame.frameId++;part.worldCenter={86,0};frame.tracks=frame.detections={part};bridge.update(frame);
        call("visionmove",{{"token",picked["Token"]},{"stage","contact"}});
        QVERIFY2(replies.last()[3].toString().contains("pick window"),qPrintable(replies.last()[3].toString()));
    }
    void sharedConveyorRequiresTimeToGripAndStopsOnAmbiguousIdentity() {
        VisionScriptBridge b;auto c=config("lead");c.geometry["mapping"]=QJsonObject{{"target","conveyor0"},{"plane",QJsonArray{0,0,0}}};
        b.configure(c,1);b.registerEncoder(0);QSignalSpy replies(&b,&VisionScriptBridge::replied);
        auto call=[&](QString action,QVariantMap args=QVariantMap{}) {b.request(1,"owner",action,c.id,args);return replies.last()[2].toMap();};
        call("visionconveyor",{{"trackingId",0},{"directionX",0},{"directionY",1}});
        call("visionrobotframe",{{"robot","robot0"},{"transform",QJsonObject{{"rotation",QJsonArray{1,0,0,0,1,0,0,0,1}},{"origin",QJsonArray{0,0,-250}}}.toVariantMap()}});
        call("visionqueue",{{"travelMm",2000},{"maxAgeMs",120000},{"mergeMm",3}});
        const auto time=now();b.encoderSample(0,0,time-100);b.encoderSample(0,10,time);
        Result r;r.cameraId=c.id;r.revision=1;r.frameId=1;r.capturedMs=time;r.coordinateTarget="conveyor0";r.image=QImage(10,10,QImage::Format_RGB888);
        Object a;a.uid=1;a.confirmed=a.worldValid=true;a.algorithm="Blob";a.worldCenter={0,70};r.tracks=r.detections={a};b.update(r);
        QVariantMap zone{{"robot","robot0"},{"minX",-10},{"maxX",10},{"minY",0},{"maxY",100},{"leadMs",500}};
        QCOMPARE(call("visionpick",zone)["Found"].toInt(),0);
        zone["leadMs"]=100;auto picked=call("visionpick",zone);QCOMPARE(picked["Found"].toInt(),1);
        call("visioncomplete",{{"token",picked["Token"]}});
        auto other=a;other.uid=2;other.worldCenter={0,74};r.frameId++;r.tracks=r.detections={a,other};b.update(r);
        other.uid=99;other.worldCenter={0,72};r.frameId++;r.tracks=r.detections={other};b.update(r);
        call("visionpick",zone);QVERIFY2(replies.last()[3].toString().contains("Ambiguous"),qPrintable(replies.last()[3].toString()));
    }
    void sharedConveyorRejectsReflectionMissingFrameAndExpiredTravel() {
        VisionScriptBridge b;auto c=config("shared-limits");c.geometry["mapping"]=QJsonObject{{"target","conveyor0"},{"plane",QJsonArray{0,0,0}}};
        b.configure(c,1);b.registerEncoder(0);QSignalSpy replies(&b,&VisionScriptBridge::replied);
        auto call=[&](QString action,QVariantMap args=QVariantMap{}) {b.request(1,"owner",action,c.id,args);return replies.last()[2].toMap();};
        call("visionconveyor",{{"trackingId",0},{"directionX",0},{"directionY",1}});
        call("visionqueue",{{"travelMm",10},{"maxAgeMs",120000},{"mergeMm",1}});QVERIFY(replies.last()[3].toString().isEmpty());
        const auto time=now();b.encoderSample(0,0,time-100);b.encoderSample(0,0,time);
        Result r;r.cameraId=c.id;r.revision=1;r.frameId=1;r.capturedMs=time;r.coordinateTarget="conveyor0";r.image=QImage(10,10,QImage::Format_RGB888);
        Object a;a.uid=1;a.confirmed=a.worldValid=true;a.algorithm="Blob";a.worldCenter={0,0};r.tracks=r.detections={a};b.update(r);
        QVariantMap zone{{"robot","robot0"},{"minX",-100},{"maxX",100},{"minY",-100},{"maxY",100}};
        call("visionpick",zone);QVERIFY(replies.last()[3].toString().contains("frame"));
        auto frame=QJsonObject{{"rotation",QJsonArray{-1,0,0,0,1,0,0,0,1}},{"origin",QJsonArray{0,0,-250}}};
        call("visionrobotframe",{{"robot","robot0"},{"transform",frame.toVariantMap()}});QVERIFY(!replies.last()[3].toString().isEmpty());
        frame["rotation"]=QJsonArray{1,0,0,0,1,0,0,0,1};call("visionrobotframe",{{"robot","robot0"},{"transform",frame.toVariantMap()}});
        auto picked=call("visionpick",zone);QCOMPARE(picked["Found"].toInt(),1);
        call("visionrobotframe",{{"robot","robot0"},{"transform",frame.toVariantMap()}});QVERIFY(replies.last()[3].toString().contains("claim"));
        call("visionrelease",{{"token",picked["Token"]}});
        QTest::qWait(2);b.encoderSample(0,20,now());
        r.frameId++;r.capturedMs=now();r.tracks.clear();r.detections.clear();b.update(r);
        QCOMPARE(call("visionpick",zone)["Found"].toInt(),0);QCOMPARE(b.cameraStatus(c.id)["QueueCount"].toInt(),0);
    }
    void tiltedPlaneTrackingRefreshKeepsCaptureAnchor() {
        VisionScriptBridge b; auto c=config("tilted");
        c.geometry["mapping"]=QJsonObject{{"plane",QJsonArray{.12,.08,-250}}};
        b.configure(c,1); b.registerEncoder(0);
        const auto time=now();
        Result r;r.cameraId=c.id;r.revision=1;r.frameId=1;r.capturedMs=time-100;r.image=QImage(10,10,QImage::Format_RGB888);r.coordinateTarget="robot0";
        Object o;o.uid=1;o.confirmed=o.worldValid=true;o.algorithm="Blob";o.worldCenter={-80,0};r.detections=r.tracks={o};b.update(r);
        QSignalSpy replies(&b,&VisionScriptBridge::replied);
        auto call=[&](QString action,QVariantMap args){b.request(1,"owner",action,c.id,args);return replies.last()[2].toMap();};
        call("visionconveyor",{{"trackingId",0},{"directionX",0},{"directionY",1},{"directionZ",0}});
        QVERIFY(replies.last()[3].toString().contains("plane"));
        call("visionconveyor",{{"trackingId",0},{"directionX",0},{"directionY",1},{"directionZ",.08}});
        QVERIFY(replies.last()[3].toString().isEmpty());
        b.encoderSample(0,0,time-200);b.encoderSample(0,20,time);
        auto picked=call("visionpick",{{"robot","robot0"},{"minX",-100},{"maxX",0},{"minY",-100},{"maxY",100}});
        QCOMPARE(picked["Found"].toInt(),1);QCOMPARE(picked["PlaneValid"].toInt(),1);
        QVERIFY(std::abs(picked["Z"].toDouble()-(-259.6+.08*picked["Y"].toDouble()))<1e-8);
        QVERIFY(picked["VelocityZ"].toDouble()>7.9);
        auto token=picked["Token"];
        auto refreshed=call("visionrefresh",{{"token",token}});
        auto twice=call("visionrefresh",{{"token",token}});
        // Refresh extrapolates to the current time, so consecutive calls can cross
        // a millisecond boundary. They must keep the capture anchor and advance
        // only by elapsed encoder time, never accumulate the previous correction.
        QCOMPARE(twice["EncoderAtCapture"],refreshed["EncoderAtCapture"]);
        const double elapsed=(twice["EncoderAgeMs"].toLongLong()-refreshed["EncoderAgeMs"].toLongLong())/1000.;
        QVERIFY(std::abs(twice["Z"].toDouble()-refreshed["Z"].toDouble()-elapsed*refreshed["VelocityZ"].toDouble())<1e-8);
        QVERIFY(std::abs(twice["Y"].toDouble()-refreshed["Y"].toDouble()-elapsed*refreshed["VelocityY"].toDouble())<1e-8);
        QTest::qWait(2); b.encoderSample(0,30,now());
        auto next=call("visionrefresh",{{"token",token}});
        QVERIFY(next["Z"].toDouble()>refreshed["Z"].toDouble());
        b.invalidateEncoder(0);call("visionrefresh",{{"token",token}});QVERIFY(!replies.last()[3].toString().isEmpty());
    }
    void scriptPickZoneAndEncoderCompensation()
    {
        VisionScriptBridge b; auto c = config("belt"); b.configure(c, 1); b.registerEncoder(0);
        Result r; r.cameraId = c.id; r.revision = 1; r.frameId = 1; r.capturedMs = now() - 100;
        r.image = QImage(10, 10, QImage::Format_RGB888); r.coordinateTarget = "robot0";
        Object o; o.uid = 1; o.confirmed = o.worldValid = true; o.algorithm = "Blob"; o.worldCenter = {12, 34};
        r.detections = r.tracks = {o}; b.update(r);
        QSignalSpy replies(&b, &VisionScriptBridge::replied);
        auto call = [&](QString action, QVariantMap args) {
            b.request(1, "owner", action, c.id, args); return replies.last()[2].toMap();
        };
        QVariantMap zone{{"robot", "robot1"}, {"minX", 0}, {"maxX", 20}, {"minY", 0}, {"maxY", 100}};
        call("visionpick", zone); QVERIFY(!replies.last()[3].toString().isEmpty());
        zone["robot"] = "robot0"; zone["minX"] = 13;
        QCOMPARE(call("visionpick", zone)["Found"].toInt(), 0);
        zone["minX"] = 0;
        call("visionconveyor", {{"trackingId", 0}, {"directionX", 0}, {"directionY", 1}});
        QCOMPARE(call("visionpick", zone)["Found"].toInt(), 0);
        const auto time = now();
        b.encoderSample(0, 0, time - 200); b.encoderSample(0, 20, time);
        const auto picked = call("visionpick", zone); QCOMPARE(picked["Found"].toInt(), 1);
        QCOMPARE(picked["Compensated"].toInt(), 1);
        QVERIFY(std::abs(picked["VelocityY"].toDouble() - 100.) < .001);
        QVERIFY(picked["Y"].toDouble() > 43 && picked["Y"].toDouble() < 46);
        const auto token = picked["Token"].toString();
        const auto refreshed = call("visionrefresh", {{"token", token}});
        QCOMPARE(refreshed["UID"].toString(), picked["UID"].toString());
        QVERIFY(refreshed["Y"].toDouble() >= picked["Y"].toDouble());
        QTest::qWait(20);
        b.encoderSample(0, 140, now());
        call("visionrefresh", {{"token", token}});
        QVERIFY(replies.last()[3].toString().contains("pick zone"));
        b.invalidateEncoder(0);
        call("visionrefresh", {{"token", token}});
        QVERIFY(!replies.last()[3].toString().isEmpty());
        QCOMPARE(call("visionpick", zone)["Found"].toInt(), 0);
    }
    void movingPickPrefersDownstreamAndSkipsOutsideWindow()
    {
        VisionScriptBridge b; auto c=config("priority"); b.configure(c,1); b.registerEncoder(0);
        const auto time=now(); b.encoderSample(0,0,time-100); b.encoderSample(0,0,time);
        Result r; r.cameraId=c.id; r.revision=1; r.frameId=1; r.capturedMs=time;
        r.image=QImage(10,10,QImage::Format_RGB888); r.coordinateTarget="robot0";
        Object a; a.uid=1; a.confirmed=a.worldValid=true; a.algorithm="Blob"; a.worldCenter={0,10};
        auto z=a; z.uid=2; z.worldCenter={0,70}; auto outside=a; outside.uid=3; outside.worldCenter={0,120};
        r.detections=r.tracks={a,outside,z}; b.update(r);
        QSignalSpy replies(&b,&VisionScriptBridge::replied);
        b.request(1,"owner","visionconveyor",c.id,{{"trackingId",0},{"directionX",0},{"directionY",1}});
        b.request(2,"owner","visionpick",c.id,{{"robot","robot0"},{"minX",-10},{"maxX",10},{"minY",0},{"maxY",100}});
        QVERIFY(replies.last()[3].toString().isEmpty()); QCOMPARE(replies.last()[2].toMap()["UID"].toString(),QString("2"));
    }
    void measuredCameraDelayCompensatesCaptureAndDoesNotAccumulate()
    {
        VisionScriptBridge b; auto c=config("delay"); b.configure(c,1); b.registerEncoder(0);
        const auto time=now();
        b.encoderSample(0,0,time-400); b.encoderSample(0,20,time-200); b.encoderSample(0,40,time);
        Result r; r.cameraId=c.id; r.revision=1; r.frameId=1; r.capturedMs=time-100;
        r.image=QImage(10,10,QImage::Format_RGB888); r.coordinateTarget="robot0";
        Object o; o.uid=1; o.confirmed=o.worldValid=true; o.algorithm="Blob"; o.worldCenter={10,20};
        r.detections=r.tracks={o}; b.update(r);
        QSignalSpy replies(&b,&VisionScriptBridge::replied);
        auto call=[&](QString action,QVariantMap args){ b.request(1,"owner",action,c.id,args); return replies.last()[2].toMap(); };
        QVariantMap motion{{"trackingId",0},{"directionX",1},{"directionY",0},{"latencyMs",100}};
        call("visionconveyor",motion); QVERIFY(replies.last()[3].toString().isEmpty());
        const auto picked=call("visionpick",{{"robot","robot0"},{"minX",0},{"maxX",100},{"minY",0},{"maxY",100}});
        QCOMPARE(picked["Found"].toInt(),1);
        QVERIFY(std::abs(picked["EncoderAtCapture"].toDouble()-20)<.001);
        QVERIFY(std::abs(picked["X"].toDouble()-30)<2);
        const auto token=picked["Token"].toString();
        for(int i=0;i<3;++i) {
            auto refreshed=call("visionrefresh",{{"token",token}});
            QVERIFY(replies.last()[3].toString().isEmpty());
            QVERIFY(std::abs(refreshed["EncoderAtCapture"].toDouble()-20)<.001);
            QVERIFY(std::abs(refreshed["X"].toDouble()-picked["X"].toDouble())<2);
        }
        call("visionrelease",{{"token",token}});
        motion["latencyMs"]=1001; call("visionconveyor",motion);
        QVERIFY(replies.last()[3].toString().contains("latency"));
    }
    void scriptBridgeSnapshotsAndOwnership()
    {
        VisionScriptBridge bridge;
        auto c = config("camera-bridge");
        bridge.configure(c, 1);
        Result r;
        r.cameraId = c.id;
        r.revision = 1;
        r.frameId = 1;
        r.capturedMs = now();
        r.image = QImage(200, 100, QImage::Format_RGB888);
        r.image.fill(Qt::black);
        Object o;
        o.uid = 7;
        o.confirmed = true;
        o.algorithm = "Blob";
        o.box = {20, 30, 10, 12};
        o.worldValid = true;
        o.worldCenter = {12, 34};
        r.detections = r.tracks = {o};
        bridge.update(r);
        QSignalSpy replies(&bridge, &VisionScriptBridge::replied);
        quint64 id = 0;
        auto call = [&](QString action, QString owner, QVariantMap args = {})
        {
            bridge.request(++id, owner, action, c.id, args);
            return replies.takeLast();
        };
        auto read = call("visionread", "one")[2].toMap();
        QCOMPARE(read["Count"].toInt(), 1);
        QCOMPARE(read["Ready"].toInt(), 1);
        r.frameId = 2;
        r.tracks[0].box.translate(50, 0);
        r.detections = r.tracks;
        bridge.update(r);
        auto object = call("visionobject", "one", {{"index", 0}})[2].toMap();
        QCOMPARE(object["FrameId"].toString(), QString("1"));
        QCOMPARE(object["PixelX"].toDouble(), 25.); // Read snapshot is stable across newer frames.
        auto claim = call("visionclaim", "one")[2].toMap();
        QCOMPARE(claim["Found"].toInt(), 1);
        QCOMPARE(claim["X"].toDouble(), 12.);
        const QString token = claim["Token"].toString();
        QVERIFY(!token.isEmpty());
        QCOMPARE(call("visionclaim", "two")[2].toMap()["Found"].toInt(), 0);
        QVERIFY(!call("visioncomplete", "two", {{"token", token}})[3].toString().isEmpty());
        QVERIFY(call("visionrelease", "one", {{"token", token}})[3].toString().isEmpty());
        claim = call("visionclaim", "two")[2].toMap();
        QCOMPARE(claim["Found"].toInt(), 1);
        QVERIFY(call("visioncomplete", "two", {{"token", claim["Token"]}})[3].toString().isEmpty());
        QCOMPARE(call("visionclaim", "one")[2].toMap()["Found"].toInt(), 0);
        bridge.state(c.id, "Review");
        QCOMPARE(call("visionread", "one")[2].toMap()["Ready"].toInt(), 0);
        QCOMPARE(call("visionobject", "one", {{"index", 0}})[2].toMap()["Found"].toInt(), 0);
    }
    void scriptBridgeRejectsStaleUnmappedAndAbandonedClaims()
    {
        VisionScriptBridge bridge;
        auto c = config("cam");
        bridge.configure(c, 1);
        Result r;
        r.cameraId = c.id;
        r.revision = 1;
        r.frameId = 1;
        r.capturedMs = now() - 1100;
        r.image = QImage(10, 10, QImage::Format_RGB888);
        Object o;
        o.uid = 1;
        o.confirmed = true;
        o.algorithm = "Blob";
        o.box = {1, 1, 3, 3};
        r.tracks = r.detections = {o};
        bridge.update(r);
        QSignalSpy replies(&bridge, &VisionScriptBridge::replied);
        auto call = [&](QString owner, QVariantMap args = {})
        {
            bridge.request(1, owner, "visionclaim", c.id, args);
            return replies.takeLast()[2].toMap();
        };
        QCOMPARE(call("a")["Ready"].toInt(), 0);
        r.capturedMs = now();
        bridge.update(r);
        QCOMPARE(call("a")["Found"].toInt(), 0); // Pixel coordinates cannot be claimed as mm.
        r.tracks[0].worldValid = true;
        bridge.update(r);
        QCOMPARE(call("a", {{"leaseMs", 100}})["Found"].toInt(), 1);
        QTest::qWait(130);
        QCOMPARE(call("b")["Found"].toInt(), 0); // Expiry quarantines; no automatic retry.
        r.tracks[0].uid = 2;
        bridge.update(r);
        auto second = call("a");
        QCOMPARE(second["Found"].toInt(), 1);
        bridge.cancelOwner("a");
        QCOMPARE(call("b")["Found"].toInt(), 0);
        bridge.configure(c, 2);
        bridge.state(c.id, "Opening…");
        bridge.request(2, "a", "visioncomplete", c.id, {{"token", second["Token"]}});
        QVERIFY(!replies.takeLast()[3].toString().isEmpty());
    }
    void scriptBridgeWaitsForNewFramesAndCancels()
    {
        VisionScriptBridge bridge;
        auto c = config("cam");
        bridge.configure(c, 1);
        bridge.state(c.id, "Opening…");
        QSignalSpy replies(&bridge, &VisionScriptBridge::replied);
        bridge.request(11, "one", "visionwait", c.id, {{"timeoutMs", 500}});
        QVERIFY(replies.isEmpty());
        Result r;
        r.cameraId = c.id;
        r.revision = 1;
        r.frameId = 1;
        r.capturedMs = now();
        r.image = QImage(10, 10, QImage::Format_RGB888);
        bridge.update(r);
        QCOMPARE(replies.size(), 1);
        QCOMPARE(replies.last()[0].toULongLong(), quint64(11));
        QVERIFY(replies.last()[3].toString().isEmpty());
        replies.clear();
        bridge.request(12, "one", "visionwait", c.id, {{"timeoutMs", 200}});
        bridge.update(r);
        QVERIFY(replies.isEmpty()); // Same frame cannot satisfy a fresh-frame wait.
        bridge.cancelOwner("one");
        QTest::qWait(220);
        QVERIFY(replies.isEmpty());
        bridge.request(13, "two", "visionwait", c.id, {{"timeoutMs", 50}});
        QTRY_COMPARE(replies.size(), 1);
        QVERIFY(!replies.last()[3].toString().isEmpty());
        replies.clear();
        bridge.request(14, "two", "visionwait", c.id, {{"timeoutMs", 500}});
        bridge.configure(c, 2);
        QTRY_COMPARE(replies.size(), 1);
        QVERIFY(replies.last()[3].toString().contains("changed"));
    }
    void nativeAngleUsesCalibrationAndRejectsAmbiguousParts()
    {
        auto c = config(); c.orientation = true;
        QString error;
        c.geometry["mapping"] = VisionGeometry::mapping(
            {{0,0},{239,0},{239,159},{0,159}}, {{239,0},{0,0},{0,159},{239,159}},
            QSize(240,160), "robot0", &error);
        QVERIFY2(!c.geometry["mapping"].toObject().isEmpty(), qPrintable(error));
        cv::Mat frame(160,240,CV_8UC3,cv::Scalar());
        cv::Point2f vertices[4]; cv::RotatedRect({120,80},{80,24},30).points(vertices);
        std::vector<cv::Point> polygon; for (auto p:vertices) polygon.emplace_back(cvRound(p.x),cvRound(p.y));
        cv::fillConvexPoly(frame,polygon,cv::Scalar(255,255,255));
        Engine engine; engine.configure(c);
        const auto r = engine.process(frame,1,1000);
        QCOMPARE(r.detections.size(),1);
        const auto o=r.detections.first();
        QVERIFY(o.pixelAngleValid); QVERIFY(o.worldAngleValid); QVERIFY(o.angleAxial);
        QVERIFY(std::abs(o.pixelAngle-30)<2); QVERIFY(std::abs(o.worldAngle+30)<2);
        QVERIFY(o.areaPx>1700);
        c.geometry={};engine.configure(c);
        const auto unmapped=engine.process(frame,2,1033).detections.first();
        QVERIFY(unmapped.pixelAngleValid); QVERIFY(!unmapped.worldAngleValid);
        frame.setTo(cv::Scalar());cv::rectangle(frame,{90,50,50,50},{255,255,255},-1);
        QVERIFY(!engine.process(frame,3,1066).detections.first().pixelAngleValid);
        c.orientation=false;engine.configure(c);
        QVERIFY(!engine.process(image(),4,1100).detections.first().pixelAngleValid);
    }
    void spoonWideEndAngleRejectsSymmetryAndDistinguishesHead() {
        auto c=config();c.orientation=true;c.segmentation["angleDirection"]="Wide end";c.segmentation["pickPoint"]="Wide end";
        c.geometry={{"mapping",QJsonObject{{"matrix",QJsonArray{1,0,0,0,1,0,0,0,1}},{"width",240},{"height",240},{"target","conveyor0"}}}};
        Engine engine;engine.configure(c);
        for(int rotation:{0,45,90,135,180,225,270,315}) {
            cv::Mat base(240,240,CV_8UC3,cv::Scalar());
            cv::rectangle(base,{55,113,100,14},{255,255,255},-1);cv::ellipse(base,{164,120},{25,18},0,0,360,{255,255,255},-1);
            cv::Mat rotated;cv::warpAffine(base,rotated,cv::getRotationMatrix2D({120,120},-rotation,1),base.size());
            auto r=engine.process(rotated,rotation+1,1000+rotation);QCOMPARE(r.detections.size(),1);
            const auto o=r.detections.first();QVERIFY(o.pickupPixelValid);QVERIFY(o.worldCenter!=o.box.center());QVERIFY2(o.worldAngleValid,qPrintable(QString::number(rotation)));QVERIFY(!o.angleAxial);
            QVERIFY2(std::abs(std::remainder(o.worldAngle-rotation,360.))<3,qPrintable(QString("%1 => %2").arg(rotation).arg(o.worldAngle)));
        }
        cv::Mat symmetric(240,240,CV_8UC3,cv::Scalar());cv::rectangle(symmetric,{55,110,130,20},{255,255,255},-1);
        QVERIFY(!engine.process(symmetric,1000,2000).detections.first().pixelAngleValid);
    }
    void webcamMarkerIsMeasuredInMillimetresAndExcludedFromObjects()
    {
        auto camera = config();
        camera.blobs = false;
        camera.qr = true;
        camera.source = "USB camera";
        camera.cameraDeviceId = "test-device";
        camera.beltMarkers = true;
        camera.beltLaneY = 310;
        camera.beltLaneWidth = 300;
        const cv::Point2f flat[] = {{0,0},{699,0},{699,609},{0,609}};
        const cv::Point2f oblique[] = {{33,30},{678,9},{696,596},{9,568}};
        const auto perspective = cv::getPerspectiveTransform(flat, oblique);
        cv::Mat world = cv::Mat(cv::Matx33d(2,0,0,0,2,0,0,0,1)) * perspective.inv();
        QJsonArray matrix;
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col)
                matrix.append(world.at<double>(row, col));
        camera.geometry["mapping"] = QJsonObject{{"target", "conveyor0"}, {"width", 700}, {"height", 610},
            {"matrix", matrix}};
        Engine engine;
        engine.configure(camera);
        auto encoder = cv::QRCodeEncoder::create();
        auto picture = [&](int shift) {
            cv::Mat frame(610,700,CV_8UC3,cv::Scalar(255,255,255));
            for (const auto& marker : {qMakePair("BELT-01", 30 + shift), qMakePair("ORDER-A", 370)}) {
                cv::Mat qr, border, resized, bgr;
                encoder->encode(marker.first, qr);
                cv::copyMakeBorder(qr, border, 4, 4, 4, 4, cv::BORDER_CONSTANT, cv::Scalar(255));
                cv::resize(border, resized, {250,250}, 0, 0, cv::INTER_NEAREST);
                cv::cvtColor(resized, bgr, cv::COLOR_GRAY2BGR);
                bgr.copyTo(frame(cv::Rect(marker.second, marker.second < 100 ? 30 : 330, 250, 250)));
            }
            cv::Mat warped;
            cv::warpPerspective(frame, warped, perspective, frame.size(), cv::INTER_LINEAR,
                                cv::BORDER_CONSTANT, cv::Scalar(255,255,255));
            return warped;
        };
        const auto before = engine.process(picture(0), 1, 1000);
        const auto after = engine.process(picture(12), 2, 1070);
        QCOMPARE(before.beltMarks.size(), 1);
        QCOMPARE(after.beltMarks.size(), 1);
        const double measured = after.beltMarks.first().beltMm.x() - before.beltMarks.first().beltMm.x();
        QVERIFY2(std::abs(measured - 24) < 2., qPrintable(QString::number(measured)));
        QCOMPARE(after.detections.size(), 1);
        QCOMPARE(after.detections.first().code, QString("ORDER-A"));
    }
    void nativeQrDecodesMultipleLabelsAndTracksPayloadIdentity()
    {
        cv::Mat frame(360,700,CV_8UC3,cv::Scalar(255,255,255));
        auto encoder=cv::QRCodeEncoder::create();
        int x=30;
        for (auto text: {"ORDER-A", "ORDER-B"}) {
            cv::Mat qr, border, resized, bgr;
            encoder->encode(text,qr);
            cv::copyMakeBorder(qr,border,4,4,4,4,cv::BORDER_CONSTANT,cv::Scalar(255));
            cv::resize(border,resized,{280,280},0,0,cv::INTER_NEAREST);
            cv::cvtColor(resized,bgr,cv::COLOR_GRAY2BGR);
            bgr.copyTo(frame(cv::Rect(x,40,280,280))); x+=340;
        }
        auto c=config();c.blobs=false;c.qr=true;c.orientation=true;c.confirmFrames=1;
        Engine engine;engine.configure(c);
        const auto r=engine.process(frame,1,1000);
        QVERIFY2(r.errors.isEmpty(),qPrintable(r.errors.join(';')));
        QCOMPARE(r.detections.size(),2);
        QStringList codes;for (auto o:r.detections) {
            QCOMPARE(o.algorithm,QString("QR"));codes<<o.code;
            QVERIFY(o.pixelAngleValid);QVERIFY(!o.angleAxial);
        }
        codes.sort();QCOMPARE(codes,QStringList({"ORDER-A","ORDER-B"}));
        cv::Mat rotated;cv::rotate(frame,rotated,cv::ROTATE_180);
        const auto reversed=engine.process(rotated,2,1033);
        QCOMPARE(reversed.detections.size(),2);
        for (const auto& object:reversed.detections) {
            auto old=std::find_if(r.detections.cbegin(),r.detections.cend(),
                                  [&](const auto& o){return o.code==object.code;});
            QVERIFY(old!=r.detections.cend());
            QVERIFY(std::abs(std::remainder(object.pixelAngle-old->pixelAngle,360.))>178.);
        }
        ObjectTracker tracker;Result first;first.capturedMs=1000;first.detections={r.detections.first()};
        tracker.update(c,first,{700,360},true);
        Result changed;changed.capturedMs=1033;changed.detections=first.detections;
        changed.detections[0].code="DIFFERENT-ORDER";
        tracker.update(c,changed,{700,360},true);
        QVERIFY(changed.detections[0].uid!=first.detections[0].uid);
        cv::Mat blank(360,700,CV_8UC3,cv::Scalar(255,255,255));
        QVERIFY(engine.process(blank,2,1033).detections.isEmpty());
    }
    void metadataReadinessAndCycleLifecycleStayUidBound()
    {
        VisionScriptBridge bridge;auto c=config("native");bridge.configure(c,1);
        QSignalSpy replies(&bridge,&VisionScriptBridge::replied);
        QSignalSpy events(&bridge,&VisionScriptBridge::cycleEvent);
        Result r;r.cameraId=c.id;r.revision=1;r.frameId=1;r.capturedMs=now();
        r.image=QImage(240,160,QImage::Format_RGB888);r.image.fill(Qt::black);
        Object o;o.uid=8;o.confirmed=true;o.algorithm="Blob";o.worldValid=true;o.worldCenter={12,34};
        o.worldAngleValid=true;o.worldAngle=25;o.code="ORDER-A";r.tracks=r.detections={o};
        bridge.update(r);QVERIFY(bridge.readiness().first().toObject()["ready"].toBool());
        auto call=[&](QString action,QVariantMap args={}) {
            bridge.request(1,"run",action,c.id,args);return replies.last()[2].toMap();
        };
        call("visionread");auto read=call("visionobject",{{"index",0}});
        QCOMPARE(read["Code"].toString(),QString("ORDER-A"));QCOMPARE(read["Angle"].toDouble(),25.);
        auto pick=call("visionclaim");QCOMPARE(pick["AngleValid"].toInt(),1);
        QCOMPARE(events.last()[0].toJsonObject()["phase"].toString(),QString("claimed"));
        const auto token=pick["Token"];
        r.frameId=2;r.capturedMs=now();r.tracks[0].worldAngleValid=false;r.tracks[0].code="";
        r.detections=r.tracks;bridge.update(r);
        auto refreshed=call("visionrefresh",{{"token",token}});
        QCOMPARE(refreshed["AngleValid"].toInt(),0);QCOMPARE(refreshed["CodeValid"].toInt(),0);
        call("visionrelease",{{"token",token}});
        QCOMPARE(events.last()[0].toJsonObject()["phase"].toString(),QString("released"));
        pick=call("visionclaim");call("visioncomplete",{{"token",pick["Token"]}});
        QCOMPARE(events.last()[0].toJsonObject()["phase"].toString(),QString("completed"));
        r.tracks[0].uid=9;r.detections=r.tracks;bridge.update(r);call("visionclaim");bridge.cancelOwner("run");
        QCOMPARE(events.last()[0].toJsonObject()["phase"].toString(),QString("abandoned"));
        r.tracks[0].uid=10;r.detections=r.tracks;bridge.update(r);call("visionclaim");bridge.state(c.id,"Review");
        QCOMPARE(events.last()[0].toJsonObject()["phase"].toString(),QString("quarantined"));
        QVERIFY(!bridge.readiness().first().toObject()["ready"].toBool());
        r.tracks[0].uid=11;r.detections=r.tracks;r.capturedMs=now();bridge.update(r);
        call("visionclaim",{{"leaseMs",100}});
        QTRY_COMPARE(events.last()[0].toJsonObject()["phase"].toString(),QString("expired"));
        r.capturedMs=now()-1001;bridge.update(r);
        QVERIFY(!bridge.readiness().first().toObject()["ready"].toBool());
        QVERIFY(!bridge.readiness().first().toObject()["reason"].toString().isEmpty());
    }
    void trackingLifecycle()
    {
        Engine engine;
        auto c = config();
        c.maxMisses = 2;
        engine.configure(c);
        const auto first = engine.process(image(), 1, 1000);
        QCOMPARE(first.detections.size(), 1);
        const auto id = first.detections[0].uid;
        QVERIFY(id > 0);
        QVERIFY(!first.tracks[0].confirmed);
        const auto next = engine.process(image(40), 2, 1033);
        QCOMPARE(next.tracks[0].uid, id);
        QVERIFY(next.tracks[0].confirmed);
        cv::Mat blank(160, 240, CV_8UC3, cv::Scalar());
        auto missed = engine.process(blank, 3, 1066);
        QCOMPARE(missed.tracks[0].missed, 1);
        engine.process(blank, 4, 1099);
        QVERIFY(engine.process(blank, 5, 1132).tracks.isEmpty());
        QVERIFY(engine.process(image(), 6, 1165).tracks[0].uid > id);
    }
    void isolationAndReconfiguration()
    {
        Engine a, b;
        a.configure(config("a"));
        b.configure(config("b"));
        auto ra = a.process(image(), 1, 1000);
        auto rb = b.process(image(100), 1, 1000);
        QCOMPARE(ra.cameraId, QString("a"));
        QCOMPARE(rb.cameraId, QString("b"));
        QVERIFY(ra.tracks[0].box.x() != rb.tracks[0].box.x());
        auto changed = config("a");
        changed.blobs = false;
        a.configure(changed);
        QVERIFY(a.process(image(), 2, 1033).tracks.isEmpty());
        QCOMPARE(b.process(image(105), 2, 1033).tracks[0].uid, rb.tracks[0].uid);
    }
    void cameraMetadataKeepsTrackIdentity()
    {
        Engine engine;
        auto c = config();
        engine.configure(c);
        const auto first = engine.process(image(), 1, 1000);
        c.name = "Renamed";
        c.fps = 5;
        engine.configure(c);
        const auto next = engine.process(image(35), 2, 1200);
        QCOMPARE(next.tracks[0].uid, first.tracks[0].uid);
        QVERIFY(next.tracks[0].confirmed);
    }
    void droppedFrameGapResetsTracking()
    {
        Engine engine;
        engine.configure(config());
        auto first = engine.process(image(), 1, 100);
        auto second = engine.process(image(), 2, 2000);
        QVERIFY(second.tracks[0].uid != first.tracks[0].uid);
    }
    void detachedImage()
    {
        Engine engine;
        engine.configure(config());
        auto input = image();
        auto result = engine.process(input, 1, 1000);
        input.setTo(cv::Scalar());
        QCOMPARE(result.image.pixelColor(35, 45), QColor(Qt::white));
    }
    void templateMatching()
    {
        QTemporaryDir tmp;
        cv::Mat patch(20, 20, CV_8UC3, cv::Scalar(30, 30, 30));
        cv::rectangle(patch, {4, 4, 10, 8}, {230, 230, 230}, -1);
        const auto path = tmp.filePath("pattern.png");
        QVERIFY(cv::imwrite(path.toStdString(), patch));
        cv::Mat frame(120, 200, CV_8UC3, cv::Scalar(60, 60, 60));
        patch.copyTo(frame(cv::Rect(20, 30, 20, 20)));
        patch.copyTo(frame(cv::Rect(110, 70, 20, 20)));
        auto c = config();
        c.blobs = false;
        c.templates = true;
        c.confidence = .99;
        c.patterns = {{"part", path, true}, {"disabled", "missing.png", false}};
        Engine engine;
        engine.configure(c);
        auto result = engine.process(frame, 1, 1000);
        QVERIFY(result.errors.isEmpty());
        QCOMPARE(result.detections.size(), 2);
        QCOMPARE(result.detections[0].label, QString("part"));
    }
    void circleDetection()
    {
        auto c = config();
        c.blobs = false;
        c.circles = true;
        Engine engine;
        engine.configure(c);
        cv::Mat frame(240, 320, CV_8UC3, cv::Scalar());
        cv::circle(frame, {150, 120}, 35, {255, 255, 255}, 3);
        const auto r = engine.process(frame, 1, 1000);
        QVERIFY(r.errors.isEmpty());
        QVERIFY(!r.detections.isEmpty());
        QVERIFY(QLineF(r.detections[0].box.center(), QPointF(150, 120)).length() < 5);
    }
    void yoloDecode()
    {
        int dimensions[] = {1, 6, 20};
        cv::Mat output(3, dimensions, CV_32F, cv::Scalar());
        auto put = [&](int n, int cls, float score, float x)
        {
            float* data = output.ptr<float>();
            data[n] = x;
            data[20 + n] = 320;
            data[40 + n] = 100;
            data[60 + n] = 100;
            data[(4 + cls) * 20 + n] = score;
        };
        put(0, 0, .9, 320);
        put(1, 0, .8, 322);
        put(2, 1, .85, 320);
        QString error;
        auto objects = Engine::decodeYolo(output, {640, 480}, 640, .5, {"a", "b"}, {}, &error);
        QVERIFY(error.isEmpty());
        QCOMPARE(objects.size(), 2);
        for (const auto& o : objects)
            QCOMPARE(o.box.y(), 190.0);
        QCOMPARE(Engine::decodeYolo(output, {640, 480}, 640, .5, {"a", "b"}, {1}, &error).size(),
                 1);
        const auto unnamed = Engine::decodeYolo(output, {640, 480}, 640, .5, {"a", ""}, {1}, &error);
        QCOMPARE(unnamed.size(), 1);
        QCOMPARE(unnamed.first().label, QString("class 1"));
        QVERIFY(Engine::decodeYolo(output, {640, 480}, 640, .5, {}, {0, 2}, &error).isEmpty());
        QVERIFY(error.contains("outside"));
        cv::Mat invalid(10, 6, CV_32F);
        QVERIFY(Engine::decodeYolo(invalid, {640, 480}, 640, .5, {}, {}, &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }
    void invalidYoloClassFilterCannotBecomeAllClasses()
    {
        auto c = config();
        c.yolo = true;
        c.setClassFilterText("0, typo");
        c = Config::fromJson(c.toJson());
        QCOMPARE(c.classFilterText(), QString("0, typo"));
        Engine engine;
        engine.configure(c);
        auto result = engine.process(image(), 1, now());
        QVERIFY(result.errors.join(' ').contains("YOLO Classes"));
        QVERIFY(std::none_of(result.detections.cbegin(), result.detections.cend(),
                             [](const Object& object) { return object.algorithm == "YOLO"; }));
        c.setClassFilterText("0, 2, 2");
        QCOMPARE(c.classes, QList<int>({0, 2}));
        QVERIFY(c.invalidClassFilter.isEmpty());
        c.setClassFilterText("All");
        QVERIFY(c.classes.isEmpty());
        QVERIFY(c.invalidClassFilter.isEmpty());
        auto invalid = c.toJson();
        invalid["classes"] = QJsonArray{0, "typo"};
        QVERIFY(!Config::fromJson(invalid).invalidClassFilter.isEmpty());
    }
    void algorithmErrorsAreIsolated()
    {
        Engine engine;
        auto c = config();
        c.yolo = true;
        c.modelPath = "missing.onnx";
        engine.configure(c);
        auto r = engine.process(image(), 1, 1000);
        QCOMPARE(r.detections.size(), 1);
        QVERIFY(!r.errors.isEmpty());
        c.yolo = false;
        engine.configure(c);
        QVERIFY(engine.process(image(), 2, 1033).errors.isEmpty());
    }
    void simultaneousCamerasAndIndependentStop()
    {
        QTemporaryDir tmp;
        auto a = config("a"), b = config("b");
        a.source = b.source = "Image / video";
        a.address = tmp.filePath("a.png");
        b.address = tmp.filePath("b.png");
        QVERIFY(cv::imwrite(a.address.toStdString(), image()));
        QVERIFY(cv::imwrite(b.address.toStdString(), image(100)));
        VisionCameraSession sa(a), sb(b);
        QSignalSpy as(&sa, &VisionCameraSession::resultReady),
            bs(&sb, &VisionCameraSession::resultReady);
        sa.start();
        sb.start();
        QTRY_VERIFY_WITH_TIMEOUT(as.size() >= 3 && bs.size() >= 3, 5000);
        QCOMPARE(latest(as).cameraId, QString("a"));
        QCOMPARE(latest(bs).cameraId, QString("b"));
        sa.stop();
        const int aCount = as.size(), bCount = bs.size();
        QTRY_VERIFY(bs.size() > bCount + 2);
        QCOMPARE(as.size(), aCount);
        QVERIFY(!sa.running());
        QVERIFY(sb.running());
    }
    void latestFrameAndStaleResults()
    {
        VisionCameraSession session(config());
        QSignalSpy results(&session, &VisionCameraSession::resultReady),
            states(&session, &VisionCameraSession::stateChanged);
        session.start();
        QTRY_VERIFY(!states.isEmpty());
        for (int n = 0; n < 100; ++n)
            session.offerFrame(image(30 + n), now());
        QTRY_VERIFY(!results.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(latest(results).detections[0].box.x(), 129.0, 2000);
        const auto previous = session.revision();
        auto changed = config();
        changed.blobs = false;
        session.setConfig(changed);
        session.offerFrame(image(), now());
        QTRY_VERIFY(latest(results).revision > previous);
        QVERIFY(latest(results).detections.isEmpty());
        session.stop();
        const int count = results.size();
        session.offerFrame(image(), now());
        QTest::qWait(100);
        QCOMPARE(results.size(), count);
    }
    void sourceFailureDoesNotStopOtherCamera()
    {
        auto good = config("good"), bad = config("bad");
        bad.source = "Orange Pi";
        bad.address = "invalid";
        VisionCameraSession a(good), b(bad);
        QSignalSpy bs(&b, &VisionCameraSession::stateChanged),
            as(&a, &VisionCameraSession::resultReady);
        a.start();
        b.start();
        QTRY_VERIFY(!bs.isEmpty());
        QTRY_VERIFY(!b.running());
        a.offerFrame(image(), now());
        QTRY_VERIFY(!as.isEmpty());
        QVERIFY(a.running());
    }
    void workspacePersistsStoppedAndScopes()
    {
        QTemporaryDir dir;
        auto& vm = VariableManager::instance();
        const QString scope = "multi-camera-test-" + QUuid::createUuid().toString();
        auto c = config("test");
        c.source = "Image / video";
        c.address = dir.filePath("input.png");
        QVERIFY(cv::imwrite(c.address.toStdString(), image()));
        auto b = c;
        b.id = "other";
        b.name = "Second";
        vm.updateVarScoped(
            scope, "Vision.Cameras",
            QString::fromUtf8(QJsonDocument(QJsonArray{c.toJson(), b.toJson()}).toJson()));
        {
            MultiCameraVisionWorkspace w(scope);
            w.resize(1600, 900);
            w.show();
            QCOMPARE(w.findChildren<VisionCameraSession*>().size(), 2);
            const auto tiles=w.findChildren<QWidget*>("visionCameraTile");
            QCOMPARE(tiles.size(),2);
            QTRY_COMPARE(tiles[0]->y(),tiles[1]->y());
            w.resize(700,900);
            QTRY_VERIFY(tiles[0]->y()!=tiles[1]->y());
            w.resize(1600,900);
            QTRY_COMPARE(tiles[0]->y(),tiles[1]->y());
            for (auto s : w.findChildren<VisionCameraSession*>())
                QVERIFY(!s->running());
            QPushButton* all = nullptr;
            for (auto button : w.findChildren<QPushButton*>())
                if (button->objectName() == "visionStartAll")
                    all = button;
            QVERIFY(all);
            all->click();
            QTRY_VERIFY(!vm.getVarScoped(scope, "vision.test.Objects").toString().isEmpty());
            QTRY_VERIFY(QJsonDocument::fromJson(
                            vm.getVarScoped(scope, "vision.test.Objects").toString().toUtf8())
                            .object()["tracks"]
                            .toArray()
                            .size() == 1);
            QVERIFY(vm.getVarScoped("other-project", "vision.test.Objects").isNull());
        }
        {
            MultiCameraVisionWorkspace w(scope);
            QCOMPARE(w.findChildren<VisionCameraSession*>().size(), 2);
            for (auto s : w.findChildren<VisionCameraSession*>())
                QVERIFY(!s->running());
        }
        vm.removeVarScoped(scope);
    }

    void workspaceScriptControlsAreCameraScopedAndIdempotent()
    {
        QTemporaryDir dir;
        const QString scope = "script-controls-" + QUuid::createUuid().toString();
        auto a = config("camera-a"), b = config("camera-b");
        a.source = b.source = "Image / video";
        a.address = b.address = dir.filePath("input.png");
        QVERIFY(cv::imwrite(a.address.toStdString(), image()));
        auto& vm = VariableManager::instance();
        vm.updateVarScoped(scope, "Vision.Cameras",
            QString::fromUtf8(QJsonDocument(QJsonArray{a.toJson(), b.toJson()}).toJson()));
        {
            MultiCameraVisionWorkspace w(scope);
            const auto sessions = w.findChildren<VisionCameraSession*>();
            QCOMPARE(sessions.size(), 2);
            auto bridge = w.scriptBridge();
            QSignalSpy replies(bridge, &VisionScriptBridge::replied);
            QSignalSpy frames(sessions[0], &VisionCameraSession::resultReady);
            bridge->request(1, "worker", "visionstart", a.id, {});
            QVERIFY(sessions[0]->running()); QVERIFY(!sessions[1]->running());
            QTRY_VERIFY(!frames.isEmpty());
            const auto revision = sessions[0]->revision();
            bridge->request(2, "worker", "visionstart", a.id, {});
            QCOMPARE(sessions[0]->revision(), revision);
            bridge->request(3, "worker", "visionread", a.id, {});
            QCOMPARE(replies.last()[2].toMap()["Ready"].toInt(), 1);
            bridge->request(4, "worker", "visionread", b.id, {});
            QCOMPARE(replies.last()[2].toMap()["Ready"].toInt(), 0);
            bridge->request(5, "worker", "visionstop", a.id, {});
            QVERIFY(!sessions[0]->running());
            bridge->request(6, "worker", "visionread", a.id, {});
            QCOMPARE(replies.last()[2].toMap()["Ready"].toInt(), 0);
        }
        vm.removeVarScoped(scope);
    }
    void workspacePauseKeepsImageAndClearsObjects()
    {
        QTemporaryDir dir;
        const QString scope = "pause-test-" + QUuid::createUuid().toString();
        auto c = config("frozen");
        c.source = "Image / video";
        c.address = dir.filePath("input.png");
        QVERIFY(cv::imwrite(c.address.toStdString(), image()));
        auto& vm = VariableManager::instance();
        vm.updateVarScoped(scope, "Vision.Cameras",
                           QString::fromUtf8(QJsonDocument(QJsonArray{c.toJson()}).toJson()));
        {
            MultiCameraVisionWorkspace w(scope);
            w.resize(1100, 700);
            w.show();
            auto session = w.findChild<VisionCameraSession*>();
            QSignalSpy frames(session, &VisionCameraSession::resultReady);
            auto* tile = w.findChild<QWidget*>("visionCameraTile");
            QVERIFY(tile);
            QVERIFY(!tile->findChild<QToolButton*>("visionCameraRun"));
            auto* run = w.deviceWidget()->findChild<QToolButton*>("visionCameraRun");
            QVERIFY(run);
            QCOMPARE(run->accessibleName(), QString("Start frozen"));
            run->click();
            QTRY_VERIFY(!frames.isEmpty());
            QWidget* preview = nullptr;
            for (auto widget : w.findChildren<QWidget*>())
                if (widget->accessibleName() == "Camera preview")
                    preview = widget;
            QVERIFY(preview);
            QTest::qWait(20);
            auto before = preview->grab().toImage();
            const QColor pixel = before.pixelColor(before.rect().center());
            QCOMPARE(run->accessibleName(), QString("Stop frozen"));
            run->click();
            QTest::qWait(50);
            QCOMPARE(run->accessibleName(), QString("Start frozen"));
            auto after = preview->grab().toImage();
            QCOMPARE(after.pixelColor(after.rect().center()), pixel);
            const auto snapshot =
                QJsonDocument::fromJson(
                    vm.getVarScoped(scope, "vision.frozen.Objects").toString().toUtf8())
                    .object();
            QCOMPARE(snapshot["state"].toString(), QString("Stopped"));
            QVERIFY(snapshot["tracks"].toArray().isEmpty());
            QVERIFY(snapshot["detections"].toArray().isEmpty());
        }
        vm.removeVarScoped(scope);
    }
    void workspaceLayouts_data()
    {
        QTest::addColumn<QString>("theme");
        QTest::addColumn<QSize>("windowSize");
        QTest::newRow("dark-large") << QString("Dark") << QSize(1300, 800);
        QTest::newRow("light-large") << QString("Light") << QSize(1300, 800);
        QTest::newRow("dark-compact") << QString("Dark") << QSize(850, 580);
        QTest::newRow("light-compact") << QString("Light") << QSize(850, 580);
    }
    void workspaceLayouts()
    {
        QFETCH(QString, theme);
        QFETCH(QSize, windowSize);
        UiTheme::apply(*qApp, theme);
        const QString scope = "layout-test-" + QUuid::createUuid().toString();
        {
            MultiCameraVisionWorkspace w(scope);
            w.resize(windowSize);
            w.show();
            QTest::qWait(20);
            QVERIFY(!w.findChild<QPushButton*>("visionAddCamera")->isVisible());
            QTabWidget devices;
            devices.addTab(w.deviceWidget(), "Cameras");
            devices.resize(360, windowSize.height());
            devices.show();
            QTest::qWait(20);
            auto add = devices.findChild<QPushButton*>("visionAddCamera");
            QVERIFY(add && add->isVisible());
            QVERIFY(add->height() >= 30);
            auto inspector = w.findChild<QScrollArea*>("visionInspectorScroll");
            QVERIFY(inspector);
            QCOMPARE(inspector->horizontalScrollBar()->maximum(), 0);
            auto copy = w.findChild<QPushButton*>("visionCopyVariablePrefix");
            QVERIFY(copy);
            const QString clipboard = QApplication::clipboard()->text();
            copy->click();
            QCOMPARE(QApplication::clipboard()->text(),
                     variablePrefix(w.findChild<VisionCameraSession*>()->config().id));
            auto script = w.findChild<QPushButton*>("visionCopyGScript");
            QVERIFY(script);
            script->click();
            QCOMPARE(
                QApplication::clipboard()->text(),
                VisionScriptBridge::readTemplate(w.findChild<VisionCameraSession*>()->config().id));
            QApplication::clipboard()->setText(clipboard);
            for (auto widget : w.findChildren<QWidget*>())
                if (widget->accessibleName() == "Camera preview")
                    QVERIFY(widget->width() >= 220 && widget->height() >= 170);
            QVERIFY(w.grab().size().width() > 0);
        }
        VariableManager::instance().removeVarScoped(scope);
        UiTheme::apply(*qApp, "Dark");
    }
    void sharedFeedSurvivesOtherCameraStop()
    {
        auto feed = std::make_shared<VisionFrameMailbox>();
        VisionCameraSession a(config("a"), nullptr, feed), b(config("b"), nullptr, feed);
        QSignalSpy as(&a, &VisionCameraSession::resultReady),
            bs(&b, &VisionCameraSession::resultReady),
            states(&a, &VisionCameraSession::stateChanged);
        a.start();
        b.start();
        QTRY_VERIFY(states.size() >= 2);
        QTest::qWait(30);
        {
            QMutexLocker lock(&feed->mutex);
            feed->image = image();
            feed->capturedMs = now();
            ++feed->sequence;
        }
        QTRY_VERIFY(!as.isEmpty() && !bs.isEmpty());
        a.stop();
        int count = bs.size();
        {
            QMutexLocker lock(&feed->mutex);
            feed->image = image(50);
            feed->capturedMs = now();
            ++feed->sequence;
        }
        QTRY_VERIFY(bs.size() > count);
        QCOMPARE(latest(bs).detections[0].box.x(), 50.0);
        QVERIFY(b.running());
    }
    void workspaceRuntimeFlagsExpireWithBridgeReadiness()
    {
        const auto scope="freshness-test-"+QUuid::createUuid().toString();
        auto& vm=VariableManager::instance();auto c=config("freshness");
        vm.updateVarScoped(scope,"Vision.Cameras",QString::fromUtf8(QJsonDocument(QJsonArray{c.toJson()}).toJson()));
        {
            MultiCameraVisionWorkspace workspace(scope);auto* session=workspace.findChild<VisionCameraSession*>();
            QVERIFY(session);QSignalSpy states(session,&VisionCameraSession::stateChanged);
            QSignalSpy publications(&vm, &VariableManager::varsUpdated);
            session->start();QTRY_VERIFY(!states.isEmpty());workspace.inputFrame(image(),now());
            QTRY_COMPARE(vm.getVarScoped(scope,"vision.freshness.Ready").toInt(),1);
            bool foundFrame = false;
            for (const auto& publication : publications) {
                const auto batch = publication.first().value<QHash<QString, QVariant>>();
                const auto key = scope + ".vision.freshness.";
                if (!batch.value(key + "Ready").toBool()) continue;
                foundFrame = true;
                const auto objects = QJsonDocument::fromJson(batch.value(key + "Objects").toString().toUtf8()).object();
                QCOMPARE(batch.value(key + "Count").toInt(), 1);
                QVERIFY(objects["ready"].toBool());
                QCOMPARE(objects["detections"].toArray().size(), 1);
            }
            QVERIFY(foundFrame);
            QTRY_COMPARE_WITH_TIMEOUT(vm.getVarScoped(scope,"vision.freshness.Ready").toInt(),0,1400);
            QVERIFY(!workspace.scriptBridge()->cameraStatus(c.id)["Ready"].toBool());
            QCOMPARE(vm.getVarScoped(scope,MultiVision::variablePrefix(c.id)+".Ready").toInt(),0);
            const auto stale = QJsonDocument::fromJson(
                vm.getVarScoped(scope, "vision.freshness.Objects").toString().toUtf8()).object();
            QVERIFY(!stale["ready"].toBool());
            QVERIFY(stale["detections"].toArray().isEmpty());
            QVERIFY(stale["tracks"].toArray().isEmpty());
            workspace.inputFrame(image(),now()-1200);
            QTest::qWait(80);
            QCOMPARE(vm.getVarScoped(scope,"vision.freshness.Ready").toInt(),0);
            workspace.inputFrame(image(),now());
            QTRY_COMPARE(vm.getVarScoped(scope,"vision.freshness.Ready").toInt(),1);
            session->stop();
        }
        vm.removeVar(scope);
    }
    void stalledFeedClearsState()
    {
        VisionCameraSession session(config());
        QSignalSpy states(&session, &VisionCameraSession::stateChanged),
            results(&session, &VisionCameraSession::resultReady);
        session.start();
        QTRY_VERIFY(states.size() >= 2);
        session.offerFrame(image(), now());
        QTRY_VERIFY(!results.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(states.last().first().toString() == "Waiting for frames", 2200);
        QVERIFY(session.running());
        session.offerFrame(image(), now());
        QTRY_VERIFY(results.size() >= 2);
        QVERIFY(latest(results).tracks[0].uid !=
                qvariant_cast<Result>(results.first().first()).tracks[0].uid);
    }
    void sixteenSourcesAreIndependent()
    {
        QTemporaryDir dir;
        auto path = dir.filePath("frame.png");
        QVERIFY(cv::imwrite(path.toStdString(), image()));
        std::vector<std::unique_ptr<VisionCameraSession>> sessions;
        std::vector<std::unique_ptr<QSignalSpy>> results;
        for (int i = 0; i < 16; ++i)
        {
            auto c = config(QString::number(i));
            c.source = "Image / video";
            c.address = path;
            sessions.push_back(std::make_unique<VisionCameraSession>(c));
            results.push_back(std::make_unique<QSignalSpy>(sessions.back().get(),
                                                           &VisionCameraSession::resultReady));
            sessions.back()->start();
        }
        QTRY_VERIFY_WITH_TIMEOUT(std::all_of(results.begin(), results.end(),
                                             [](const auto& spy) { return spy->size() >= 2; }),
                                 5000);
        for (int i = 0; i < 16; ++i)
            QCOMPARE(latest(*results[i]).cameraId, QString::number(i));
    }
    void uiBackpressureBoundsResults()
    {
        VisionCameraSession session(config());
        QSignalSpy states(&session, &VisionCameraSession::stateChanged),
            results(&session, &VisionCameraSession::resultReady);
        session.start();
        QTRY_VERIFY(states.size() >= 2);
        session.offerFrame(image(), now());
        QThread::msleep(250);
        QCOMPARE(results.size(), 0);
        QCoreApplication::processEvents();
        QVERIFY(results.size() <= 1);
        QTRY_VERIFY(!results.isEmpty());
        for (int i = 0; i < 50; ++i)
            session.offerFrame(image(i + 30), now());
        QTRY_COMPARE(latest(results).detections[0].box.x(), 79.0);
    }
    void realYoloInference()
    {
        const auto model = qEnvironmentVariable("DELTA_YOLO_TEST_MODEL");
        if (model.isEmpty())
            QSKIP("Set DELTA_YOLO_TEST_MODEL to test a local YOLOv8/11 detection ONNX model");
        auto c = config();
        c.yolo = true;
        c.modelPath = model;
        c.inputSize = 640;
        Engine engine;
        engine.configure(c);
        const auto r = engine.process(image(), 1, 1000);
        QVERIFY2(r.errors.isEmpty(), qPrintable(r.errors.join('\n')));
        QVERIFY(!r.image.isNull());
    }
};
int main(int argc, char** argv)
{
    if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--camera-capture-helper") {
        const auto attempts = qEnvironmentVariable("DELTAX_TEST_CAPTURE_ATTEMPTS");
        if (!attempts.isEmpty()) {
            char input[16384];
            if (!std::fgets(input, sizeof(input), stdin)) return 2;
            QFile marker(attempts);
            if (!marker.open(QIODevice::Append) || marker.write("1", 1) != 1) return 2;
            marker.close();
            QThread::msleep(600);
            std::fputs("{\"op\":\"open\",\"error\":\"Test camera sent no frames\"}\n", stdout);
            std::fflush(stdout);
            return 1;
        }
        return runCameraCaptureHelper(argc, argv);
    }
    if (argc == 2 && QString::fromLocal8Bit(argv[1]).startsWith("--capture-fault-")) {
        const QString mode = QString::fromLocal8Bit(argv[1]).mid(16);
        char input[16384];
        if (!std::fgets(input, sizeof(input), stdin)) return 2;
        if (mode == "open-hang") { QThread::sleep(60); return 0; }
        if (mode == "bad-reply") { std::fputs("garbage\n", stdout); std::fflush(stdout); QThread::sleep(60); return 0; }
        if (mode == "oversized") {
            const QByteArray block(65536, 'x');
            for (int i = 0; i < 600; ++i) std::fwrite(block.constData(), 1, block.size(), stdout);
            std::fflush(stdout); QThread::sleep(60); return 0;
        }
        std::fputs("{\"op\":\"open\",\"width\":240,\"height\":160}\n", stdout); std::fflush(stdout);
        if (!std::fgets(input, sizeof(input), stdin)) return 2;
        if (mode == "crash") return 17;
        QThread::sleep(60); return 0;
    }
    QApplication app(argc, argv);
    app.setApplicationName("DeltaVisionTests");
    if (app.arguments().contains("--preview"))
    {
        UiTheme::apply(app, "Dark");
        auto& vm = VariableManager::instance();
        const QString folder = QDir::tempPath() + "/delta-vision-preview";
        QDir().mkpath(folder);
        cv::Mat a(480, 640, CV_8UC3, cv::Scalar(25, 32, 45));
        cv::rectangle(a, {120, 130, 100, 80}, {230, 230, 230}, -1);
        cv::circle(a, {410, 300}, 55, {230, 230, 230}, -1);
        cv::Mat b(480, 640, CV_8UC3, cv::Scalar(38, 32, 26));
        cv::rectangle(b, {280, 200, 100, 100}, {230, 230, 230}, -1);
        cv::imwrite((folder + "/a.png").toStdString(), a);
        cv::imwrite((folder + "/b.png").toStdString(), b);
        auto ca = config("camera-a"), cb = config("camera-b");
        ca.name = "Overhead";
        cb.name = "Inspection";
        ca.source = cb.source = "Image / video";
        ca.address = folder + "/a.png";
        cb.address = folder + "/b.png";
        const bool moving = app.arguments().contains("--counting-preview");
        if (moving)
        {
            ca.source = "Current camera";
            ca.name = "Conveyor demo";
            ca.counting = {{"enabled", true}, {"algorithm", "Blob"}, {"position", .5}};
        }
        vm.updateVarScoped(
            "preview", "Vision.Cameras",
            QString::fromUtf8(QJsonDocument(QJsonArray{ca.toJson(), cb.toJson()}).toJson()));
        MultiCameraVisionWorkspace w("preview");
        QTabWidget window;
        window.addTab(&w, "Cameras");
        window.addTab(w.setupWidget(), "Camera setup");
        QObject::connect(&w, &MultiCameraVisionWorkspace::setupRequested, &window,
                         [&] { window.setCurrentIndex(1); });
        QObject::connect(&w, &MultiCameraVisionWorkspace::devicesRequested, &window,
                         [&] { window.setCurrentIndex(0); });
        window.setWindowTitle("Object Detector · camera workspace preview");
        window.resize(1200, 760);
        window.show();
        for (auto s : w.findChildren<VisionCameraSession*>())
            s->start();
        QTimer feed;
        int step = 0;
        QObject::connect(&feed, &QTimer::timeout, &w,
                         [&]
                         {
                             cv::Mat frame(480, 640, CV_8UC3, cv::Scalar(25, 32, 45));
                             const int x = 20 + (step++ % 140) * 4;
                             cv::rectangle(frame, {x, 180, 40, 60}, {230, 230, 230}, -1);
                             w.inputFrame(frame, now());
                         });
        if (moving)
            feed.start(33);
        const int result = app.exec();
        w.setParent(nullptr);
        return result;
    }
    Test test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_multi_camera_vision.moc"
