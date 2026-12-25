#pragma once

#include "graph/scene.h"
#include <QPointer>
#include <QSharedPointer>
#include <QtCore/QPointF>
#include <QtCore/QRectF>
#include <QtCore/QSizeF>
#include <QtWidgets/QGraphicsView>

class QWidget;
class QWheelEvent;
class QKeyEvent;
class QMouseEvent;
class QPainter;
class QWheelEvent;
class QShowEvent;

namespace nodegraph {
class Scene;
class Node;
class Connection;
typedef QSharedPointer<Scene> ScenePtr;
typedef QSharedPointer<Node> NodePtr;
typedef QSharedPointer<Connection> ConnectionPtr;
class Port;

// Geometry of every movable item, captured around a mouse gesture so a node
// drag, frame move/resize or comment move is recorded as one undo step.
struct LayoutSnapshot {
    QMap<QString, QPointF> nodes;      // node centers
    QMap<QString, QPointF> frames;     // frame pos()
    QMap<QString, QSizeF> frameSizes;  // frame rect size
    QMap<QString, QPointF> comments;   // comment pos()

    bool isEmpty() const
    {
        return nodes.isEmpty() && frames.isEmpty() && frameSizes.isEmpty() &&
               comments.isEmpty();
    }
};

struct MouseButtonStates {
    bool left;
    bool middle;
    bool right;

    MouseButtonStates();

    // reset all to false
    void reset();
};

/*
This class draws a lot of inspiration from NodeGraphQt
https://github.com/jchanvfx/NodeGraphQt/blob/master/NodeGraphQt/widgets/viewer.py
*/
class NodeGraph : public QGraphicsView {
    Q_OBJECT
public:
    NodeGraph(QWidget* parent = nullptr);

    ScenePtr scene() const { return _scene; }
    void setNodeGraphScene(const ScenePtr& scene);

    // Asks for the selected nodes/frames/comments to be deleted (emits
    // deleteRequested; GraphWidget pushes the undo command).
    void deleteSelection();

    void scaleUp();

    void scaleDown();

    // Centres the view on the whole graph at 100%. A graph too big for the
    // view is zoomed out until all of it shows.
    void showAll();

    virtual ~NodeGraph();

protected:
    void wheelEvent(QWheelEvent* event) override;

    void keyPressEvent(QKeyEvent* event) override;

    void keyReleaseEvent(QKeyEvent* event) override;

    void mousePressEvent(QMouseEvent* event) override;

    void mouseMoveEvent(QMouseEvent* event) override;

    void mouseReleaseEvent(QMouseEvent* event) override;

    void mouseDoubleClickEvent(QMouseEvent* event) override;

    void contextMenuEvent(QContextMenuEvent* event) override;

    void drawBackground(QPainter* painter, const QRectF& r) override;

    void showEvent(QShowEvent* event) override;

    void resizeEvent(QResizeEvent* event) override;

    void paintEvent(QPaintEvent* event) override;

    bool eventFilter(QObject* o, QEvent* e) override;

    // events coming from the scene
    // void sceneKeyPressEvent(QKeyEvent *event);

    // void sceneKeyReleaseEvent(QKeyEvent *event);

    // NOTE: these functions return true if they swallow the event
    // this is because they're implemented using eventFilters and
    // that's how eventFilters work in qt
    bool sceneMousePressEvent(QGraphicsSceneMouseEvent* event);

    bool sceneMouseMoveEvent(QGraphicsSceneMouseEvent* event);

    bool sceneMouseReleaseEvent(QGraphicsSceneMouseEvent* event);

    // allow drag and drop
    // https://stackoverflow.com/a/7210404
    // must ignore the events in nodegraph so they
    // propagate to the parent widget
    void dragEnterEvent(QDragEnterEvent* evt);
    void dragMoveEvent(QDragMoveEvent* event);
    void dropEvent(QDropEvent* event);

    const Port* getPortAtScenePos(float x, float y) const;
    const Node* getNodeAtScenePos(float x, float y) const;
    void handleSelectionChange();

private:
    static constexpr float SOCKET_LABEL_RADIUS = 150.0f;

    QPointF _clickPos;
    ScenePtr _scene;
    // showAll() was asked for and the view hasn't been painted since: a view
    // that is still being laid out fits again at each size it is given.
    bool _showAllPending = false;
    void fitAll();
    MouseButtonStates mbStates;
    ConnectionPtr activeCon;

    QList<NodePtr> nodes;
    QList<ConnectionPtr> cons;
    // Guarded: a node can be deleted mid-drag.
    QList<QPointer<Node>> _nodesWithSocketNamesShown;

    // Position tracking for move commands
    bool _trackingMove = false;
    LayoutSnapshot _preDragLayout;
    LayoutSnapshot captureLayout() const;

signals:
    void connectionAdded(ConnectionPtr con);
    void connectionRemoved(ConnectionPtr con);
    void nodeAdded(NodePtr node);
    void nodeRemoved(NodePtr node);

    // Emitted instead of directly deleting; GraphWidget pushes the undo command
    void deleteRequested(QList<NodePtr> nodes,
                         QList<FramePtr> frames,
                         QList<CommentPtr> comments);

    // Emitted on mouse-release when any node, frame or comment moved (or a
    // frame was resized). Both snapshots hold only the items that changed.
    void layoutChanged(nodegraph::LayoutSnapshot before,
                       nodegraph::LayoutSnapshot after);

    // null nodeptr means no active node selected
    void nodeSelectionChanged(const NodePtr& node);
    void nodeDoubleClicked(const NodePtr& node);
    // Right-click on a node (selected first), at `globalPos`.
    void nodeContextMenuRequested(const NodePtr& node, const QPoint& globalPos);
    // Right-click on empty space (or a frame or comment).
    void backgroundContextMenuRequested(const QPoint& globalPos);

    // null ptr means no active frame/comment selected
    void frameSelectionChanged(const FramePtr& frame);
    void commentSelectionChanged(const CommentPtr& comment);

    void itemsDeleted(QList<NodePtr> nodes, QList<ConnectionPtr> cons);
};
} // namespace nodegraph