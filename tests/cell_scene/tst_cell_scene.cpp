#include "CellCalibration.h"
#include "CellScene.h"
#include "CellViewport.h"
#include "VariableManager.h"
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QStandardPaths>
#include <QtTest>

class SceneTest : public QObject
{
    Q_OBJECT
  private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setApplicationName("DeltaX-SceneTest");
    }
    void transform()
    {
        CellPose p;
        p.axis = {10, 20, 30, 90, 0, 90};
        const auto m = p.transform();
        QVERIFY((m.map(QVector3D(0, 0, 1)) - QVector3D(11, 20, 30)).length() < .001);
        QVERIFY((m.map(QVector3D(1, 0, 0)) - QVector3D(10, 21, 30)).length() < .001);
    }
    void trackingRouting()
    {
        using CellCalibration::trackingConveyor;
        QCOMPARE(trackingConveyor({"conveyor0"}, {}, {}), "conveyor0");
        QCOMPARE(trackingConveyor({"conveyor0", "conveyor1"}, {}, {}), QString());
        QCOMPARE(trackingConveyor({"conveyor0", "conveyor1"}, {}, "conveyor1"), "conveyor1");
        QCOMPARE(trackingConveyor({"conveyor0", "conveyor1"}, "conveyor0", "conveyor1"),
                 "conveyor0");
        QCOMPARE(trackingConveyor({"conveyor0"}, "manual", "conveyor0"), QString());
        QCOMPARE(trackingConveyor({"conveyor0"}, {}, "conveyor1"), QString());
        CellPose robot, belt;
        robot.axis = {10, 23, 91, 0, 0, 30};
        belt.axis = {100, -23, 55, 0, 0, 120};
        QVERIFY((CellCalibration::trackingDirection(belt.transform(), robot.transform()) -
                 QVector3D(0, 1, 0))
                    .length() < .001);
        const auto onPlane = CellCalibration::onPlane(robot.transform(), {0, 0}, 12);
        QCOMPARE(onPlane, QVector3D(10, 23, 12));
    }
    void calibratedCoverage()
    {
        const auto before = CellCalibration::footprint(QTransform(), {641, 481}, true);
        const auto after =
            CellCalibration::footprint(QTransform(2, 0, 0, 2, 30, 40), {641, 481}, true);
        QCOMPARE(before[2], QPointF(640, -480));
        QCOMPARE(after[2], QPointF(1310, -920));
        QCOMPARE(
            CellCalibration::footprint(QTransform(1, 0, .001, 0, 1, 0, 0, 0, 1), {641, 481}, false)
                .size(),
            4);
        QVERIFY(
            CellCalibration::footprint(QTransform(1, 0, -.01, 0, 1, 0, 0, 0, 1), {641, 481}, false)
                .isEmpty());
        QVERIFY(CellCalibration::footprint(QTransform(), {}, false).isEmpty());
    }
    void editAndReopen()
    {
        const QString scope = "scene-test";
        auto& vm = VariableManager::instance();
        vm.removeVarScoped(scope);
        const QVector<CellDevice> devices = {{"robot0", "Robot 1", "Offline"},
                                             {"conveyor0", "Conveyor 1", "Connected"}};
        CellScene scene(scope);
        scene.setDevices(devices);
        auto* x = scene.findChild<QDoubleSpinBox*>("poseX");
        auto* yaw = scene.findChild<QDoubleSpinBox*>("poseYaw");
        auto* apply = scene.findChild<QPushButton*>("applyPose");
        auto* revert = scene.findChild<QPushButton*>("revertPose");
        QSignalSpy applied(&scene, &CellScene::poseApplied);
        scene.selectDevice("conveyor0");
        x->setValue(58.42);
        yaw->setValue(12);
        QVERIFY(!vm.containsFullKeyScoped(scope, "conveyor0.Pose.X"));
        scene.selectDevice("robot0");
        scene.setDevices(devices);
        scene.selectDevice("conveyor0");
        QCOMPARE(x->value(), 58.42);
        scene.setApplyLocked(true);
        QVERIFY(!apply->isEnabled());
        scene.setApplyLocked(false);
        apply->click();
        QCOMPARE(applied.size(), 1);
        QCOMPARE(applied.first().at(0).toString(), QString("conveyor0"));
        QVERIFY(scene.hasAppliedPose("conveyor0"));
        QCOMPARE(vm.getVarScoped(scope, "conveyor0.Pose.X").toDouble(), 58.42);
        QVERIFY(!vm.containsFullKeyScoped(scope, "robot0.Pose.X"));
        QVERIFY(!vm.containsFullKeyScoped(scope, "conveyor0.Position.X"));
        x->setValue(14);
        revert->click();
        QCOMPARE(x->value(), 58.42);
        vm.saveToQSettings();
        vm.loadFromQSettings();
        CellScene reopened(scope);
        reopened.setDevices(devices);
        reopened.selectDevice("conveyor0");
        QCOMPARE(reopened.findChild<QDoubleSpinBox*>("poseYaw")->value(), 12.);
        vm.updateVarScoped(scope, "conveyor0.Pose.Yaw", 15.);
        QTRY_COMPARE(reopened.findChild<QDoubleSpinBox*>("poseYaw")->value(), 15.);
        CellScene other("other-scene");
        other.setDevices(devices);
        QCOMPARE(other.findChild<QDoubleSpinBox*>("poseYaw")->value(), 0.);
    }
    void footprintOverlayCanBeUpdatedAndCleared()
    {
        CellScene scene("scene-footprint-test");
        scene.resize(600, 480);
        scene.show();
        auto* canvas = scene.findChild<QWidget*>("cellCanvas");
        QCoreApplication::processEvents();
        const auto before = canvas->grab().toImage();
        scene.setVisionFootprint(QPolygonF({{-50, -50}, {50, -50}, {50, 50}, {-50, 50}}),
                                 "Calibrated detector area", "robot0");
        const auto calibrated = canvas->grab().toImage();
        QVERIFY(calibrated != before);
        scene.setVisionFootprint(QPolygonF({{-120, -50}, {50, -50}, {50, 50}, {-120, 50}}),
                                 "Calibrated detector area", "robot0");
        QVERIFY(canvas->grab().toImage() != calibrated);
        scene.setVisionFootprint({}, {}, {});
        QCOMPARE(canvas->grab().toImage(), before);
    }
    void cameraIdentity()
    {
        const QString scope = "camera-roster-test";
        VariableManager::instance().removeVarScoped(scope);
        QCOMPARE(CellScene::rememberCamera(scope, "usb:a", "UVC"), "camera0");
        QCOMPARE(CellScene::rememberCamera(scope, "usb:b", "UVC"), "camera1");
        QCOMPARE(CellScene::rememberCamera(scope, "usb:a", "UVC"), "camera0");
        const auto list = CellScene::cameras(scope, {"camera1"});
        QCOMPARE(list.size(), 2);
        QCOMPARE(list.first().status, "Offline");
        QCOMPARE(list.last().status, "Connected");
        QCOMPARE(
            CellScene::rememberCamera(
                scope, "industrial:Hikrobot Test  ·  GigE Vision  ·  S/N X34  ·  10.0.0.1", "A"),
            "camera2");
        QCOMPARE(
            CellScene::rememberCamera(
                scope, "industrial:Hikrobot Test  ·  GigE Vision  ·  S/N X34  ·  10.0.0.2", "A"),
            "camera2");
    }
    void removedCameraCanOnlyReturnThroughExplicitRestore()
    {
        const QString scope = "camera-removal-test";
        auto& vars = VariableManager::instance();
        vars.removeVarScoped(scope);
        QCOMPARE(CellScene::rememberCamera(scope, "industrial:Fixture A", "Fixture A"), "camera0");
        QCOMPARE(CellScene::rememberCamera(scope, "industrial:Fixture B", "Fixture B"), "camera1");
        vars.updateBatchScoped(scope, {{"detect0.CameraSourceId", "camera0"}, {"detect1.CameraSourceId", "camera1"},
            {"Cell.Vision.detect2.0.LastCamera", "camera0"}, {"camera0.Capture.Fps", 20}});
        QVERIFY(CellScene::removeCamera(scope, "camera0"));
        QVERIFY(!CellScene::removeCamera(scope, "camera0"));
        QVERIFY(CellScene::cameraIdentity(scope, "camera0").isEmpty());
        QVERIFY(CellScene::rememberCamera(scope, "industrial:Fixture A", "Fixture A").isEmpty());
        QCOMPARE(CellScene::cameras(scope, {}).size(), 1);
        QCOMPARE(CellScene::cameras(scope, {}).first().id, QString("camera1"));
        QCOMPARE(vars.getVarScoped(scope, "detect0.CameraSourceId").toString(), QString());
        QCOMPARE(vars.getVarScoped(scope, "Cell.Vision.detect2.0.LastCamera").toString(), QString());
        QCOMPARE(vars.getVarScoped(scope, "detect1.CameraSourceId").toString(), QString("camera1"));
        QCOMPARE(CellScene::rememberCamera(scope, "industrial:Fixture A", "Fixture A", true), "camera0");
        QCOMPARE(vars.getVarScoped(scope, "camera0.Capture.Fps").toInt(), 20);
        QVERIFY(vars.getVarScoped(scope, "detect0.CameraSourceId").toString().isEmpty());
    }
    void dragPreview()
    {
        CellScene scene("scene-gesture-test");
        scene.resize(650, 525);
        scene.show();
        scene.setDevices({{"conveyor0", "Conveyor 1", "Offline"}});
        auto* canvas = scene.findChild<QWidget*>("cellCanvas");
        QCoreApplication::processEvents();
        canvas->repaint();
        QPoint start = canvas->rect().center(), end = start + QPoint(32, 5);
        auto drag = [&]
        {
            QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
            QMouseEvent move(QEvent::MouseMove, end, canvas->mapToGlobal(end), Qt::NoButton,
                             Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(canvas, &move);
            QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, end);
        };
        auto* mode = scene.findChildren<QComboBox*>().last();
        QVERIFY(mode->findText("Orbit") >= 0);
        drag(); // Default drag over a device navigates instead of editing.
        QVERIFY(!scene.findChild<QPushButton*>("revertPose")->isEnabled());
        canvas->setFocus();
        QTest::keyClick(canvas, Qt::Key_Home);
        canvas->repaint();
        mode->setCurrentText("Move XY");
        drag();
        QVERIFY(scene.findChild<QDoubleSpinBox*>("poseX")->value() != 0.);
        scene.findChild<QPushButton*>("revertPose")->click();
        canvas->repaint();
        for (auto* tool : scene.findChildren<QComboBox*>())
            if (tool->findText("Rotate Z") >= 0)
                tool->setCurrentText("Rotate Z");
        drag();
        QCOMPARE(scene.findChild<QDoubleSpinBox*>("poseYaw")->value(), 16.);
    }
    void cameraNavigation()
    {
        Cell3D::View v;
        const QSize size(900, 520);
        const auto original = v.rotation;
        v.orbit({0, 400}); // Pass the pole and look up from below.
        QVERIFY(v.rotation.rotatedVector({0, 0, 1}).z() < 0);
        v.orbit({0, 400});
        QVERIFY(std::abs(QQuaternion::dotProduct(original, v.rotation)) > .9999);
        const auto front = v.rotation.rotatedVector({0, 0, 1});
        v.roll(200);
        QVERIFY((v.rotation.rotatedVector({0, 0, 1}) - front).length() < .001);
        QPointF cursor(80, 122);
        auto w = v.center + v.screenVector(cursor - QPointF(450, 260), size);
        v.zoomAt(22, cursor, size);
        QVERIFY(QLineF(v.project(w, size), cursor).length() < .01);
        v.pan({14, -26}, size);
        QVERIFY(QLineF(v.project(w, size), cursor + QPointF(14, -26)).length() < .02);
        v.rotation = QQuaternion::fromAxisAndAngle(1, 0, 0, 90);
        const auto a = v.planeDrag({12, 50}, size, false);
        QVERIFY(std::abs(a.z()) < .001);
        QVERIFY(a.length() < 13. / v.scale(size));
        v.rotation = QQuaternion();
        QVERIFY(std::isfinite(v.planeDrag({0, 20}, size, true).z()));
    }
    void visibleSurfacePicking()
    {
        Cell3D::View v;
        v.rotation = QQuaternion();
        v.span = 100;
        // The blue plate slopes through the orange plate: no face ordering
        // can give correct colors/picks on both sides.
        Cell3D::Mesh slope = {{{-40, -30, -10}, {40, -30, 10}, {0, 40, 0}, qRgb(40, 120, 210)}};
        Cell3D::Mesh flat = {{{-40, -30, 0}, {40, -30, 0}, {0, 40, 0}, qRgb(210, 120, 40)}};
        for (bool reverse : {true, false})
        {
            Cell3D::Surface s;
            s.begin(QSize(100, 100), 1.5);
            if (reverse)
                s.draw(flat, {}, v, 2);
            s.draw(slope, {}, v, 1);
            if (!reverse)
                s.draw(flat, {}, v, 2);
            QCOMPARE(s.pick({35, 60}), 2);
            QCOMPARE(s.pick({65, 60}), 1);
            QCOMPARE(s.pick({2, 2}), -1);
        }
    }
    void deviceMeshesVisibleFromBelow()
    {
        Cell3D::View v;
        v.rotation = QQuaternion::fromAxisAndAngle(1, 0, 0, 180);
        v.span = 520;
        for (const QString id :
             {"robot0", "conveyor0", "slider0", "encoder0", "camera0", "device0"})
        {
            Cell3D::Surface s;
            s.begin(QSize(200, 160), 1.);
            s.draw(Cell3D::mesh(id), {}, v, 42);
            QCOMPARE(s.pick({100, 80}), 42);
        }
    }
};
QTEST_MAIN(SceneTest)
#include "tst_cell_scene.moc"
