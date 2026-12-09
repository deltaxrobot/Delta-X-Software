#include "GeometryPage.h"
#include "ui_GeometryPage.h"

#include <QGroupBox>
#include <QLayout>
#include <QTest>

class GeometryPageTest : public QObject
{
    Q_OBJECT

  private slots:
    void formKeepsTheNamesItsUsersLookUp();
    void formKeepsTheMargins();
    void groupBoxesShowAndHideTheirFrames();
};

void GeometryPageTest::formKeepsTheNamesItsUsersLookUp()
{
    QWidget window;
    auto* tab = new QWidget(&window);
    GeometryPage page(tab);
    // CloudPointToolController finds these by name.
    for (const char* name :
         {"gbCloudPointMapping", "cbInterpolationMethod", "sbGridResolution", "cbAutoRebuild",
          "tableCalibrationPoints", "pbAddCalibrationPoint", "pbRemoveCalibrationPoint",
          "pbUpdateCalibrationPoint", "pbClearCalibrationPoints", "pbRebuildMapping",
          "pbValidateMapping", "leCloudTestInputX", "leCloudTestInputY", "leCloudTestOutputX",
          "leCloudTestOutputY", "leCloudTestConfidence", "leCloudTestError",
          "pbTransformCloudPoint", "pbSaveCloudMapping", "pbLoadCloudMapping",
          "pbExportToVariables", "pbImportFromVariables", "lbPointCount", "lbAvgError",
          "lbMaxError", "lbCoverage", "lbCloudMappingStatus", "frameCloudPointCalibration",
          "frameCloudPointSettings", "frameCloudPointTest", "frameCloudPointStats",
          "frameCloudPointButtons", "frameCloudPointFiles"})
        QVERIFY2(tab->findChild<QWidget*>(name), name);
    // RobotWindow moves the tracking manager to the Vision page and adds the
    // calibration camera view to fPointTool.
    QCOMPARE(page.ui->gbTrackingManager->parentWidget()->objectName(), QString("fPointTool"));
    QVERIFY(page.ui->fPointTool->layout());
    QVERIFY(qobject_cast<QVBoxLayout*>(page.ui->fPointTool->layout()));
    QCOMPARE(page.ui->cbTrackingEncoderSource->window(), &window);
}

void GeometryPageTest::formKeepsTheMargins()
{
    // A tab inside a window: the style gives a top-level widget other margins.
    QWidget window;
    auto* tab = new QWidget(&window);
    GeometryPage page(tab);
    QVERIFY(tab->layout());
    // The margins of the form RobotWindow.ui held this page in.
    QCOMPARE(tab->layout()->contentsMargins(), QMargins(11, 11, 11, 11));
    QCOMPARE(page.ui->verticalLayout_9->contentsMargins(), QMargins(11, 11, 11, 11));
}

void GeometryPageTest::groupBoxesShowAndHideTheirFrames()
{
    QWidget window;
    auto* tab = new QWidget(&window);
    GeometryPage page(tab);
    auto* layout = new QVBoxLayout(&window);
    layout->addWidget(tab);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const QList<QPair<QGroupBox*, QWidget*>> pairs{
        {page.ui->gbTrackingManager, page.ui->fTrackingManager},
        {page.ui->gbCloudPointMapping, page.ui->fCloudPointMapping}};
    for (const auto& [box, frame] : pairs)
    {
        box->setChecked(true);
        QVERIFY2(!frame->isHidden(), qPrintable(box->objectName()));
        box->setChecked(false);
        QVERIFY2(frame->isHidden(), qPrintable(box->objectName()));
        box->setChecked(true);
        QVERIFY2(!frame->isHidden(), qPrintable(box->objectName()));
    }
}

QTEST_MAIN(GeometryPageTest)
#include "tst_geometry_page.moc"
