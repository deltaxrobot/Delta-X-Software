#ifndef GCODEHIGHLIGHTER_H
#define GCODEHIGHLIGHTER_H

#include <QSyntaxHighlighter>
#include <QRegularExpression>
#include <QTextCharFormat>
#include <QFont>
#include <QColor>

class GCodeHighlighter : public QSyntaxHighlighter
{
public:
    GCodeHighlighter(QTextDocument *parent = nullptr);
    void refreshTheme();
    void setEditorFont(const QFont& font);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void highlightBlock(const QString &text) override;

private:
    struct highlightRule {
        QRegularExpression pattern;
        QTextCharFormat format;
    };
    QVector<highlightRule> highlightRules;
    QTextCharFormat editorFormat;
};

#endif // GCODEHIGHLIGHTER_H
