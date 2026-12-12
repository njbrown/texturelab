#include "findbar.h"

#include "codeeditor.h"
#include "widgets/themedicon.h"

#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpression>
#include <QStyle>
#include <QTextBlock>
#include <QToolButton>

namespace {
QToolButton* barButton(const QString& text, const QString& tip, QWidget* parent,
                       const QString& icon = QString())
{
    auto* b = new QToolButton(parent);
    b->setText(text);
    b->setToolTip(tip);
    b->setAutoRaise(true);
    if (!icon.isEmpty()) {
        b->setIcon(themedToolIcon(icon));
        b->setToolButtonStyle(Qt::ToolButtonIconOnly);
    }
    return b;
}
} // namespace

FindBar::FindBar(CodeEditor* editor, QWidget* parent) : QWidget(parent), editor(editor)
{
    setObjectName("ShaderFindBar");
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(8, 4, 8, 4);
    grid->setHorizontalSpacing(4);
    grid->setVerticalSpacing(4);

    findEdit = new QLineEdit(this);
    findEdit->setPlaceholderText("Find");
    findEdit->setClearButtonEnabled(true);
    replaceEdit = new QLineEdit(this);
    replaceEdit->setPlaceholderText("Replace");
    caseButton = barButton("Aa", "Match case", this);
    caseButton->setCheckable(true);
    wordButton = barButton("W", "Whole words", this);
    wordButton->setCheckable(true);
    countLabel = new QLabel(this);
    countLabel->setObjectName("ShaderFindCount");
    countLabel->setMinimumWidth(QFontMetrics(font()).horizontalAdvance("999 of 999"));
    auto* prev = barButton("↑", "Previous match (Shift+Enter)", this);
    auto* next = barButton("↓", "Next match (Enter)", this);
    auto* closeButton = barButton("×", "Close (Esc)", this);
    auto* replace = barButton("Replace", "Replace this match and go to the next", this);
    auto* all = barButton("All", "Replace every match", this);

    grid->addWidget(findEdit, 0, 0);
    grid->addWidget(caseButton, 0, 1);
    grid->addWidget(wordButton, 0, 2);
    grid->addWidget(countLabel, 0, 3);
    grid->addWidget(prev, 0, 4);
    grid->addWidget(next, 0, 5);
    grid->addWidget(closeButton, 0, 6);
    grid->addWidget(replaceEdit, 1, 0);
    grid->addWidget(replace, 1, 1, 1, 2);
    grid->addWidget(all, 1, 3);
    grid->setColumnStretch(0, 1);

    connect(findEdit, &QLineEdit::textChanged, this, [this]() {
        refresh();
        // Jump to the first match at or after the cursor, as you type.
        QTextCursor c = this->editor->textCursor();
        c.setPosition(c.selectionStart());
        this->editor->setTextCursor(c);
        step(false);
    });
    connect(caseButton, &QToolButton::toggled, this, &FindBar::refresh);
    connect(wordButton, &QToolButton::toggled, this, &FindBar::refresh);
    connect(editor, &QPlainTextEdit::textChanged, this, [this]() {
        if (isVisible())
            refresh();
    });
    connect(prev, &QToolButton::clicked, this, [this]() { step(true); });
    connect(next, &QToolButton::clicked, this, [this]() { step(false); });
    connect(closeButton, &QToolButton::clicked, this, &FindBar::close);
    connect(replace, &QToolButton::clicked, this, &FindBar::replaceOne);
    connect(all, &QToolButton::clicked, this, &FindBar::replaceAll);

    findEdit->installEventFilter(this);
    replaceEdit->installEventFilter(this);
    hide();
}

void FindBar::open()
{
    const QTextCursor c = editor->textCursor();
    const QString selected = c.selectedText();
    if (!selected.isEmpty() && !selected.contains(QChar::ParagraphSeparator)) {
        QSignalBlocker block(findEdit);
        findEdit->setText(selected);
    }
    show();
    refresh();
    findEdit->setFocus();
    findEdit->selectAll();
}

void FindBar::close()
{
    hide();
    editor->setFindRanges({});
    editor->setFocus();
}

QList<QPair<int, int>> FindBar::matches() const
{
    QList<QPair<int, int>> found;
    const QString needle = findEdit->text();
    if (needle.isEmpty())
        return found;
    QString pattern = QRegularExpression::escape(needle);
    if (wordButton->isChecked())
        pattern = QStringLiteral("\\b") + pattern + QStringLiteral("\\b");
    QRegularExpression re(pattern, caseButton->isChecked()
                                       ? QRegularExpression::NoPatternOption
                                       : QRegularExpression::CaseInsensitiveOption);
    auto it = re.globalMatch(editor->toPlainText());
    while (it.hasNext()) {
        const auto m = it.next();
        if (m.capturedLength() > 0)
            found.append({int(m.capturedStart()), int(m.capturedLength())});
    }
    return found;
}

void FindBar::refresh()
{
    const auto found = matches();
    editor->setFindRanges(found);
    const QTextCursor c = editor->textCursor();
    int current = 0;
    for (int i = 0; i < found.size(); ++i)
        if (c.hasSelection() && found[i].first == c.selectionStart() &&
            found[i].second == c.selectionEnd() - c.selectionStart())
            current = i + 1;
    if (findEdit->text().isEmpty())
        countLabel->clear();
    else if (found.isEmpty())
        countLabel->setText("No results");
    else if (current)
        countLabel->setText(QString("%1 of %2").arg(current).arg(found.size()));
    else
        countLabel->setText(QString("%1 found").arg(found.size()));
    const bool noMatch = !findEdit->text().isEmpty() && found.isEmpty();
    if (findEdit->property("noMatch").toBool() != noMatch) {
        findEdit->setProperty("noMatch", noMatch);
        findEdit->style()->unpolish(findEdit);
        findEdit->style()->polish(findEdit);
    }
}

void FindBar::step(bool backwards)
{
    const auto found = matches();
    if (found.isEmpty()) {
        refresh();
        return;
    }
    const QTextCursor c = editor->textCursor();
    int index = -1;
    if (backwards) {
        for (int i = int(found.size()) - 1; i >= 0 && index < 0; --i)
            if (found[i].first < c.selectionStart())
                index = i;
        if (index < 0)
            index = int(found.size()) - 1; // wrap
    }
    else {
        const int from = c.hasSelection() ? c.selectionStart() + 1 : c.position();
        for (int i = 0; i < found.size() && index < 0; ++i)
            if (found[i].first >= from)
                index = i;
        if (index < 0)
            index = 0; // wrap
    }
    QTextCursor m(editor->document());
    m.setPosition(found[index].first);
    m.setPosition(found[index].first + found[index].second, QTextCursor::KeepAnchor);
    editor->setTextCursor(m);
    editor->centerCursor();
    refresh();
}

void FindBar::replaceOne()
{
    // Replace the selected match, if the selection is one; then go on.
    QTextCursor c = editor->textCursor();
    for (const auto& [start, length] : matches())
        if (c.hasSelection() && start == c.selectionStart() &&
            length == c.selectionEnd() - c.selectionStart()) {
            c.insertText(replaceEdit->text());
            editor->setTextCursor(c);
            break;
        }
    step(false);
}

void FindBar::replaceAll()
{
    const auto found = matches();
    if (found.isEmpty())
        return;
    QTextCursor c(editor->document());
    c.beginEditBlock();
    // Back to front, so earlier positions stay valid.
    for (int i = int(found.size()) - 1; i >= 0; --i) {
        c.setPosition(found[i].first);
        c.setPosition(found[i].first + found[i].second, QTextCursor::KeepAnchor);
        c.insertText(replaceEdit->text());
    }
    c.endEditBlock();
    refresh();
    countLabel->setText(QString("Replaced %1").arg(found.size()));
}

bool FindBar::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::ShortcutOverride) {
        // Esc closes the bar rather than leaving the Shader layout.
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape) {
            event->accept();
            return false;
        }
    }
    if (event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape) {
            close();
            return true;
        }
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
            if (watched == replaceEdit)
                replaceOne();
            else
                step(key->modifiers() & Qt::ShiftModifier);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
