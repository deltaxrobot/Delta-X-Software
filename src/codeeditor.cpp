/****************************************************************************
**
** Copyright (C) 2016 The Qt Company Ltd.
** Contact: https://www.qt.io/licensing/
**
** This file is part of the examples of the Qt Toolkit.
**
** $QT_BEGIN_LICENSE:BSD$
** Commercial License Usage
** Licensees holding valid commercial Qt licenses may use this file in
** accordance with the commercial license agreement provided with the
** Software or, alternatively, in accordance with the terms contained in
** a written agreement between you and The Qt Company. For licensing terms
** and conditions see https://www.qt.io/terms-conditions. For further
** information use the contact form at https://www.qt.io/contact-us.
**
** BSD License Usage
** Alternatively, you may use this file under the terms of the BSD license
** as follows:
**
** "Redistribution and use in source and binary forms, with or without
** modification, are permitted provided that the following conditions are
** met:
**   * Redistributions of source code must retain the above copyright
**     notice, this list of conditions and the following disclaimer.
**   * Redistributions in binary form must reproduce the above copyright
**     notice, this list of conditions and the following disclaimer in
**     the documentation and/or other materials provided with the
**     distribution.
**   * Neither the name of The Qt Company Ltd nor the names of its
**     contributors may be used to endorse or promote products derived
**     from this software without specific prior written permission.
**
**
** THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
** "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
** LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
** A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
** OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
** SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
** LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
** DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
** THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
** (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
** OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE."
**
** $QT_END_LICENSE$
**
****************************************************************************/

#include <QtWidgets>
#include <QMimeData>
#include <QCompleter>
#include <QStringListModel>

#include "codeeditor.h"
#include "GScriptCompletionGuides.h"
#include "GScriptSyntax.h"

namespace {
bool guideAtCursor(const GScriptCompletionGuides::Guide& guide, const QTextCursor& cursor,
                   const QString& prefix)
{
    const QString line = cursor.block().text();
    if (cursor.hasSelection() || prefix.isEmpty() || line.trimmed() != prefix ||
        line.left(cursor.positionInBlock()).trimmed() != prefix ||
        !guide.keyword.startsWith(prefix, Qt::CaseInsensitive))
        return false;
    auto next = cursor.block().next();
    while (next.isValid() && next.text().trimmed().isEmpty())
        next = next.next();
    return guide.closing.isEmpty() || !next.isValid() ||
           GScriptSyntax::command(next.text()) != guide.closing;
}

const GScriptCompletionGuides::Guide* guideForItem(const QString& item)
{
    QString keyword = item.section(' ', 0, 0);
    if (keyword.endsWith("()"))
        keyword.chop(2);
    return GScriptCompletionGuides::find(keyword);
}

bool inControlCondition(const QString& line)
{
    const auto keyword = GScriptSyntax::command(line);
    return keyword == "IF" || keyword == "ELIF" || keyword == "WHILE";
}

class CompletionGuideDelegate final : public QStyledItemDelegate
{
public:
    explicit CompletionGuideDelegate(QObject* parent) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const auto row = guideRow(index);
        if (row.title.isEmpty())
            return QStyledItemDelegate::sizeHint(option, index);
        const QFontMetrics heading(titleFont(option));
        const QFontMetrics detail(detailFont(option, row.example));
        int width = heading.horizontalAdvance(row.title);
        for (const auto& line : row.lines)
            width = qMax(width, detail.horizontalAdvance(line));
        return {width + 16, heading.height() + 14 + detail.lineSpacing() * int(row.lines.size())};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const auto row = guideRow(index);
        if (row.title.isEmpty()) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        QStyleOptionViewItem background(option);
        initStyleOption(&background, index);
        background.text.clear();
        auto* style = option.widget ? option.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &background, painter, option.widget);

        painter->save();
        painter->setClipRect(option.rect);
        painter->setPen(option.palette.color(option.state & QStyle::State_Selected
            ? QPalette::HighlightedText : QPalette::Text));
        const auto bounds = option.rect.adjusted(8, 5, -8, -5);
        painter->setFont(titleFont(option));
        const auto heading = painter->fontMetrics();
        painter->drawText(bounds.left(), bounds.top() + heading.ascent(),
                          heading.elidedText(row.title, Qt::ElideRight, bounds.width()));
        painter->setFont(detailFont(option, row.example));
        const auto detail = painter->fontMetrics();
        int baseline = bounds.top() + heading.height() + 3 + detail.ascent();
        for (const auto& line : row.lines) {
            painter->drawText(bounds.left(), baseline,
                              detail.elidedText(line, Qt::ElideRight, bounds.width()));
            baseline += detail.lineSpacing();
        }
        painter->restore();
    }

private:
    struct Row {
        QString title;
        QStringList lines;
        bool example = false;
    };

    static Row guideRow(const QModelIndex& index)
    {
        const auto label = index.data(Qt::DisplayRole).toString();
        const auto* guide = guideForItem(label);
        if (guide && label == guide->exampleItem())
            return {tr("Insert example"), guide->example.split('\n'), true};
        if (guide && label == guide->templateItem())
            return {label, {guide->description}, false};
        return {};
    }

    static QFont titleFont(const QStyleOptionViewItem& option)
    {
        QFont font(option.font);
        font.setWeight(QFont::DemiBold);
        return font;
    }

    static QFont detailFont(const QStyleOptionViewItem& option, bool example)
    {
        if (!example)
            return option.font;
        auto font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        if (option.font.pointSizeF() > 0)
            font.setPointSizeF(option.font.pointSizeF());
        return font;
    }
};

const QStringList conditionOperators = {"==", "!=", "<", "<=", ">", ">="};
}

//![constructor]

CodeEditor::CodeEditor(QWidget *parent) : QTextEdit(parent)
{
    lineNumberArea = new LineNumberArea(this);
    lineNumberArea->setObjectName("gscriptLineNumbers");
    lineNumberArea->setAttribute(Qt::WA_TransparentForMouseEvents);
    connect(document(), &QTextDocument::blockCountChanged, this, &CodeEditor::updateLineNumberAreaWidth);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, lineNumberArea, qOverload<>(&QWidget::update));
    connect(this, &QTextEdit::cursorPositionChanged, lineNumberArea, qOverload<>(&QWidget::update));
    connect(this, SIGNAL(cursorPositionChanged()), this, SLOT(highlightCurrentLine()));

    updateLineNumberAreaWidth(0);
    highlightCurrentLine();
}

void CodeEditor::setCompletionWords(const QStringList& words)
{
    QStringList normalized = words;
    normalized.removeAll(QString());
    normalized.removeDuplicates();
    normalized.sort(Qt::CaseInsensitive);

    if (!completionModel) {
        completionModel = new QStringListModel(this);
        completer = new QCompleter(completionModel, this);
        completer->setWidget(this);
        completer->setCaseSensitivity(Qt::CaseInsensitive);
        completer->setCompletionMode(QCompleter::PopupCompletion);
        completer->setFilterMode(Qt::MatchStartsWith);
        completer->setMaxVisibleItems(14);
        completer->popup()->setItemDelegate(new CompletionGuideDelegate(completer->popup()));
        connect(completer, QOverload<const QString&>::of(&QCompleter::activated),
                this, &CodeEditor::insertCompletion);
    }
    if (completionWords != normalized) {
        completionWords = std::move(normalized);
        if (completer->popup()->isVisible())
            showCompletionPopup(true);
        else
            completionModel->setStringList(completionWords);
    }
}

//![constructor]

//![extraAreaWidth]

int CodeEditor::lineNumberAreaWidth()
{
    int digits = 1;
    QTextDocument *doc = document();
    if (!doc) {
        qDebug() << "Warning: Null document in lineNumberAreaWidth";
        return 50; // Return reasonable default width
    }
    
    int max = qMax(1, doc->blockCount());
    while (max >= 10) {
        max /= 10;
        ++digits;
    }

    int space = 15 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * qMax(2, digits);

    return space;
}

void CodeEditor::setTabWidth(int width)
{
    QFontMetrics metrics(font());
    setTabStopDistance(width * metrics.horizontalAdvance(' '));
}

void CodeEditor::setDiagnosticLines(const QHash<int, int>& lines)
{
    diagnosticLines = lines;
    refreshExtraSelections();
}

void CodeEditor::setExecutionLine(int oneBasedLine)
{
    executionLine = oneBasedLine;
    refreshExtraSelections();
}

void CodeEditor::goToLine(int oneBasedLine)
{
    if (oneBasedLine < 1)
        return;
    QTextBlock block = document()->findBlockByNumber(oneBasedLine - 1);
    if (!block.isValid())
        return;
    QTextCursor cursor(block);
    setTextCursor(cursor);
    ensureCursorVisible();
    setFocus();
    refreshExtraSelections();
}

//![extraAreaWidth]

//![slotUpdateExtraAreaWidth]

void CodeEditor::updateLineNumberAreaWidth(int newBlockCount )
{
    Q_UNUSED(newBlockCount)
    const int width = lineNumberAreaWidth();
    if (viewportMargins().left() != width)
        setViewportMargins(width, 0, 0, 0);
    const QRect area = viewport()->geometry();
    lineNumberArea->setGeometry(area.left() - width, area.top(), width, area.height());
    lineNumberArea->update();
}

//![slotUpdateExtraAreaWidth]

//![slotUpdateRequest]

void CodeEditor::updateLineNumberArea(const QRect &rect, int dy)
{
    /*if (dy)
        lineNumberArea->scroll(0, dy);
    else
        lineNumberArea->update(0, rect.y(), lineNumberArea->width(), rect.height());

    if (rect.contains(viewport()->rect()))
        updateLineNumberAreaWidth(0);*/
}

void CodeEditor::setLockState(int state)
{
    if (state == Qt::Checked)
        setTextInteractionFlags(Qt::TextBrowserInteraction);
    else
        setTextInteractionFlags(Qt::TextEditorInteraction);
}

void CodeEditor::commentSelectedLines()
{
    QTextCursor cursor = textCursor();
    if (cursor.isNull()) {
        qDebug() << "Warning: Invalid cursor in commentSelectedLines";
        return;
    }
    
    cursor.beginEditBlock();

    int startPos = cursor.selectionStart();
    int endPos = cursor.selectionEnd();
    
    // Validate selection positions
    if (startPos < 0 || endPos < 0 || startPos > endPos) {
        cursor.endEditBlock();
        return;
    }

    cursor.setPosition(startPos, QTextCursor::MoveAnchor);
    cursor.movePosition(QTextCursor::StartOfLine);

    bool allLinesCommented = true;
    int previousPosition = -1;
    while (cursor.position() <= endPos && cursor.position() != previousPosition) {
        previousPosition = cursor.position();
        cursor.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, 1);
        if (cursor.selectedText() != ";") {
            allLinesCommented = false;
            break;
        }
        if (!cursor.movePosition(QTextCursor::Down)) {
            // Cannot move down, we're at the last line
            break;
        }
        cursor.movePosition(QTextCursor::StartOfLine);
    }

    cursor.setPosition(startPos, QTextCursor::MoveAnchor);
    cursor.movePosition(QTextCursor::StartOfLine);

    previousPosition = -1;
    while (cursor.position() <= endPos && cursor.position() != previousPosition) {
        previousPosition = cursor.position();
        if (allLinesCommented) {
            cursor.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, 1);
            if (cursor.selectedText() == ";") {
                cursor.removeSelectedText();
            }
        } else {
            cursor.insertText(";");
        }
        if (!cursor.movePosition(QTextCursor::Down)) {
            // Cannot move down, we're at the last line
            break;
        }
        cursor.movePosition(QTextCursor::StartOfLine);
    }

    cursor.endEditBlock();
}

void CodeEditor::indentText()
{
    QTextCursor cursor = textCursor();
    if (cursor.isNull()) {
        qDebug() << "Warning: Invalid cursor in indentText";
        return;
    }
    
    if (!cursor.selectedText().isEmpty()) {
        cursor.beginEditBlock();

        int startPos = cursor.selectionStart();
        int endPos = cursor.selectionEnd();
        
        // Validate selection positions
        if (startPos < 0 || endPos < 0 || startPos > endPos) {
            cursor.endEditBlock();
            return;
        }

        cursor.setPosition(startPos, QTextCursor::MoveAnchor);
        cursor.movePosition(QTextCursor::StartOfLine);

        int previousPosition = -1;
        while (cursor.position() <= endPos && cursor.position() != previousPosition) {
            previousPosition = cursor.position();
            cursor.insertText("\t");
            if (!cursor.movePosition(QTextCursor::Down)) {
                // Cannot move down, we're at the last line
                break;
            }
            cursor.movePosition(QTextCursor::StartOfLine);
        }

        cursor.endEditBlock();
    }
    else
    {
        // Insert a tab at the cursor.
        cursor.insertText("\t");

        // Update the QTextEdit cursor.
        setTextCursor(cursor);
    }
}

void CodeEditor::deleleIndentText()
{
    QTextCursor cursor = textCursor();
    if (cursor.isNull()) {
        qDebug() << "Warning: Invalid cursor in deleleIndentText";
        return;
    }
    
    if (!cursor.selectedText().isEmpty()) {
        cursor.beginEditBlock();

        int startPos = cursor.selectionStart();
        int endPos = cursor.selectionEnd();
        
        // Validate selection positions
        if (startPos < 0 || endPos < 0 || startPos > endPos) {
            cursor.endEditBlock();
            return;
        }

        cursor.setPosition(startPos, QTextCursor::MoveAnchor);
        cursor.movePosition(QTextCursor::StartOfLine);

        int previousPosition = -1;
        while (cursor.position() <= endPos && cursor.position() != previousPosition) {
            previousPosition = cursor.position();
            // Remove a leading tab from the current line when present.
            QTextBlock currentBlock = cursor.block();
            if (currentBlock.isValid() && currentBlock.text().startsWith("\t")) {
                cursor.deleteChar();
            }
            if (!cursor.movePosition(QTextCursor::Down)) {
                // Cannot move down, we're at the last line
                break;
            }
            cursor.movePosition(QTextCursor::StartOfLine);
        }

        cursor.endEditBlock();
    }
    else
    {
        // Remove a leading tab from the current line when present.
        QTextBlock currentBlock = cursor.block();
        if (currentBlock.isValid() && currentBlock.text().startsWith("\t")) {
            cursor.deletePreviousChar();
        }

        // Update the QTextEdit cursor.
        setTextCursor(cursor);
    }
}

//![slotUpdateRequest]

//![resizeEvent]

void CodeEditor::resizeEvent(QResizeEvent *e)
{
    QTextEdit::resizeEvent(e);
    updateLineNumberAreaWidth(document()->blockCount());
}

void CodeEditor::keyPressEvent(QKeyEvent *event)
{
    if (!event)
        return;

    if (completer && completer->popup()->isVisible()) {
        switch (event->key()) {
        case Qt::Key_Enter:
        case Qt::Key_Return:
        case Qt::Key_Escape:
        case Qt::Key_Tab:
        case Qt::Key_Backtab:
            event->ignore();
            return;
        default:
            break;
        }
    }

    const bool completionShortcut =
        event->key() == Qt::Key_Space &&
        event->modifiers().testFlag(Qt::ControlModifier);
    if (completionShortcut) {
        showCompletionPopup(true);
        return;
    }

    if (event->modifiers() == Qt::ControlModifier && event->key() == Qt::Key_Slash) {
        commentSelectedLines();
    }
    else if (event->key() == Qt::Key_Tab)
    {
        const auto cursor = textCursor();
        if (!guidedBody.isNull() && cursor.block() == guidedBody.block().previous()) {
            const auto* guide = GScriptCompletionGuides::find(GScriptSyntax::command(cursor.block().text()));
            if (guide && !guide->closing.isEmpty() &&
                GScriptSyntax::command(guidedBody.block().next().text()) == guide->closing) {
                setTextCursor(guidedBody);
                guidedBody = {};
                return;
            }
        }
        indentText();
    }
    else if (event->key() == Qt::Key_Backtab)
    {
        deleleIndentText();
    }
    else {
        QTextEdit::keyPressEvent(event);
    }

    if (textInteractionFlags().testFlag(Qt::TextEditable))
        showCompletionPopup(false);
}

QString CodeEditor::completionPrefix() const
{
    QTextCursor cursor = textCursor();
    const QString block = cursor.block().text().left(cursor.positionInBlock());
    int start = block.size();
    while (start > 0) {
        const QChar c = block.at(start - 1);
        if (!c.isLetterOrNumber() && c != '_' && c != '#' && c != '.')
            break;
        --start;
    }
    return block.mid(start);
}

void CodeEditor::insertCompletion(const QString& completion)
{
    if (!completer || completer->widget() != this || isReadOnly() || completion.isEmpty())
        return;
    const QString prefix = completionPrefix();
    QTextCursor cursor = textCursor();
    const auto* guide = guideForItem(completion);
    const bool example = guide && completion == guide->exampleItem();
    const bool scaffold = guide && completion == guide->templateItem();
    if (example || scaffold) {
        if (!guideAtCursor(*guide, cursor, prefix))
            return;
        const auto indentation = cursor.block().text().left(cursor.positionInBlock() - prefix.size());
        cursor.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, prefix.size());
        const auto start = cursor.selectionStart();
        if (example) {
            auto source = guide->example;
            source.replace('\n', '\n' + indentation);
            cursor.insertText(source);
        } else if (guide->closing.isEmpty()) {
            cursor.insertText(guide->templateItem());
            cursor.movePosition(QTextCursor::Left);
        } else {
            const auto header = guide->keyword + ' ';
            const auto bodyIndent = indentation + QStringLiteral("    ");
            cursor.insertText(header + '\n' + bodyIndent + '\n' + indentation + guide->closing);
            guidedBody = cursor;
            guidedBody.setPosition(start + header.size() + 1 + bodyIndent.size());
            cursor.setPosition(start + header.size());
        }
        setTextCursor(cursor);
        return;
    }
    cursor.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, prefix.size());
    cursor.insertText(conditionOperators.contains(completion) ? completion + ' ' : completion);
    setTextCursor(cursor);
}

void CodeEditor::showCompletionPopup(bool force)
{
    if (!completer || !completionModel || completionWords.isEmpty() ||
        !textInteractionFlags().testFlag(Qt::TextEditable))
        return;
    const QTextCursor cursor = textCursor();
    const QString prefix = completionPrefix();
    const QString before = cursor.block().text().left(cursor.positionInBlock());
    static const QRegularExpression afterVariable(QStringLiteral(R"(#[A-Za-z0-9_][A-Za-z0-9_.]*\s+$)"));
    const QString maskedBefore = GScriptSyntax::maskStringsAndComments(before);
    const bool condition = inControlCondition(maskedBefore);
    const bool suggestOperators = condition && prefix.isEmpty() &&
        afterVariable.match(maskedBefore).hasMatch() &&
        afterVariable.match(before).hasMatch();
    const bool suggestVariables = condition && prefix == "#" && maskedBefore.endsWith('#');
    if (!force && prefix.size() < 2 && !suggestOperators && !suggestVariables) {
        completer->popup()->hide();
        return;
    }
    QStringList words = suggestOperators ? conditionOperators : completionWords;
    bool guided = false;
    for (const auto& guide : GScriptCompletionGuides::guides) {
        if (!guideAtCursor(guide, cursor, prefix))
            continue;
        const auto index = words.indexOf(guide.keyword);
        if (index < 0)
            continue;
        words[index] = guide.templateItem();
        words.insert(index + 1, guide.exampleItem());
        guided = true;
    }
    const bool modelChanged = completionModel->stringList() != words;
    if (modelChanged)
        completionModel->setStringList(words);
    if (modelChanged || completer->completionPrefix() != prefix) {
        completer->setCompletionPrefix(prefix);
        completer->popup()->setCurrentIndex(completer->completionModel()->index(0, 0));
    }
    if (completer->completionCount() <= 0) {
        completer->popup()->hide();
        return;
    }
    QRect popupRect = cursorRect();
    auto* popup = completer->popup();
    popupRect.setWidth(qBound(260, popup->sizeHintForColumn(0)
                                  + popup->verticalScrollBar()->sizeHint().width(), 540));
    completer->complete(popupRect);
    if (!guided)
        return;

    // The completion view normally sizes all rows from the first row. Guided
    // entries carry multiple lines, so fit the preview on the available side.
    const QPoint anchor = mapToGlobal(popupRect.topLeft());
    const QScreen* screen = QGuiApplication::screenAt(anchor);
    if (!screen)
        return;
    const QRect available = screen->availableGeometry();
    int desiredHeight = 2 * popup->frameWidth();
    const int visibleRows = qMin(completer->maxVisibleItems(), completer->completionCount());
    for (int row = 0; row < visibleRows; ++row)
        desiredHeight += qMax(1, popup->sizeHintForRow(row));
    const int below = available.bottom() - anchor.y() - popupRect.height() + 1;
    const int above = anchor.y() - available.top();
    const bool useBelow = below >= desiredHeight || below >= above;
    const int height = qMin(desiredHeight, useBelow ? below : above);
    if (height > 0) {
        QRect geometry = popup->geometry();
        geometry.setY(useBelow ? anchor.y() + popupRect.height() : anchor.y() - height);
        geometry.setHeight(height);
        popup->setGeometry(geometry);
    }
}

void CodeEditor::mousePressEvent(QMouseEvent *event)
{
    if (!event) {
        qDebug() << "Warning: Null event in mousePressEvent";
        return;
    }
    
    QTextEdit::mousePressEvent(event);
    if (event->button() != Qt::LeftButton || event->modifiers() != Qt::NoModifier)
        return;
    variablePressPosition = event->pos();
}

namespace {
QTextCursor clickedNumber(const QTextBlock& block, const QString& source, int column)
{
    static const QString number = QStringLiteral(R"((?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?)");
    static const QRegularExpression bareNumber(
        QStringLiteral(R"((?<![\w.#])(%1)(?![\w.]))").arg(number));
    static const QRegularExpression gcodeParameter(
        QStringLiteral(R"((?<![A-Za-z_#.])[A-Za-z]([+-]?%1))").arg(number));
    static const QRegularExpression gcode(
        QStringLiteral(R"(^(?:(?:robot|conveyor|slider|encoder|device)\d+\s+)?[GM]\d+(?=\s|$|[A-Za-z][+\.\-\d]))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression unaryKeyword(
        QStringLiteral(R"(\b(?:RETURN|CASE|TO|STEP|IF|ELIF|WHILE|SWITCH)$)"),
        QRegularExpression::CaseInsensitiveOption);
    const QString effective = GScriptSyntax::effectiveStatement(source);
    const auto command = gcode.match(effective);
    const int payload = command.hasMatch() ? source.lastIndexOf(effective) + command.capturedEnd() : -1;

    const auto cursorFor = [&block](int first, int end) {
        QTextCursor cursor(block);
        cursor.setPosition(block.position() + first);
        cursor.setPosition(block.position() + end, QTextCursor::KeepAnchor);
        return cursor;
    };
    if (payload >= 0 && column >= payload) {
        auto parameters = gcodeParameter.globalMatch(source, payload);
        while (parameters.hasNext()) {
            const auto parameter = parameters.next();
            const int start = parameter.capturedStart(1);
            const int end = parameter.capturedEnd(1);
            if (column >= start && column < end)
                return cursorFor(start, end);
        }
    }

    auto numbers = bareNumber.globalMatch(source);
    while (numbers.hasNext()) {
        const auto match = numbers.next();
        int start = match.capturedStart(1);
        const int end = match.capturedEnd(1);
        if (start > 0 && (source.at(start - 1) == '+' || source.at(start - 1) == '-')) {
            const QString before = source.left(start - 1).trimmed();
            const QString beforeArgument = payload >= 0 ? before.mid(payload) : QString();
            const bool deviceArgument = payload >= 0 && start > payload && start >= 2 &&
                source.at(start - 2).isSpace() &&
                beforeArgument.count('[') == beforeArgument.count(']') &&
                beforeArgument.count('(') == beforeArgument.count(')');
            if (before.isEmpty() || QStringLiteral("=([{:,*/%^!<>+-").contains(before.back()) ||
                deviceArgument || unaryKeyword.match(before).hasMatch())
                --start;
        }
        if (column >= start && column < end)
            return cursorFor(start, end);
    }
    return {};
}
}

void CodeEditor::mouseReleaseEvent(QMouseEvent* event)
{
    QTextEdit::mouseReleaseEvent(event);
    if (event->button() != Qt::LeftButton || event->modifiers() != Qt::NoModifier ||
        textCursor().hasSelection() ||
        (event->pos() - variablePressPosition).manhattanLength() >= QApplication::startDragDistance())
        return;

    const QPoint offset(horizontalScrollBar()->value(), verticalScrollBar()->value());
    const int hit = document()->documentLayout()->hitTest(event->pos() + offset, Qt::ExactHit);
    const QTextBlock block = hit >= 0 ? document()->findBlock(hit) : QTextBlock();
    if (block.isValid()) {
        static const QRegularExpression variable("#[A-Za-z0-9_]+(?:\\.[A-Za-z0-9_]+)*");
        const QString statement = GScriptSyntax::maskStringsAndComments(block.text());
        auto matches = variable.globalMatch(statement);
        while (matches.hasNext()) {
            const auto match = matches.next();
            const int column = hit - block.position();
            if (column < match.capturedStart() || column >= match.capturedEnd())
                continue;

            const QString name = match.captured();
            bool mayBeLocal = false;
            if (!name.contains('.')) {
                for (QTextBlock line = block; line.isValid(); line = line.previous()) {
                    const QString command = GScriptSyntax::command(GScriptSyntax::stripComment(line.text()));
                    if (command == "ENDFUNCTION")
                        break;
                    if (command == "FUNCTION") {
                        mayBeLocal = true;
                        break;
                    }
                }
            }

            if (isReadOnly() && !mayBeLocal) {
                for (const auto& operand : GScriptSyntax::liveOperands(block.text())) {
                    if (operand.start != match.capturedStart() || operand.length != match.capturedLength())
                        continue;
                    QTextCursor selection(block);
                    selection.setPosition(block.position() + operand.start);
                    selection.setPosition(block.position() + operand.start + operand.length, QTextCursor::KeepAnchor);
                    emit numberClicked(selection);
                    return;
                }
            }
            emit variableClicked(name, mayBeLocal);
            return;
        }
        const QTextCursor number = clickedNumber(block, statement, hit - block.position());
        if (!number.isNull()) {
            emit numberClicked(number);
            return;
        }
    }
    emit variableClicked({}, false);
}

//![resizeEvent]

//![cursorPositionChanged]

void CodeEditor::highlightCurrentLine()
{
    refreshExtraSelections();
}

void CodeEditor::refreshExtraSelections()
{
    QList<QTextEdit::ExtraSelection> extraSelections;

    QTextCursor cursor = textCursor();
    if (cursor.isNull()) {
        // If cursor is invalid, don't highlight anything
        setExtraSelections(extraSelections);
        return;
    }

    QTextEdit::ExtraSelection currentSelection;
    currentSelection.format.setBackground(palette().color(QPalette::AlternateBase));
    currentSelection.format.setProperty(QTextFormat::FullWidthSelection, true);
    currentSelection.cursor = cursor;
    currentSelection.cursor.clearSelection();
    extraSelections.append(currentSelection);

    for (auto it = diagnosticLines.cbegin(); it != diagnosticLines.cend(); ++it) {
        const QTextBlock block = document()->findBlockByNumber(it.key() - 1);
        if (!block.isValid())
            continue;
        QTextEdit::ExtraSelection diagnosticSelection;
        const QColor color = it.value() >= 2
            ? QColor(220, 70, 70, 55) : QColor(235, 170, 45, 45);
        diagnosticSelection.format.setBackground(color);
        diagnosticSelection.format.setUnderlineStyle(QTextCharFormat::WaveUnderline);
        diagnosticSelection.format.setUnderlineColor(
            it.value() >= 2 ? QColor("#ff6b6b") : QColor("#f0b24a"));
        diagnosticSelection.format.setProperty(QTextFormat::FullWidthSelection, true);
        diagnosticSelection.cursor = QTextCursor(block);
        diagnosticSelection.cursor.clearSelection();
        extraSelections.append(diagnosticSelection);
    }

    if (executionLine > 0) {
        const QTextBlock block = document()->findBlockByNumber(executionLine - 1);
        if (block.isValid()) {
            QTextEdit::ExtraSelection executionSelection;
            executionSelection.format.setBackground(QColor(49, 149, 239, 75));
            executionSelection.format.setProperty(QTextFormat::FullWidthSelection, true);
            executionSelection.cursor = QTextCursor(block);
            executionSelection.cursor.clearSelection();
            extraSelections.append(executionSelection);
        }
    }

    setExtraSelections(extraSelections);
}

//![cursorPositionChanged]

//![extraAreaPaintEvent_0]

void CodeEditor::lineNumberAreaPaintEvent(QPaintEvent *event)
{
    QPainter painter(lineNumberArea);
    painter.fillRect(event->rect(), palette().color(QPalette::AlternateBase));
    const int selected = textCursor().blockNumber();
    for (auto block = cursorForPosition({0, qMax(0, event->rect().top())}).block();
         block.isValid(); block = block.next()) {
        const QRect line = cursorRect(QTextCursor(block));
        if (line.top() > event->rect().bottom())
            break;
        if (line.bottom() < event->rect().top())
            continue;
        const QRect rtl(0, line.top(), lineNumberArea->width() - 7, line.height());
        const auto number = QString::number(block.blockNumber() + 1);
        painter.setPen(palette().color(block.blockNumber() == selected ? QPalette::Text : QPalette::WindowText));
        painter.drawText(rtl, Qt::AlignRight | Qt::AlignVCenter, number);
    }
}
//![extraAreaPaintEvent_2]

void CodeEditor::insertFromMimeData(const QMimeData *source)
{
    // Override to ensure only plain text is inserted, preventing rich text formatting issues
    if (source && source->hasText()) {
        QString plainText = source->text();
        
        // Clean the text to remove any unwanted characters
        plainText = plainText.replace('\r', ""); // Remove carriage returns
        
        // Validate cursor before insertion
        QTextCursor cursor = textCursor();
        if (cursor.isNull()) {
            qDebug() << "Warning: Invalid cursor in insertFromMimeData";
            return;
        }
        
        // Insert only plain text to avoid formatting conflicts with syntax highlighter
        cursor.insertText(plainText);
        setTextCursor(cursor);
    } else if (source) {
        // Fallback to default behavior if no text is available
        QTextEdit::insertFromMimeData(source);
    } else {
        qDebug() << "Warning: Null source in insertFromMimeData";
    }
}

