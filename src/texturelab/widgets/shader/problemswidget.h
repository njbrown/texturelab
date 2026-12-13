#pragma once

// The Problems section at the bottom of the Shader Editor (spec §B5):
// interface and compiler problems of the shader being edited. A header row
// (the counts) folds the list away. Activating a problem jumps to its line
// in the code, or to its row in the Interface panel.

#include "shadertexture.h"

#include <QWidget>

class QLabel;
class QToolButton;
class QTreeWidget;

class ProblemsWidget : public QWidget {
    Q_OBJECT

public:
    explicit ProblemsWidget(QWidget* parent = nullptr);

    // `shaderName` empty: nothing is being edited.
    void setProblems(const QString& shaderName, const QList<ShaderProblem>& problems);
    int count() const { return int(problems.size()); }

    // Folded: only the header row shows. Remembered across sessions.
    bool isExpanded() const;
    void setExpanded(bool expanded);
    // The height of the header row alone.
    int headerHeight() const;

signals:
    void lineActivated(int line);
    // A problem in an included shader library (§B3.4); line 0 for none.
    void libraryLineActivated(const QString& library, int line);
    void interfaceItemActivated(const QString& itemId);
    void expandedChanged(bool expanded);

private:
    QToolButton* toggle;
    QLabel* summary;
    QWidget* header;
    QTreeWidget* list;
    QList<ShaderProblem> problems;
};
