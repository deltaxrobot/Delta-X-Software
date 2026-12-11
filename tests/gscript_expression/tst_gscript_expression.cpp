#include "GScriptExpression.h"

#include <QHash>
#include <QTest>

namespace
{

// Variables a program could hold, and a call log for the resolver.
struct Resolver
{
    QHash<QString, QString> values{{"#Count", "4"},    {"#Name", "box"}, {"#Ready", "true"},
                                   {"#Idle", "False"}, {"Speed", "250"}, {"#Huge", "1e308"},
                                   {"double(3)", "6"}, {"#Text", "ab"}};
    QStringList asked;

    QString operator()(const QString& name)
    {
        asked << name;
        if (!values.contains(name))
            throw GScriptExpression::Error("unknown " + name);
        return values.value(name);
    }
};

QString eval(const QString& expression, Resolver* resolver = nullptr)
{
    Resolver local;
    auto* used = resolver ? resolver : &local;
    return GScriptExpression::evaluate(expression,
                                       [used](const QString& name) { return (*used)(name); });
}

QString error(const QString& expression, Resolver* resolver = nullptr)
{
    try
    {
        eval(expression, resolver);
    }
    catch (const GScriptExpression::Error& failure)
    {
        return QString::fromStdString(failure.what());
    }
    return {};
}

} // namespace

class GScriptExpressionTest : public QObject
{
    Q_OBJECT

private slots:
    void arithmeticFollowsPrecedence_data()
    {
        QTest::addColumn<QString>("expression");
        QTest::addColumn<QString>("value");
        QTest::newRow("sum") << "1 + 2" << "3";
        QTest::newRow("product first") << "1 + 2 * 3" << "7";
        QTest::newRow("parentheses") << "(1 + 2) * 3" << "9";
        QTest::newRow("brackets") << "[1 + 2] * 3" << "9";
        QTest::newRow("left-associative minus") << "10 - 4 - 3" << "3";
        QTest::newRow("left-associative divide") << "100 / 10 / 5" << "2";
        QTest::newRow("modulo") << "17 % 5" << "2";
        QTest::newRow("power binds tighter than product") << "2 * 3 ^ 2" << "18";
        QTest::newRow("right-associative power") << "2 ^ 3 ^ 2" << "512";
        QTest::newRow("unary minus on a group") << "-(2 + 3)" << "-5";
        QTest::newRow("negative literal") << "-2.5" << "-2.5";
        QTest::newRow("minus after operator") << "4 * -2" << "-8";
        QTest::newRow("scientific notation") << "1e-3 + 1" << "1.001";
        QTest::newRow("exponent sign is not an operator") << "2.5E+2 - 50" << "200";
        QTest::newRow("twelve digits") << "1 / 3" << "0.333333333333";
        QTest::newRow("plain literal kept as written") << "007" << "007";
    }
    void arithmeticFollowsPrecedence()
    {
        QFETCH(QString, expression);
        QFETCH(QString, value);
        QCOMPARE(eval(expression), value);
    }

    void comparisonsAndBooleans_data()
    {
        QTest::addColumn<QString>("expression");
        QTest::addColumn<QString>("value");
        QTest::newRow("less") << "2 < 3" << "1";
        QTest::newRow("less or equal") << "3 <= 3" << "1";
        QTest::newRow("greater or equal") << "2 >= 3" << "0";
        QTest::newRow("word operator") << "2 LT 3" << "1";
        QTest::newRow("word operator any case") << "3 ge 3" << "1";
        QTest::newRow("equal numbers") << "2 == 2.0" << "1";
        QTest::newRow("not equal") << "2 != 3" << "1";
        QTest::newRow("equal strings") << "'box' == #Name" << "1";
        QTest::newRow("string differs") << "\"bag\" EQ #Name" << "0";
        QTest::newRow("boolean true equals one") << "#Ready == 1" << "1";
        QTest::newRow("and") << "1 AND 0" << "0";
        QTest::newRow("or") << "0 || 2" << "1";
        QTest::newRow("xor") << "1 XOR 1" << "0";
        QTest::newRow("xor symbol") << "1 ^^ 0" << "1";
        QTest::newRow("or is lowest") << "0 && 1 || 1" << "1";
        QTest::newRow("comparison below sum") << "1 + 1 == 2" << "1";
        QTest::newRow("boolean variable") << "#Idle OR #Ready" << "1";
    }
    void comparisonsAndBooleans()
    {
        QFETCH(QString, expression);
        QFETCH(QString, value);
        QCOMPARE(eval(expression), value);
    }

    void wordOperatorsNeedSpaces()
    {
        Resolver resolver;
        resolver.values.insert("#ANDROID", "5");
        QCOMPARE(eval("#ANDROID + 1", &resolver), QString("6"));
        QVERIFY(resolver.asked.contains("#ANDROID"));
    }

    void namesAndCallsGoToTheResolver()
    {
        Resolver resolver;
        QCOMPARE(eval("#Count * Speed", &resolver), QString("1000"));
        QCOMPARE(eval("double(3) + 1", &resolver), QString("7"));
        QCOMPARE(eval("#Text", &resolver), QString("ab"));
        QCOMPARE(resolver.asked, (QStringList{"#Count", "Speed", "double(3)", "#Text"}));
    }

    void stringsKeepOperatorsInside()
    {
        QCOMPARE(eval("'a + b'"), QString("a + b"));
        QCOMPARE(eval("\"x(1]\""), QString("x(1]"));
        QCOMPARE(eval("'1 OR 2' == '1 OR 2'"), QString("1"));
    }

    void guardsSkipTheRightHandSide()
    {
        Resolver resolver;
        QCOMPARE(eval("1 OR #Missing", &resolver), QString("1"));
        QCOMPARE(eval("0 AND #Missing", &resolver), QString("0"));
        QVERIFY(!resolver.asked.contains("#Missing"));
        QVERIFY(!error("0 OR #Missing", &resolver).isEmpty());
    }

    void badExpressionsThrow_data()
    {
        QTest::addColumn<QString>("expression");
        QTest::addColumn<QString>("message");
        QTest::newRow("empty") << "  " << "Expression is empty or has a missing operand.";
        QTest::newRow("missing operand")
            << "1 +" << "Expression is empty or has a missing operand.";
        QTest::newRow("mismatched") << "(1 + 2]" << "Expression has mismatched delimiters.";
        QTest::newRow("unclosed") << "(1 + 2" << "Expression has an unclosed delimiter or string.";
        QTest::newRow("unclosed string")
            << "'abc" << "Expression has an unclosed delimiter or string.";
        QTest::newRow("divide by zero") << "1 / 0" << "Division or modulo by zero.";
        QTest::newRow("modulo by zero") << "1 % 0" << "Division or modulo by zero.";
        QTest::newRow("text in arithmetic")
            << "#Name + 1" << "Operator + requires finite numeric operands.";
        QTest::newRow("overflow") << "#Huge * 10" << "Expression produced a non-finite result.";
        QTest::newRow("malformed") << "1 2" << "Malformed expression '1 2'.";
        QTest::newRow("text after string") << "'a' 'b'" << "Unexpected text after a string literal.";
        QTest::newRow("infinite literal") << "inf" << "Numeric literal is not finite.";
        QTest::newRow("unary on text")
            << "-#Name" << "Unary operator requires a finite number; received 'box'.";
    }
    void badExpressionsThrow()
    {
        QFETCH(QString, expression);
        QFETCH(QString, message);
        QCOMPARE(error(expression), message);
    }

    void helpers()
    {
        QCOMPARE(GScriptExpression::conditionNumber("TRUE"), QString("1"));
        QCOMPARE(GScriptExpression::conditionNumber("false"), QString("0"));
        QCOMPARE(GScriptExpression::conditionNumber("2"), QString("2"));
        QCOMPARE(GScriptExpression::finiteNumber(" 2.5 ", "X"), 2.5);
        try
        {
            GScriptExpression::finiteNumber("nan", "Map source X");
            QFAIL("no error");
        }
        catch (const GScriptExpression::Error& failure)
        {
            QCOMPARE(QString::fromStdString(failure.what()),
                     QString("Map source X requires a finite number; received 'nan'."));
        }
    }
};

QTEST_MAIN(GScriptExpressionTest)
#include "tst_gscript_expression.moc"
