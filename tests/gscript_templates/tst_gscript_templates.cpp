#include "GScriptAnalyzer.h"
#include "GScriptTemplateDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QtTest>

class GScriptTemplatesTest : public QObject
{
    Q_OBJECT

private slots:
    void visionTemplateUsesTrackingAndDelay();
    void robotTemplateCarriesEveryOption();
    void onlyTheChosenTemplatesFieldsCanBeEdited();
    void robotIdNamesTheVacuumVariable();
    void tabletopExampleReadsTheSelectedDetector();
    void generatedProgramsPassTheAnalyzer();

private:
    template <typename T> static T* child(const QDialog& dialog, const char* name)
    {
        auto* widget = dialog.findChild<T*>(QString::fromLatin1(name));
        if (!widget)
            qFatal("missing %s", name);
        return widget;
    }
};

void GScriptTemplatesTest::visionTemplateUsesTrackingAndDelay()
{
    GScriptTemplateDialog dialog;
    QCOMPARE(dialog.chosenTemplate(), GScriptTemplateDialog::Template::Vision);
    child<QSpinBox>(dialog, "templateTrackingId")->setValue(4);
    child<QSpinBox>(dialog, "templateLoopDelay")->setValue(25);
    QCOMPARE(dialog.program(QStringLiteral("detect0")), GScriptEditorSupport::visionTemplate(4, 25));
}

void GScriptTemplatesTest::robotTemplateCarriesEveryOption()
{
    GScriptTemplateDialog dialog;
    child<QComboBox>(dialog, "templateRole")->setCurrentIndex(1);
    child<QSpinBox>(dialog, "templateTrackingId")->setValue(2);
    child<QSpinBox>(dialog, "templateRobotId")->setValue(3);
    child<QSpinBox>(dialog, "templateTypeFilter")->setValue(7);
    child<QDoubleSpinBox>(dialog, "templateMinX")->setValue(-90.5);
    child<QDoubleSpinBox>(dialog, "templateMaxX")->setValue(95.25);
    child<QDoubleSpinBox>(dialog, "templateMinY")->setValue(310);
    child<QDoubleSpinBox>(dialog, "templateMaxY")->setValue(420);
    child<QCheckBox>(dialog, "templateVacuumFeedback")->setChecked(true);

    const auto options = dialog.robotOptions();
    QCOMPARE(options.trackingId, 2);
    QCOMPARE(options.robotId, 3);
    QCOMPARE(options.typeFilter, 7);
    QCOMPARE(options.minX, -90.5);
    QCOMPARE(options.maxX, 95.25);
    QCOMPARE(options.minY, 310.0);
    QCOMPARE(options.maxY, 420.0);
    QVERIFY(options.useVacuumFeedback);
    QCOMPARE(options.vacuumVariable, QString("Vacuum.R3.OK"));
    QCOMPARE(dialog.program(QStringLiteral("detect0")), GScriptEditorSupport::robotTemplate(options));
}

void GScriptTemplatesTest::onlyTheChosenTemplatesFieldsCanBeEdited()
{
    GScriptTemplateDialog dialog;
    auto* role = child<QComboBox>(dialog, "templateRole");
    auto* loopDelay = child<QSpinBox>(dialog, "templateLoopDelay");
    auto* robotId = child<QSpinBox>(dialog, "templateRobotId");
    auto* vacuum = child<QCheckBox>(dialog, "templateVacuumFeedback");
    auto* vacuumVariable = child<QLineEdit>(dialog, "templateVacuumVariable");
    auto* explanation = child<QLabel>(dialog, "templateExplanation");

    // Vision: loop delay only.
    QVERIFY(loopDelay->isEnabled());
    QVERIFY(!robotId->isEnabled());
    QVERIFY(!vacuum->isEnabled());

    role->setCurrentIndex(1); // Robot pick.
    QVERIFY(!loopDelay->isEnabled());
    QVERIFY(robotId->isEnabled());
    QVERIFY(!vacuumVariable->isEnabled()); // Until vacuum confirmation is asked for.
    vacuum->setChecked(true);
    QVERIFY(vacuumVariable->isEnabled());
    QVERIFY(explanation->text().startsWith("Generate a safe starting point"));

    role->setCurrentIndex(2); // Tabletop: no fields at all.
    for (QWidget* field : {static_cast<QWidget*>(loopDelay), static_cast<QWidget*>(robotId),
                           static_cast<QWidget*>(vacuum),
                           static_cast<QWidget*>(child<QSpinBox>(dialog, "templateTrackingId"))})
        QVERIFY(field->isHidden());
    QVERIFY(explanation->text().startsWith("Starts in camera-only mode"));

    role->setCurrentIndex(0);
    QVERIFY(!loopDelay->isHidden());
}

void GScriptTemplatesTest::robotIdNamesTheVacuumVariable()
{
    GScriptTemplateDialog dialog;
    child<QSpinBox>(dialog, "templateRobotId")->setValue(12);
    QCOMPARE(child<QLineEdit>(dialog, "templateVacuumVariable")->text(), QString("Vacuum.R12.OK"));
}

void GScriptTemplatesTest::tabletopExampleReadsTheSelectedDetector()
{
    GScriptTemplateDialog dialog;
    child<QComboBox>(dialog, "templateRole")->setCurrentIndex(2);
    QString error;
    const QString program = dialog.program(QStringLiteral("camera2"), &error);
    QVERIFY2(!program.isEmpty(), qPrintable(error));
    QVERIFY(program.contains(QStringLiteral("\"camera2\"")));
    QVERIFY(!program.contains(QStringLiteral("\"detect0\"")));
}

void GScriptTemplatesTest::generatedProgramsPassTheAnalyzer()
{
    GScriptTemplateDialog dialog;
    for (int role = 0; role < 3; ++role)
    {
        child<QComboBox>(dialog, "templateRole")->setCurrentIndex(role);
        const QString program = dialog.program(QStringLiteral("detect0"));
        const auto analysis = GScriptAnalyzer::analyze(program);
        QVERIFY2(!analysis.hasErrors(), qPrintable(QString::number(role)));
    }
}

QTEST_MAIN(GScriptTemplatesTest)
#include "tst_gscript_templates.moc"
