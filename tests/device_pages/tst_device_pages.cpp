#include "ExternalDevicePage.h"
#include "SliderPage.h"
#include "ui_ExternalDevicePage.h"
#include "ui_SliderPage.h"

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

QTEST_MAIN(DevicePagesTest)
#include "tst_device_pages.moc"
