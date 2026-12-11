#include "CameraSelectionDialog.h"
#include "../common/MouseDrag.h"
#include "CropOverlay.h"
#include "ColorSampleView.h"
#include "FilterWindow.h"
#include "FrameTransformEditor.h"
#include "ProgrammingReference.h"
#include "ProjectSocketStatus.h"
#include "ProjectSettingsDialog.h"
#include "GScriptSyntax.h"
#include "VariableManager.h"
#include "HomographyImageView.h"
#include "UsbCameraDiscovery.h"
#include "DevicePillBar.h"
#include "DrawingExporter.h"
#include "GcodeHighlighter.h"
#include <QPlainTextEdit>
#include "GScriptVariableInspector.h"
#include "ModernDialog.h"
#include "PhoneCameraDialog.h"
#include "PhoneCameraServer.h"
#include "RobotJogControls.h"
#include "RobotPanelLayout.h"
#include "ProgramStartPage.h"
#include "SettingsPanel.h"
#include "TwoPointCalibrationDialog.h"
#include "UiTheme.h"
#include "DrawingPage.h"
#include "ExternalDevicePage.h"
#include "GeometryPage.h"
#include "SliderPage.h"
#include <QSslSocket>
#include <QXmlStreamReader>
#include <QtTest>
#include <QtWidgets>
#include <cmath>
#include <opencv2/core/version.hpp>
#include <opencv2/imgproc.hpp>
#if CV_VERSION_MAJOR > 4 || (CV_VERSION_MAJOR == 4 && \
    (CV_VERSION_MINOR > 5 || (CV_VERSION_MINOR == 5 && CV_VERSION_REVISION >= 5)))
#include <opencv2/objdetect.hpp>
#endif
#include "ui_FilterWindow.h"
#include "ui_MainWindow.h"
#include "ui_RobotWindow.h"
#include "ui_ConveyorPage.h"
#include "ui_RobotPage.h"
#include "ui_EncoderPage.h"
#include "ui_ProgramCodePage.h"
#include "ui_VisionPage.h"

namespace
{
double luminance(const QColor& c)
{
    auto linear = [](double v)
    { return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4); };
    return .2126 * linear(c.redF()) + .7152 * linear(c.greenF()) + .0722 * linear(c.blueF());
}
double contrast(const QColor& a, const QColor& b)
{
    const double x = luminance(a), y = luminance(b);
    return (qMax(x, y) + .05) / (qMin(x, y) + .05);
}
void snapshot(QWidget& widget, const QString& name)
{
    const QString directory = qEnvironmentVariable("DELTA_X_UI_SNAPSHOTS");
    if (directory.isEmpty())
        return;
    QDir().mkpath(directory);
    QVERIFY(widget.grab().save(directory + '/' + name + ".png"));
}
} // namespace

class UiThemeTest : public QObject
{
    Q_OBJECT
  private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("DeltaXUiTests");
        QCoreApplication::setApplicationName("ui-theme-test");
#ifdef Q_OS_WIN
        // Windows offscreen QPA has no native font database by default.
        const QString fonts = qEnvironmentVariable("WINDIR") + "/Fonts/";
        QFontDatabase::addApplicationFont(fonts + "segoeui.ttf");
        QFontDatabase::addApplicationFont(fonts + "segoeuib.ttf");
        QFontDatabase::addApplicationFont(fonts + "consola.ttf");
        for (const QString& family :
             {QString("Sans Serif"), QString("MS Shell Dlg 2"), QString(".AppleSystemUIFont")})
            QFont::insertSubstitution(family, "Segoe UI");
#endif
    }
    void onlyRestylesOnThemeChange()
    {
        class StyleProbe : public QWidget {
        public:
            int changes = 0;
            void changeEvent(QEvent* event) override
            {
                if (event->type() == QEvent::StyleChange)
                    ++changes;
                QWidget::changeEvent(event);
            }
        };
        UiTheme::apply(*qApp, "Dark");
        StyleProbe probe;
        probe.ensurePolished();
        const int initial = probe.changes;
        UiTheme::apply(*qApp, "dark");
        QCOMPARE(probe.changes, initial);
        UiTheme::apply(*qApp, "Light");
        QVERIFY(probe.changes > initial);
        QCOMPARE(qApp->property("deltaTheme").toString(), QString("Light"));
    }
    void autoRestoresSystemAppearanceAfterManualSelection()
    {
        const QString systemTheme = UiTheme::effectiveTheme("Auto");
        const QString opposite = systemTheme == "Dark" ? "Light" : "Dark";
        UiTheme::apply(*qApp, opposite);
        QCOMPARE(qApp->property("deltaTheme").toString(), opposite);
        UiTheme::apply(*qApp, "Auto");
        QCOMPARE(qApp->property("deltaTheme").toString(), systemTheme);
    }
    void semanticStatusFollowsTheme()
    {
        QWidget panel;
        QLabel error(&panel);
        UiTheme::setStatusRole(&error, "danger");
        QTableWidget table(1, 1);
        auto* item = UiTheme::statusItem("Faulted", "danger");
        table.setItem(0, 0, item);
        QColor previous;
        for (const auto& theme : {QString("Dark"), QString("Light")}) {
            UiTheme::apply(*qApp, theme);
            error.ensurePolished();
            const auto color = item->foreground().color();
            QCOMPARE(color, error.palette().color(QPalette::WindowText));
            QVERIFY(color != previous);
            previous = color;
            for (auto role : {"success", "info", "warning", "danger", "muted"})
                QVERIFY2(contrast(UiTheme::statusColor(role), qApp->palette().color(QPalette::Base)) >= 4.5, role);
        }
    }
    void applicationFormsInheritSharedStyle()
    {
        const QString mainForm = QFINDTESTDATA("../../ui/MainWindow.ui");
        QVERIFY(!mainForm.isEmpty());
        const QDir forms = QFileInfo(mainForm).absoluteDir();
        for (const auto& name : forms.entryList({"*.ui"}, QDir::Files)) {
            QFile file(forms.filePath(name));
            QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(name));
            QXmlStreamReader xml(&file);
            while (!xml.atEnd()) {
                xml.readNext();
                if (xml.isStartElement() && xml.name() == QLatin1String("property"))
                    QVERIFY2(xml.attributes().value("name") != QLatin1String("styleSheet"),
                             qPrintable(QString("%1:%2 defines a local stylesheet").arg(name).arg(xml.lineNumber())));
            }
            QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
        }
    }
    void frameTransformSupportsOptionalCheck()
    {
        FrameTransformEditor editor;
        const auto fill = [&](int row, std::array<double,4> values) {
            for (int i = 0; i < 4; ++i)
                editor.findChild<QLineEdit*>(QString("pair%1_%2").arg(row).arg(i))
                    ->setText(QString::number(values[i], 'g', 14));
        };
        auto* save = editor.findChild<QPushButton*>("geometrySaveTransform");
        auto* method = editor.findChild<QComboBox*>("geometryMethod");
        QSignalSpy saved(&editor, &FrameTransformEditor::saveRequested);
        editor.findChild<QLineEdit*>("transformName")->setText("ConveyorToRobot");
        fill(0, {0,-150,-60,-20});
        QVERIFY(!save->isEnabled());
        fill(1, {0,-200,-10,-20});
        QVERIFY(save->isEnabled());
        save->click();
        QCOMPARE(saved.size(), 1);
        const auto unchecked = saved.takeFirst();
        QCOMPARE(unchecked[0].toString(), QString("ConveyorToRobot"));
        QCOMPARE(unchecked[1].value<QTransform>().map(QPointF(0,-150)), QPointF(-60,-20));
        QVERIFY(!unchecked[2].toMap().contains("checkError"));
        auto* partial = editor.findChild<QLineEdit*>("pair4_3");
        partial->setText("0");
        QVERIFY(!save->isEnabled());
        partial->clear();
        QVERIFY(save->isEnabled());
        editor.findChild<QLineEdit*>("targetFrame")->setText("Fixture");
        editor.findChild<QLineEdit*>("targetUnit")->setText("cm");
        fill(0, {0,0,100,200}); fill(1, {10,0,100,210});
        QVERIFY(save->isEnabled());
        fill(4, {0,0,100,200});
        QVERIFY(!save->isEnabled());
        fill(4, {4,3,120,204});
        QVERIFY(!save->isEnabled());
        fill(4, {4,3,97,204});
        QVERIFY(save->isEnabled());
        save->click();
        QCOMPARE(saved.size(), 1);
        const auto details = saved[0][2].toMap();
        QVERIFY(details.contains("checkError"));
        QCOMPARE(details.value("target").toString(), QString("Fixture"));
        QCOMPARE(details.value("targetUnit").toString(), QString("cm"));
        QCOMPARE(saved[0][1].value<QTransform>().map(QPointF(5,6)), QPointF(94,205));
        method->setCurrentIndex(1);
        QVERIFY(!save->isEnabled());
        fill(0, {0,0,0,0}); fill(1, {10,0,5,0});
        fill(2, {10,10,5,5}); fill(3, {0,10,0,10});
        fill(4, {5,5,10./3,10./3});
        QVERIFY(save->isEnabled());
        save->click();
        QVERIFY(!saved[1][1].value<QTransform>().isAffine());
        fill(2, {10,0,5,0});
        QVERIFY(!save->isEnabled());
    }
    void programmingReferenceSearchAndNavigation()
    {
        PluginGScriptPrimitive plugin;
        plugin.name = "sampleCommand";
        plugin.pluginId = "example.provider";
        plugin.signature = "sampleCommand(value)";
        ProgrammingReference help({plugin});
        auto* query = help.findChild<QLineEdit*>();
        auto* topics = help.findChild<QComboBox*>();
        auto* reader = help.findChild<QTextBrowser*>();
        QVERIFY(reader->toPlainText().contains("Your first run"));
        reader->anchorClicked(QUrl("command-signatures.md"));
        const auto signatures = reader->toPlainText().toLower();
        for (const auto& primitive : GScriptSyntax::builtInPrimitives())
            QVERIFY2(signatures.contains(primitive.name + "("), qPrintable(primitive.name));
        QVERIFY(signatures.contains("example.provider: samplecommand(value)"));
        query->setText("TrayToRobot");
        QVERIFY(topics->count() >= 3);
        const int preview = topics->findText("05-tray-to-robot-preview", Qt::MatchContains);
        QVERIFY(preview >= 0);
        topics->setCurrentIndex(preview);
        QVERIFY(reader->toPlainText().startsWith("; SOFTWARE PREVIEW"));
        query->setText("no-such-command-0000");
        QCOMPARE(topics->count(), 0);
        query->clear();
        reader->anchorClicked(QUrl("programming-start.md"));
        QVERIFY(reader->toPlainText().contains("Your first run"));
        reader->anchorClicked(QUrl("../script-example/robot-workshop/05-tray-to-robot-preview.gcode"));
        QVERIFY(reader->toPlainText().contains("Learn.TrayX"));
    }
    void projectSocketStatusStaysVisibleDuringNotifications()
    {
        UiTheme::apply(*qApp, "Dark");
        QMainWindow window;
        Ui::MainWindow ui;
        ui.setupUi(&window);
        UiTheme::prepareForm(&window);
        auto* socket = new ProjectSocketStatus;
        window.statusBar()->addPermanentWidget(socket);
        window.resize(900, 560);
        window.show();
        QApplication::processEvents();
        auto* address = socket->findChild<QLabel*>("projectSocketAddress");
        auto* copy = socket->findChild<QToolButton*>("copyProjectSocketAddress");
        QVERIFY(address && copy);
        QCOMPARE(address->text(), QString("Socket: not listening"));
        QVERIFY(!copy->isEnabled());
        socket->setEndpoint("127.0.0.1:8844");
        QCOMPARE(address->text(), QString("Socket: 127.0.0.1:8844"));
        socket->setEndpoint("127.0.0.1:8845");
        window.statusBar()->showMessage("Checking for updates");
        QVERIFY(socket->isVisible());
        QVERIFY(address->isVisible());
        QCOMPARE(address->text(), QString("Socket: 127.0.0.1:8845"));
        QTest::mouseClick(copy, Qt::LeftButton);
        QCOMPARE(QApplication::clipboard()->text(), QString("127.0.0.1:8845"));
        socket->setEndpoint({});
        QVERIFY(!copy->isEnabled());
    }
    void phoneControlLivesInStatusBar()
    {
        UiTheme::apply(*qApp, "Dark");
        QMainWindow robot;
        Ui::RobotWindow robotUi;
        robotUi.setupUi(&robot);
        Ui::RobotPage robotForm;
        robotForm.setupUi(robotUi.tRobot);
        RobotPanelLayout::setup(robotForm, robotUi.tRobot, robotUi.twDevices);
        auto* tabs = robotUi.tRobot->findChild<QTabWidget*>("robotControlTabs");
        QVERIFY(tabs);
        QVERIFY(!tabs->cornerWidget()); // Phone access belongs to the project, not to one robot.

        QMainWindow window;
        Ui::MainWindow ui;
        ui.setupUi(&window);
        UiTheme::prepareForm(&window);
        auto* status = new ProjectSocketStatus;
        window.statusBar()->addPermanentWidget(status);
        window.resize(900, 560);
        window.show();
        auto* phone = status->findChild<QToolButton*>("phoneControlStatus");
        QVERIFY(phone);
        QSignalSpy requested(status, &ProjectSocketStatus::phoneControlRequested);
        QTest::mouseClick(phone, Qt::LeftButton);
        QCOMPARE(requested.count(), 1);

        QCOMPARE(phone->text(), QString("Phone control"));
        QVERIFY(!phone->property("phoneActive").toBool());
        status->setPhoneControl(true, 0);
        QCOMPARE(phone->text(), QString("Phone access on"));
        QVERIFY(phone->property("phoneActive").toBool());
        status->setPhoneControl(true, 1);
        QCOMPARE(phone->text(), QString("Phone access on · 1 device"));
        status->setPhoneControl(true, 2);
        QCOMPARE(phone->text(), QString("Phone access on · 2 devices"));
        QCOMPARE(phone->accessibleName(), phone->text());
        status->setPhoneControl(false, 0, {"project0"});
        QCOMPARE(phone->text(), QString("Phone access on in project0"));
        QVERIFY(phone->property("phoneActive").toBool());
        QVERIFY(phone->toolTip().contains("project0"));

        for (auto theme : {"Dark", "Light"}) {
            UiTheme::apply(*qApp, theme);
            for (bool active : {false, true}) {
                status->setPhoneControl(active, active ? 1 : 0);
                QApplication::processEvents();
                QVERIFY(phone->isVisible());
                // The bold on-state text must never be elided.
                QTRY_VERIFY(phone->width() >= phone->sizeHint().width());
                const QImage glyph = phone->icon().pixmap(20, 20).toImage();
                int ink = 0;
                for (int y = 0; y < glyph.height(); ++y)
                    for (int x = 0; x < glyph.width(); ++x) {
                        const auto pixel = glyph.pixelColor(x, y);
                        ink += pixel.alpha() > 160 && contrast(pixel, qApp->palette().window().color()) >= 3;
                    }
                QVERIFY(ink >= 20);
                snapshot(window, QString("phone-control-%1-%2").arg(theme, active ? "on" : "off"));
            }
        }
    }
    void projectSettingsGroupsAndDrafts()
    {
        ProjectSettingsDialog::Context ctx;
        ctx.project = "project1";
        ctx.endpoint = "127.0.0.1:8845";
        ctx.robots = ctx.targets = {{"Robot 1", "robot0"}, {"Robot 2", "robot1"}};
        ctx.devices = ctx.robots;
        ctx.addresses = {{"This computer", "127.0.0.1"}};
        ctx.zooms = QStringList{"100%", "125%"};
        ProjectSettingsDialog::Values saved;
        saved.zoom = "100%";
        saved.address = "127.0.0.1";
        saved.defaultRobot = "robot0";
        ProjectSettingsDialog dialog(ctx, saved);
        auto* tabs = dialog.findChild<QTabWidget*>();
        QCOMPARE(tabs->count(), 3);
        dialog.show();
        for (int i = 0; i < tabs->count(); ++i) {
            tabs->setCurrentIndex(i);
            QApplication::processEvents();
            snapshot(dialog, "project-settings-" + tabs->tabText(i));
        }
        QVERIFY(!dialog.findChild<QComboBox*>("projectSocketListenAddress")->isEnabled());
        dialog.findChild<QComboBox*>("startupDevice")->setCurrentIndex(2);
        dialog.findChild<QComboBox*>("deviceDensity")->setCurrentIndex(1);
        dialog.findChild<QComboBox*>("defaultProgramRobot")->setCurrentIndex(1);
        dialog.findChild<QComboBox*>("projectEditorZoom")->setCurrentIndex(1);
        const auto draft = dialog.values();
        QCOMPARE(draft.startupRobot, QString("robot1"));
        QCOMPARE(draft.defaultRobot, QString("robot1"));
        QCOMPARE(draft.zoom, QString("125%"));
        QVERIFY(draft.compact);
        dialog.reject();
        ctx.editableTarget = false;
        ProjectSettingsDialog reopened(ctx, saved);
        QVERIFY(!reopened.findChild<QComboBox*>("defaultProgramRobot")->isEnabled());
        QVERIFY(!reopened.values().compact);
        QCOMPARE(reopened.values().defaultRobot, QString("robot0"));
        reopened.findChild<QToolButton*>("configureProjectDevice")->menu()->actions().last()->trigger();
        QCOMPARE(reopened.result(), int(QDialog::Accepted));
        QCOMPARE(reopened.requestedDevice(), QString("robot1"));
    }
    void devicePillReadability()
    {
        DevicePillBar bar;
        QVector<DevicePill> devices {
            {"robot0", "Robot 1", "Robot 1 · Delta X 2", "Connected", DevicePill::Online},
            {"encoder0", "Encoder 1", "Encoder 1", "Offline", DevicePill::Offline},
            {"camera0", "Camera 1", "Camera 1 · Hikrobot", "Offline", DevicePill::Offline}
        };
        bar.show();
        for (const QString& theme : {QString("Dark"), QString("Light")}) {
            UiTheme::apply(*qApp, theme);
            for (int width : {200, 380, 640}) {
                bar.sync(devices, "robot0", false);
                bar.resize(width, bar.sizeHint().height());
                QApplication::processEvents();
                const int height = bar.tabRect(0).height();
                QVERIFY(height > 20 && height < 48);
                QCOMPARE(bar.tabRect(0).top(), bar.tabRect(2).top());
                QTest::keyClick(&bar, Qt::Key_Right);
                QCOMPARE(bar.tabData(bar.currentIndex()).toString(), QString("encoder0"));
                QSignalSpy changes(&bar, &QTabBar::currentChanged);
                devices[1].state = DevicePill::Online;
                bar.sync(devices, "encoder0", true);
                QCOMPARE(changes.count(), 0);
                QCOMPARE(bar.currentIndex(), 1);
                QVERIFY(bar.tabText(1).contains("encoder0"));
                QVERIFY(bar.tabToolTip(0).contains("Delta X 2"));
                QCOMPARE(bar.tabRect(1).height(), height);
                snapshot(bar, QString("device-pills-%1-%2").arg(theme).arg(width));
            }
        }
    }
    void variableInspectorAdjustsBothRingsImmediately()
    {
        const QString project = "ui_theme_variable_dial";
        const QString key = "#BeltTune.Speed";
        auto& variables = VariableManager::instance();
        variables.updateVarScoped(project, key, 20.0);
        UiTheme::apply(*qApp, "Dark");

        QWidget host;
        QHBoxLayout row(&host);
        CodeEditor editor(&host);
        const QString source = "G1 X0 F#BeltTune.Speed\n; #BeltTune.Speed\nPrint(\"#BeltTune.Speed\")\n"
                               "FUNCTION Test()\n#Speed = 12\nENDFUNCTION\n#Undefined";
        editor.setPlainText(source);
        GScriptVariableInspector panel(project, &editor, &host);
        row.addWidget(&editor, 1);
        row.addWidget(&panel, 0, Qt::AlignTop);
        connect(&editor, &CodeEditor::variableClicked, &panel, &GScriptVariableInspector::inspect);
        host.resize(800, 440);
        host.show();
        QApplication::processEvents();

        const auto clickText = [&](int line, int column) {
            QApplication::processEvents();
            const QTextBlock block = editor.document()->findBlockByNumber(line);
            QTextCursor start(block);
            start.setPosition(block.position() + column);
            QTextCursor end(start);
            end.movePosition(QTextCursor::NextCharacter);
            const QRect rect = editor.cursorRect(start);
            const QPoint cell((rect.x() + editor.cursorRect(end).x()) / 2, rect.center().y());
            QTest::mouseClick(editor.viewport(), Qt::LeftButton, Qt::NoModifier, cell);
        };
        clickText(1, 5);
        QVERIFY(panel.isHidden());
        clickText(2, 9);
        QVERIFY(panel.isHidden());
        clickText(0, 15);
        QVERIFY(panel.isVisible());
        auto* knob = panel.findChild<QWidget*>("variableRotaryKnob");
        auto* value = panel.findChild<QLineEdit*>("gscriptVariableValue");
        auto* reload = panel.findChild<QPushButton*>("gscriptVariableReload");
        QVERIFY(knob && value && reload);
        QVERIFY(!panel.findChild<QPushButton*>("gscriptVariableApply"));
        QCOMPARE(value->text(), QString("20"));
        snapshot(panel, "program-variable-knob-dark");

        const auto drag = [knob](int pressRadius, int moveRadius, double degrees) {
            const QPoint center(knob->width() / 2, knob->height() / 2);
            const double angle = degrees * std::acos(-1.0) / 180;
            const QPoint from = center + QPoint(pressRadius, 0);
            const QPoint to = center + QPoint(qRound(moveRadius * std::cos(angle)),
                                              qRound(moveRadius * std::sin(angle)));
            QTest::mousePress(knob, Qt::LeftButton, Qt::NoModifier, from);
            QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(knob->mapToGlobal(to)),
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(knob, &move);
            QTest::mouseRelease(knob, Qt::LeftButton, Qt::NoModifier, to);
        };
        const int outer = knob->property("outerRadius").toInt();
        const int inner = knob->property("innerRadius").toInt();
        QVERIFY(outer > inner && inner > 0);
        QVERIFY(knob->width() <= 2 * outer + 16);  // compact: the rings fill the widget
        drag(outer, inner, 20); // Crossing into the inner ring keeps the coarse increment.
        QCOMPARE(value->text(), QString("21"));
        QCOMPARE(variables.getVarScoped(project, key).toDouble(), 21.0);
        drag(inner, outer, -20);
        QCOMPARE(value->text(), QString("20.9"));
        QCOMPARE(variables.getVarScoped(project, key).toDouble(), 20.9);
        value->setText("21");
        variables.updateVarScoped(project, key, 30.0);
        QTest::keyClick(value, Qt::Key_Return); // Even before the next refresh, the newer value wins.
        QCOMPARE(variables.getVarScoped(project, key).toDouble(), 30.0);
        QCOMPARE(value->text(), QString("21"));
        QVERIFY(reload->isVisible());
        QTest::mouseClick(reload, Qt::LeftButton);
        QCOMPARE(value->text(), QString("30"));
        value->setText("31.25");
        QTest::keyClick(value, Qt::Key_Return);
        QCOMPARE(variables.getVarScoped(project, key).toDouble(), 31.25);
        QTest::keyClick(value, Qt::Key_Escape);
        QTRY_VERIFY(panel.isHidden());
        QCOMPARE(editor.toPlainText(), source);

        variables.updateVarScoped(project, "Speed", 100.0);
        clickText(4, 3);
        QVERIFY(panel.isVisible());
        QVERIFY(knob->isHidden());
        clickText(6, 3);
        QVERIFY(panel.isVisible());
        QVERIFY(knob->isHidden());
        QVERIFY(!variables.getVarScoped(project, "Undefined").isValid());
        variables.removeVarScoped(project);
    }

    void numberInspectorEditsOnlyTheClickedCodeValue()
    {
        QWidget host;
        QHBoxLayout row(&host);
        CodeEditor editor(&host);
        GScriptVariableInspector panel("ui_theme_numeric_literals", &editor, &host);
        row.addWidget(&editor, 1);
        row.addWidget(&panel, 0, Qt::AlignTop);
        connect(&editor, &CodeEditor::variableClicked, &panel, &GScriptVariableInspector::inspect);
        connect(&editor, &CodeEditor::numberClicked, &panel, &GScriptVariableInspector::inspectNumber);
        const QString source = "N120 robot0 G01 X-12.50 Y.5 F1500\n"
                               "#Speed = [10-5]\n"
                               "IF #Height > 10 THEN G1X-2.5Y8\n"
                               "delay(1e2)\n"
                               "; 123\nPrint(\"456\")";
        editor.setPlainText(source);
        host.resize(800, 430);
        host.show();
        auto* value = panel.findChild<QLineEdit*>("gscriptVariableValue");
        QVERIFY(value);
        const auto click = [&editor](int line, const QString& token, int offset = 0) {
            QApplication::processEvents();
            const auto block = editor.document()->findBlockByNumber(line);
            const int column = block.text().indexOf(token) + offset;
            QVERIFY(column >= 0);
            QTextCursor from(block);
            from.setPosition(block.position() + column);
            QTextCursor to(from);
            to.movePosition(QTextCursor::NextCharacter);
            const auto rect = editor.cursorRect(from);
            QTest::mouseClick(editor.viewport(), Qt::LeftButton, Qt::NoModifier,
                QPoint((rect.x() + editor.cursorRect(to).x()) / 2, rect.center().y()));
        };
        for (const auto& token : {"120", "robot0", "G01"}) {
            click(0, token, QString(token).size() - 1);
            QVERIFY(panel.isHidden());
        }
        click(0, "-12.50");
        QVERIFY(panel.isVisible());
        QCOMPARE(value->text(), QString("-12.50"));
        QVERIFY(!editor.geometry().intersects(panel.geometry()));
        value->setText("-15.25");
        QCOMPARE(editor.toPlainText(), source);
        QTest::keyClick(value, Qt::Key_Return);
        QString edited = source;
        edited.replace("-12.50", "-15.25");
        QCOMPARE(editor.toPlainText(), edited);
        QVERIFY(panel.isVisible());
        editor.undo();
        QCOMPARE(editor.toPlainText(), source);
        QVERIFY(panel.isHidden());

        click(0, "Y.5", 1);
        QCOMPARE(value->text(), QString(".5"));
        click(0, "F1500", 1);
        QCOMPARE(value->text(), QString("1500"));
        click(1, "-5", 1);
        QCOMPARE(value->text(), QString("5"));
        value->setText("-6");
        QTest::keyClick(value, Qt::Key_Return);
        QVERIFY(editor.toPlainText().contains("[10- -6]"));
        editor.undo();
        click(2, "-2.5");
        QCOMPARE(value->text(), QString("-2.5"));
        click(2, "Y8", 1);
        QCOMPARE(value->text(), QString("8"));
        click(3, "1e2", 2);
        QCOMPARE(value->text(), QString("1e2"));
        click(4, "123");
        QVERIFY(panel.isHidden());
        click(5, "456");
        QVERIFY(panel.isHidden());

        editor.setReadOnly(true);
        auto* status = panel.findChild<QLabel*>("gscriptLiveSpeedStatus");
        QVERIFY(status);
        click(0, "F1500", 1);
        QVERIFY(panel.isVisible());
        QVERIFY(!value->isEnabled());
        QCOMPARE(editor.toPlainText(), source);

        std::optional<double> queued;
        panel.setLiveSpeedAccess(
            [&](const QTextCursor& selected) -> std::optional<GScriptSyntax::LiveSpeed> {
                if (selected.selectedText() != "1500")
                    return std::nullopt;
                return GScriptSyntax::LiveSpeed{7, 1500.0, queued, false};
            },
            [&](const QTextCursor&, quint64 run, double speed) {
                if (run != 7)
                    return false;
                queued = speed;
                return true;
            });
        QTRY_VERIFY(value->isEnabled());
        auto* knob = panel.findChild<QWidget*>("variableRotaryKnob");
        const QPoint center = knob->rect().center();
        const int outer = knob->property("outerRadius").toInt();
        const QPoint from = center + QPoint(outer - 1, 0);
        const QPoint to = center + QPoint(outer - 3, 16);  // ~21 degrees: one tick
        QTest::mousePress(knob, Qt::LeftButton, Qt::NoModifier, from);
        QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(knob->mapToGlobal(to)),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(knob, &move);
        QTest::mouseRelease(knob, Qt::LeftButton, Qt::NoModifier, to);
        QVERIFY(queued.has_value());
        QCOMPARE(*queued, 1501.0);
        QCOMPARE(status->text(), QString("Next cycle"));
        QCOMPARE(editor.toPlainText(), source);
    }

    void firstProgramEntry()
    {
        QMainWindow window;
        Ui::RobotWindow ui;
        ui.setupUi(&window);
        Ui::ProgramCodePage code;
        code.setupUi(ui.tGcodeEditor);
        QVERIFY(code.pteGcodeArea->toPlainText().isEmpty());
        ProgramStartPage page;
        QSignalSpy open(&page, &ProgramStartPage::openRequested);
        QSignalSpy example(&page, &ProgramStartPage::exampleRequested);
        QSignalSpy blank(&page, &ProgramStartPage::blankRequested);
        for (auto* button : page.findChildren<QPushButton*>()) button->click();
        QCOMPARE(open.count(), 1);
        QCOMPARE(example.count(), 1);
        QCOMPARE(blank.count(), 1);
        QTemporaryDir dir;
        const QString project = QUuid::createUuid().toString();
        QVERIFY(ProgramStartPage::savedFiles(project).isEmpty());
        QFile file(dir.filePath("parts.gcode"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        ProgramStartPage::rememberFile(project, file.fileName());
        QCOMPARE(ProgramStartPage::savedFiles(project).value(0), QFileInfo(file).absoluteFilePath());
        QVERIFY(ProgramStartPage::savedFiles(project + "other").isEmpty());
        QVERIFY(file.remove());
        QCOMPARE(ProgramStartPage::savedFiles(project).value(0), QFileInfo(file).absoluteFilePath());
        VariableManager::instance().removeVarScoped(project, "Program.Workers");
        QVERIFY(ProgramStartPage::savedFiles(project).isEmpty());
    }
    void cropOverlayKeepsContrastAndOnlyShadesTheOutside_data()
    {
        QTest::addColumn<QColor>("color");
        QTest::newRow("bright") << QColor("#ffffff");
        QTest::newRow("dark") << QColor("#181818");
        QTest::newRow("saturated") << QColor("#f008c4");
    }
    void cropOverlayKeepsContrastAndOnlyShadesTheOutside()
    {
        QFETCH(QColor, color);
        const QRectF bounds(0, 0, 200, 140);
        const QRectF area(48, 34, 106, 72);
        const QColor canvas("#365065");
        for (double zoom : {.5, 1., 2.}) {
            QImage screen(440, 320, QImage::Format_RGB32);
            screen.fill(canvas);
            QPainter painter(&screen);
            painter.translate(12, 10);
            painter.scale(zoom, zoom);
            const auto mapping = painter.worldTransform();
            painter.fillRect(bounds, color);
            CropOverlay::paint(painter, bounds, area);
            QCOMPARE(painter.worldTransform(), mapping);
            painter.end();
            const auto sample = [&](QPointF point) { return screen.pixelColor(mapping.map(point).toPoint()); };
            QCOMPARE(sample(area.center()), color);
            QCOMPARE(screen.pixelColor(2, 2), canvas);
            const auto shade = sample({16, 20});
            for (int channel : {0, 1, 2}) {
                const int original = channel == 0 ? color.red() : channel == 1 ? color.green() : color.blue();
                const int dimmed = channel == 0 ? shade.red() : channel == 1 ? shade.green() : shade.blue();
                QVERIFY(qAbs(dimmed - qRound(original * .73)) <= 2);
            }
            const auto edge = mapping.mapRect(area);
            int light = 0, dark = 0;
            for (int x = qCeil(edge.left()) + 8; x < qFloor(edge.right()) - 8; ++x) {
                for (int y = qRound(edge.top()) - 2; y <= qRound(edge.top()) + 1; ++y) {
                    const QColor pixel = screen.pixelColor(x, y);
                    light += pixel.red() >= 180 && pixel.green() >= 180 && pixel.blue() >= 180;
                    dark += pixel.red() <= 48 && pixel.green() <= 48 && pixel.blue() <= 48;
                }
            }
            QVERIFY(light > 4);
            QVERIFY(dark > 4);
            QCOMPARE(sample(area.topLeft()), QColor(Qt::white));
            QCOMPARE(sample(area.bottomRight()), QColor(Qt::white));
        }
    }
    void themes_data()
    {
        QTest::addColumn<QString>("theme");
        QTest::newRow("dark") << QStringLiteral("Dark");
        QTest::newRow("light") << QStringLiteral("Light");
    }
    void themes()
    {
        QFETCH(QString, theme);
        UiTheme::apply(*qApp, theme);
        QWidget gallery;
        auto* grid = new QGridLayout(&gallery);
        int row = 0;
        for (const QString& role :
             {QString("primary"), QString("success"), QString("warning"), QString("danger")})
        {
            auto* enabled = new QPushButton(role, &gallery);
            auto* disabled = new QPushButton(role + " (disabled)", &gallery);
            UiTheme::setControlRole(enabled, role);
            UiTheme::setControlRole(disabled, role);
            disabled->setEnabled(false);
            grid->addWidget(enabled, row, 0);
            grid->addWidget(disabled, row++, 1);
            enabled->ensurePolished();
            disabled->ensurePolished();
            QVERIFY2(contrast(enabled->palette().color(QPalette::ButtonText),
                              enabled->palette().color(QPalette::Button)) >= 4.5,
                     qPrintable(theme + ' ' + role + " text contrast"));
            QVERIFY(enabled->palette().color(QPalette::Button) !=
                    disabled->palette().color(QPalette::Disabled, QPalette::Button));
        }
        for (int state = 0; state < 3; ++state)
        {
            auto* checkbox = new QCheckBox(QString("Check state %1").arg(state));
            checkbox->setTristate(true);
            checkbox->setCheckState(static_cast<Qt::CheckState>(state));
            grid->addWidget(checkbox, row++, 0);
        }
        auto* radio = new QRadioButton("Selected radio");
        radio->setChecked(true);
        grid->addWidget(radio, row++, 0);
        auto* combo = new QComboBox;
        combo->addItems({"Camera source", "USB / GigE"});
        grid->addWidget(combo, row, 0);
        grid->addWidget(new QSpinBox, row++, 1);
        for (const QString& glyph :
             {QString("up-light"), QString("down-light"), QString("up-dark"), QString("down-dark"),
              QString("right-light"), QString("right-dark"), QString("check"), QString("mixed"),
              QString("dot")})
            QVERIFY2(!QIcon(":/icon/theme/" + glyph + ".svg").pixmap(16, 16).isNull(),
                     qPrintable(glyph));
        auto* icon = new QToolButton;
        QPixmap lowContrastIcon(16, 16);
        lowContrastIcon.fill(QColor("#777777"));
        icon->setIcon(QIcon(lowContrastIcon));
        icon->setMaximumSize(20, 20);
        icon->setToolTip("Save program");
        grid->addWidget(icon, row++, 0);
        auto* coloredIcon = new QPushButton("Colored artwork");
        QImage coloredArtwork(16, 16, QImage::Format_ARGB32);
        coloredArtwork.fill(Qt::transparent);
        for (int y = 2; y < 14; ++y)
            for (int x = 2; x < 14; ++x)
                coloredArtwork.setPixelColor(x, y, x < 8 ? QColor("#E53935") : QColor("#1565C0"));
        coloredIcon->setIcon(QIcon(QPixmap::fromImage(coloredArtwork)));
        grid->addWidget(coloredIcon, row++, 0);
        UiTheme::polishWidgetTree(&gallery);
        gallery.resize(550, 420);
        gallery.show();
        QCoreApplication::processEvents();
        QVERIFY(icon->width() >= 30);
        QVERIFY(icon->height() >= 30);
        QCOMPARE(icon->accessibleName(), QString("Save program"));
        QVERIFY(icon->property("deltaContrastIcon").toBool());
        QCOMPARE(icon->icon().pixmap(16, 16, QIcon::Normal, QIcon::Off).toImage().pixelColor(8, 8),
                 qApp->palette().color(QPalette::ButtonText));
        icon->setCheckable(true);
        icon->setChecked(true);
        QCOMPARE(icon->icon().pixmap(16, 16, QIcon::Normal, QIcon::On).toImage().pixelColor(8, 8),
                 qApp->palette().color(QPalette::HighlightedText));
        icon->setEnabled(false);
        QCOMPARE(icon->icon().pixmap(16, 16, QIcon::Disabled, QIcon::On).toImage().pixelColor(8, 8),
                 qApp->palette().color(QPalette::Disabled, QPalette::ButtonText));
        const QImage preserved =
            coloredIcon->icon().pixmap(16, 16, QIcon::Normal, QIcon::Off).toImage();
        QCOMPARE(preserved.pixelColor(4, 8), QColor("#E53935"));
        QCOMPARE(preserved.pixelColor(11, 8), QColor("#1565C0"));
        QCOMPARE(preserved.pixelColor(1, 8).alpha(), 0);
        snapshot(gallery, theme + "-controls");
        ModernDialog dialog;
        dialog.setTitle("Choose camera or project");
        dialog.setItems({"USB camera", "GigE camera"});
        dialog.show();
        QCoreApplication::processEvents();
        auto* ok = dialog.findChild<QPushButton*>("okButton");
        QVERIFY(ok);
        QVERIFY(ok->height() >= ok->sizeHint().height());
        snapshot(dialog, theme + "-dialog");
    }
    void phoneCameraLayout_data()
    {
        themes_data();
    }
    void phoneCameraLayout()
    {
        QFETCH(QString, theme);
        UiTheme::apply(*qApp, theme);
        PhoneCameraServer server;
        PhoneCameraDialog dialog(&server);
        dialog.show();
        QCoreApplication::processEvents();
        auto* toggle = dialog.findChild<QToolButton*>("phoneCameraSetupToggle");
        auto* setup = dialog.findChild<QWidget*>("phoneCameraSetup");
        auto* start = dialog.findChild<QPushButton*>("phoneCameraStart");
        QVERIFY(toggle);
        QVERIFY(setup);
        QVERIFY(start);
        toggle->setChecked(true);
        QCoreApplication::processEvents();
        QVERIFY(setup->isVisible());
        QVERIFY2(dialog.height() <= 760, "Phone pairing must fit a laptop-height display");
        for (auto* button : dialog.findChildren<QPushButton*>())
        {
            QVERIFY2(button->height() >= button->sizeHint().height(), qPrintable(button->text()));
            QVERIFY2(button->width() >= button->sizeHint().width(), qPrintable(button->text()));
        }
        snapshot(dialog, theme + "-phone-camera-setup");
        toggle->setChecked(false);
        QCoreApplication::processEvents();
        QVERIFY(!setup->isVisible());
        snapshot(dialog, theme + "-phone-camera");
        // Missing credentials should show the setup without blocking on the UI thread.
        start->click();
        QVERIFY(setup->isVisible());
        QVERIFY(!server.isListening());
    }
    void phoneCameraQr()
    {
        const auto openssl = QStandardPaths::findExecutable("openssl");
        if (openssl.isEmpty() || !QSslSocket::supportsSsl())
            QSKIP("QR pairing integration needs test TLS credentials");
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto cert = directory.filePath("test.crt"), key = directory.filePath("test.key");
        QProcess process;
        process.start(openssl, {"req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                                "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
                                "-keyout", key, "-out", cert});
        QVERIFY(process.waitForFinished(15000));
        QCOMPARE(process.exitCode(), 0);
        PhoneCameraServer server;
        PhoneCameraDialog dialog(&server);
        dialog.findChild<QLineEdit*>("phoneCameraCertificate")->setText(cert);
        dialog.findChild<QLineEdit*>("phoneCameraKey")->setText(key);
        auto* network = dialog.findChild<QComboBox*>("phoneCameraNetwork");
        network->addItem("Localhost (test only)", "127.0.0.1");
        network->setCurrentIndex(network->count() - 1);
        dialog.show();
        dialog.findChild<QPushButton*>("phoneCameraStart")->click();
        QVERIFY(server.isListening());
#if CV_VERSION_MAJOR > 4 || (CV_VERSION_MAJOR == 4 && \
    (CV_VERSION_MINOR > 5 || (CV_VERSION_MINOR == 5 && CV_VERSION_REVISION >= 5)))
        const QImage qr = dialog.findChild<QLabel*>("phoneCameraQr")
                              ->pixmap()
                              .toImage()
                              .convertToFormat(QImage::Format_Grayscale8);
        QVERIFY(!qr.isNull());
        cv::Mat pixels(qr.height(), qr.width(), CV_8UC1, const_cast<uchar*>(qr.constBits()),
                       qr.bytesPerLine());
        // The classic detector misreads about 3% of these codes; the ArUco
        // based one (OpenCV 4.8+) reads them all.
#if CV_VERSION_MAJOR > 4 || (CV_VERSION_MAJOR == 4 && CV_VERSION_MINOR >= 8)
        cv::QRCodeDetectorAruco detector;
#else
        cv::QRCodeDetector detector;
#endif
        QCOMPARE(QString::fromStdString(detector.detectAndDecode(pixels)), server.pairingUrl());
        snapshot(dialog, "phone-camera-qr");
#else
        QVERIFY(dialog.findChild<QLabel*>("phoneCameraQr")->text().contains("copied link"));
#endif
        dialog.reject();
        QVERIFY(!server.isListening());
        QSettings settings;
        settings.remove("PhoneCamera");
    }
    void syntaxContrastAndThemeSwitch()
    {
        // An editor gives the document a layout; without one there are no
        // formats to check.
        QPlainTextEdit editor;
        GCodeHighlighter highlighter(editor.document());
        editor.setPlainText("G1 X0\nIF #ready THEN\n; comment\nPclaimObject\n\"part\"");
        for (const QString& theme : {QString("Dark"), QString("Light"), QString("Dark")})
        {
            // The highlighter follows the switch on its own.
            UiTheme::apply(*qApp, theme);
            QCoreApplication::processEvents();
            int checked = 0;
            for (QTextBlock block = editor.document()->begin(); block.isValid();
                 block = block.next())
            {
                for (const auto& range : block.layout()->formats())
                {
                    ++checked;
                    QVERIFY2(contrast(range.format.foreground().color(),
                                      qApp->palette().color(QPalette::Base)) >= 4.5,
                             qPrintable(theme + " syntax: " + block.text()));
                }
            }
            QVERIFY2(checked > 0, qPrintable(theme));
        }
    }
    void usbCameraIdentityMatchesAcrossWindowsBackends()
    {
        using namespace UsbCameraDiscovery;
#ifdef Q_OS_WIN
        const QString stem = QStringLiteral("usb#vid_1234&pid_5678&mi_00#instance-a");
        const QString mediaFoundation = stem + QStringLiteral("#{capture-category-a}\\global");
        const QString directShow = QStringLiteral("@device:pnp:") + stem.toUpper() +
                                   QStringLiteral("#{capture-category-b}\\global");
        QVERIFY(sameIdentity(mediaFoundation, directShow));
        QVERIFY(matchesSaved(QStringLiteral("webcam:") + directShow, 3, mediaFoundation));
        QVERIFY(!matchesSaved(QStringLiteral("webcam:") + directShow, 3,
                              QStringLiteral("usb#vid_1234&pid_5678&mi_00#instance-b#{category}")));
        QVERIFY(!sameIdentity(QStringLiteral("virtual#{one}"), QStringLiteral("virtual#{two}")));
#endif
        QVERIFY(matchesSaved(QStringLiteral("webcam-index:2"), 2, {}));
        QVERIFY(!matchesSaved(QStringLiteral("webcam-index:2"), 1, {}));
        QVERIFY(!matchesSaved(QStringLiteral("webcam-index:2"), 2, QStringLiteral("different-camera")));
    }

    void homographyImagePicksSourcePixelsAndKeepsVerificationSeparate()
    {
        HomographyImageView view;
        view.resize(510, 330);
        QPixmap source(1280, 720);
        source.setDevicePixelRatio(2.);
        source.fill(Qt::darkGray);
        view.setFrame(source);
        view.show();
        QCoreApplication::processEvents();
        view.fitFrame();
        QCOMPARE(view.frameSize(), QSize(1280, 720));

        QSignalSpy references(&view, &HomographyImageView::referencePicked);
        QSignalSpy verification(&view, &HomographyImageView::verificationPicked);
        const auto position = view.mapFromScene(QPointF(350, 260));
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, position);
        QCOMPARE(references.size(), 1);
        QCOMPARE(references.first().at(0).toInt(), 0);
        const auto picked = references.first().at(1).toPointF();
        QVERIFY(QLineF(picked, QPointF(350, 260)).length() < 3.0);
        QVERIFY(view.reference(0).has_value());

        view.scale(2, 2);
        view.centerOn(QPointF(800, 450));
        view.selectReference(1);
        const auto zoomed = view.mapFromScene(QPointF(800, 450));
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, zoomed);
        QCOMPARE(references.size(), 2);
        QCOMPARE(references.last().at(0).toInt(), 1);
        QVERIFY(QLineF(references.last().at(1).toPointF(), QPointF(800, 450)).length() < 2.0);

        view.setVerificationMode(true);
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier,
                          view.mapFromScene(QPointF(860, 490)));
        QCOMPARE(verification.size(), 1);
        QCOMPARE(references.size(), 2);
        QCOMPARE(view.reference(0).value(), picked);

        view.setPickingEnabled(false);
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, zoomed);
        QCOMPARE(verification.size(), 1);
        view.setFrame(source);
        QVERIFY(!view.reference(0).has_value());
        QVERIFY(!view.reference(1).has_value());
    }

    void twoPointCalibrationEditsOnImageAndVerifiesTheDraft()
    {
        TwoPointCalibrationDialog dialog("Test camera", true);
        dialog.setLocale(QLocale(QLocale::German));
        dialog.show();
        QCoreApplication::processEvents();
        auto* view = dialog.findChild<HomographyImageView*>("twoPointImage");
        auto* x1 = dialog.findChild<QLineEdit*>("twoPoint1X");
        auto* y1 = dialog.findChild<QLineEdit*>("twoPoint1Y");
        auto* x2 = dialog.findChild<QLineEdit*>("twoPoint2X");
        auto* y2 = dialog.findChild<QLineEdit*>("twoPoint2Y");
        auto* verify = dialog.findChild<QToolButton*>("twoPointVerify");
        auto* apply = dialog.findChild<QPushButton*>("twoPointApply");
        auto* status = dialog.findChild<QLabel*>("twoPointStatus");
        QVERIFY(view && x1 && y1 && x2 && y2 && verify && apply && status);
        QVERIFY(!apply->isEnabled());

        QPixmap frame(640, 480);
        frame.fill(Qt::darkGray);
        dialog.beginCapture();
        dialog.setFrame(frame);
        const auto click = [view](QPointF p) {
            QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(p));
        };
        click({120, 90});
        QVERIFY(x1->isVisible() && y1->isVisible());
        QVERIFY(x1->hasFocus());
        QVERIFY(!x2->isVisible());
        QTest::keyClicks(x1, "-10,5");
        QTest::keyClick(x1, Qt::Key_Return);
        QVERIFY(y1->hasFocus());
        QTest::keyClicks(y1, "20.25");
        QTest::keyClick(y1, Qt::Key_Return);
        QVERIFY(view->reference(0).has_value());
        click({510, 370});
        QVERIFY(x2->hasFocus());
        x2->setText("-10,5");
        y2->setText("20.25");
        QVERIFY(!apply->isEnabled()); // Reject coincident robot points.
        x2->setText("184,5");
        y2->setText("-119.75");
        QVERIFY(apply->isEnabled() && verify->isEnabled());
        QVERIFY(!x1->parentWidget()->geometry().intersects(x2->parentWidget()->geometry()));
        const auto p1 = view->reference(0).value();
        QVERIFY(QLineF(dialog.solution().transform.map(p1), QPointF(-10.5, 20.25)).length() < .001);

        verify->click();
        QVERIFY(!x1->isVisible()); // Verification can use pixels behind the editors.
        click({300, 232});
        QVERIFY(status->text().startsWith("Robot X"));
        QCOMPARE(view->reference(0).value(), p1);
        verify->click();
        QVERIFY(x1->isVisible());
        dialog.setCaptureAvailable(false);
        QVERIFY(!apply->isEnabled());
        dialog.setCaptureAvailable(true);
        apply->click();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
    }

    void cameraSelectionIdentifiesDevices_data()
    {
        themes_data();
    }
    void cameraSelectionIdentifiesDevices()
    {
        QFETCH(QString, theme);
        UiTheme::apply(*qApp, theme);
        CameraSelectionDialog dialog(nullptr, false);
        dialog.addTestCameraItem(2, "Logitech BRIO 4K Stream Edition", "USB / UVC",
                                 "Media Foundation", "up to 3840 × 2160 @ 30 fps",
                                 "usb#vid_046d&pid_085e#unit-a", true);
        dialog.addTestCameraItem(-1, "OBS Virtual Camera", "Virtual camera",
                                 "Unavailable to OpenCV", {}, "obs-virtual-camera", false, false);
        dialog.show();
        QCoreApplication::processEvents();
        auto* list = dialog.findChild<QListWidget*>("cameraList");
        auto* refresh = dialog.findChild<QPushButton*>("refreshButton");
        QVERIFY(list);
        QVERIFY(refresh);
        QCOMPARE(list->count(), 2);
        const QString firstAccessible = list->item(0)->data(Qt::AccessibleTextRole).toString();
        QVERIFY(firstAccessible.contains("Logitech BRIO 4K Stream Edition"));
        QVERIFY(firstAccessible.contains("3840 × 2160"));
        QVERIFY(firstAccessible.contains("VID:PID 046D:085E"));
        QVERIFY(firstAccessible.contains("Default"));
        QVERIFY(list->itemWidget(list->item(0)));
        QVERIFY(!(list->item(1)->flags() & Qt::ItemIsEnabled));
        QVERIFY(list->item(1)->data(Qt::AccessibleTextRole).toString().contains("Unavailable"));
        QVERIFY(dialog.width() >= 520);
        QVERIFY(dialog.height() >= 320);
        snapshot(dialog, theme + "-camera-selection");
    }
    void gcodeDirtyStateIgnoresPresentationChanges()
    {
        QTextDocument document;
        document.setPlainText(QStringLiteral("G28\nG1 X10"));
        const QString cleanText = document.toPlainText();
        document.setModified(false);

        QTextCursor cursor(&document);
        cursor.select(QTextCursor::Document);
        QTextCharFormat format;
        format.setFontPointSize(18.0);
        cursor.mergeCharFormat(format);

        QVERIFY(document.isModified());
        QCOMPARE(document.toPlainText(), cleanText);

        cursor.movePosition(QTextCursor::End);
        cursor.insertText(QStringLiteral("\nG1 Y20"));
        QVERIFY(document.toPlainText() != cleanText);
    }
    void formLayout_data()
    {
        themes_data();
    }
    void formLayout()
    {
        QFETCH(QString, theme);
        UiTheme::apply(*qApp, theme);
        QMainWindow window;
        Ui::RobotWindow ui;
        ui.setupUi(&window);
        Ui::RobotPage robotForm;
        robotForm.setupUi(ui.tRobot);
        new SliderPage(ui.SliderTab);
        new ExternalDevicePage(ui.MCUTab);
        new GeometryPage(ui.tPointTool);
        // VisionPage itself needs the real image viewer; the form alone is enough here.
        Ui::VisionPage visionUi;
        visionUi.setupUi(ui.tObjectDetecting);
        Ui::ProgramCodePage code;
        code.setupUi(ui.tGcodeEditor);
        Ui::EncoderPage encoderUi;
        encoderUi.setupUi(ui.EncoderTab);
        Ui::ConveyorPage conveyorUi;
        conveyorUi.setupUi(ui.ConveyorTab);
        UiTheme::prepareForm(&window, {visionUi.wConveyorCanvas});
        DrawingExporter drawing(&window);
        auto* drawingLayout = new QVBoxLayout(ui.tDrawing);
        drawingLayout->setContentsMargins(0, 0, 0, 0);
        auto* drawingPage = new DrawingPage(&drawing, code.pteGcodeArea, [] { return QString(); },
                                            ui.tDrawing);
        drawingLayout->addWidget(drawingPage);
        auto* drawingCanvas = drawingPage->canvas();
        auto* exportDrawing = drawingPage->findChild<QToolButton*>("pbExportDrawingGcodes");
        QVERIFY(exportDrawing);
        for (QAbstractButton* button : window.findChildren<QAbstractButton*>())
        {
            if (button->icon().isNull() ||
                button->property("Func").toString() == QStringLiteral("Jogging"))
                continue;
            QVERIFY2(button->property("deltaNavigationIcon").toBool() ||
                         button->property("deltaContrastIcon").toBool() ||
                         button->property("preserveIconColors").toBool(),
                     qPrintable(button->objectName() + " has an unmanaged fixed-color icon"));
        }
        QCOMPARE(robotForm.tbStepYMinus->maximumSize(), QSize(48, 48));
        drawingCanvas->replacePaths({{{-20, -20}, {20, -20}, {20, 20}, {-20, 20}, {-20, -20}}});
        QCOMPARE(visionUi.wObjectDetecting->minimumHeight(), 0);
        QCOMPARE(robotForm.wgJoggingScrollWidget->minimumHeight(), 0);
        QVERIFY(code.pbSaveGcode->maximumWidth() >= 30);
        QVERIFY(encoderUi.pbReadEncoder->maximumHeight() >= encoderUi.pbReadEncoder->sizeHint().height());
        window.resize(1600, 950);
        window.show();
        QCoreApplication::processEvents();
        for (QToolButton* button : robotForm.frame_31->findChildren<QToolButton*>())
        {
            QVERIFY2(robotForm.frame_31->rect().contains(
                         QRect(button->mapTo(robotForm.frame_31, QPoint()), button->size())),
                     qPrintable(button->objectName() + " clipped by jogging panel"));
            if (button->property("jogStep").toBool())
                QCOMPARE(button->size(), QSize(48, 48));
        }
        for (int index = 0; index < ui.twModule->count(); ++index)
        {
            ui.twModule->setCurrentIndex(index);
            QCoreApplication::processEvents();
            snapshot(window, theme + QString("-workspace-%1").arg(index));
            if (ui.twModule->currentWidget() == ui.tDrawing)
            {
                QVERIFY(drawingCanvas->isVisible());
                QVERIFY(drawingCanvas->width() >= 240);
                QVERIFY(exportDrawing->isVisible());
                snapshot(*ui.tDrawing, theme + "-drawing");
            }
        }
        for (int index = 0; index < ui.twDevices->count(); ++index)
        {
            ui.twDevices->setCurrentIndex(index);
            QCoreApplication::processEvents();
            snapshot(*ui.DeviceTabManagerWidget, theme + QString("-device-%1").arg(index));
        }
    }
    void mainFormLayout_data()
    {
        themes_data();
    }
    void jogStepSelection()
    {
        QMainWindow form;
        Ui::RobotWindow ui;
        ui.setupUi(&form);
        Ui::RobotPage robotForm;
        robotForm.setupUi(ui.tRobot);
        RobotPanelLayout::setup(robotForm, ui.tRobot, ui.twDevices);
        float configured = 10.0f;
        QList<QPair<QChar, float>> holds, steps;
        bool restoredAtStepDispatch = false;
        RobotJogControls::bind(robotForm, ui.tRobot, [&] { return configured; },
            [&](float step) { configured = step; },
            [&](QChar axis, float step) {
                restoredAtStepDispatch = robotForm.rb100->isChecked();
                steps.append({axis, step});
            },
            [&](QChar axis, float step) { holds.append({axis, step}); });

        ui.tRobot->setParent(nullptr);
        QScopedPointer<QWidget> panel(ui.tRobot);
        panel->resize(640, 800);
        panel->show();
        panel->activateWindow();
        QCoreApplication::processEvents();
        QToolButton* const stepButtons[] = {robotForm.tbStepXMinus, robotForm.tbStepXPlus, robotForm.tbStepYMinus,
            robotForm.tbStepYPlus, robotForm.tbStepZMinus, robotForm.tbStepZPlus};
        const QStringList names = {"tbStepXMinus", "tbStepXPlus", "tbStepYMinus", "tbStepYPlus",
                                   "tbStepZMinus", "tbStepZPlus"};
        robotForm.rb100->click();
        for (int i = 0; i < 6; ++i) {
            auto* button = stepButtons[i];
            QCOMPARE(button->objectName(), names[i]);
            const QChar axis = QChar::fromLatin1("XYZ"[i / 2]);
            const int before = steps.size();
            QTest::mousePress(button, Qt::LeftButton);
            QCOMPARE(steps.size(), before);
            QTest::mouseRelease(button, Qt::LeftButton);
            QCOMPARE(steps.size(), before + 1);
            QCOMPARE(steps.last(), qMakePair(axis, i % 2 ? 10.f : -10.f));
            QVERIFY(restoredAtStepDispatch);
            const int starts = holds.size();
            QTest::mousePress(button, Qt::LeftButton);
            QTest::qWait(125);
            QCOMPARE(holds.size(), starts);
            QTRY_COMPARE(holds.size(), starts + 1);
            QCOMPARE(holds.last(), qMakePair(axis, i % 2 ? 1.f : -1.f));
            QVERIFY(robotForm.rb100->isChecked());
            QCOMPARE(configured, 10.f);
            QTest::mouseRelease(button, Qt::LeftButton);
            QCOMPARE(holds.last(), qMakePair(axis, 0.f));
            QCOMPARE(steps.size(), before + 1);
        }

        QTest::mousePress(robotForm.tbStepZPlus, Qt::LeftButton);
        QEvent cancel(QEvent::Leave);
        QApplication::sendEvent(robotForm.tbStepZPlus, &cancel);
        QTest::qWait(350);
        QTest::mouseRelease(robotForm.tbStepZPlus, Qt::LeftButton);
        QCOMPARE(holds.size(), 12);
        QCOMPARE(steps.size(), 6);
        QTest::mousePress(robotForm.tbStepXPlus, Qt::LeftButton);
        QTRY_COMPARE(holds.size(), 13);
        QEvent hide(QEvent::Hide);
        QApplication::sendEvent(robotForm.tbStepXPlus, &hide);
        QCOMPARE(holds.last(), qMakePair(QChar('X'), 0.f));
        QTest::mouseRelease(robotForm.tbStepXPlus, Qt::LeftButton);
        QCOMPARE(steps.size(), 6);
        robotForm.tbStepXPlus->setFocus();
        QTRY_COMPARE(QApplication::focusWidget(), robotForm.tbStepXPlus);
        QTest::keyPress(robotForm.tbStepXPlus, Qt::Key_Space);
        QTRY_COMPARE(holds.size(), 15);
        QTest::keyRelease(robotForm.tbStepXPlus, Qt::Key_Space);
        QCOMPARE(holds.last(), qMakePair(QChar('X'), 0.f));
        QCOMPARE(steps.size(), 6);
        QTest::keyClick(robotForm.tbStepXPlus, Qt::Key_PageDown);
        QCOMPARE(steps.last(), qMakePair(QChar('Z'), -10.f));
        // A real click reaches the window before the button; it must still step.
        {
            const int before = steps.size();
            const int holdsBefore = holds.size();
            auto* window = robotForm.tbStepYPlus->window()->windowHandle();
            QVERIFY(window);
            const QPoint centre = robotForm.tbStepYPlus->mapTo(robotForm.tbStepYPlus->window(), robotForm.tbStepYPlus->rect().center());
            QTest::mousePress(window, Qt::LeftButton, {}, centre);
            QTest::mouseRelease(window, Qt::LeftButton, {}, centre);
            QCOMPARE(steps.size(), before + 1);
            QCOMPARE(steps.last(), qMakePair(QChar('Y'), 10.f));
            QCOMPARE(holds.size(), holdsBefore);
            // Releasing over another control cancels without a step.
            const QPoint elsewhere = robotForm.tbStepZPlus->mapTo(robotForm.tbStepZPlus->window(), robotForm.tbStepZPlus->rect().center());
            QTest::mousePress(window, Qt::LeftButton, {}, centre);
            QTest::mouseRelease(window, Qt::LeftButton, {}, elsewhere);
            QCOMPARE(steps.size(), before + 1);
        }
        configured = 2.5f;
        robotForm.tbStepXPlus->click();
        QCOMPARE(steps.last().second, 2.5f);
        QToolButton* const rotaryMinus[] = {robotForm.pbSubRoll, robotForm.pbSubYaw, robotForm.pbSubPitch};
        QToolButton* const rotaryPlus[] = {robotForm.pbPlusRoll, robotForm.pbPlusYaw, robotForm.pbPlusPitch};
        for (int rotaryAxes : {0, 1, 2, 3}) {
            robotForm.cbRobotDOF->setCurrentIndex(rotaryAxes);
            for (int i = 0; i < 3; ++i) {
                const auto before = steps.size();
                rotaryMinus[i]->click();
                rotaryPlus[i]->click();
                if (i < rotaryAxes) {
                    QCOMPARE(steps.size(), before + 2);
                    const QChar axis = QLatin1Char("WUV"[i]);
                    QCOMPARE(steps[before], qMakePair(axis, -2.5f));
                    QCOMPARE(steps[before + 1], qMakePair(axis, 2.5f));
                } else {
                    QCOMPARE(steps.size(), before);
                }
            }
        }
    }
    void robotWorkspace_data()
    {
        themes_data();
    }
    void robotWorkspace()
    {
        QFETCH(QString, theme);
        UiTheme::apply(*qApp, theme);
        QMainWindow form;
        Ui::RobotWindow ui;
        ui.setupUi(&form);
        Ui::RobotPage robotForm;
        robotForm.setupUi(ui.tRobot);
        UiTheme::prepareForm(&form);
        QObject* inputParent = robotForm.pbReadI0X3->parent();
        QObject* inputOptionParent = robotForm.cbToggle0X3->parent();
        QSignalSpy homeCommands(robotForm.pbHome, &QToolButton::clicked);
        QSignalSpy jogCommands(robotForm.tbStepYPlus, &QToolButton::pressed);
        QSignalSpy outputCommands(robotForm.pbPumpX3, &QPushButton::clicked);
        QSignalSpy dofCommands(robotForm.cbRobotDOF, qOverload<int>(&QComboBox::currentIndexChanged));
        RobotPanelLayout::setup(robotForm, ui.tRobot, ui.twDevices);
        RobotPanelLayout::setup(robotForm, ui.tRobot, ui.twDevices); // Idempotent; no duplicated pages/bindings.
        // Only the device page on show sets the dock width.
        for (int index = 0; index < ui.twDevices->count(); ++index)
            QCOMPARE(ui.twDevices->widget(index)->sizePolicy().horizontalPolicy(),
                     index == ui.twDevices->currentIndex() ? QSizePolicy::Preferred : QSizePolicy::Ignored);
        QCOMPARE(robotForm.tbDisableRobot->toolButtonStyle(), Qt::ToolButtonIconOnly);
        QCOMPARE(robotForm.tbDisableRobot->accessibleName(), QStringLiteral("Motor hold"));
        const QIcon motorIcon = robotForm.tbDisableRobot->icon();
        const auto released = motorIcon.pixmap(20, 20, QIcon::Normal, QIcon::Off);
        const auto held = motorIcon.pixmap(20, 20, QIcon::Normal, QIcon::On);
        QVERIFY(!released.isNull() && !held.isNull());
        QVERIFY(released.toImage() != held.toImage());
        for (auto* button : {robotForm.tbStepXMinus, robotForm.tbStepXPlus, robotForm.tbStepYMinus,
                             robotForm.tbStepYPlus, robotForm.tbStepZMinus, robotForm.tbStepZPlus}) {
            QVERIFY(button->toolTip().contains("0.3 s"));
            QCOMPARE(button->accessibleDescription(), button->toolTip());
        }
        QCOMPARE(homeCommands.count(), 0);
        QCOMPARE(jogCommands.count(), 0);
        QCOMPARE(outputCommands.count(), 0);
        for (auto* button : {robotForm.pbPump, robotForm.pbPumpX3}) {
            QSignalSpy transitions(button, &QPushButton::toggled);
            button->click();
            QVERIFY(!button->isChecked());
            button->setChecked(true);
            button->click();
            QVERIFY(button->isChecked());
            QCOMPARE(transitions.count(), 1);
            button->setChecked(false);
        }
        outputCommands.clear();
        QCOMPARE(dofCommands.count(), 0);
        QCOMPARE(robotForm.pbReadI0X3->parent(), inputParent);
        QCOMPARE(robotForm.cbToggle0X3->parent(), inputOptionParent);
        QVERIFY(!robotForm.leW->isEnabled());
        auto* tabs = ui.tRobot->findChild<QTabWidget*>("robotControlTabs");
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 3);
        QCOMPARE(tabs->tabText(0), QStringLiteral("Manual control"));
        // Exercise the complete dock: a wider, inactive device page must
        // not push Robot's controls beyond the right edge of the splitter.
        ui.DeviceTabManagerWidget->setParent(nullptr);
        QScopedPointer<QWidget> dock(ui.DeviceTabManagerWidget);
        dock->resize(420, 850);
        dock->show();
        QCoreApplication::processEvents();
        QCOMPARE(dock->width(), 420);
        for (QWidget* control : QList<QWidget*>{robotForm.pbConnectRobot, robotForm.tbStepZPlus, robotForm.tbStepXPlus, robotForm.leZ}) {
            QVERIFY2(dock->rect().contains(QRect(control->mapTo(dock.data(), QPoint()), control->size())),
                     qPrintable(control->objectName() + " clipped in the full device dock"));
        }
        ui.tRobot->setParent(nullptr);
        QScopedPointer<QWidget> panel(ui.tRobot);
        robotForm.pbConnectRobot->setText("Disconnect");
        robotForm.lbComName->setText("COM123");
        panel->show();
        const QList<QLineEdit*> axes = {robotForm.leX, robotForm.leY, robotForm.leZ, robotForm.leW, robotForm.leU, robotForm.leV};
        for (int dof : {0, 1, 2, 3})
        {
            robotForm.cbRobotDOF->setCurrentIndex(dof); // Isolated form: no device/controller.
            for (int width : {380, 420, 480, 720})
            {
                panel->resize(width, 650);
                QTest::qWait(20);
                QCOMPARE(panel->width(), width);
                QVERIFY(robotForm.cbSelectedRobot->isHidden());
                for (int index = 0; index < tabs->count(); ++index)
                {
                    tabs->setCurrentIndex(index);
                    QTest::qWait(20);
                    auto* scroll = qobject_cast<QScrollArea*>(tabs->widget(index));
                    QVERIFY(scroll);
                    QVERIFY2(scroll->horizontalScrollBar()->maximum() == 0,
                             qPrintable(QString("%1 width=%2 dof=%3 scroll=%4")
                                            .arg(scroll->objectName())
                                            .arg(width)
                                            .arg(dof)
                                            .arg(scroll->horizontalScrollBar()->maximum())));
                    if (index == 0)
                    {
                        QVERIFY(robotForm.leW->geometry().top() > robotForm.leX->geometry().bottom());
                        for (int i = 0; i < axes.size(); ++i) {
                            auto* field = axes[i];
                            QVERIFY(field->isVisible());
                            QCOMPARE(field->isEnabled(), i < 3 + dof);
                            QCOMPARE(field->y(), axes[(i / 3) * 3]->y());
                            QVERIFY(robotForm.frame_28->rect().contains(field->geometry()));
                            QVERIFY(field->geometry().bottom() < robotForm.tbDisableRobot->geometry().top());
                        }
                        for (QLabel* label : robotForm.frame_28->findChildren<QLabel*>()) {
                            if (!axes.contains(qobject_cast<QLineEdit*>(label->buddy())))
                                continue;
                            auto* field = label->buddy();
                            QVERIFY(label->isVisible());
                            QCOMPARE(label->isEnabled(), field->isEnabled());
                            QVERIFY(qAbs(label->geometry().center().y() - field->geometry().center().y()) <= 1);
                        }
                        for (QToolButton* button : robotForm.frame_31->findChildren<QToolButton*>())
                        {
                            if (!button->isVisible())
                                continue;
                            if (button->property("jogStep").toBool())
                                QCOMPARE(button->size(), QSize(48, 48));
                            QVERIFY2(robotForm.frame_31->rect().contains(QRect(
                                         button->mapTo(robotForm.frame_31, QPoint()), button->size())),
                                     qPrintable(button->objectName() + " escapes jogging panel"));
                        }
                        const QList<QToolButton*> rotary = {robotForm.pbSubRoll, robotForm.pbPlusRoll,
                            robotForm.pbSubYaw, robotForm.pbPlusYaw, robotForm.pbSubPitch, robotForm.pbPlusPitch};
                        for (int i = 0; i < rotary.size(); ++i) {
                            QVERIFY(rotary[i]->isVisible());
                            QCOMPARE(rotary[i]->isEnabled(), i / 2 < dof);
                            QCOMPARE(rotary[i]->size(), QSize(48, 48));
                        }
                        for (QRadioButton* preset : robotForm.frame_32->findChildren<QRadioButton*>()) {
                            QVERIFY(preset->isVisible());
                            QCOMPARE(preset->y(), robotForm.rb01->y());
                        }
                        QVERIFY(scroll->viewport()->rect().contains(QRect(
                            robotForm.leVelocity->mapTo(scroll->viewport(), QPoint()), robotForm.leVelocity->size())));
                        QVERIFY(!robotForm.frame_31->geometry().intersects(robotForm.frame_32->geometry()));
                    }
                    snapshot(*panel,
                             theme + QString("-robot-%1-%2-%3").arg(dof).arg(width).arg(index));
                }
            }
        }
        QCOMPARE(robotForm.tbStepYPlus->size(), QSize(48, 48));
        QVERIFY(robotForm.leW->isEnabled());
        QVERIFY(robotForm.pbPlusPitch->isEnabled());
        QCOMPARE(homeCommands.count(), 0);
        QCOMPARE(jogCommands.count(), 0);
        QCOMPARE(outputCommands.count(), 0);
    }
    void robotConnectionAndProgramControls_data()
    {
        themes_data();
    }
    void robotConnectionAndProgramControls()
    {
        QFETCH(QString, theme);
        UiTheme::apply(*qApp, theme);
        QMainWindow window;
        Ui::RobotWindow ui;
        ui.setupUi(&window);
        Ui::RobotPage robotForm;
        robotForm.setupUi(ui.tRobot);
        Ui::ProgramCodePage code;
        code.setupUi(ui.tGcodeEditor);
        UiTheme::prepareForm(&window);
        code.cbEditGcodeLock->setText("Safe line run");
        // Exercise the actual Designer connection card at a narrow dock width.
        robotForm.frame_12->setParent(nullptr);
        QScopedPointer<QFrame> connectionCard(robotForm.frame_12);
        connectionCard->resize(500, connectionCard->sizeHint().height());
        connectionCard->show();
        window.resize(1600, 950);
        window.show();
        QCoreApplication::processEvents();
        QVERIFY(code.cbEditGcodeLock->width() >= code.cbEditGcodeLock->sizeHint().width());
        for (QComboBox* combo : {robotForm.cbRobotModel, robotForm.cbRobotDOF})
        {
            QVERIFY2(combo->width() >= combo->sizeHint().width(), qPrintable(combo->objectName()));
            QVERIFY(connectionCard->rect().contains(
                QRect(combo->mapTo(connectionCard.data(), QPoint()), combo->size())));
        }
        QVERIFY(robotForm.groupBox_3->y() > robotForm.groupBox->y());
        snapshot(*connectionCard, theme + "-robot-connection");
    }
    void mainFormLayout()
    {
        QFETCH(QString, theme);
        UiTheme::apply(*qApp, theme);
        QMainWindow window;
        Ui::MainWindow ui;
        ui.setupUi(&window);
        ui.wgLeftPanel->setProperty("navigationRail", true);
        UiTheme::prepareForm(&window);
        SettingsPanel settings(ui.twSettingsCategories);
        UiTheme::polishWidgetTree(&window);
        ui.stackedWidget->setCurrentWidget(ui.page);
        window.resize(1280, 800);
        window.show();
        QCoreApplication::processEvents();
        QVERIFY2(window.width() <= 1280, "Main shell cannot shrink to 1280 logical pixels");
        for (QToolButton* button : ui.wgLeftPanel->findChildren<QToolButton*>())
            QVERIFY2(button->width() >= button->fontMetrics().horizontalAdvance(button->text()) + 8,
                     qPrintable(button->objectName() + " navigation text clipped"));
        for (QWidget* page : {ui.pVariable, ui.pOperator, ui.pHome, ui.pSetting, ui.pProject})
        {
            ui.swPageStack->setCurrentWidget(page);
            QCoreApplication::processEvents();
            snapshot(window, theme + "-main-" + page->objectName());
            if (page == ui.pSetting)
            {
                for (int index = 0; index < ui.twSettingsCategories->count(); ++index)
                {
                    ui.twSettingsCategories->setCurrentIndex(index);
                    QCoreApplication::processEvents();
                    snapshot(window, theme + QString("-settings-%1").arg(index));
                }
            }
        }
    }
    void settingsPanelShowsSavedPreferences()
    {
        auto& prefs = SettingsManager::instance();
        const auto original = prefs.getGeneralSettings();
        const auto restore = qScopeGuard([&] { prefs.setGeneralSettings(original); });
        for (const bool updatesOn : {true, false})
        {
            SettingsManager::GeneralSettings saved;
            saved.theme = updatesOn ? "Auto" : "Light";
            saved.checkUpdates = updatesOn;
            prefs.setGeneralSettings(saved);
            QMainWindow window;
            Ui::MainWindow ui;
            ui.setupUi(&window);
            SettingsPanel panel(ui.twSettingsCategories);
            QCOMPARE(ui.twSettingsCategories->count(), 1);
            auto* theme = ui.tabGeneral->findChild<QComboBox*>("cbSettingsTheme");
            auto* updates = ui.tabGeneral->findChild<QCheckBox*>("chkSettingsCheckUpdates");
            QVERIFY(theme && updates);
            QCOMPARE(theme->currentText(), saved.theme);
            QCOMPARE(updates->isChecked(), updatesOn);
        }
    }
    void navigationThemeSwitch()
    {
        QMainWindow window;
        Ui::MainWindow ui;
        ui.setupUi(&window);
        ui.wgLeftPanel->setProperty("navigationRail", true);
        UiTheme::prepareForm(&window);
        for (const QString& theme : {QString("Dark"), QString("Light"), QString("Dark")})
        {
            UiTheme::apply(*qApp, theme);
            for (bool selected : {false, true})
            {
                ui.tbProject->setProperty("navigationSelected", selected);
                const QImage pixels = ui.tbProject->icon().pixmap(20, 20).toImage();
                const QColor expected = qApp->palette().color(selected ? QPalette::HighlightedText
                                                                       : QPalette::ButtonText);
                int opaquePixels = 0;
                for (int y = 0; y < pixels.height(); ++y)
                {
                    for (int x = 0; x < pixels.width(); ++x)
                    {
                        const QColor pixel = pixels.pixelColor(x, y);
                        if (pixel.alpha() == 255)
                        {
                            QCOMPARE(pixel, expected);
                            ++opaquePixels;
                        }
                    }
                }
                QVERIFY(opaquePixels > 5);
            }
        }
    }
    void filterFormLayout_data()
    {
        themes_data();
    }
    void colorFilterSamplesFromImageAndDoesNotApplyUntilConfirmed()
    {
        const QString project = QStringLiteral("filter-test-") + QUuid::createUuid().toString();
        FilterWindow dialog(nullptr, project);
        dialog.SetProfile("detect2");
        cv::Mat source(210, 330, CV_8UC3, cv::Scalar(75,105,66));
        cv::circle(source, {90,100}, 35, cv::Scalar(19,26,205), cv::FILLED);
        cv::circle(source, {245,102}, 27, cv::Scalar(24,34,184), cv::FILLED);
        cv::circle(source, {216,169}, 12, cv::Scalar(19,26,205), cv::FILLED);
        dialog.SetImage(source);
        dialog.show();
        QCoreApplication::processEvents();
        auto* view = dialog.findChild<ColorSampleView*>("colorFilterSource");
        auto* mask = dialog.findChild<ColorSampleView*>("colorFilterMask");
        auto* state = dialog.findChild<QLabel*>("colorFilterStatus");
        auto* apply = dialog.findChild<QPushButton*>("colorFilterApply");
        auto* matchSize = dialog.findChild<QCheckBox*>("objectFilterMatchSize");
        auto* dimensions = dialog.findChild<QLabel*>("objectFilterSizeSummary");
        QVERIFY(view && mask && state && apply && matchSize && dimensions);
        const auto point = [](ColorSampleView* frame, QPointF px) {
            const auto area = frame->imageRect();
            return (area.topLeft() + QPointF(px.x()*area.width()/330., px.y()*area.height()/210.)).toPoint();
        };
        QSignalSpy boxes(view, &ColorSampleView::boxSelected);
        QSignalSpy changes(&dialog, &FilterWindow::filterChanged);
        // Test reverse drag and a letterboxed image displayed at view scale.
        QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, point(view, {141,151}));
        dragMouseTo(view, point(view, {39,49}));
        QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier, point(view, {39,49}));
        QCOMPARE(boxes.size(), 1);
        const auto box = boxes.first().at(0).toRect();
        QVERIFY(QLineF(box.center(), QPointF(90,100)).length() < 3.);
        QTRY_VERIFY(state->text().startsWith("Sampled color"));
        QTRY_VERIFY(apply->isEnabled());
        const auto sample = [&](const QImage& image, QPointF sourcePoint) {
            const auto logical = point(mask, sourcePoint);
            return image.pixelColor(logical * image.devicePixelRatio());
        };
        const auto preview = mask->grab().toImage();
        QCOMPARE(sample(preview, {90,100}), QColor(Qt::white));
        QCOMPARE(sample(preview, {245,102}), QColor(Qt::white));
        QCOMPARE(sample(preview, {216,169}), QColor(Qt::black));
        QCOMPARE(sample(preview, {159,155}), QColor(Qt::black));
        QVERIFY(matchSize->isChecked());
        QVERIFY(dimensions->text().endsWith("px"));
        matchSize->setChecked(false);
        QTRY_VERIFY(apply->isEnabled());
        QCOMPARE(sample(mask->grab().toImage(), {216,169}), QColor(Qt::white));
        matchSize->setChecked(true);
        QTRY_VERIFY(apply->isEnabled());
        QCOMPARE(changes.size(), 0);
        auto& variables = VariableManager::instance();
        QVERIFY(!variables.containsFullKeyScoped(project, "detect2.filter0.hsvV"));
        QTest::mouseClick(apply, Qt::LeftButton);
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        dialog.Commit();
        QCOMPARE(changes.size(), 1);
        QCOMPARE(changes.first().at(0).value<QList<int>>().size(), 6);
        QVERIFY(changes.first().at(3).value<ColorMask::ObjectSize>().isValid());
        QCOMPARE(variables.getVarScoped(project, "detect2.filter0.hsvV").toList().size(), 6);
        QCOMPARE(variables.getVarScoped(project, "detect2.filter0.objectSize").toList().size(), 4);
        QVERIFY(!variables.containsFullKeyScoped(project, "detect0.filter0.hsvV"));
        dialog.SetProfile("detect0");
        QVERIFY(!changes.last().at(3).value<ColorMask::ObjectSize>().isValid());
        dialog.SetProfile("detect2");
        QVERIFY(changes.last().at(3).value<ColorMask::ObjectSize>().isValid());
    }
    void filterFormLayout()
    {
        QFETCH(QString, theme);
        UiTheme::apply(*qApp, theme);
        QDialog dialog;
        Ui::FilterWindow ui;
        ui.setupUi(&dialog);
        UiTheme::prepareForm(&dialog);
        dialog.resize(1000, 750);
        dialog.show();
        QCoreApplication::processEvents();
        snapshot(dialog, theme + "-filter");
        QVERIFY2(dialog.height() <= 750, "Image filter controls exceed a laptop-height window");
    }
};
int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    if (app.arguments().contains("--robot-preview"))
    {
        // Native visual review without RobotWindow, device objects, settings or
        // command connections. Safe even when a real cell is running elsewhere.
        UiTheme::apply(app, QStringLiteral("Dark"));
        QMainWindow form;
        Ui::RobotWindow ui;
        ui.setupUi(&form);
        Ui::RobotPage robotForm;
        robotForm.setupUi(ui.tRobot);
        UiTheme::prepareForm(&form);
        robotForm.cbRobotModel->setCurrentIndex(2);
        robotForm.gbX1->hide();
        robotForm.gbOutputXS->hide();
        robotForm.gbInputXS->hide();
        for (QLineEdit* field : {robotForm.leX, robotForm.leY, robotForm.leZ, robotForm.leW, robotForm.leU, robotForm.leV})
            field->setText("0");
        robotForm.leVelocity->setText("200");
        RobotPanelLayout::setup(robotForm, ui.tRobot, ui.twDevices);
        UiTheme::setControlRole(robotForm.pbConnectRobot, "primary");
        UiTheme::setControlRole(robotForm.tbDisableRobot, "warning");
        ui.tRobot->setParent(nullptr);
        QScopedPointer<QWidget> panel(ui.tRobot);
        panel->setWindowTitle("Robot panel preview - no hardware commands");
        panel->resize(560, 900);
        panel->show();
        return app.exec();
    }
    UiThemeTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_ui_theme.moc"
