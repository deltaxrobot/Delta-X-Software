#include <QtTest>

#include <QDir>
#include <QLabel>
#include <QPluginLoader>
#include <QPushButton>
#include <QComboBox>

#include "DeltaXPlugin.h"
#include "DeltaXCommandProvider.h"
#include "DeltaXPanelProvider.h"
#include "DeltaXPluginMetadata.h"
#include "DeltaXPluginV2.h"

class IndustrialCameraOptionalRuntimeTest : public QObject
{
    Q_OBJECT

private slots:
    void pluginLoadsWithoutMakingVendorSdkMandatory();
    void gigEVisionAcquisition();
};

void IndustrialCameraOptionalRuntimeTest::pluginLoadsWithoutMakingVendorSdkMandatory()
{
    QString pluginPath = qEnvironmentVariable("DELTA_X_INDUSTRIAL_PLUGIN");
    if (pluginPath.isEmpty()) {
        pluginPath = QFINDTESTDATA("../../plugin/IndustrialCameraPlugin.dll");
    }

    QVERIFY2(QFileInfo::exists(pluginPath), qPrintable(pluginPath));
    QPluginLoader loader(pluginPath);
    QVERIFY2(DeltaXPluginContract::compatibilityError(loader.metaData()).isEmpty(),
             qPrintable(DeltaXPluginContract::compatibilityError(loader.metaData())));
    QCOMPARE(DeltaXPluginContract::declaredApiVersion(loader.metaData()), 2);
    QVERIFY2(loader.load(), qPrintable(loader.errorString()));

    QObject* instance = loader.instance();
    QVERIFY2(instance, qPrintable(loader.errorString()));
    DeltaXPlugin* plugin = qobject_cast<DeltaXPlugin*>(instance);
    QVERIFY(plugin);
    QCOMPARE(plugin->GetName(), QStringLiteral("industrialcamera"));

    DeltaXPluginV2* pluginV2 = qobject_cast<DeltaXPluginV2*>(instance);
    QVERIFY(pluginV2);
    QCOMPARE(pluginV2->id(), QStringLiteral("industrialcamera"));
    QCOMPARE(pluginV2->version(), QStringLiteral("2.0.0"));
    QVERIFY(pluginV2->capabilities().contains(QStringLiteral("camera.capture")));
    QVERIFY(qobject_cast<DeltaXPanelProvider*>(instance));
    QVERIFY(qobject_cast<DeltaXCommandProvider*>(instance));

    QWidget* interfaceWidget = plugin->GetUI();
    QVERIFY(interfaceWidget);
    QCOMPARE(qobject_cast<DeltaXPanelProvider*>(instance)->panel(), interfaceWidget);
    QVERIFY(plugin->property("cameraBackendAvailable").isValid());
    QVERIFY(!plugin->property("cameraBackendStatus").toString().isEmpty());

    QPushButton* refreshButton =
        interfaceWidget->findChild<QPushButton*>(QStringLiteral("pbRefresh"));
    QVERIFY(refreshButton);
    refreshButton->click();
    QTest::qWait(500); // Allow the worker-thread enumeration to finish.

    if (qEnvironmentVariableIntValue("DELTA_X_EXPECT_NO_VENDOR") == 1) {
        QVERIFY(!plugin->property("cameraBackendAvailable").toBool());
        QComboBox* cameraList =
            interfaceWidget->findChild<QComboBox*>(QStringLiteral("cbCameraList"));
        QVERIFY(cameraList);
        QCOMPARE(cameraList->count(), 0);
    }

    interfaceWidget->close();
    QVERIFY(loader.unload());
}

// Run explicitly against the local GigE simulator, never the first camera found.
void IndustrialCameraOptionalRuntimeTest::gigEVisionAcquisition()
{
    const QString serial = qEnvironmentVariable("DELTA_X_TEST_GIGE_SERIAL");
    if (serial.isEmpty())
        QSKIP("Set DELTA_X_TEST_GIGE_SERIAL to the simulator serial");
    QPluginLoader loader(qEnvironmentVariable("DELTA_X_INDUSTRIAL_PLUGIN"));
    QVERIFY2(loader.load(), qPrintable(loader.errorString()));
    auto* plugin = qobject_cast<DeltaXPlugin*>(loader.instance());
    QVERIFY(plugin);
    auto* panel = plugin->GetUI();
    auto* cameras = panel->findChild<QComboBox*>("cbCameraList");
    auto* refresh = panel->findChild<QPushButton*>("pbRefresh");
    auto* connectButton = panel->findChild<QPushButton*>("pbConnectCamera");
    auto* shot = panel->findChild<QPushButton*>("pbShotImage");
    QVERIFY(cameras && refresh && connectButton && shot);
    refresh->click();
    panel->resize(420,650);
    panel->show();
    QTRY_VERIFY_WITH_TIMEOUT(cameras->count() > 0, 10000);
    QString saved;
    for (int i = 0; i < cameras->count(); ++i) {
        if (cameras->itemText(i).split(QStringLiteral("  ·  ")).contains("S/N " + serial))
            saved = cameras->itemText(i);
    }
    QVERIFY(!saved.isEmpty());
    const auto bind = [&](const QString& name) {
        bool matched = false;
        QMetaObject::invokeMethod(loader.instance(), "SelectCameraByName", Q_RETURN_ARG(bool, matched), Q_ARG(QString, name));
        return matched;
    };
    QVERIFY(!bind(QStringLiteral("Missing camera")));
    connectButton->click();
    auto* status = panel->findChild<QLabel*>("lbBackendStatus");
    QTRY_VERIFY_WITH_TIMEOUT(status->text().contains("not found"), 10000);
    QCOMPARE(connectButton->text(), QString("Connect"));
    QVERIFY(bind(saved));
    QVERIFY(!cameras->isVisible());
    auto* pause = panel->findChild<QPushButton*>("pbShotVideo");
    auto* display = panel->findChild<QLabel*>("lbCameraDisplay");
    auto* telemetry = panel->findChild<QLabel*>("lbTelemetry");
    QVERIFY(pause && display && telemetry);
    int visionFrames = 0;
    connect(plugin, &DeltaXPlugin::CapturedImage, this, [&](const cv::Mat& frame) {
        if (!frame.empty()) ++visionFrames;
    });
    for (int cycle = 0; cycle < 2; ++cycle) {
        connectButton->click();
        QTRY_COMPARE_WITH_TIMEOUT(status->text(), QString("Live"), 10000);
        QVERIFY(!display->pixmap().isNull());
        QTRY_VERIFY_WITH_TIMEOUT(!telemetry->text().endsWith(" 0.0 fps"), 6000);
        QVERIFY(shot->isEnabled());
        qInfo() << "Live preview:" << telemetry->text();
        QCOMPARE(visionFrames, cycle);
        pause->click();
        const auto held = display->pixmap().cacheKey();
        QTest::qWait(300);
        QCOMPARE(display->pixmap().cacheKey(), held);
        emit plugin->RequestCapture();
        QTRY_COMPARE_WITH_TIMEOUT(visionFrames, cycle + 1, 5000);
        pause->click();
        QTRY_VERIFY_WITH_TIMEOUT(display->pixmap().cacheKey() != held, 5000);
        connectButton->click();
        QVERIFY(!shot->isEnabled());
        QVERIFY(display->pixmap().isNull());
    }
    QVERIFY(loader.unload());
}

QTEST_MAIN(IndustrialCameraOptionalRuntimeTest)
#include "tst_industrial_camera_optional_runtime.moc"
