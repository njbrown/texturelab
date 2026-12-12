#pragma once

// The code editor's find and replace bar (spec §B5, Ctrl+F): matches are
// highlighted as you type, Enter / Shift+Enter step through them, and
// Replace / Replace All edit the text as single undo steps in the editor.
// Esc closes it.

#include <QWidget>

class CodeEditor;
class QLabel;
class QLineEdit;
class QToolButton;

class FindBar : public QWidget {
    Q_OBJECT

public:
    FindBar(CodeEditor* editor, QWidget* parent = nullptr);

    // Shows the bar with the editor's selection (if it is on one line) as
    // the search, and focuses it.
    void open();
    void close();

    // The matches' {start, length}, in document order.
    QList<QPair<int, int>> matches() const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void refresh();
    void step(bool backwards);
    void replaceOne();
    void replaceAll();

    CodeEditor* editor;
    QLineEdit* findEdit;
    QLineEdit* replaceEdit;
    QToolButton* caseButton;
    QToolButton* wordButton;
    QLabel* countLabel;
};
