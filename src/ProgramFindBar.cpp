#include "ProgramFindBar.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextEdit>
#include <functional>

namespace
{

class ProgramFindEdit final : public QLineEdit
{
public:
    using QLineEdit::QLineEdit;
    std::function<void()> closeSearch;

protected:
    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Escape && closeSearch)
        {
            closeSearch();
            event->accept();
            return;
        }
        QLineEdit::keyPressEvent(event);
    }
};

} // namespace

ProgramFindBar::ProgramFindBar(QTextEdit* text, QWidget* parent) : QWidget(parent), m_text(text)
{
    setObjectName("programFindBar");
    auto* findLayout = new QHBoxLayout(this);
    findLayout->setContentsMargins(0, 0, 0, 0);
    auto* query = new ProgramFindEdit(this);
    m_query = query;
    query->setObjectName("programFindQuery");
    query->setPlaceholderText(tr("Find text"));
    query->setAccessibleName(tr("Find in program"));
    auto* previousMatch = new QPushButton(tr("Previous"), this);
    auto* nextMatch = new QPushButton(tr("Next"), this);
    auto* closeFind = new QPushButton(tr("Close"), this);
    m_status = new QLabel(this);
    m_status->setObjectName("programFindStatus");
    findLayout->addWidget(query, 1);
    findLayout->addWidget(m_status);
    findLayout->addWidget(previousMatch);
    findLayout->addWidget(nextMatch);
    findLayout->addWidget(closeFind);
    hide();
    connect(query, &QLineEdit::returnPressed, this, [this] { find(false); });
    connect(query, &QLineEdit::textChanged, m_status, &QLabel::clear);
    connect(previousMatch, &QPushButton::clicked, this, [this] { find(true); });
    connect(nextMatch, &QPushButton::clicked, this, [this] { find(false); });
    connect(closeFind, &QPushButton::clicked, this, &ProgramFindBar::close);
    query->closeSearch = [this] { close(); };
}

void ProgramFindBar::open()
{
    const auto selection = m_text->textCursor().selectedText();
    if (!selection.isEmpty() && !selection.contains(QChar::ParagraphSeparator))
        m_query->setText(selection);
    show();
    m_query->setFocus();
    m_query->selectAll();
}

void ProgramFindBar::find(bool reverse)
{
    if (m_query->text().isEmpty())
        return;
    auto* text = m_text;
    const auto flags = reverse ? QTextDocument::FindFlags(QTextDocument::FindBackward)
                               : QTextDocument::FindFlags();
    auto result = text->document()->find(m_query->text(), text->textCursor(), flags);
    if (result.isNull())
    {
        QTextCursor edge(text->document());
        edge.movePosition(reverse ? QTextCursor::End : QTextCursor::Start);
        result = text->document()->find(m_query->text(), edge, flags);
    }
    m_status->setText(result.isNull() ? tr("No match") : QString());
    if (!result.isNull())
    {
        text->setTextCursor(result);
        text->ensureCursorVisible();
    }
}

void ProgramFindBar::close()
{
    hide();
    m_text->setFocus();
}
