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
class Node;
typedef QSharedPointer<Scene> ScenePtr;
typedef QSharedPointer<Node> NodePtr;

} // namespace nodegraph
class Library;
enum class TextureChannel : int;

class TextureProject;
class TextureNode;
class Comment;
class Frame;
typedef QSharedPointer<TextureProject> TextureProjectPtr;
typedef QSharedPointer<TextureNode> TextureNodePtr;
typedef QSharedPointer<Comment> CommentPtr;
typedef QSharedPointer<Frame> FramePtr;

class QLabel;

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
    // Right-click menus: on a node, and on empty space.
    void showNodeMenu(const nodegraph::NodePtr& node, const QPoint& globalPos);
    void showBackgroundMenu(const QPoint& globalPos);
    void addExtractAction(QMenu& menu);
    // Centre the view on a node without changing the selection.
    void centerOnNode(const QString& nodeId);

    // Brings the graph nodes using texture `shaderId` (a shader or a
    // graph), in every texture's scene, in line with it: ports, labels, the
    // error badge (`error`: the shader didn't compile).
    void syncShaderNodes(const QString& shaderId, bool error);
    // The same for one node of the shown texture.
    void syncInstanceNode(const QString& nodeId);
    // "Clean Up" on a @texture node (one undo step).
    void cleanUpInstance(const QString& nodeId);
    // The textures the shown one was opened through, ending with it. Hidden
    // with fewer than two.
    void setBreadcrumb(const QStringList& names);
    // Adds a @texture node using `shader` at `scenePos` (one undo step).
    // `isNew`: the shader texture is new and goes into the document with it.
    void addShaderNode(const TextureProjectPtr& shader, bool isNew,
                       const QPointF& scenePos);
    // "Custom Shader": a new shader texture from the filter template and a
    // node using it.
    void addCustomShader(const QPointF& scenePos,
                         const QString& templateId = QStringLiteral("filter"));
    // Convert to Custom Shader (spec §B3.5): the library node becomes a
    // @texture node using a new shader texture holding its code. One undo
    // step. Does nothing for nodes that can't be converted.
    void convertToCustomShader(const QString& nodeId);
    // Duplicate as new shader (spec §B4.1): copies the node's shader into a
    // new shader texture and points only this node at it.
    void duplicateAsNewShader(const QString& nodeId);
    // Create Texture from Selection (spec §A8): the selected nodes move into
    // a new graph texture, used here by one node in their place. One undo
    // step.
    void createTextureFromSelection();
    // The ids of the selected nodes.
    QStringList selectedNodeIds() const;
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
    // The badge shows an error: a missing texture, a failed compile, an
    // instance that can't render.
    bool nodeError(const TextureNodePtr& node, bool shaderError) const;
    // Texture nodes and Graph Input are library v4 (0.5.0). False for an
    // older texture; with `where`, also says why there.
    bool textureNodesAllowed(const QPointF* where = nullptr) const;
    // The graph texture a @texture node uses, or null.
    TextureProjectPtr usedGraphOf(const TextureNodePtr& node) const;
    QLabel* breadcrumb = nullptr;
    QAction* breadcrumbAction = nullptr;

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
    // From a node's context menu: "Edit Code", "Texture Channel",
    // "Save Image..." and "Copy Image".
    void editShaderRequested(const TextureNodePtr& node);
    void textureChannelRequested(TextureChannel channel, const TextureNodePtr& node);
    void saveImageRequested(const TextureNodePtr& node);
    void copyImageRequested(const TextureNodePtr& node);
    // Double-click or "Open Texture" on a graph texture used as node
    // `nodeId` of the shown texture.
    void openTextureRequested(const TextureProjectPtr& texture, const QString& nodeId);
    // A breadcrumb entry was clicked (its index in setBreadcrumb's list).
    void breadcrumbClicked(int index);
    // "Clean Up" (or its undo) changed a node's ports and values.
    void instanceCleanedUp(const QString& nodeId);
};