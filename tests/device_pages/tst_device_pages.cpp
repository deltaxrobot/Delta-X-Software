#include "ConveyorPage.h"
#include "EncoderPage.h"
#include "ExternalDevicePage.h"
#include "SliderPage.h"
#include "ui_ConveyorPage.h"
#include "ui_EncoderPage.h"
#include "ui_ExternalDevicePage.h"
#include "ui_SliderPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <QTextEdit>

class DevicePagesTest : public QObject
{
    Q_OBJECT

  private slots:
    void sliderFormKeepsNamesAndDefaults();
    void sliderReportsConfirmedFields();
    void externalDeviceFormKeepsNames();
    void externalDeviceSendsAndClearsTheField();
    void externalDeviceShowsReceivedLines();
    void encoderFormKeepsNamesAndMargins();
    void encoderShowsControlsForItsType_data();
    void encoderShowsControlsForItsType();
    void encoderShowsMeasuredVelocity();
    void conveyorFormKeepsNamesAndMargins();
    void conveyorCustomCommandsAreRequested();
    void conveyorJogSpeedFollowsTheDirection_data();
    void conveyorJogSpeedFollowsTheDirection();
};

void DevicePagesTest::sliderFormKeepsNamesAndDefaults()
{
    // A tab inside a window: the style gives a top-level widget other margins.
    QWidget window;
    QWidget& tab = *new QWidget(&window);
    SliderPage page(&tab);
    // RobotWindow, the device inventory and the tests find these by name.
    for (const char* name : {"frame_45", "lbSliderCOMName", "pbSlidingConnect", "cbSelectedSlider",
                             "cbSliderType", "pbSlidingHome", "pbSlidingDisable", "leSlidingSpeed",
                             "leSlidingPosition"})
        QVERIFY2(tab.findChild<QWidget*>(name), name);
    QCOMPARE(page.ui->pbSlidingConnect->text(), QString("Connect"));
    QCOMPARE(page.ui->pbSlidingHome->text(), QString("Home"));
    QCOMPARE(page.ui->pbSlidingDisable->text(), QString("Disable motors"));
    QCOMPARE(page.ui->cbSliderType->currentText(), QString("V1"));
    // The margins of the form RobotWindow.ui held these pages in.
    QCOMPARE(tab.layout()->contentsMargins(), QMargins(11, 11, 11, 11));
}

void DevicePagesTest::sliderReportsConfirmedFields()
{
    QWidget tab;
    SliderPage page(&tab);
    QSignalSpy speed(&page, &SliderPage::speedEntered);
    QSignalSpy position(&page, &SliderPage::positionEntered);

    page.ui->leSlidingSpeed->setText("40");
    page.ui->leSlidingPosition->setText("125.5");
    QCOMPARE(speed.size(), 0);
    QTest::keyClick(page.ui->leSlidingSpeed, Qt::Key_Return);
    QCOMPARE(speed.size(), 1);
    QCOMPARE(speed.at(0).at(0).toString(), QString("40"));
    QCOMPARE(position.size(), 0);
    QTest::keyClick(page.ui->leSlidingPosition, Qt::Key_Return);
    QCOMPARE(position.size(), 1);
    QCOMPARE(position.at(0).at(0).toString(), QString("125.5"));
    QCOMPARE(speed.size(), 1);
    // The fields keep their text, so the operator can send the value again.
    QCOMPARE(page.ui->leSlidingSpeed->text(), QString("40"));
}

void DevicePagesTest::externalDeviceFormKeepsNames()
{
    // A tab inside a window: the style gives a top-level widget other margins.
    QWidget window;
    QWidget& tab = *new QWidget(&window);
    ExternalDevicePage page(&tab);
    for (const char* name : {"frame_49", "lbExternalCOMName", "pbExternalControllerConnect",
                             "cbSelectedDevice", "leTransmitToMCU", "teReceiveFromMCU"})
        QVERIFY2(tab.findChild<QWidget*>(name), name);
    QCOMPARE(page.ui->pbExternalControllerConnect->text(), QString("Connect"));
    // The margins of the form RobotWindow.ui held these pages in.
    QCOMPARE(tab.layout()->contentsMargins(), QMargins(11, 11, 11, 11));
}

void DevicePagesTest::externalDeviceSendsAndClearsTheField()
{
    QWidget tab;
    ExternalDevicePage page(&tab);
    QString fieldDuringSignal;
    QSignalSpy sent(&page, &ExternalDevicePage::textEntered);
    connect(&page, &ExternalDevicePage::textEntered, &page,
            [&] { fieldDuringSignal = page.ui->leTransmitToMCU->text(); });

    page.ui->leTransmitToMCU->setText("LED ON");
    QTest::keyClick(page.ui->leTransmitToMCU, Qt::Key_Return);
    QCOMPARE(sent.size(), 1);
    QCOMPARE(sent.at(0).at(0).toString(), QString("LED ON"));
    QCOMPARE(fieldDuringSignal, QString("LED ON"));
    QVERIFY(page.ui->leTransmitToMCU->text().isEmpty());
}

void DevicePagesTest::externalDeviceShowsReceivedLines()
{
    QWidget tab;
    ExternalDevicePage page(&tab);
    auto* view = page.ui->teReceiveFromMCU;

    page.appendReceived("first");
    page.appendReceived("second\n");
    QCOMPARE(view->toPlainText(), QString("first\nsecond\n"));
    QCOMPARE(view->textCursor().position(), view->toPlainText().size());

    // With 50 lines shown, the next text starts the view again.
    for (int i = 0; i < 48; ++i)
        page.appendReceived(QString::number(i));
    QCOMPARE(view->toPlainText().count('\n'), 50);
    QVERIFY(view->toPlainText().startsWith("first\n"));
    page.appendReceived("fresh");
    QCOMPARE(view->toPlainText(), QString("fresh\n"));
}

void DevicePagesTest::encoderFormKeepsNamesAndMargins()
{
    QWidget window;
    QWidget& tab = *new QWidget(&window);
    tab.setObjectName("EncoderTab");
    EncoderPage page(&tab);
    // RobotWindow, the device inventory and the tests find these by name.
    for (const char* name : {"frame_40", "lbEncoderCOMname", "cbSelectedEncoder", "pbConnectEncoder",
                             "cbEncoderType", "pbCalibrateEncoder", "leEncoderVelocity",
                             "leEncoderInterval", "leEncoderCurrentPosition", "pbStartScheduledEncoder"})
        QVERIFY2(tab.findChild<QWidget*>(name), name);
    QCOMPARE(tab.objectName(), QString("EncoderTab"));
    QCOMPARE(tab.layout(), page.ui->verticalLayout_8);
    QCOMPARE(tab.layout()->contentsMargins(), QMargins(11, 11, 11, 11));
    QCOMPARE(page.ui->frame_40ConnectionLayout->contentsMargins(), QMargins(6, 2, 6, 2));
}

void DevicePagesTest::encoderShowsControlsForItsType_data()
{
    QTest::addColumn<QString>("type");
    QTest::addColumn<bool>("linked");
    QTest::addColumn<QList<bool>>("shown"); // connect, set velocity, link to X, conveyor source
    QTest::newRow("X Encoder") << "X Encoder" << false << QList<bool>{true, false, true, true};
    QTest::newRow("X Encoder linked") << "X Encoder" << true << QList<bool>{false, false, true, true};
    QTest::newRow("Sub Encoder") << "Sub Encoder" << false << QList<bool>{false, false, false, true};
    QTest::newRow("Virtual Encoder") << "Virtual Encoder" << false << QList<bool>{false, true, true, true};
    QTest::newRow("Virtual Encoder linked") << "Virtual Encoder" << true << QList<bool>{false, true, true, true};
    QTest::newRow("no type") << "" << false << QList<bool>{false, false, false, false};
}

void DevicePagesTest::encoderShowsControlsForItsType()
{
    QFETCH(QString, type);
    QFETCH(bool, linked);
    QFETCH(QList<bool>, shown);
    QWidget tab;
    EncoderPage page(&tab);
    page.ui->cbEncoderType->setCurrentIndex(page.ui->cbEncoderType->findText(type));
    page.ui->cbLinkToConveyorX->setChecked(linked);

    page.showTypeControls();

    QCOMPARE((QList<bool>{!page.ui->pbConnectEncoder->isHidden(), !page.ui->pbSetEncoderVelocity->isHidden(),
                          !page.ui->cbLinkToConveyorX->isHidden(), !page.ui->cbConveyorLinkToEncoder->isHidden()}),
             shown);
}

void DevicePagesTest::encoderShowsMeasuredVelocity()
{
    QWidget tab;
    EncoderPage page(&tab);
    page.ui->leEncoderVelocity->setText("unchanged");

    // The first position only starts the measurement.
    page.showMeasuredVelocity(100.0f);
    QCOMPARE(page.ui->leEncoderVelocity->text(), QString("unchanged"));

    QElapsedTimer elapsed;
    elapsed.start();
    QTest::qWait(200);
    const qint64 upper = elapsed.elapsed();
    page.showMeasuredVelocity(120.0f);
    const qint64 lower = 200;
    // 20 units in 200 ms or a little more: just under 100 units per second.
    const double velocity = page.ui->leEncoderVelocity->text().toDouble();
    QVERIFY2(velocity <= 20.0 * 1000.0 / lower + 0.001, qPrintable(page.ui->leEncoderVelocity->text()));
    QVERIFY2(velocity >= 20.0 * 1000.0 / (upper + 50) - 0.001, qPrintable(page.ui->leEncoderVelocity->text()));
    QCOMPARE(page.ui->leEncoderVelocity->text().section('.', 1).size(), 3);

    // Moving back gives a negative velocity from the last position.
    QTest::qWait(100);
    page.showMeasuredVelocity(110.0f);
    QVERIFY2(page.ui->leEncoderVelocity->text().toDouble() < 0, qPrintable(page.ui->leEncoderVelocity->text()));
}

void DevicePagesTest::conveyorFormKeepsNamesAndMargins()
{
    QWidget window;
    QWidget& tab = *new QWidget(&window);
    tab.setObjectName("ConveyorTab");
    ConveyorPage page(&tab);
    // RobotWindow, the device inventory and the tests find these by name.
    for (const char* name : {"frame_38", "lbConveyorCOMName", "cbSelectedConveyor", "pbConveyorConnect",
                             "cbConveyorType", "cbConveyorMode", "pbSetConveyorMode", "leConveyorXSpeed",
                             "pbSetConveyorSpeed", "pbForwardConveyor", "pbBackwardConveyor", "pbStopConveyor",
                             "leConveyorXAbsolutePosition", "pbMoveConveyorPosition", "pbResetConveyorOrigin"})
        QVERIFY2(tab.findChild<QWidget*>(name), name);
    QCOMPARE(tab.objectName(), QString("ConveyorTab"));
    QCOMPARE(tab.layout(), page.ui->verticalLayout_22);
    QCOMPARE(tab.layout()->contentsMargins(), QMargins(11, 11, 11, 11));
}

void DevicePagesTest::conveyorCustomCommandsAreRequested()
{
    QWidget tab;
    ConveyorPage page(&tab);
    QSignalSpy requested(&page, &ConveyorPage::customCommandRequested);
    const QList<QPair<QPushButton*, QLineEdit*>> rows{
        {page.ui->pbStartCustomConveyor1, page.ui->pbStartCustomConveyor1Command},
        {page.ui->pbStartCustomConveyor2, page.ui->pbStartCustomConveyor2Command},
        {page.ui->pbStartCustomConveyor3, page.ui->pbStartCustomConveyor3Command},
        {page.ui->pbStopCustomConveyor1, page.ui->pbStopCustomConveyor1Command},
        {page.ui->pbStopCustomConveyor2, page.ui->pbStopCustomConveyor2Command},
        {page.ui->pbStopCustomConveyor3, page.ui->pbStopCustomConveyor3Command}};
    QStringList expected;
    for (int i = 0; i < rows.size(); ++i) {
        const QString command = QString("conveyor0 M31%1").arg(i);
        rows[i].second->setText(command);
        rows[i].first->click();
        QTest::keyClick(rows[i].second, Qt::Key_Return);
        expected << command << command;
    }
    QStringList seen;
    for (const auto& arguments : requested)
        seen << arguments.at(0).toString();
    QCOMPARE(seen, expected);
}

void DevicePagesTest::conveyorJogSpeedFollowsTheDirection_data()
{
    QTest::addColumn<QString>("field");
    QTest::addColumn<int>("direction");
    QTest::addColumn<bool>("accepted");
    QTest::addColumn<QString>("result");
    QTest::newRow("forward") << "30" << 1 << true << "30";
    QTest::newRow("backward") << "30" << -1 << true << "-30";
    QTest::newRow("forward from negative") << "-30" << 1 << true << "30";
    QTest::newRow("backward from negative") << "-30" << -1 << true << "-30";
    QTest::newRow("zero forward") << "0" << 1 << true << "50";
    QTest::newRow("zero backward") << "0" << -1 << true << "-50";
    QTest::newRow("decimal") << "12.5" << -1 << true << "-12.5";
    QTest::newRow("empty") << "" << 1 << false << "";
    QTest::newRow("not a number") << "fast" << 1 << false << "fast";
    QTest::newRow("infinite") << "inf" << -1 << false << "inf";
}

void DevicePagesTest::conveyorJogSpeedFollowsTheDirection()
{
    QFETCH(QString, field);
    QFETCH(int, direction);
    QFETCH(bool, accepted);
    QFETCH(QString, result);
    QWidget tab;
    ConveyorPage page(&tab);
    page.ui->leConveyorXSpeed->setText(field);
    QCOMPARE(page.setJogSpeed(direction), accepted);
    QCOMPARE(page.ui->leConveyorXSpeed->text(), result);
}

QTEST_MAIN(DevicePagesTest)
#include "tst_device_pages.moc"
