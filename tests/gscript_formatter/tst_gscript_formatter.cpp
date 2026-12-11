#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QtTest>

#include "GScriptAnalyzer.h"
#include "GScriptFormatter.h"
#include "GScriptSyntax.h"

namespace
{

QString formatted(const QString& source)
{
    return GScriptFormatter::format(source).text;
}

QString program(const QStringList& lines)
{
    return lines.join(QLatin1Char('\n'));
}

// The statement that each GOTO of a program lands on, in program order.
QStringList jumpTargets(const QString& source)
{
    static const QRegularExpression jump(QStringLiteral("\\bGOTO\\s+(\\d+)"));
    const QStringList lines = source.split(QLatin1Char('\n'));
    QHash<int, QString> statements;
    for (const QString& line : lines)
    {
        int number = -1;
        const QString statement = GScriptSyntax::withoutLineNumber(line, &number);
        if (number >= 0)
            statements.insert(number, statement.simplified());
    }
    QStringList targets;
    for (const QString& line : lines)
    {
        auto matches = jump.globalMatch(GScriptSyntax::maskStringsAndComments(line));
        while (matches.hasNext())
        {
            const int number = matches.next().captured(1).toInt();
            targets << statements.value(number, QStringLiteral("<no line %1>").arg(number));
        }
    }
    return targets;
}

} // namespace

class GScriptFormatterTest : public QObject
{
    Q_OBJECT

private slots:
    void numbersStatementsInStepsOfFive();
    void replacesOldNumbers();
    void leavesCommentsAndBlockLinesWithoutANumber();
    void cleansWhitespace();
    void keepsEveryJumpOnItsStatement();
    void numberIsUsedForOneStatementOnly();
    void leavesAJumpToAnUnknownNumberAlone();
    void numberOnItsOwnLineNamesTheNextStatement();
    void numberOnABlockLineMovesToTheNextStatement();
    void acceptsLowerCaseNumbers();
    void statementStartingWithNKeepsItsText();
    void formattingAgainKeepsNumbersAndJumps();
    void refusesProgramsOverTheLimits();
    void bundledExamplesKeepTheirMeaning();
};

void GScriptFormatterTest::numbersStatementsInStepsOfFive()
{
    const auto result = GScriptFormatter::format(program({"G28", "G01 X10 Y20", "M03"}));
    QCOMPARE(result.status, GScriptFormatResult::Status::Formatted);
    QCOMPARE(result.text, QStringLiteral("N0 G28\nN5 G01 X10 Y20\nN10 M03\n"));
    QCOMPARE(result.numberedLines, 3);
    QCOMPARE(result.controlLines, 0);
    QCOMPARE(result.updatedJumps, 0);
    QCOMPARE(GScriptFormatter::LineStep, 5);
}

void GScriptFormatterTest::replacesOldNumbers()
{
    QCOMPARE(formatted(program({"N100 G28", "N20 G01 X10", "G01 X20", "N7 M03"})),
             QStringLiteral("N0 G28\nN5 G01 X10\nN10 G01 X20\nN15 M03\n"));
}

void GScriptFormatterTest::leavesCommentsAndBlockLinesWithoutANumber()
{
    const auto result = GScriptFormatter::format(program({
        "; setup",
        "(old style comment)",
        "%",
        "FOR #i = 0 TO 2",
        "    G01 X#i",
        "ENDFOR",
        "if #a > 1",
        "G28",
        "ELSE",
        "G04 P10",
        "ENDIF",
        "WHILE #a < 3",
        "#a = #a + 1",
        "ENDWHILE",
        "FUNCTION #f(#x)",
        "    RETURN #x",
        "ENDFUNCTION",
        "LABEL TOP",
        "O2000",
        "M99",
    }));
    // Indentation is removed as well.
    QCOMPARE(result.text, program({
                              "; setup",
                              "(old style comment)",
                              "%",
                              "FOR #i = 0 TO 2",
                              "N0 G01 X#i",
                              "ENDFOR",
                              "if #a > 1",
                              "N5 G28",
                              "ELSE",
                              "N10 G04 P10",
                              "ENDIF",
                              "WHILE #a < 3",
                              "N15 #a = #a + 1",
                              "ENDWHILE",
                              "FUNCTION #f(#x)",
                              "RETURN #x",
                              "ENDFUNCTION",
                              "LABEL TOP",
                              "O2000",
                              "N20 M99",
                              "",
                          }));
    QCOMPARE(result.numberedLines, 5);
    QCOMPARE(result.controlLines, 11); // Comments, % and LABEL are not counted.
}

void GScriptFormatterTest::cleansWhitespace()
{
    // Runs of spaces and tabs become one space; several blank lines become one.
    QCOMPARE(formatted(QStringLiteral("  G01   X10\t\tY20  \n\n \n\t\n\nG28")),
             QStringLiteral("N0 G01 X10 Y20\n\nN5 G28\n"));
    QCOMPARE(formatted(QStringLiteral("G28\n\nM03")), QStringLiteral("N0 G28\n\nN5 M03\n"));
    QCOMPARE(formatted(QString()), QStringLiteral("\n"));
}

void GScriptFormatterTest::keepsEveryJumpOnItsStatement()
{
    const auto result = GScriptFormatter::format(program({
        "N10 G28",
        "N20 G01 X5",
        "N30 GOTO 20",
        "IF [#a < 3] THEN GOTO 10",
        "N50 GOTO  50 ; twice spaced",
    }));
    QCOMPARE(result.text, program({
                              "N0 G28",
                              "N5 G01 X5",
                              "N10 GOTO 5",
                              "IF [#a < 3] THEN GOTO 0",
                              "N15 GOTO 15 ; twice spaced",
                              "",
                          }));
    QCOMPARE(result.updatedJumps, 3);
}

void GScriptFormatterTest::numberIsUsedForOneStatementOnly()
{
    // The statements after N100 have no number. They must not take over the
    // jump that belongs to N100.
    const QString source = program({
        "N100 #count = #count + 1",
        "IF [#count < 9] THEN GOTO 100",
        "M98 Pcheck(#count)",
        "GOTO 200",
        "G04 P10",
        "N200 M03",
        "M05",
    });
    const QString result = formatted(source);
    QCOMPARE(result, program({
                         "N0 #count = #count + 1",
                         "IF [#count < 9] THEN GOTO 0",
                         "N5 M98 Pcheck(#count)",
                         "N10 GOTO 20",
                         "N15 G04 P10",
                         "N20 M03",
                         "N25 M05",
                         "",
                     }));
    QCOMPARE(jumpTargets(result), jumpTargets(source));
}

void GScriptFormatterTest::leavesAJumpToAnUnknownNumberAlone()
{
    const auto result = GScriptFormatter::format(program({"G28", "GOTO 70", "; GOTO nowhere"}));
    QCOMPARE(result.text, QStringLiteral("N0 G28\nN5 GOTO 70\n; GOTO nowhere\n"));
    QCOMPARE(result.updatedJumps, 0);
}

void GScriptFormatterTest::numberOnItsOwnLineNamesTheNextStatement()
{
    QCOMPARE(formatted(program({"G28", "N50", "; pick", "G01 X5", "GOTO 50"})),
             QStringLiteral("N0 G28\n\n; pick\nN5 G01 X5\nN10 GOTO 5\n"));
}

void GScriptFormatterTest::numberOnABlockLineMovesToTheNextStatement()
{
    // Block lines carry no number, so a jump to one lands on the statement after it.
    QCOMPARE(formatted(program({"N20 WHILE #a < 3", "#a = #a + 1", "ENDWHILE", "GOTO 20"})),
             QStringLiteral("WHILE #a < 3\nN0 #a = #a + 1\nENDWHILE\nN5 GOTO 0\n"));
}

void GScriptFormatterTest::acceptsLowerCaseNumbers()
{
    QCOMPARE(formatted(program({"n10 G28", "GOTO 10"})), QStringLiteral("N0 G28\nN5 GOTO 0\n"));
}

void GScriptFormatterTest::statementStartingWithNKeepsItsText()
{
    // Only N followed by digits and a word break is a line number.
    QCOMPARE(formatted(program({"Notify(\"door open\")", "NextRow = 5", "N10G01 X5", "N-3 G01"})),
             program({
                 "N0 Notify(\"door open\")",
                 "N5 NextRow = 5",
                 "N10 N10G01 X5",
                 "N15 N-3 G01",
                 "",
             }));
    QCOMPARE(formatted(QStringLiteral("N10 M98 PN10 N10 ")), QStringLiteral("N0 M98 PN10 N10\n"));
}

void GScriptFormatterTest::formattingAgainKeepsNumbersAndJumps()
{
    const QString once = formatted(program({
        "N100 #count = #count + 1",
        "IF [#count < 9] THEN GOTO 100",
        "FOR #i = 0 TO 2",
        "G01 X#i",
        "ENDFOR",
        "GOTO 100",
    }));
    const QString twice = formatted(once);
    // Every pass ends each line with a line break, so only the tail may differ.
    QCOMPARE(twice.trimmed(), once.trimmed());
}

void GScriptFormatterTest::refusesProgramsOverTheLimits()
{
    const auto maxLines =
        GScriptFormatter::format(QStringLiteral("G28\n").repeated(GScriptFormatter::MaxLines - 1));
    QCOMPARE(maxLines.status, GScriptFormatResult::Status::Formatted);
    QCOMPARE(maxLines.numberedLines, GScriptFormatter::MaxLines - 1);

    const auto tooManyLines =
        GScriptFormatter::format(QStringLiteral("G28\n").repeated(GScriptFormatter::MaxLines));
    QCOMPARE(tooManyLines.status, GScriptFormatResult::Status::TooManyLines);
    QVERIFY(tooManyLines.text.isEmpty());

    const auto maxSize =
        GScriptFormatter::format(QString(GScriptFormatter::MaxCharacters, QLatin1Char('G')));
    QCOMPARE(maxSize.status, GScriptFormatResult::Status::Formatted);

    const auto tooLarge =
        GScriptFormatter::format(QString(GScriptFormatter::MaxCharacters + 1, QLatin1Char('G')));
    QCOMPARE(tooLarge.status, GScriptFormatResult::Status::TooLarge);
    QVERIFY(tooLarge.text.isEmpty());
}

void GScriptFormatterTest::bundledExamplesKeepTheirMeaning()
{
    const QString exampleRoot = QFINDTESTDATA("../../script-example");
    QVERIFY2(!exampleRoot.isEmpty(), "Cannot locate the bundled examples");

    int checked = 0;
    int jumps = 0;
    QDirIterator examples(exampleRoot, {QStringLiteral("*.gcode")}, QDir::Files,
                          QDirIterator::Subdirectories);
    while (examples.hasNext())
    {
        const QString path = examples.next();
        QFile file(path);
        QVERIFY2(file.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(path));
        const QString source = QString::fromUtf8(file.readAll());

        const auto result = GScriptFormatter::format(source);
        QCOMPARE(result.status, GScriptFormatResult::Status::Formatted);
        QVERIFY2(jumpTargets(result.text) == jumpTargets(source),
                 qPrintable(QStringLiteral("%1: a GOTO lands on another statement after formatting")
                                .arg(path)));
        if (!GScriptAnalyzer::analyze(source).hasErrors())
        {
            const auto analysis = GScriptAnalyzer::analyze(result.text);
            QVERIFY2(!analysis.hasErrors(), qPrintable(QStringLiteral("%1: %2").arg(
                                                path, analysis.diagnostics.value(0).message)));
        }
        jumps += jumpTargets(source).size();
        ++checked;
    }
    QVERIFY2(checked >= 20, "Too few bundled examples were found");
    QVERIFY2(jumps >= 2, "The bundled examples no longer exercise GOTO");
}

QTEST_APPLESS_MAIN(GScriptFormatterTest)

#include "tst_gscript_formatter.moc"
