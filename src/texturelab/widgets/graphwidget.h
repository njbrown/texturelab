#pragma once

#include "nodesearchpopup.h"
#include <QComboBox>
#include <QHash>
#include <QTransform>
#include <QMainWindow>
#include <QSharedPointer>
#include <QSpinBox>
#include <QUndoStack>

class QAction;
class QDragEnterEvent;
class TextureRenderer;

namespace nodegraph {
class NodeGraph;
class Scene;
typedef QSharedPointer<Scene> ScenePtr;

} // namespace nodegraph
class Library;

class TextureProject;
class TextureNode;
class Comment;
class Frame;
typedef QSharedPointer<TextureProject> TextureProjectPtr;
typedef QSharedPointer<TextureNode> TextureNodePtr;
typedef QSharedPointer<Comment> CommentPtr;
typedef QSharedPointer<Frame> FramePtr;

class GraphWidget : public QMainWindow {
    Q_OBJECT

public:
    GraphWidget();

    // Shows `project`'s graph. Each texture keeps its scene (and where the
    // view was) for as long as the document is open: undo commands hold the
    // scene they edit, so switching back must show that same one.
    void setTextureProject(TextureProjectPtr project);
    // Drops every cached scene (a different document), or one texture's.
    void forgetScenes();
    void forgetScene(const TextureProjectPtr& project);
    void setUndoStack(QUndoStack* stack);

    void dragEnterEvent(QDragEnterEvent* evt);
    void dragMoveEvent(QDragMoveEvent* event);
    void dropEvent(QDropEvent* event);
    void keyPressEvent(QKeyEvent* event) override;

    void setTextureRenderer(TextureRenderer* renderer);
    void syncPositionsToModel();

    void syncFrameToScene(const FramePtr& frame);
    void syncCommentToScene(const CommentPtr& comment);

    // Select a node (which shows it in the property panel) and centre the
    // view on it.
    void selectNode(const QString& nodeId);

    // Brings the graph nodes using shader `shaderId`, in every texture's
    // scene, in line with their shader: ports, labels, the error badge.
    void syncShaderNodes(const QString& shaderId, bool error);
    // Adds a @texture node using `shader` at `scenePos` (one undo step).
    // `isNew`: the shader texture is new and goes into the document with it.
    void addShaderNode(const TextureProjectPtr& shader, bool isNew,
                       const QPointF& scenePos);
    // "Custom Shader": a new shader texture from the filter template and a
    // node using it.
    void addCustomShader(const QPointF& scenePos);
    // Where a node goes when it isn't placed by the mouse.
    QPointF viewCenter() const;

    nodegraph::NodeGraph* graph;
    // Library* library;
    nodegraph::ScenePtr scene;
    TextureProjectPtr project;

    TextureRenderer* renderer;
    QUndoStack* undoStack = nullptr;

    // Clipboard actions. These own the Cut/Copy/Paste shortcuts, scoped to
    // this widget so line edits elsewhere in the window keep their own, and
    // are reused by the main window's Edit menu so it shows the same keys
    // without registering a second, ambiguous binding.
    QAction* cutAction;
    QAction* copyAction;
    QAction* pasteAction;
    // No shortcut of its own: NodeGraph handles Delete/Backspace directly so
    // they still work inside in-place text editing.
    QAction* deleteAction;

protected:
    void addNode(const TextureNodePtr& node);
    void addItemFromSearch(const QString& name, PopupItemType type,
                           const QPoint& position);

private:
    void setupToolbar();

    struct CachedScene {
        nodegraph::ScenePtr scene;
        QTransform transform;
        QPointF center;
        bool hasView = false;
    };
    QHash<TextureProjectPtr, CachedScene> scenes;
    void applyResolution(int res);
    void applySeed(int seed);

    // Breadcrumbs the change, and — when the driver tells us how much VRAM is
    // free — asks first if the new resolution plausibly won't fit. Returns
    // false if the user backed out.
    bool confirmResolutionChange(int from, int to);

    // Puts the picker back and explains, after TextureRenderer gave up on a
    // resolution and rolled the project back.
    void onResolutionChangeFailed(int requested, int fallback, bool onLoad);

    NodeSearchPopup* searchPopup;
    QPoint lastMousePos;

    QComboBox* resolutionPicker;
    QSpinBox* seedInput;

public slots:
    void executeCopy();
    void executeCut();
    void executePaste();

signals:
    void nodeSelectionChanged(const TextureNodePtr& node);
    void nodeDoubleClicked(const TextureNodePtr& node);
    void frameSelectionChanged(const FramePtr& frame);
    void commentSelectionChanged(const CommentPtr& comment);
    // A @texture node was added; `isNew`: with a new shader texture.
    void shaderNodeAdded(const TextureProjectPtr& shader, const QString& nodeId,
                         bool isNew);
};