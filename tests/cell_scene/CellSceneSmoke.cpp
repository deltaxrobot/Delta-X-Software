#include "CellScene.h"
#include "ImageViewer.h"
#include "RobotWindow.h"
#include "UiTheme.h"
#include <QAbstractButton>
#include <QDoubleSpinBox>
#include <QGroupBox>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

namespace
{
template <typename T> T* control(RobotWindow& window, const char* name)
{
    auto* widget = window.findChild<T*>(QString::fromLatin1(name));
    if (!widget)
        qFatal("Missing test control: %s", name);
    return widget;
}

void setField(RobotWindow& w, const char* name, double value)
{
    control<QLineEdit>(w, name)->setText(QString::number(value));
}
} // namespace

class CellSceneSmoke final : public QObject
{
    Q_OBJECT
  private slots:
    void trackingAndCalibration();
};

void CellSceneSmoke::trackingAndCalibration()
{
    const QString project = QStringLiteral("simulation");
    auto& vars = VariableManager::instance();
    vars.updateBatchScoped(project,
                           {{"Devices.Inventory", QStringList{"robot0", "conveyor0", "encoder0"}},
                            {"encoder0.EncoderType", 2},
                            {"detect0.CameraSourceId", QStringLiteral("media")}});

    QTextEdit logSink;
    teSoftwareLog = &logSink;
    RobotWindow w(nullptr, project);
    w.resize(1320, 840);
    w.show();
    auto* scene = control<CellScene>(w, "cellScene");
    control<QTabWidget>(w, "twModule")->setCurrentWidget(scene);
    auto* canvas = control<QWidget>(w, "cellCanvas");
    auto* tracking = w.TrackingManagerInstance->Trackings.first();
    auto* encoder = control<QComboBox>(w, "cbEncoderType");
    encoder->setCurrentText("Virtual Encoder");
    QCOMPARE(encoder->currentText(), QString("Virtual Encoder"));
    auto provideSample = [&](float mm)
    {
        return QMetaObject::invokeMethod(
            tracking,
            [tracking, mm]
            {
                tracking->SetVirtualEncoderPosition(mm);
                tracking->GetVirtualEncoderPosition();
                tracking->PublishNow();
            },
            Qt::BlockingQueuedConnection);
    };
    QVERIFY(provideSample(0));
    scene->selectDevice("conveyor0");
    auto* yaw = control<QDoubleSpinBox>(w, "poseYaw");
    auto* apply = control<QPushButton>(w, "applyPose");
    apply->click();
    control<QGroupBox>(w, "gbCameraVariable")->setChecked(true);
    control<QComboBox>(w, "cbAutoUpdateObjectsDisplay")->setCurrentIndex(1);
    setField(w, "leAddObjectWidth", 14);
    setField(w, "leAddObjectHeight", 18);
    for (const auto& p : {QPointF(-50, 12), QPointF(0, -20), QPointF(70, 26)})
    {
        setField(w, "leAddObjectX", p.x());
        setField(w, "leAddObjectY", p.y());
        auto* add = control<QPushButton>(w, "pbAddObjectHere");
        QVERIFY(add->isEnabled());
        add->click();
    }
    QTRY_COMPARE_WITH_TIMEOUT(tracking->getTrackedObjectsCopy().size(), 3, 1500);
    const auto initial = tracking->getTrackedObjectsCopy();
    yaw->setValue(90); // The direction must remain +X while this is only a draft.
    QVERIFY(provideSample(25));
    const auto before = tracking->getTrackedObjectsCopy();
    apply->click();
    QCOMPARE(vars.getVarScoped(project, "conveyor0.Pose.Yaw").toDouble(), 90.);
    QVERIFY(provideSample(25)); // Apply with stationary encoder.
    const auto atApply = tracking->getTrackedObjectsCopy();
    QVERIFY(provideSample(50));
    const auto after = tracking->getTrackedObjectsCopy();
    QCOMPARE(after.size(), 3);
    const QString list = tracking->GetListName();
    for (int i = 0; i < 3; ++i)
    {
        QVERIFY((before[i].center - initial[i].center - QVector3D(25, 0, 0)).length() < .001f);
        QCOMPARE(atApply[i].center, before[i].center);
        QVERIFY((after[i].center - atApply[i].center - QVector3D(0, 25, 0)).length() < .001f);
        QCOMPARE(after[i].uid, initial[i].uid);
        QCOMPARE(after[i].angle, initial[i].angle);
        QCOMPARE(vars.getVarScoped(project, list + QString(".%1.Y").arg(i)).toFloat(),
                 after[i].center.y());
        qInfo() << "UID" << after[i].uid << "start" << initial[i].center << "before Apply"
                << before[i].center << "at Apply" << atApply[i].center
                << "after virtual encoder +25 mm" << after[i].center;
    }

    auto* source = control<QComboBox>(w, "detectorCamera");
    QCOMPARE(source->currentData().toString(), QString("media"));
    // Supply pixels via the real Camera -> ImageProcessing -> DisplayImageNode pipeline.
    QVERIFY(QMetaObject::invokeMethod(
        w.CameraInstance,
        [&w] { w.CameraInstance->SetImages({cv::Mat(240, 320, CV_8UC3, cv::Scalar(55, 55, 55))}); },
        Qt::BlockingQueuedConnection));
    QSignalSpy display(w.ImageProcessingInstance->GetNode("DisplayImageNode"),
                       qOverload<QPixmap>(&TaskNode::HadOutput));
    control<QAbstractButton>(w, "pbCapture")->click();
    auto* viewer = control<ImageViewer>(w, "gvImageViewer");
    QTRY_VERIFY_WITH_TIMEOUT(!display.isEmpty(), 2000);
    QCoreApplication::processEvents();
    QVERIFY(viewer->GetImageSize().width() > 1 && viewer->GetImageSize().height() > 1);
    control<QGroupBox>(w, "gbCameraCalibration_2")->setChecked(true);
    setField(w, "leMappingSourcePoint1X", 0);
    setField(w, "leMappingSourcePoint1Y", 0);
    setField(w, "leMappingSourcePoint2X", 100);
    setField(w, "leMappingSourcePoint2Y", 0);
    auto setTargets = [&](QPointF a, QPointF b)
    {
        setField(w, "leMappingDestinationPoint1X", a.x());
        setField(w, "leMappingDestinationPoint1Y", a.y());
        setField(w, "leMappingDestinationPoint2X", b.x());
        setField(w, "leMappingDestinationPoint2Y", b.y());
        control<QPushButton>(w, "pbCalculateMappingMatrixTool")->click();
    };
    setTargets({-100, 100}, {0, 100});
    QString footprintKey;
    const auto root = project + QStringLiteral(".Cell.Vision.");
    for (const auto& key : vars.keys(project, false))
        if (key.startsWith(root) && key.endsWith(QStringLiteral(".Points")))
            footprintKey = key;
    QVERIFY2(!footprintKey.isEmpty(),
             "Calibration did not publish a footprint from the processed image");
    const QPolygonF first = vars.getVar(footprintKey).value<QPolygonF>();
    QCOMPARE(first.size(), 4);
    QCOMPARE(first[0], QPointF(-100, 100));
    const auto beforeImage = canvas->grab().toImage();
    setTargets({-80, 110}, {-80, 160});
    const QPolygonF second = vars.getVar(footprintKey).value<QPolygonF>();
    const auto afterImage = canvas->grab().toImage();
    QCOMPARE(second.size(), 4);
    QCOMPARE(second[0], QPointF(-80, 110));
    const QSize size = viewer->GetImageSize();
    const QPointF corner(size.height() * .5 - 80.5, size.width() * .5 + 109.5);
    QVERIFY(QLineF(second[2], corner).length() < .01);
    QVERIFY(beforeImage != afterImage);
    qInfo() << "Detector image" << size << "first footprint" << first << "updated footprint"
            << second;
    if (const auto out = qEnvironmentVariable("DELTA_X_SCENE_SMOKE_ARTIFACTS"); !out.isEmpty())
    {
        QVERIFY(beforeImage.save(QDir(out).filePath("coverage-before.png")));
        QVERIFY(afterImage.save(QDir(out).filePath("coverage-after.png")));
    }

    const auto timerStart = tracking->getTrackedObjectsCopy().first().center;
    setField(w, "leEncoderVelocity", 80);
    control<QPushButton>(w, "pbSetEncoderVelocity")->click();
    setField(w, "leEncoderInterval", 100);
    control<QPushButton>(w, "pbSetEncoderInterval")->click();
    QTRY_VERIFY(tracking->getTrackedObjectsCopy().first().center.y() >= timerStart.y() + 5);
    setField(w, "leEncoderInterval", 0);
    control<QPushButton>(w, "pbSetEncoderInterval")->click();
    const auto timerEnd = tracking->getTrackedObjectsCopy().first().center;
    QVERIFY(std::abs(timerEnd.x() - timerStart.x()) < .01);
    qInfo() << "Scheduled virtual encoder confirmed +Y" << timerStart << "->" << timerEnd;

    // Exercise the same callbacks that the GigE/USB3 plugin uses without
    // starting a vendor SDK or touching a physical camera.
    QVERIFY(QMetaObject::invokeMethod(&w, "industrialSceneSources",
                                      Q_ARG(QStringList, (QStringList{"Fixture A", "Fixture B"}))));
    const auto roster = vars.getVarScoped(project, "Devices.CameraSources").toStringList();
    QCOMPARE(roster.size(), 2);
    QVERIFY(source->findData("camera0") >= 0);
    QVERIFY(source->findData("camera1") >= 0);
    const auto frame = cv::Mat(240, 320, CV_8UC3, cv::Scalar(60, 60, 60));
    connect(
        w.CameraInstance, &Camera::RequestCapture, w.CameraInstance,
        [camera = w.CameraInstance, frame] { camera->GetImageFromExternal(frame); },
        Qt::DirectConnection);
    auto online = [&](bool state, QString name)
    {
        return QMetaObject::invokeMethod(&w, "industrialSceneConnection", Q_ARG(bool, state),
                                         Q_ARG(QString, name));
    };
    source->setCurrentIndex(source->findData("camera0"));
    auto* capture = control<QAbstractButton>(w, "pbCapture");
    QVERIFY(!capture->isEnabled());
    QVERIFY(online(true, "Fixture A"));
    QVERIFY(capture->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(viewer->GetImageSize().width() > 1, 5000);
    setTargets({-100, 100}, {0, 100});
    const auto a =
        vars.getVarScoped(project, "Cell.Vision.detect0.camera0.Points").value<QPolygonF>();
    QCOMPARE(a.size(), 4);
    source->setCurrentIndex(source->findData("camera1"));
    QVERIFY(!capture->isEnabled());
    QVERIFY(vars.getVarScoped(project, "camera0.Connected").toBool());
    QVERIFY(control<QLabel>(w, "calibrationCamera")->text().contains("Fixture B"));
    QVERIFY(!vars.containsFullKeyScoped(project, "Cell.Vision.detect0.camera1.Mapping"));
    QVERIFY(online(true, "Fixture B"));
    QTRY_VERIFY_WITH_TIMEOUT(viewer->GetImageSize().width() > 1, 5000);
    setTargets({-80, 110}, {-80, 160});
    const auto b =
        vars.getVarScoped(project, "Cell.Vision.detect0.camera1.Points").value<QPolygonF>();
    QCOMPARE(b.size(), 4);
    QVERIFY(a != b);
    QCOMPARE(vars.getVarScoped(project, "Cell.Vision.detect0.camera0.Points").value<QPolygonF>(),
             a);
    source->setCurrentIndex(source->findData("camera0"));
    QVERIFY(!capture->isEnabled()); // A is offline; its calibration remains available in 3D.
    QVERIFY(vars.getVarScoped(project, "camera1.Connected").toBool());
    QVERIFY(control<QLabel>(w, "calibrationCamera")->text().contains("Fixture A"));
    QCOMPARE(vars.getVarScoped(project, "detect0.CameraSourceId").toString(), QString("camera0"));
    qInfo() << "Camera routing kept independent device states and calibration for" << roster;
}

int main(int argc, char** argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir config;
    if (!config.isValid())
        return 2;
    QCoreApplication::setOrganizationName(QStringLiteral("DeltaXSceneSmoke"));
    QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::WithoutBraces));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, config.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, config.path());
    QApplication app(argc, argv);
    UiTheme::apply(app, QStringLiteral("Dark"));
    CellSceneSmoke test;
    return QTest::qExec(&test, argc, argv);
}

#include "CellSceneSmoke.moc"
