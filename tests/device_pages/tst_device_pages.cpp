#include "ConveyorPage.h"
#include "ConveyorProtocol.h"
#include "EncoderPage.h"
#include "RobotPage.h"
#include "ExternalDevicePage.h"
#include "SliderPage.h"
#include "ui_ConveyorPage.h"
#include "ui_EncoderPage.h"
#include "ui_RobotPage.h"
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
#include <QVBoxLayout>

class DevicePagesTest : public QObject
{
    Q_OBJECT

  private slots:
    void sliderFormKeepsNamesAndDefaults();
    void sliderReportsConfirmedFields();
    void externalDeviceFormKeepsNames();
    void externalDeviceSendsAndClearsTheField();
    void externalDeviceShowsReceivedLines();
    void externalDeviceSamplesIndependentlyForEachProject();
    void encoderFormKeepsNamesAndMargins();
    void encoderShowsControlsForItsType_data();
    void encoderShowsControlsForItsType();
    void encoderShowsMeasuredVelocity();
    void conveyorFormKeepsNamesAndMargins();
    void conveyorCustomCommandsAreRequested();
    void conveyorNamesTheModesOfItsType();
    void conveyorJogSpeedFollowsTheDirection_data();
    void conveyorJogSpeedFollowsTheDirection();
    void robotFormKeepsNamesAndMargins();
    void robotShowsMotion();
    void robotKeepsTheFieldBeingTyped();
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

void DevicePagesTest::externalDeviceSamplesIndependentlyForEachProject()
{
    QWidget firstTab, secondTab;
    ExternalDevicePage first(&firstTab), second(&secondTab);
    first.appendReceivedSample({});
    first.appendReceivedSample("first reply");
    first.appendReceivedSample("busy");
    second.appendReceivedSample("another project");
    QCOMPARE(first.ui->teReceiveFromMCU->toPlainText(), QString("first reply\n"));
    QCOMPARE(second.ui->teReceiveFromMCU->toPlainText(), QString("another project\n"));
    QTest::qWait(510);
    first.appendReceivedSample("next reply");
    QCOMPARE(first.ui->teReceiveFromMCU->toPlainText(), QString("first reply\nnext reply\n"));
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
    QTest::addColumn<QString>("connection"); // the conveyor whose connection Connect opens
    QTest::newRow("X Encoder") << "X Encoder" << false << QList<bool>{true, false, true, true} << "";
    // One board: Connect stays and opens the linked X Conveyor's connection.
    QTest::newRow("X Encoder linked") << "X Encoder" << true << QList<bool>{true, false, true, true} << "conveyor1";
    QTest::newRow("Sub Encoder") << "Sub Encoder" << false << QList<bool>{false, false, false, true} << "";
    QTest::newRow("Sub Encoder checked") << "Sub Encoder" << true << QList<bool>{false, false, false, true} << "";
    QTest::newRow("Virtual Encoder") << "Virtual Encoder" << false << QList<bool>{false, true, true, true} << "";
    QTest::newRow("Virtual Encoder linked") << "Virtual Encoder" << true << QList<bool>{false, true, true, true} << "";
    QTest::newRow("no type") << "" << false << QList<bool>{false, false, false, false} << "";
}

void DevicePagesTest::encoderShowsControlsForItsType()
{
    QFETCH(QString, type);
    QFETCH(bool, linked);
    QFETCH(QList<bool>, shown);
    QFETCH(QString, connection);
    QWidget tab;
    EncoderPage page(&tab);
    page.ui->cbEncoderType->setCurrentIndex(page.ui->cbEncoderType->findText(type));
    page.ui->cbLinkToConveyorX->setChecked(linked);
    page.ui->cbConveyorLinkToEncoder->addItems({"conveyor0", "conveyor1"});
    page.ui->cbConveyorLinkToEncoder->setCurrentText("conveyor1");

    page.showTypeControls();

    QCOMPARE((QList<bool>{!page.ui->pbConnectEncoder->isHidden(), !page.ui->pbSetEncoderVelocity->isHidden(),
                          !page.ui->cbLinkToConveyorX->isHidden(), !page.ui->cbConveyorLinkToEncoder->isHidden()}),
             shown);
    QCOMPARE(page.linkedConveyor(), connection);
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

void DevicePagesTest::conveyorNamesTheModesOfItsType()
{
    using namespace ConveyorProtocol;
    QWidget tab;
    ConveyorPage page(&tab);
    auto* modes = page.ui->cbConveyorMode;
    const auto outputsEnabled = [modes] {
        return bool(modes->model()->flags(modes->model()->index(Outputs, 0)) & Qt::ItemIsEnabled);
    };

    page.showModesOf(XConveyor);
    QCOMPARE(modes->itemText(Local), QString("Input Control"));
    QVERIFY(modes->itemData(Local, Qt::ToolTipRole).toString().contains("input pins"));
    QVERIFY(outputsEnabled());

    page.showModesOf(Desktop);
    QCOMPARE(modes->itemText(Local), QString("Potentiometer"));
    QCOMPARE(modes->itemData(Local, Qt::ToolTipRole).toString(), QString("Use the onboard speed knob."));
    QVERIFY(!outputsEnabled());

    page.showModesOf(XConveyor);
    QCOMPARE(modes->itemText(Local), QString("Input Control"));
    QVERIFY(outputsEnabled());
    QCOMPARE(modes->itemText(Velocity), QString("Velocity Control"));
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

void DevicePagesTest::robotFormKeepsNamesAndMargins()
{
    QWidget window;
    QWidget& tab = *new QWidget(&window);
    tab.setObjectName("tRobot");
    RobotPage page(&tab);
    // RobotWindow, the panel layout, the jog controls and the tests find these by name.
    for (const char* name : {"frame_12", "cbSelectedRobot", "pbConnectRobot", "pbHome", "tbDisableRobot",
                             "tbStepXMinus", "tbStepXPlus", "tbStepYMinus", "tbStepYPlus", "tbStepZMinus",
                             "tbStepZPlus", "rb01", "rb100", "rb1000", "leX", "leY", "leZ", "leJerk",
                             "cbRobotDOF", "cbRobotModel", "wgJoggingScrollWidget", "frame_22", "scrollArea_2"})
        QVERIFY2(tab.findChild<QWidget*>(name), name);
    QCOMPARE(tab.objectName(), QString("tRobot"));
    QCOMPARE(tab.layout(), page.ui->verticalLayout_4);
    QCOMPARE(tab.layout()->contentsMargins(), QMargins(0, 0, 0, 0));
    // A layout with no margins of its own takes the form default.
    QCOMPARE(page.ui->gridLayout_56->contentsMargins(), QMargins(11, 11, 11, 11));
    QCOMPARE(page.ui->gridLayout_56->spacing(), 6);
}

namespace
{
QList<QLineEdit*> motionFields(const Ui::RobotPage& ui)
{
    return {ui.leX,        ui.leY,     ui.leZ,  ui.leW,          ui.leU,        ui.leV,
            ui.leVelocity, ui.leAccel, ui.leJerk, ui.leStartSpeed, ui.leEndSpeed};
}
} // namespace

void DevicePagesTest::robotShowsMotion()
{
    QWidget tab;
    RobotPage page(&tab);
    QList<QLineEdit*> fields = motionFields(*page.ui);
    fields.removeOne(page.ui->leJerk); // Jerk was never quiet while written; it has no listener.
    QList<QSharedPointer<QSignalSpy>> spies;
    for (auto* field : fields)
        spies << QSharedPointer<QSignalSpy>::create(field, &QLineEdit::textChanged);

    RobotPara robot;
    robot.X = 12.5f;
    robot.Y = -40;
    robot.Z = -310.25f;
    robot.W = 1;
    robot.U = 2;
    robot.V = 3;
    robot.F = 250;
    robot.A = 1500;
    robot.J = 300000;
    robot.S = 20;
    robot.E = 30;
    page.showMotion(robot);

    const QStringList expected{"12.5", "-40", "-310.25", "1", "2", "3", "250", "1500", "300000", "20", "30"};
    const QList<QLineEdit*> all = motionFields(*page.ui);
    for (int i = 0; i < all.size(); ++i)
        QCOMPARE(all[i]->text(), expected[i]);
    for (const auto& spy : spies)
        QCOMPARE(spy->count(), 0);
    // The fields send again once the readout is written.
    for (auto* field : all) {
        QVERIFY2(!field->signalsBlocked(), qPrintable(field->objectName()));
        QSignalSpy typed(field, &QLineEdit::textChanged);
        field->setText("7");
        QCOMPARE(typed.count(), 1);
    }
}

void DevicePagesTest::robotKeepsTheFieldBeingTyped()
{
    QWidget window;
    auto* tab = new QWidget(&window);
    auto* layout = new QVBoxLayout(&window);
    layout->addWidget(tab);
    RobotPage page(tab);
    window.show();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    const QList<QLineEdit*> all = motionFields(*page.ui);
    for (auto* typing : all) {
        for (auto* field : all)
            field->setText("typed");
        typing->setFocus();
        QTRY_VERIFY(typing->hasFocus());
        RobotPara robot;
        page.showMotion(robot);
        for (auto* field : all) {
            if (field == typing)
                QCOMPARE(field->text(), QString("typed"));
            else
                QVERIFY2(field->text() != "typed", qPrintable(field->objectName()));
        }
    }
}

QTEST_MAIN(DevicePagesTest)
#include "tst_device_pages.moc"
