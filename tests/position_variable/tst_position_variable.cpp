#include "PositionVariable.h"
#include "PositionVariableDialog.h"

#include <QDoubleSpinBox>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <QtTest>

using namespace PositionVariable;

namespace
{
const QVector3D Point(10, 250.5, -320);

// Closes a message box the dialog opens and records its text.
void closeNextMessageBox(QString* text)
{
    QTimer::singleShot(0, qApp, [text] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
        {
            *text = box->text();
            box->close();
        }
    });
}
} // namespace

class PositionVariableTest : public QObject
{
    Q_OBJECT

private slots:
    void namesAreGScriptVariables();
    void readsStoredPoints();
    void addsTheDeclarationBelowTheOthers();
    void replacesOnlyTheSameName();
    void keepsTheLineNumberOfAReplacedDeclaration();
    void dialogUsesTheRobotPosition();
    void dialogLoadsAStoredPoint();
    void dialogNeedsANameToSave();
};

void PositionVariableTest::namesAreGScriptVariables()
{
    QCOMPARE(normalizedName(QStringLiteral("#PickPoint")), QString("#PickPoint"));
    QCOMPARE(normalizedName(QStringLiteral(" Pick Point ")), QString("#PickPoint"));
    QCOMPARE(normalizedName(QStringLiteral("##Place")), QString("#Place"));
    QVERIFY(normalizedName(QStringLiteral(" # ")).isEmpty());
    QVERIFY(normalizedName(QString()).isEmpty());
}

void PositionVariableTest::readsStoredPoints()
{
    QVector3D point;
    QVERIFY(toVector(QVariant::fromValue(Point), &point));
    QCOMPARE(point, Point);
    QVERIFY(toVector(QStringLiteral("1.5, -2 3"), &point));
    QCOMPARE(point, QVector3D(1.5f, -2, 3));
    QVERIFY(!toVector(QStringLiteral("1, 2"), &point));
    QVERIFY(!toVector(QStringLiteral("1, two, 3"), &point));
    QVERIFY(!toVector(QVariant(), &point));
    QVERIFY(!toVector(QVariant(12), &point));
}

void PositionVariableTest::addsTheDeclarationBelowTheOthers()
{
    QCOMPARE(withDeclaration(QStringLiteral("\n#Speed = 500\nG28\n"), "#PickPoint", Point),
             QString("\n#Speed = 500\n#PickPoint = (10.000, 250.500, -320.000)\nG28\n"));
    QCOMPARE(withDeclaration(QStringLiteral("G28"), "#PickPoint", Point),
             QString("#PickPoint = (10.000, 250.500, -320.000)\nG28"));
    QCOMPARE(withDeclaration(QString(), "#PickPoint", Point),
             QString("#PickPoint = (10.000, 250.500, -320.000)"));
    // A declaration below the first statement is not part of the block.
    QCOMPARE(withDeclaration(QStringLiteral("G28\n#PickPoint = (0, 0, 0)"), "#PickPoint", Point),
             QString("#PickPoint = (10.000, 250.500, -320.000)\nG28\n#PickPoint = (0, 0, 0)"));
}

void PositionVariableTest::replacesOnlyTheSameName()
{
    const QString program = QStringLiteral("#PickPoint = (1, 2, 3)\n#Pick = (4, 5, 6)\nG28");
    QCOMPARE(withDeclaration(program, "#Pick", Point),
             QString("#PickPoint = (1, 2, 3)\n#Pick = (10.000, 250.500, -320.000)\nG28"));
    QCOMPARE(withDeclaration(QStringLiteral("#PickPoint = (1, 2, 3)\nG28"), "#Pick", Point),
             QString("#PickPoint = (1, 2, 3)\n#Pick = (10.000, 250.500, -320.000)\nG28"));
    QCOMPARE(withDeclaration(QStringLiteral("#Pick=(1, 2, 3)"), "#Pick", Point),
             QString("#Pick = (10.000, 250.500, -320.000)"));
}

void PositionVariableTest::keepsTheLineNumberOfAReplacedDeclaration()
{
    QCOMPARE(withDeclaration(QStringLiteral("N5 #Pick = (1, 2, 3)\nN10 G28"), "#Pick", Point),
             QString("N5 #Pick = (10.000, 250.500, -320.000)\nN10 G28"));
}

void PositionVariableTest::dialogUsesTheRobotPosition()
{
    std::optional<QVector3D> robot;
    PositionVariableDialog dialog(QStringLiteral("#Pick"), [&robot] { return robot; }, {});
    QString message;
    closeNextMessageBox(&message);
    dialog.findChild<QPushButton*>("positionUseCurrent")->click();
    QCOMPARE(message, QString("Robot position is not available yet."));
    robot = Point;
    dialog.findChild<QPushButton*>("positionUseCurrent")->click();
    QCOMPARE(dialog.position(), Point);
}

void PositionVariableTest::dialogLoadsAStoredPoint()
{
    QString asked;
    PositionVariableDialog dialog(QString(), {}, [&asked](const QString& name) {
        asked = name;
        return QVariant(QStringLiteral("7, 8, 9"));
    });
    dialog.findChild<QLineEdit*>("positionName")->setText(QStringLiteral("Place"));
    dialog.findChild<QPushButton*>("positionLoad")->click();
    QCOMPARE(asked, QString("#Place"));
    QCOMPARE(dialog.position(), QVector3D(7, 8, 9));
}

void PositionVariableTest::dialogNeedsANameToSave()
{
    PositionVariableDialog dialog(QString(), {}, {});
    QString message;
    closeNextMessageBox(&message);
    dialog.findChild<QPushButton*>("positionSave")->click();
    QCOMPARE(message, QString("Please enter a variable name."));
    QCOMPARE(dialog.result(), int(QDialog::Rejected));
    dialog.findChild<QLineEdit*>("positionName")->setText(QStringLiteral("Home Pose"));
    dialog.findChild<QDoubleSpinBox*>("positionZ")->setValue(-300);
    dialog.findChild<QPushButton*>("positionSave")->click();
    QCOMPARE(dialog.result(), int(QDialog::Accepted));
    QCOMPARE(dialog.name(), QString("#HomePose"));
    QCOMPARE(dialog.position(), QVector3D(0, 0, -300));
}

QTEST_MAIN(PositionVariableTest)
#include "tst_position_variable.moc"
