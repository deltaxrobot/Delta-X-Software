#include "VisionPage.h"

#include "Object.h"
#include "VisionWorkflow.h"
#include <QSignalSpy>
#include "ui_VisionPage.h"

#include <QGroupBox>
#include <QLayout>
#include <QPixmap>
#include <QTest>

namespace
{
// A Vision tab inside a window, as RobotWindow gives it to the page.
QWidget* namedTab(QWidget* window)
{
    auto* tab = new QWidget(window);
    tab->setObjectName("tObjectDetecting");
    return tab;
}

struct Fixture
{
    QWidget window;
    QWidget* tab = namedTab(&window);
    VisionPage page{tab};
};

void setFields(VisionPage& page, const QStringList& values)
{
    page.ui->leEdgeThreshold->setText(values.value(0));
    page.ui->leCenterThreshold->setText(values.value(1));
    page.ui->leMinRadius->setText(values.value(2));
    page.ui->leMaxRadius->setText(values.value(3));
}
} // namespace

class VisionPageTest : public QObject
{
    Q_OBJECT

  private slots:
    void toolbarRoutesOnlyTheDisplayedAction();
    void formKeepsTheNamesItsUsersLookUp();
    void formKeepsTheMargins();
    void groupBoxesShowAndHideTheirFrames();
    void circleParametersFallBackToDefaults_data();
    void circleParametersFallBackToDefaults();
    void drawnRectangleGivesTheSizeFilter();
    void imageInfoShowsSizeAndZoom();
    void closingViewersReleasesTheirLastFrame();
};

void VisionPageTest::toolbarRoutesOnlyTheDisplayedAction()
{
    Fixture f;
    QSignalSpy sources(&f.page, &VisionPage::selectSourceRequested);
    QSignalSpy files(f.page.ui->pbLoadTestImage, &QAbstractButton::clicked);
    QSignalSpy setup(&f.page, &VisionPage::setupStepRequested);
    QSignalSpy tracking(&f.page, &VisionPage::trackingRequested);
    VisionWorkflow::State state;
    using VisionWorkflow::Action;
    state.action = Action::SelectSource;
    f.page.triggerToolbarAction(state);
    QCOMPARE(sources.count(), 1);
    QCOMPARE(files.count(), 0);
    state.action = Action::OpenFile;
    f.page.triggerToolbarAction(state);
    QCOMPARE(files.count(), 1);
    state.action = Action::Unavailable;
    f.page.triggerToolbarAction(state);
    QCOMPARE(files.count(), 1);
    QCOMPARE(sources.count(), 1);
    QCOMPARE(setup.count(), 0);
    QCOMPARE(tracking.count(), 0);
    state.action = Action::GoToStep;
    state.blockedStep = VisionWorkflow::Calibration;
    f.page.triggerToolbarAction(state);
    QCOMPARE(setup.count(), 1);
    QCOMPARE(setup.first().first().toInt(), int(VisionWorkflow::Calibration));
    state.action = Action::Start;
    f.page.triggerToolbarAction(state);
    state.action = Action::Stop;
    f.page.triggerToolbarAction(state);
    QCOMPARE(tracking.count(), 2);
    QVERIFY(tracking.first().first().toBool());
    QVERIFY(!tracking.last().first().toBool());
}

void VisionPageTest::formKeepsTheNamesItsUsersLookUp()
{
    Fixture f;
    // RobotWindow finds the intrinsic calibration button by name.
    QVERIFY(f.tab->findChild<QPushButton*>("pbIntrinsicCalibration"));
    // The tab keeps the name RobotWindow and the tests use for it.
    QCOMPARE(f.tab->objectName(), QString("tObjectDetecting"));
    QCOMPARE(f.page.ui->saObjectDetecting->parentWidget(), f.tab);
    QCOMPARE(f.page.ui->gvImageViewer->window(), &f.window);
}

void VisionPageTest::formKeepsTheMargins()
{
    Fixture f;
    // The tab layout keeps the margins it had in RobotWindow.ui.
    QCOMPARE(f.tab->layout(), f.page.ui->verticalLayout_25);
    QCOMPARE(f.tab->layout()->contentsMargins(), QMargins(0, 5, 0, 0));
    QCOMPARE(f.tab->layout()->spacing(), 5);
    // Panels without their own margins get the form default of RobotWindow.ui.
    QCOMPARE(f.page.ui->fCirclePanel->layout()->contentsMargins(), QMargins(11, 11, 11, 11));
    QCOMPARE(f.page.ui->gbTracking->layout()->contentsMargins(), QMargins(11, 11, 11, 11));
}

void VisionPageTest::groupBoxesShowAndHideTheirFrames()
{
    Fixture f;
    auto* layout = new QVBoxLayout(&f.window);
    layout->addWidget(f.tab);
    f.window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&f.window));
    const QList<QPair<QGroupBox*, QWidget*>> pairs{
        {f.page.ui->gbImageProvider, f.page.ui->fImageProvider},
        {f.page.ui->gbCameraObject, f.page.ui->fVisionObjectFrame},
        {f.page.ui->gbCameraVariable, f.page.ui->fVisionVariableFrame},
        {f.page.ui->gbTracking, f.page.ui->fTracking},
        {f.page.ui->gbImageViewer, f.page.ui->fImageViewer}};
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

void VisionPageTest::circleParametersFallBackToDefaults_data()
{
    QTest::addColumn<QStringList>("fields");
    QTest::addColumn<QList<int>>("expected");
    QTest::newRow("valid") << QStringList{"150", "40", "20", "80"} << QList<int>{150, 40, 20, 80};
    QTest::newRow("empty") << QStringList{"", "", "", ""} << QList<int>{100, 30, 10, 60};
    QTest::newRow("zero and negative") << QStringList{"0", "-5", "0", "-1"} << QList<int>{100, 30, 10, 60};
    QTest::newRow("not a number") << QStringList{"abc", "x", "y", "z"} << QList<int>{100, 30, 10, 60};
    QTest::newRow("max equal to min") << QStringList{"100", "30", "25", "25"} << QList<int>{100, 30, 25, 75};
    QTest::newRow("max below min") << QStringList{"100", "30", "40", "20"} << QList<int>{100, 30, 40, 90};
    QTest::newRow("max just above min") << QStringList{"100", "30", "40", "41"} << QList<int>{100, 30, 40, 41};
    QTest::newRow("max below default min") << QStringList{"100", "30", "", "8"} << QList<int>{100, 30, 10, 60};
}

void VisionPageTest::circleParametersFallBackToDefaults()
{
    QFETCH(QStringList, fields);
    QFETCH(QList<int>, expected);
    Fixture f;
    setFields(f.page, fields);
    const CircleDetectionParameters circle = f.page.circleParameters();
    QCOMPARE((QList<int>{circle.edgeThreshold, circle.centerThreshold, circle.minRadius, circle.maxRadius}),
             expected);
}

void VisionPageTest::drawnRectangleGivesTheSizeFilter()
{
    Fixture f;
    f.page.ui->leMinLRec->setText("0.8");
    f.page.ui->leMaxLRec->setText("1.2");
    f.page.ui->leMinWRec->setText("0.5");
    f.page.ui->leMaxWRec->setText("1.5");

    const Object filter = f.page.objectFilterFromImageRect(QRectF(10, 20, 30.7, 50.9));

    // The length is the height of the rectangle and the width its width,
    // both cut to whole pixels.
    QCOMPARE(f.page.ui->leWRec->text(), QString("30"));
    QCOMPARE(f.page.ui->leLRec->text(), QString("50"));
    QCOMPARE(filter.RangeLength.Min.Image, 40.0f);
    QCOMPARE(filter.RangeLength.Max.Image, 60.0f);
    QCOMPARE(filter.RangeWidth.Min.Image, 15.0f);
    QCOMPARE(filter.RangeWidth.Max.Image, 45.0f);
}

void VisionPageTest::imageInfoShowsSizeAndZoom()
{
    Fixture f;
    f.page.ui->lbMatSize->setText("stale");
    f.page.showImageInfo();
    QCOMPARE(f.page.ui->lbMatSize->text(), QString());
    QVERIFY(f.page.ui->lbDisplayRatio->text().endsWith('%'));

    QPixmap image(640, 480);
    image.fill(Qt::gray);
    f.page.ui->gvImageViewer->SetImage(image);
    f.page.showImageInfo();
    QCOMPARE(f.page.ui->lbMatSize->text(), QStringLiteral("640 × 480"));
    const int zoom = qRound(f.page.ui->gvImageViewer->GetRatio() * 100);
    QCOMPARE(f.page.ui->lbDisplayRatio->text(), QString("%1%").arg(zoom));
}

void VisionPageTest::closingViewersReleasesTheirLastFrame()
{
    QPointer<QGraphicsScene> visionScene, previewScene;
    {
        ImageViewer vision;
        ImageViewer2 preview;
        QPixmap frame(1280, 720);
        frame.fill(Qt::blue);
        vision.SetImage(frame);
        preview.SetImage(frame);
        visionScene = vision.scene();
        previewScene = preview.scene();
    }
    QVERIFY(visionScene.isNull());
    QVERIFY(previewScene.isNull());
}

QTEST_MAIN(VisionPageTest)
#include "tst_vision_page.moc"
