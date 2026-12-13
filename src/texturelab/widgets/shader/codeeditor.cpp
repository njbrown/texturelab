#include "codeeditor.h"

#include "thememanager.h"
#include "tokens.h"

#include <QAbstractItemView>
#include <QCompleter>
#include <QHelpEvent>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QPainter>
#include <QTextBlock>
#include <QToolTip>

namespace {

constexpr int kIndent = 4;

class Gutter : public QWidget {
public:
    explicit Gutter(CodeEditor* editor) : QWidget(editor), editor(editor) {}
    QSize sizeHint() const override { return QSize(editor->gutterWidth(), 0); }

protected:
    void paintEvent(QPaintEvent* event) override { editor->paintGutter(event); }

private:
    CodeEditor* editor;
};

QColor themeColor(const char* token)
{
    return ThemeManager::instance().theme().color(token);
}

} // namespace

CodeEditor::CodeEditor(QWidget* parent) : QPlainTextEdit(parent)
{
    setObjectName("CodeEditor");
    gutter = new Gutter(this);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setTabChangesFocus(false);
    setMouseTracking(true);

    connect(this, &QPlainTextEdit::blockCountChanged, this, [this]() { updateGutterWidth(); });
    connect(this, &QPlainTextEdit::updateRequest, this, &CodeEditor::updateGutter);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &CodeEditor::updateSelections);
    // Usages were found in the text as it was.
    connect(this, &QPlainTextEdit::textChanged, this, [this]() {
        if (!usageRanges.isEmpty()) {
            usageRanges.clear();
            updateSelections();
        }
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &CodeEditor::applyTheme);
    completionModel = new QStandardItemModel(this);
    completer = new QCompleter(completionModel, this);
    completer->setWidget(this);
    completer->setCompletionMode(QCompleter::PopupCompletion);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setCompletionRole(Qt::UserRole);
    completer->setMaxVisibleItems(10);
    connect(completer, qOverload<const QString&>(&QCompleter::activated), this,
            &CodeEditor::insertCompletion);

    applyTheme();
    updateGutterWidth();
    updateSelections();
}

void CodeEditor::setCompletions(const QList<Completion>& completions)
{
    QList<Completion> sorted = completions;
    std::sort(sorted.begin(), sorted.end(), [](const Completion& a, const Completion& b) {
        return a.word.compare(b.word, Qt::CaseInsensitive) < 0;
    });
    completionModel->clear();
    QSet<QString> seen;
    for (const auto& c : std::as_const(sorted)) {
        // One row per word: the first detail wins (overloads share a name).
        if (seen.contains(c.word))
            continue;
        seen.insert(c.word);
        auto* item = new QStandardItem(c.detail.isEmpty() ? c.word
                                                          : c.word + QStringLiteral("    ") + c.detail);
        item->setData(c.word, Qt::UserRole);
        item->setToolTip(c.detail);
        completionModel->appendRow(item);
    }
}

QString CodeEditor::wordBeforeCursor() const
{
    QTextCursor c = textCursor();
    const QString line = c.block().text().left(c.positionInBlock());
    int start = int(line.size());
    while (start > 0 && (line[start - 1].isLetterOrNumber() || line[start - 1] == QLatin1Char('_')))
        --start;
    return line.mid(start);
}

void CodeEditor::insertCompletion(const QString& word)
{
    QTextCursor c = textCursor();
    const QString prefix = wordBeforeCursor();
    c.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, int(prefix.size()));
    c.insertText(word);
    setTextCursor(c);
}

void CodeEditor::updateCompletion(bool force)
{
    const QString prefix = wordBeforeCursor();
    const bool startsWithDigit = !prefix.isEmpty() && prefix[0].isDigit();
    if (startsWithDigit || (!force && prefix.size() < 2)) {
        completer->popup()->hide();
        return;
    }
    if (prefix != completer->completionPrefix()) {
        completer->setCompletionPrefix(prefix);
        completer->popup()->setCurrentIndex(completer->completionModel()->index(0, 0));
    }
    // Nothing to offer, or only the word already typed.
    const int count = completer->completionCount();
    if (count == 0 ||
        (count == 1 && !force && completer->currentCompletion() == prefix)) {
        completer->popup()->hide();
        return;
    }
    QRect r = cursorRect();
    r.translate(viewportMargins().left(), 0);
    r.setWidth(std::max(320, completer->popup()->sizeHintForColumn(0) +
                                 completer->popup()->verticalScrollBar()->sizeHint().width() + 16));
    completer->complete(r);
}

void CodeEditor::applyTheme()
{
    QFont mono = ThemeManager::instance().theme().font("mono");
    mono.setStyleHint(QFont::Monospace);
    mono.setFixedPitch(true);
    setFont(mono);
    if (completer)
        completer->popup()->setFont(mono);
    setTabStopDistance(QFontMetricsF(mono).horizontalAdvance(QLatin1Char(' ')) * kIndent);
    QPalette p = palette();
    p.setColor(QPalette::Base, themeColor(Tokens::EditorBg));
    setPalette(p);
    updateGutterWidth();
    updateSelections();
}

void CodeEditor::changeEvent(QEvent* e)
{
    QPlainTextEdit::changeEvent(e);
    if (e->type() == QEvent::FontChange)
        updateGutterWidth();
}

int CodeEditor::gutterWidth() const
{
    int digits = 2;
    for (int n = std::max(1, blockCount()); n >= 100; n /= 10)
        ++digits;
    // Digits, then room for the problem marker.
    return 10 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits + 12;
}

void CodeEditor::updateGutterWidth()
{
    setViewportMargins(gutterWidth(), 0, 0, 0);
}

void CodeEditor::updateGutter(const QRect& rect, int dy)
{
    if (dy)
        gutter->scroll(0, dy);
    else
        gutter->update(0, rect.y(), gutter->width(), rect.height());
}

void CodeEditor::resizeEvent(QResizeEvent* e)
{
    QPlainTextEdit::resizeEvent(e);
    const QRect cr = contentsRect();
    gutter->setGeometry(QRect(cr.left(), cr.top(), gutterWidth(), cr.height()));
}

void CodeEditor::paintGutter(QPaintEvent* event)
{
    QPainter painter(gutter);
    painter.fillRect(event->rect(), themeColor(Tokens::EditorGutter));
    const QColor text = themeColor(Tokens::EditorGutterText);
    const QColor current = themeColor(Tokens::TextPrimary);
    const int currentLine = textCursor().blockNumber();

    QTextBlock block = firstVisibleBlock();
    int number = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());
    const int lineHeight = fontMetrics().height();
    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            const int line = number + 1;
            if (lineProblems.contains(line)) {
                const bool error = lineProblems[line].severity == ShaderProblem::Error;
                painter.setRenderHint(QPainter::Antialiasing);
                painter.setPen(Qt::NoPen);
                painter.setBrush(themeColor(error ? Tokens::DiagError : Tokens::DiagWarning));
                const int d = 8;
                painter.drawEllipse(QRect(4, top + (lineHeight - d) / 2, d, d));
            }
            painter.setPen(number == currentLine ? current : text);
            painter.drawText(0, top, gutter->width() - 6, lineHeight, Qt::AlignRight,
                             QString::number(line));
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
        ++number;
    }
}

void CodeEditor::setProblems(const QList<ShaderProblem>& problems)
{
    lineProblems.clear();
    for (const auto& p : problems) {
        if (p.line <= 0)
            continue;
        auto it = lineProblems.find(p.line);
        if (it == lineProblems.end() ||
            (it->severity == ShaderProblem::Warning && p.severity == ShaderProblem::Error))
            lineProblems.insert(p.line, p);
    }
    updateSelections();
    gutter->update();
}

void CodeEditor::goToLine(int line)
{
    QTextBlock block = document()->findBlockByNumber(std::max(0, line - 1));
    if (!block.isValid())
        return;
    QTextCursor c(block);
    c.movePosition(QTextCursor::StartOfBlock);
    // After the indentation, where the code starts.
    while (!c.atBlockEnd() && document()->characterAt(c.position()).isSpace())
        c.movePosition(QTextCursor::NextCharacter);
    setTextCursor(c);
    centerCursor();
    setFocus();
}

void CodeEditor::updateSelections()
{
    QList<QTextEdit::ExtraSelection> selections;

    QTextEdit::ExtraSelection currentLine;
    currentLine.format.setBackground(themeColor(Tokens::EditorCurrentLine));
    currentLine.format.setProperty(QTextFormat::FullWidthSelection, true);
    currentLine.cursor = textCursor();
    currentLine.cursor.clearSelection();
    selections.append(currentLine);

    // Highlighted words: find matches, then usages of an interface item.
    auto addRanges = [&](const QList<QPair<int, int>>& ranges, const char* token) {
        for (const auto& [start, length] : ranges) {
            QTextEdit::ExtraSelection s;
            s.format.setBackground(themeColor(token));
            s.cursor = QTextCursor(document());
            s.cursor.setPosition(start);
            s.cursor.setPosition(start + length, QTextCursor::KeepAnchor);
            selections.append(s);
        }
    };
    addRanges(usageRanges, Tokens::EditorUsage);
    addRanges(findRanges, Tokens::EditorFindMatch);

    // The bracket at (or just before) the cursor and its partner.
    const int match = matchingBracket();
    if (match >= 0) {
        const int at = bracketAtCursor();
        for (int pos : {at, match}) {
            QTextEdit::ExtraSelection s;
            s.format.setBackground(themeColor(Tokens::EditorBracketMatch));
            s.cursor = QTextCursor(document());
            s.cursor.setPosition(pos);
            s.cursor.setPosition(pos + 1, QTextCursor::KeepAnchor);
            selections.append(s);
        }
    }

    for (auto it = lineProblems.begin(); it != lineProblems.end(); ++it) {
        QTextBlock block = document()->findBlockByNumber(it.key() - 1);
        if (!block.isValid())
            continue;
        QTextEdit::ExtraSelection s;
        s.format.setUnderlineStyle(QTextCharFormat::WaveUnderline);
        s.format.setUnderlineColor(themeColor(
            it->severity == ShaderProblem::Error ? Tokens::DiagError : Tokens::DiagWarning));
        // The line's code, without its indentation.
        const QString text = block.text();
        int start = 0;
        while (start < text.size() && text[start].isSpace())
            ++start;
        QTextCursor c(block);
        c.setPosition(block.position() + start);
        c.setPosition(block.position() + std::max(int(text.size()), start + 1),
                      QTextCursor::KeepAnchor);
        s.cursor = c;
        selections.append(s);
    }
    setExtraSelections(selections);
    gutter->update();
}

static bool isBracket(QChar c)
{
    return c == QLatin1Char('(') || c == QLatin1Char(')') || c == QLatin1Char('[') ||
           c == QLatin1Char(']') || c == QLatin1Char('{') || c == QLatin1Char('}');
}

int CodeEditor::bracketAtCursor() const
{
    const int pos = textCursor().position();
    if (isBracket(document()->characterAt(pos)))
        return pos;
    if (pos > 0 && isBracket(document()->characterAt(pos - 1)))
        return pos - 1;
    return -1;
}

int CodeEditor::matchingBracket() const
{
    const int at = bracketAtCursor();
    if (at < 0 || textCursor().hasSelection())
        return -1;
    const QString text = toPlainText();
    const QChar c = text[at];
    static const QString open = QStringLiteral("([{"), close = QStringLiteral(")]}");
    const bool forward = open.contains(c);
    const QChar partner = forward ? close[open.indexOf(c)] : open[close.indexOf(c)];
    int depth = 0;
    for (int i = at; i >= 0 && i < text.size(); i += forward ? 1 : -1) {
        if (text[i] == c)
            ++depth;
        else if (text[i] == partner && --depth == 0)
            return i;
    }
    return -1;
}

void CodeEditor::setUsageRanges(const QList<QPair<int, int>>& ranges)
{
    usageRanges = ranges;
    updateSelections();
}

void CodeEditor::setFindRanges(const QList<QPair<int, int>>& ranges)
{
    findRanges = ranges;
    updateSelections();
}

bool CodeEditor::event(QEvent* e)
{
    if (e->type() == QEvent::ShortcutOverride) {
        // Ours while typing: undo and redo go to the text, Ctrl+Enter
        // compiles.
        auto* key = static_cast<QKeyEvent*>(e);
        if (key == QKeySequence::Undo || key == QKeySequence::Redo ||
            ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) &&
             (key->modifiers() & Qt::ControlModifier)) ||
            (key->key() == Qt::Key_Slash && (key->modifiers() & Qt::ControlModifier)) ||
            key == QKeySequence::Find ||
            (key->key() == Qt::Key_Space && (key->modifiers() & Qt::ControlModifier)) ||
            (key->key() == Qt::Key_Escape && completer->popup()->isVisible())) {
            e->accept();
            return true;
        }
    }
    if (e->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(e);
        const QPoint pos = help->pos() - QPoint(viewportMargins().left(), 0);
        const QTextCursor c = cursorForPosition(pos);
        const int line = c.blockNumber() + 1;
        if (lineProblems.contains(line))
            QToolTip::showText(help->globalPos(), lineProblems[line].message, this);
        else
            QToolTip::hideText();
        return true;
    }
    return QPlainTextEdit::event(e);
}

void CodeEditor::focusOutEvent(QFocusEvent* e)
{
    QPlainTextEdit::focusOutEvent(e);
    emit focusLost();
}

void CodeEditor::indentSelection(bool outdent)
{
    QTextCursor c = textCursor();
    const int startPos = std::min(c.anchor(), c.position());
    const int endPos = std::max(c.anchor(), c.position());
    QTextBlock first = document()->findBlock(startPos);
    QTextBlock last = document()->findBlock(endPos);
    // A selection ending at the start of a line doesn't include that line.
    if (last != first && endPos == last.position())
        last = last.previous();

    c.beginEditBlock();
    for (QTextBlock b = first; b.isValid(); b = b.next()) {
        QTextCursor lc(b);
        if (outdent) {
            int n = 0;
            const QString text = b.text();
            while (n < kIndent && n < text.size() && text[n] == QLatin1Char(' '))
                ++n;
            if (n == 0 && text.startsWith(QLatin1Char('\t')))
                n = 1;
            lc.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, n);
            lc.removeSelectedText();
        }
        else {
            lc.insertText(QString(kIndent, QLatin1Char(' ')));
        }
        if (b == last)
            break;
    }
    c.endEditBlock();
}

void CodeEditor::toggleComment()
{
    QTextCursor c = textCursor();
    const int startPos = std::min(c.anchor(), c.position());
    const int endPos = std::max(c.anchor(), c.position());
    QTextBlock first = document()->findBlock(startPos);
    QTextBlock last = document()->findBlock(endPos);
    if (last != first && endPos == last.position())
        last = last.previous();

    // Uncomment when every non-blank line is commented.
    bool allCommented = true;
    for (QTextBlock b = first; b.isValid(); b = b.next()) {
        const QString t = b.text().trimmed();
        if (!t.isEmpty() && !t.startsWith(QLatin1String("//")))
            allCommented = false;
        if (b == last)
            break;
    }
    c.beginEditBlock();
    for (QTextBlock b = first; b.isValid(); b = b.next()) {
        const QString text = b.text();
        int indent = 0;
        while (indent < text.size() && text[indent].isSpace())
            ++indent;
        QTextCursor lc(b);
        if (allCommented) {
            if (text.mid(indent).startsWith(QLatin1String("//"))) {
                lc.setPosition(b.position() + indent);
                const int n = text.mid(indent).startsWith(QLatin1String("// ")) ? 3 : 2;
                lc.setPosition(b.position() + indent + n, QTextCursor::KeepAnchor);
                lc.removeSelectedText();
            }
        }
        else if (!text.trimmed().isEmpty()) {
            lc.setPosition(b.position() + indent);
            lc.insertText(QStringLiteral("// "));
        }
        if (b == last)
            break;
    }
    c.endEditBlock();
}

void CodeEditor::keyPressEvent(QKeyEvent* e)
{
    const bool ctrl = e->modifiers() & Qt::ControlModifier;
    // While the completion popup is open the completer takes Enter, Tab and
    // Esc (it inserts through insertCompletion()).
    if (completer->popup()->isVisible()) {
        switch (e->key()) {
        case Qt::Key_Enter:
        case Qt::Key_Return:
        case Qt::Key_Tab:
        case Qt::Key_Escape:
        case Qt::Key_Backtab:
            e->ignore();
            return;
        default:
            break;
        }
    }
    if (e->key() == Qt::Key_Space && ctrl) {
        updateCompletion(true);
        return;
    }
    if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && ctrl) {
        emit compileRequested();
        return;
    }
    if (e->key() == Qt::Key_Slash && ctrl) {
        toggleComment();
        return;
    }
    if (e == QKeySequence::Find) {
        emit findRequested();
        return;
    }
    if (e->key() == Qt::Key_Backtab) {
        indentSelection(true);
        return;
    }
    if (e->key() == Qt::Key_Tab && !ctrl) {
        if (textCursor().hasSelection())
            indentSelection(false);
        else
            insertPlainText(QString(kIndent - textCursor().positionInBlock() % kIndent,
                                    QLatin1Char(' ')));
        return;
    }
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
        // Keep the indentation, one level more after an opening brace.
        const QString line = textCursor().block().text();
        const QString before = line.left(textCursor().positionInBlock());
        int indent = 0;
        while (indent < line.size() && line[indent].isSpace())
            ++indent;
        QString insert = QStringLiteral("\n") + line.left(indent);
        if (before.trimmed().endsWith(QLatin1Char('{')))
            insert += QString(kIndent, QLatin1Char(' '));
        textCursor().insertText(insert);
        ensureCursorVisible();
        return;
    }
    if (e->text() == QLatin1String("}")) {
        // Dedent a closing brace typed on an otherwise blank line.
        QTextCursor c = textCursor();
        const QString before = c.block().text().left(c.positionInBlock());
        if (!before.isEmpty() && before.trimmed().isEmpty() && before.size() >= kIndent) {
            c.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, kIndent);
            c.insertText(QStringLiteral("}"));
            setTextCursor(c);
            return;
        }
    }
    QPlainTextEdit::keyPressEvent(e);

    // Typing a word offers completions; anything else closes them.
    const QString typed = e->text();
    const bool wordChar = !typed.isEmpty() &&
                          (typed[0].isLetterOrNumber() || typed[0] == QLatin1Char('_'));
    if (wordChar && !ctrl)
        updateCompletion(false);
    else if (e->key() == Qt::Key_Backspace && completer->popup()->isVisible())
        updateCompletion(false);
    else if (!typed.isEmpty() || e->key() == Qt::Key_Left || e->key() == Qt::Key_Right)
        completer->popup()->hide();
}
