#pragma once

// The Shader Editor dock (spec §B5): a shader texture's code, edited in the
// context of a node that uses it. The header says which shader and which
// node; the generated declarations (what the code can use) fold out above
// the code, the Problems section folds under it, and the Interface panel
// (the shader's inputs, parameters and output) sits to the right.
//
// Code is committed (one ShaderCodeCommand on the document stack) 400 ms
// after typing stops when auto-compile is on, on Ctrl+Enter or Compile,
// and when the editor loses focus. Committing recompiles every node using
// the shader; problems come back through setProblems().

#include "document.h"

#include <QPointer>
#include <QWidget>

class CodeEditor;
class FindBar;
class GlslHighlighter;
class ProblemsWidget;
class QScrollArea;
class QSplitter;
class ShaderInterfaceWidget;
class QLabel;
class QPlainTextEdit;
class QTimer;
class QToolButton;
class QUndoStack;

class ShaderEditorWidget : public QWidget {
    Q_OBJECT

public:
    explicit ShaderEditorWidget(QWidget* parent = nullptr);

    void setDocument(const TextureDocumentPtr& document, QUndoStack* stack);
    // Shows `shader`'s code. `graph` and `nodeId` are the context: the
    // node whose output the 2D view shows. Either may be empty.
    void showShader(const TextureProjectPtr& shader, const TextureProjectPtr& graph,
                    const QString& nodeId);
    // Shows a shared shader library's code (§B3.4): no interface or
    // context, its includes picked in the header, problems from compiling
    // it on its own.
    void showLibrary(const QString& name);
    // The library shown; empty when a shader (or nothing) is.
    QString library() const { return libraryName; }
    void clear();
    TextureProjectPtr shader() const { return current; }
    QString contextNodeId() const { return nodeId; }

    // The last compile's problems for the shown shader: underlined in the
    // code and listed in the Problems section below it.
    void setProblems(const QList<ShaderProblem>& problems);
    void goToLine(int line);
    void focusCode();

    // Pushes the editor's text if it differs from the shader's code.
    void commit();
    // Replaces the shader's code and interface with a template's (asks
    // first; one undo step).
    void applyTemplate(const QString& id);

signals:
    void backToGraphRequested();
    // The shader isn't used in the graph being edited: add a node for it.
    void addToGraphRequested(const TextureProjectPtr& shader);
    // Probe (spec §B4.3): an Interface item was picked; the 2D view shows
    // what feeds that input of the context node, or its output.
    void probeRequested(const TextureProjectPtr& graph, const QString& nodeId,
                        const QString& itemId);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void refreshHeader();
    // The "?" popup: the API shader code can use (spec §B5 "Help").
    void showApiHelp(QWidget* anchor);
    void refreshDeclarations();
    void fitProblems(bool expanded);
    void fitInterfacePane();
    void onShaderChanged(const TextureProjectPtr& shader, bool interfaceChanged);
    void onLibrariesChanged();
    void refreshLibraryProblems();
    // Shader mode: the shader's problems, kept to re-filter.
    QList<ShaderProblem> shaderProblems;

    TextureDocumentPtr document;
    QPointer<QUndoStack> stack;
    TextureProjectPtr current;
    TextureProjectPtr graph;
    QString nodeId;
    QString libraryName;

    QLabel* title;
    QLabel* contextLabel;
    QLabel* hint;
    QToolButton* backButton;
    QToolButton* addButton;
    QToolButton* templatesButton;
    QToolButton* autoButton;
    QToolButton* compileButton;
    QToolButton* includesButton;
    QToolButton* declarationsToggle;
    QPlainTextEdit* declarations;
    CodeEditor* editor;
    FindBar* findBar;
    QSplitter* splitter;
    QSplitter* columns;
    ShaderInterfaceWidget* interfacePanel;
    QScrollArea* interfaceScroll;
    ProblemsWidget* problemsSection;
    GlslHighlighter* highlighter;
    QTimer* debounce;
    bool settingText = false;
};
