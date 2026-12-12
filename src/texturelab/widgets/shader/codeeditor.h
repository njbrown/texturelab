#pragma once

// A plain-text code editor for shader code (spec §B5 "Code editor"): line
// numbers with error and warning markers, current-line highlight, problems
// underlined with their message as a tooltip, auto-indent, Tab / Shift+Tab
// block indent, Ctrl+/ to toggle comments, bracket matching and
// highlighted ranges (find matches, usages).
//
// While it has focus it keeps Ctrl+Z, Ctrl+Shift+Z and Ctrl+Enter for
// itself: the window-wide undo would otherwise change the graph behind the
// user's back.

#include "shadertexture.h"

#include <QPlainTextEdit>

class CodeEditor : public QPlainTextEdit {
    Q_OBJECT

public:
    explicit CodeEditor(QWidget* parent = nullptr);

    // Problems to show, by line (1-based). Replaces the previous ones.
    void setProblems(const QList<ShaderProblem>& problems);
    void goToLine(int line);

    // Character ranges {start, length} drawn highlighted: where an
    // interface item is used, and the find bar's matches. Replaced each call.
    void setUsageRanges(const QList<QPair<int, int>>& ranges);
    void setFindRanges(const QList<QPair<int, int>>& ranges);

    int gutterWidth() const;
    void paintGutter(QPaintEvent* event);

signals:
    // Ctrl+Enter.
    void compileRequested();
    // Ctrl+F.
    void findRequested();
    void focusLost();

protected:
    bool event(QEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void focusOutEvent(QFocusEvent* e) override;
    void changeEvent(QEvent* e) override;

private:
    void updateGutterWidth();
    void updateGutter(const QRect& rect, int dy);
    void updateSelections();
    void applyTheme();
    // Indents (or with `outdent`, unindents) every line the selection
    // touches by one level.
    void indentSelection(bool outdent);
    void toggleComment();
    // The bracket at the cursor (or just before it), and its partner; -1
    // when there is none.
    int bracketAtCursor() const;
    int matchingBracket() const;

    QWidget* gutter;
    QMap<int, ShaderProblem> lineProblems; // worst problem per line
    QList<QPair<int, int>> usageRanges, findRanges;
};
