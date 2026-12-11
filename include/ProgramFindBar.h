#pragma once

#include <QWidget>

class QLabel;
class QLineEdit;
class QTextEdit;

// The Find bar under the program editor. Return finds the next match,
// Previous searches backwards, both wrap around the document, and Escape or
// Close hides the bar and gives the focus back to the editor.
class ProgramFindBar : public QWidget
{
    Q_OBJECT
public:
    ProgramFindBar(QTextEdit* text, QWidget* parent = nullptr);

    // Shows the bar, taking a one-line selection as the query.
    void open();
    void find(bool reverse);
    void close();

private:
    QTextEdit* m_text = nullptr;
    QLineEdit* m_query = nullptr;
    QLabel* m_status = nullptr;
};
