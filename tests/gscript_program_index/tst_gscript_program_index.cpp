#include "GScriptProgramIndex.h"

#include <QTest>

class GScriptProgramIndexTest : public QObject
{
    Q_OBJECT

private slots:
    void functionsGetNameParametersAndEnd()
    {
        const QStringList program{
            "G28",                    // 0
            "FUNCTION #pick(#x, #y)", // 1
            "  G01 X#x Y#y",          // 2
            ";ENDFUNCTION",           // 3: a comment, not the end
            "ENDFUNCTION ; done",     // 4
            "FUNCTION place",         // 5
            "ENDFUNCTION",            // 6
        };
        const auto index = GScriptProgramIndex::scan(program);
        QCOMPARE(index.functions.keys(), (QStringList{"PICK", "PLACE"}));
        const auto pick = index.functions.value("PICK");
        QCOMPARE(pick.name, QString("PICK"));
        QCOMPARE(pick.parameters, (QStringList{"x", "y"}));
        QCOMPARE(pick.startLine, 1);
        QCOMPARE(pick.endLine, 4);
        const auto place = index.functions.value("PLACE");
        QVERIFY(place.parameters.isEmpty());
        QCOMPARE(place.startLine, 5);
        QCOMPARE(place.endLine, 6);
        QVERIFY(index.labels.isEmpty());
    }

    void parametersMayStandApartAndNest()
    {
        const auto index =
            GScriptProgramIndex::scan({"FUNCTION move (#a, limit(1, 2), #b)", "ENDFUNCTION"});
        const auto move = index.functions.value("MOVE");
        QCOMPARE(move.parameters, (QStringList{"a", "limit(1, 2)", "b"}));
        QCOMPARE(move.endLine, 1);
    }

    void missingEndIsMinusOne()
    {
        const auto index = GScriptProgramIndex::scan({"function Lonely()", "G01 X1"});
        QCOMPARE(index.functions.value("LONELY").endLine, -1);
        QCOMPARE(index.functions.value("LONELY").startLine, 0);
    }

    void labelsAreUpperCaseAndLastWins()
    {
        const QStringList program{
            "LABEL #start", "G01 X1", "label Loop ; comment", "LABEL START", "LABEL",
        };
        const auto index = GScriptProgramIndex::scan(program);
        QCOMPARE(index.labels.keys(), (QStringList{"LOOP", "START"}));
        QCOMPARE(index.labels.value("START"), 3);
        QCOMPARE(index.labels.value("LOOP"), 2);
    }

    void commentsBlanksAndBareLineNumbersAreSkipped()
    {
        const QStringList program{"", "; FUNCTION hidden()", "N10", "  ; LABEL hidden",
                                  "N20 G01 X1"};
        const auto index = GScriptProgramIndex::scan(program);
        QVERIFY(index.functions.isEmpty());
        QVERIFY(index.labels.isEmpty());
    }

    void lineNumbersDoNotHideTheName()
    {
        const auto index = GScriptProgramIndex::scan(
            {"N40 LABEL end", "n50 FUNCTION numbered(#v)", "N60 ENDFUNCTION", "NEXT LABEL x"});
        QCOMPARE(index.labels.keys(), QStringList{"END"});
        QCOMPARE(index.labels.value("END"), 0);
        QCOMPARE(index.functions.keys(), QStringList{"NUMBERED"});
        QCOMPARE(index.functions.value("NUMBERED").parameters, QStringList{"v"});
        QCOMPARE(index.functions.value("NUMBERED").startLine, 1);
        QCOMPARE(index.functions.value("NUMBERED").endLine, 2);
    }
};

QTEST_MAIN(GScriptProgramIndexTest)
#include "tst_gscript_program_index.moc"
