#include "ProgramFindBar.h"

#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTest>
#include <QTextEdit>
#include <QVBoxLayout>

namespace
{

struct Page
{
    QWidget widget;
    QTextEdit* text = nullptr;
    ProgramFindBar* bar = nullptr;

    Page()
    {
        auto* layout = new QVBoxLayout(&widget);
        text = new QTextEdit(&widget);
        text->setPlainText("G01 X10\n#Part.A = 1\nG01 X20\n#Part.B = 2\n");
        bar = new ProgramFindBar(text, &widget);
        layout->addWidget(text);
        layout->addWidget(bar);
        // Hiding the bar would otherwise hand the focus to the next field.
        layout->addWidget(new QLineEdit(&widget));
        widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&widget));
    }

    QLineEdit* query() const
    {
        return bar->findChild<QLineEdit*>("programFindQuery");
    }
    QLabel* status() const
    {
        return bar->findChild<QLabel*>("programFindStatus");
    }
    QPushButton* button(const QString& text) const
    {
        for (auto* button : bar->findChildren<QPushButton*>())
            if (button->text() == text)
                return button;
        return nullptr;
    }
    int line() const
    {
        return text->textCursor().blockNumber();
    }
};

} // namespace

class ProgramFindBarTest : public QObject
{
    Q_OBJECT

private slots:
    void startsHiddenAndTakesTheSelection()
    {
        Page page;
        QVERIFY(!page.bar->isVisible());
        QCOMPARE(page.bar->objectName(), QString("programFindBar"));
        auto cursor = page.text->textCursor();
        cursor.setPosition(9);
        cursor.setPosition(15, QTextCursor::KeepAnchor);
        page.text->setTextCursor(cursor);
        page.bar->open();
        QVERIFY(page.bar->isVisible());
        QCOMPARE(page.query()->text(), QString("Part.A"));
        QVERIFY(page.query()->hasFocus());
        QCOMPARE(page.query()->selectedText(), QString("Part.A"));
    }

    void multiLineSelectionIsNotAQuery()
    {
        Page page;
        page.text->selectAll();
        page.bar->open();
        QVERIFY(page.query()->text().isEmpty());
    }

    void returnAndNextFindForwardAndWrap()
    {
        Page page;
        page.bar->open();
        page.query()->setText("G01");
        QTest::keyClick(page.query(), Qt::Key_Return);
        QCOMPARE(page.text->textCursor().selectedText(), QString("G01"));
        QCOMPARE(page.line(), 0);
        page.button("Next")->click();
        QCOMPARE(page.line(), 2);
        page.button("Next")->click();
        QCOMPARE(page.line(), 0);
        QVERIFY(page.status()->text().isEmpty());
    }

    void previousFindsBackwardAndWraps()
    {
        Page page;
        page.bar->open();
        page.query()->setText("#Part");
        page.button("Previous")->click();
        QCOMPARE(page.line(), 3);
        page.button("Previous")->click();
        QCOMPARE(page.line(), 1);
        page.button("Previous")->click();
        QCOMPARE(page.line(), 3);
    }

    void missingTextSaysNoMatchUntilTheQueryChanges()
    {
        Page page;
        page.bar->open();
        page.query()->setText("M03");
        page.button("Next")->click();
        QCOMPARE(page.status()->text(), QString("No match"));
        QVERIFY(!page.text->textCursor().hasSelection());
        page.query()->setText("M0");
        QVERIFY(page.status()->text().isEmpty());
        page.query()->clear();
        page.button("Next")->click();
        QVERIFY(page.status()->text().isEmpty());
    }

    void escapeAndCloseHideTheBarAndFocusTheEditor()
    {
        Page page;
        page.bar->open();
        QTest::keyClick(page.query(), Qt::Key_Escape);
        QVERIFY(!page.bar->isVisible());
        QVERIFY(page.text->hasFocus());
        page.bar->open();
        page.button("Close")->click();
        QVERIFY(!page.bar->isVisible());
        QVERIFY(page.text->hasFocus());
    }
};

QTEST_MAIN(ProgramFindBarTest)
#include "tst_program_find_bar.moc"
