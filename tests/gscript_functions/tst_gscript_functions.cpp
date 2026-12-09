#include "CloudPointMapper.h"
#include "GScriptCloudPoint.h"
#include "GScriptFunctions.h"
#include "UnityTool.h"
#include "VariableManager.h"

#include <QTest>

#include <cmath>

namespace
{

float math(const QString& name, const QStringList& arguments)
{
    float result = 0.0f;
    if (!GScriptFunctions::evaluateMath(name, arguments + QStringList{"0", "0"}, &result))
        return NAN;
    return result;
}

// Runs a cloud point function the way the interpreter does: padded with two "0".
float cloud(GScriptCloudPoint& functions, const QString& project, const QString& name,
            const QStringList& arguments = {})
{
    return functions.evaluate(project, name, arguments + QStringList{"0", "0"},
                              static_cast<int>(arguments.size()));
}

QStringList numbers(std::initializer_list<double> values)
{
    QStringList text;
    for (const double value : values)
        text << QString::number(value);
    return text;
}

} // namespace

class GScriptFunctionsTest : public QObject
{
    Q_OBJECT

private slots:
    void cleanup();
    void mathUsesDegrees();
    void mathCoversEveryFunction();
    void arityAndTextArguments();
    void calibrationPointsAreStoredAndSaved();
    void pointReadersReportMissingPoints();
    void updateRemoveAndClear();
    void projectSwitchLoadsThatProjectsMapping();
    void exportAndImportUseNamedVariables();
    void transformFollowsTheCalibration();
    void unknownNameGivesNullNumber();

private:
    const QString project = QStringLiteral("gscript_functions_test");
    const QString other = QStringLiteral("gscript_functions_other");
};

void GScriptFunctionsTest::cleanup()
{
    VariableManager::instance().removeVarScoped(project, QString());
    VariableManager::instance().removeVarScoped(other, QString());
}

void GScriptFunctionsTest::mathUsesDegrees()
{
    QCOMPARE(math("sin", {"30"}), 0.5f);
    QVERIFY(std::abs(math("cos", {"60"}) - 0.5f) < 1e-6f);
    QVERIFY(std::abs(math("tan", {"45"}) - 1.0f) < 1e-6f);
    QCOMPARE(math("atan", {"1"}), 45.0f);
    QCOMPARE(math("atan2", {"1", "-1"}), 135.0f);
}

void GScriptFunctionsTest::mathCoversEveryFunction()
{
    QCOMPARE(math("sqrt", {"16"}), 4.0f);
    QCOMPARE(math("abs", {"-2.5"}), 2.5f);
    QCOMPARE(math("round", {"2.5"}), 3.0f);
    QCOMPARE(math("floor", {"-1.5"}), -2.0f);
    QCOMPARE(math("ceil", {"1.2"}), 2.0f);
    QCOMPARE(math("min", {"3", "-4"}), -4.0f);
    QCOMPARE(math("max", {"3", "-4"}), 3.0f);
    QCOMPARE(math("pow", {"2", "10"}), 1024.0f);
    QCOMPARE(math("log", {QString::number(std::exp(2.0), 'g', 17)}), 2.0f);
    QCOMPARE(math("log10", {"1000"}), 3.0f);
    QCOMPARE(math("exp", {"0"}), 1.0f);
    float untouched = 7.0f;
    QVERIFY(!GScriptFunctions::evaluateMath("cloudpointgetcount", {"0", "0"}, &untouched));
    QVERIFY(!GScriptFunctions::evaluateMath("Sin", {"30", "0", "0"}, &untouched));
    QCOMPARE(untouched, 7.0f);
}

void GScriptFunctionsTest::arityAndTextArguments()
{
    int minimum = -1, maximum = -1;
    QVERIFY(GScriptFunctions::arity("atan2", &minimum, &maximum));
    QCOMPARE(minimum, 2);
    QCOMPARE(maximum, 2);
    QVERIFY(GScriptFunctions::arity("cloudpointaddcalibration", &minimum, &maximum));
    QCOMPARE(minimum, 6);
    QCOMPARE(maximum, 8);
    QVERIFY(GScriptFunctions::arity("cloudpointgetcount", &minimum, &maximum));
    QCOMPARE(minimum, 0);
    QCOMPARE(maximum, 0);
    minimum = maximum = -1;
    QVERIFY(!GScriptFunctions::arity("cloudpointgetlabel", &minimum, &maximum));
    QVERIFY(!GScriptFunctions::arity("SIN", &minimum, &maximum));
    QCOMPARE(minimum, -1);

    // Every listed name has an arity, and every math function evaluates.
    const QStringList names = GScriptFunctions::names();
    QCOMPARE(names.size(), 41);
    QVERIFY(names.contains("atan2"));
    QVERIFY(names.contains("cloudpointgetpointerror"));
    int mathFunctions = 0;
    for (const QString& name : names)
    {
        QVERIFY2(GScriptFunctions::arity(name, &minimum, &maximum), qPrintable(name));
        float result = 0.0f;
        if (GScriptFunctions::evaluateMath(name, {"1", "1", "0", "0"}, &result))
            ++mathFunctions;
        else
            QVERIFY2(name.startsWith("cloudpoint"), qPrintable(name));
    }
    QCOMPARE(mathFunctions, 16);

    QVERIFY(GScriptFunctions::isTextArgument("cloudpointsave", 0));
    QVERIFY(GScriptFunctions::isTextArgument("cloudpointimport", 0));
    QVERIFY(GScriptFunctions::isTextArgument("cloudpointaddcalibration", 7));
    QVERIFY(!GScriptFunctions::isTextArgument("cloudpointaddcalibration", 6));
    QVERIFY(!GScriptFunctions::isTextArgument("sin", 0));
}

void GScriptFunctionsTest::calibrationPointsAreStoredAndSaved()
{
    GScriptCloudPoint functions;
    QCOMPARE(cloud(functions, project, "cloudpointgetcount"), 0.0f);
    QCOMPARE(
        cloud(functions, project, "cloudpointaddcalibration", numbers({10, 20, 0, 110, 220, -300})),
        0.0f);
    QCOMPARE(cloud(functions, project, "cloudpointaddcalibration",
                   QStringList{"30", "40", "1", "130", "240", "-301", "0.5", "corner"}),
             1.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetcount"), 2.0f);

    QCOMPARE(cloud(functions, project, "cloudpointgetimagex", {"1"}), 30.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetimagey", {"1"}), 40.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetimagez", {"1"}), 1.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetrealx", {"0"}), 110.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetrealy", {"0"}), 220.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetrealz", {"0"}), -300.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetpointconfidence", {"0"}), 1.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetpointconfidence", {"1"}), 0.5f);
    QCOMPARE(functions.mapper(project)->getCalibrationPoint(1).label, QString("corner"));

    // Each added point is saved to the project's CloudMapping variable.
    const QString saved = VariableManager::scopedKey(project, "CloudMapping");
    QVERIFY(VariableManager::instance().containsFullKey(saved + "_mapping"));
    CloudPointMapper reloaded;
    QVERIFY(reloaded.importFromVariableManager(saved));
    QCOMPARE(reloaded.getPointCount(), 2);
}

void GScriptFunctionsTest::pointReadersReportMissingPoints()
{
    GScriptCloudPoint functions;
    for (const QString& index : {QString("-1"), QString("0")})
    {
        QCOMPARE(cloud(functions, project, "cloudpointgetimagex", {index}), float(NULL_NUMBER));
        QCOMPARE(cloud(functions, project, "cloudpointgetrealz", {index}), float(NULL_NUMBER));
        QCOMPARE(cloud(functions, project, "cloudpointgetpointconfidence", {index}), 0.0f);
        QCOMPARE(cloud(functions, project, "cloudpointgetpointerror", {index}), 999.0f);
    }
    // With no mapping a transform fails the same way.
    QCOMPARE(cloud(functions, project, "cloudpointtransformx", numbers({1, 2, 0})),
             float(NULL_NUMBER));
    QCOMPARE(cloud(functions, project, "cloudpointgetconfidence", numbers({1, 2, 0})), 0.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgeterror", numbers({1, 2, 0})), 999.0f);
    QCOMPARE(cloud(functions, project, "cloudpointisvalid"), 0.0f);
    QCOMPARE(cloud(functions, project, "cloudpointload"), 0.0f);
}

void GScriptFunctionsTest::updateRemoveAndClear()
{
    GScriptCloudPoint functions;
    cloud(functions, project, "cloudpointaddcalibration", numbers({0, 0, 0, 100, 200, -300}));
    cloud(functions, project, "cloudpointaddcalibration", numbers({50, 0, 0, 150, 200, -300}));

    QCOMPARE(
        cloud(functions, project, "cloudpointupdate", numbers({1, 60, 5, 0, 160, 205, -305, 0.25})),
        1.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetimagex", {"1"}), 60.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetrealz", {"1"}), -305.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetpointconfidence", {"1"}), 0.25f);
    QCOMPARE(cloud(functions, project, "cloudpointupdate", numbers({5, 0, 0, 0, 0, 0, 0})), 0.0f);

    QCOMPARE(cloud(functions, project, "cloudpointremove", {"0"}), 1.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetcount"), 1.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetimagex", {"0"}), 60.0f);
    QCOMPARE(cloud(functions, project, "cloudpointremove", {"3"}), 0.0f);

    // Clear empties the mapping in memory but keeps the saved copy.
    QCOMPARE(cloud(functions, project, "cloudpointclear"), 1.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetcount"), 0.0f);
    CloudPointMapper saved;
    QVERIFY(saved.importFromVariableManager(VariableManager::scopedKey(project, "CloudMapping")));
    QCOMPARE(saved.getPointCount(), 1);
}

void GScriptFunctionsTest::projectSwitchLoadsThatProjectsMapping()
{
    GScriptCloudPoint functions;
    cloud(functions, project, "cloudpointaddcalibration", numbers({1, 2, 3, 4, 5, 6}));
    QCOMPARE(cloud(functions, other, "cloudpointgetcount"), 0.0f);
    cloud(functions, other, "cloudpointaddcalibration", numbers({7, 8, 9, 10, 11, 12}));
    cloud(functions, other, "cloudpointaddcalibration", numbers({13, 14, 15, 16, 17, 18}));

    QCOMPARE(cloud(functions, project, "cloudpointgetcount"), 1.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetrealz", {"0"}), 6.0f);
    QCOMPARE(cloud(functions, other, "cloudpointgetcount"), 2.0f);

    // A second instance starts from what the projects saved.
    GScriptCloudPoint fresh;
    QCOMPARE(cloud(fresh, other, "cloudpointgetimagex", {"1"}), 13.0f);
}

void GScriptFunctionsTest::exportAndImportUseNamedVariables()
{
    GScriptCloudPoint functions;
    cloud(functions, project, "cloudpointaddcalibration", numbers({1, 2, 3, 4, 5, 6}));
    QCOMPARE(cloud(functions, project, "cloudpointexport", {"Backup"}), 1.0f);
    QVERIFY(VariableManager::instance().containsFullKey(
        VariableManager::scopedKey(project, "Backup") + "_mapping"));

    cloud(functions, project, "cloudpointclear");
    QCOMPARE(cloud(functions, project, "cloudpointimport", {"Backup"}), 1.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetcount"), 1.0f);
    QCOMPARE(cloud(functions, project, "cloudpointimport", {"Missing"}), 0.0f);

    // Without a name, or with an empty one, CloudMapping is used.
    cloud(functions, project, "cloudpointclear");
    QCOMPARE(cloud(functions, project, "cloudpointimport", {""}), 1.0f);
    QCOMPARE(cloud(functions, project, "cloudpointgetcount"), 1.0f);
    cloud(functions, project, "cloudpointaddcalibration", numbers({7, 8, 9, 10, 11, 12}));
    QCOMPARE(cloud(functions, project, "cloudpointexport"), 1.0f);
    CloudPointMapper saved;
    QVERIFY(saved.importFromVariableManager(VariableManager::scopedKey(project, "CloudMapping")));
    QCOMPARE(saved.getPointCount(), 2);
}

void GScriptFunctionsTest::transformFollowsTheCalibration()
{
    // real = image * 2 + (100, -50) on a 5 x 5 grid of points.
    GScriptCloudPoint functions;
    for (int row = 0; row < 5; ++row)
        for (int column = 0; column < 5; ++column)
        {
            const double x = column * 40, y = row * 40;
            cloud(functions, project, "cloudpointaddcalibration",
                  numbers({x, y, 0, x * 2 + 100, y * 2 - 50, -300}));
        }
    for (const QString method : {"0", "1"})
    {
        const QStringList at = numbers({60, 100, 0}) << method;
        QVERIFY2(std::abs(cloud(functions, project, "cloudpointtransformx", at) - 220.0f) < 0.5f,
                 qPrintable(method));
        QVERIFY2(std::abs(cloud(functions, project, "cloudpointtransformy", at) - 150.0f) < 0.5f,
                 qPrintable(method));
        QVERIFY2(std::abs(cloud(functions, project, "cloudpointtransformz", at) + 300.0f) < 0.5f,
                 qPrintable(method));
        QVERIFY(cloud(functions, project, "cloudpointgetconfidence", at) > 0.0f);
        QVERIFY(cloud(functions, project, "cloudpointgeterror", at) < 999.0f);
    }
    QCOMPARE(cloud(functions, project, "cloudpointbuildgrid", {"20"}), 1.0f);

    // Validation reports the mapper's own figures.
    QCOMPARE(cloud(functions, project, "cloudpointisvalid"), 0.0f);
    const float average = cloud(functions, project, "cloudpointvalidate", {"0.2"});
    const CloudPointMapper::MappingStats stats = functions.mapper(project)->getMappingStats();
    QVERIFY(stats.hasBeenValidated);
    QCOMPARE(average, stats.averageError);
    QCOMPARE(cloud(functions, project, "cloudpointisvalid"), stats.isValid ? 1.0f : 0.0f);
}

void GScriptFunctionsTest::unknownNameGivesNullNumber()
{
    GScriptCloudPoint functions;
    QCOMPARE(cloud(functions, project, "sin", {"30"}), float(NULL_NUMBER));
    QCOMPARE(cloud(functions, project, "cloudpointgetlabel", {"0"}), float(NULL_NUMBER));
}

QTEST_MAIN(GScriptFunctionsTest)
#include "tst_gscript_functions.moc"
