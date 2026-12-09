#include "ProgramCodePage.h"

#include "ui_ProgramCodePage.h"

#include <QDir>
#include <QFileSystemModel>
#include <QLayout>
#include <QTemporaryDir>
#include <QTest>

namespace
{
QWidget* namedTab(QWidget* window)
{
    auto* tab = new QWidget(window);
    tab->setObjectName("tGcodeEditor");
    return tab;
}

// A Program tab inside a window, as RobotWindow gives it to the page.
struct Fixture
{
    QWidget window;
    QWidget* tab = namedTab(&window);
    ProgramCodePage page{tab};
};

QString rootPath(const Fixture& f, const QFileSystemModel& model)
{
    return QDir::cleanPath(model.filePath(f.page.ui->tvGcodeExplorer->rootIndex()));
}
} // namespace

class ProgramCodePageTest : public QObject
{
    Q_OBJECT

  private slots:
    void formKeepsTheNamesItsUsersLookUp();
    void formKeepsTheMargins();
    void explorerDoesNothingWithoutAModel();
    void explorerShowsTheChosenFolder();
    void explorerGoesUpOneFolder();
    void explorerStopsAtTheTop();
    void explorerRefreshShowsTheTypedFolder();
    void terminalAppendsText();
    void terminalClearsPastTwoHundredLines();
};

void ProgramCodePageTest::formKeepsTheNamesItsUsersLookUp()
{
    Fixture f;
    // The cell smoke test, the integration tests and the Web Control page
    // find these by name.
    for (const char* name : {"pteGcodeArea", "cbProgramThreadID", "cbEditGcodeLock", "cbProgramSource",
                             "tvGcodeExplorer", "leGcodeExplorer", "teDebug"})
        QVERIFY2(f.tab->findChild<QWidget*>(name), name);
    QCOMPARE(f.tab->objectName(), QString("tGcodeEditor"));
    QCOMPARE(f.page.ui->pteGcodeArea->window(), &f.window);
}

void ProgramCodePageTest::formKeepsTheMargins()
{
    Fixture f;
    // A tab inside a window: the style gives a top-level widget other margins.
    QCOMPARE(f.tab->layout(), f.page.ui->verticalLayout);
    QCOMPARE(f.tab->layout()->contentsMargins(), QMargins(11, 11, 11, 11));
    QCOMPARE(f.page.ui->frame_55->layout()->contentsMargins(), QMargins(11, 11, 11, 11));
}

void ProgramCodePageTest::explorerDoesNothingWithoutAModel()
{
    Fixture f;
    f.page.ui->leGcodeExplorer->setText("unchanged");
    f.page.showFolder(QDir::tempPath());
    f.page.showParentFolder();
    f.page.refreshFolder();
    QCOMPARE(f.page.ui->leGcodeExplorer->text(), QString("unchanged"));
}

void ProgramCodePageTest::explorerShowsTheChosenFolder()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("programs"));
    const QString programs = QDir::cleanPath(dir.filePath("programs"));
    Fixture f;
    QFileSystemModel model;
    model.setRootPath(dir.path());
    f.page.ui->tvGcodeExplorer->setModel(&model);

    f.page.showFolder(programs);

    QCOMPARE(f.page.ui->leGcodeExplorer->text(), programs);
    QCOMPARE(rootPath(f, model), programs);
}

void ProgramCodePageTest::explorerGoesUpOneFolder()
{
    QTemporaryDir dir;
    QVERIFY(QDir(dir.path()).mkpath("programs/pick"));
    const QString programs = QDir::cleanPath(dir.filePath("programs"));
    Fixture f;
    QFileSystemModel model;
    model.setRootPath(dir.path());
    f.page.ui->tvGcodeExplorer->setModel(&model);
    f.page.showFolder(dir.filePath("programs/pick"));

    f.page.showParentFolder();

    QCOMPARE(QDir::cleanPath(f.page.ui->leGcodeExplorer->text()), programs);
    QCOMPARE(rootPath(f, model), programs);
}

void ProgramCodePageTest::explorerStopsAtTheTop()
{
    Fixture f;
    QFileSystemModel model;
    model.setRootPath(QString());
    f.page.ui->tvGcodeExplorer->setModel(&model);
    // The invalid root index stands for the top of the file system.
    f.page.ui->tvGcodeExplorer->setRootIndex(QModelIndex());
    f.page.ui->leGcodeExplorer->setText("top");

    f.page.showParentFolder();

    QCOMPARE(f.page.ui->leGcodeExplorer->text(), QString("top"));
    QVERIFY(!f.page.ui->tvGcodeExplorer->rootIndex().isValid());
}

void ProgramCodePageTest::explorerRefreshShowsTheTypedFolder()
{
    QTemporaryDir dir;
    QVERIFY(QDir(dir.path()).mkpath("a"));
    QVERIFY(QDir(dir.path()).mkpath("b"));
    Fixture f;
    QFileSystemModel model;
    model.setRootPath(dir.path());
    f.page.ui->tvGcodeExplorer->setModel(&model);
    f.page.showFolder(dir.filePath("a"));

    f.page.ui->leGcodeExplorer->setText(dir.filePath("b"));
    f.page.refreshFolder();

    QCOMPARE(rootPath(f, model), QDir::cleanPath(dir.filePath("b")));
}

void ProgramCodePageTest::terminalAppendsText()
{
    Fixture f;
    f.page.appendTerminalText("Ok\n");
    f.page.appendTerminalText("Position");
    f.page.appendTerminalText(":1,2\n");
    QCOMPARE(f.page.ui->teDebug->toPlainText(), QString("Ok\nPosition:1,2\n"));

    // A click in the panel moves the cursor; new text still goes at the end.
    f.page.ui->teDebug->moveCursor(QTextCursor::Start);
    f.page.appendTerminalText("Done\n");
    QCOMPARE(f.page.ui->teDebug->toPlainText(), QString("Ok\nPosition:1,2\nDone\n"));
}

void ProgramCodePageTest::terminalClearsPastTwoHundredLines()
{
    Fixture f;
    // 199 lines and the empty one after them: 200 blocks are kept.
    for (int i = 0; i < 199; ++i)
        f.page.appendTerminalText(QString("line %1\n").arg(i));
    QCOMPARE(f.page.ui->teDebug->document()->blockCount(), 200);
    f.page.appendTerminalText("line 199\n");
    QCOMPARE(f.page.ui->teDebug->document()->blockCount(), 201);
    QVERIFY(f.page.ui->teDebug->toPlainText().startsWith("line 0\n"));

    // Past 200 the panel starts again with the new text only.
    f.page.appendTerminalText("fresh\n");
    QCOMPARE(f.page.ui->teDebug->toPlainText(), QString("fresh\n"));
}

QTEST_MAIN(ProgramCodePageTest)
#include "tst_program_code_page.moc"
