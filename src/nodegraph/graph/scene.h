#pragma once

#include <QGraphicsObject>
#include <QGraphicsPathItem>
#include <QGraphicsScene>
#include <QList>
#include <QMap>
#include <QOpenGLBuffer>
#include <QOpenGLContext>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QPixmap>
#include <QRectF>
#include <QSharedPointer>
#include <QVector>

class QGraphicsTextItem;
class QPainterPath;

namespace nodegraph {

class Node;
class Port;
class Connection;
class Scene;
class Frame;
class Comment;

typedef QSharedPointer<Node> NodePtr;
typedef QSharedPointer<Connection> ConnectionPtr;
typedef QSharedPointer<Port> PortPtr;
typedef QSharedPointer<Scene> ScenePtr;
typedef QSharedPointer<Frame> FramePtr;
typedef QSharedPointer<Comment> CommentPtr;

enum class SceneItemType : int {
    Node = 1,
    Port = 2,
    Connection = 3,
    Comment = 4,
    Frame = 5
};

class Scene : public QGraphicsScene, public QEnableSharedFromThis<Scene> {
public:
    QMap<QString, NodePtr> nodes;
    QMap<QString, FramePtr> frames;
    QMap<QString, CommentPtr> comments;
    QString id;

    Scene();
    static ScenePtr create();

    void addNode(NodePtr node);
    NodePtr getNodeById(QString id);

    void addFrame(FramePtr frame);
    FramePtr getFrameById(QString id);
    void removeFrame(FramePtr frame);

    void addComment(CommentPtr comment);
    CommentPtr getCommentById(QString id);
    void removeComment(CommentPtr comment);

    ConnectionPtr connectNodes(NodePtr leftNode, QString leftOutputName,
                               NodePtr rightNode, QString rightInputName);

    // this removes the node and associating connections
    // and node from scene
    void removeNode(NodePtr node);

    // removes connection and item from scene
    void removeConnection(ConnectionPtr con);

    ~Scene();
};

// A port as a node wants it: matched by `name` (what connections
// use), shown as `label`. A missing port is one kept only because a
// connection still uses it.
struct PortSpec {
    QString name;
    QString label;
    bool missing = false;
};

class Node : public QGraphicsObject, public QEnableSharedFromThis<Node> {
    QString _id;
    QString badge;
    bool badgeError = false;
    void layoutPorts(QVector<PortPtr>& ports, int x);

    static constexpr int NODE_WIDTH = 100;
    static constexpr int NODE_HEIGHT = 100;

    int width;
    int height;
    GLuint texId = 0;

    QGraphicsTextItem* text;
    QGraphicsTextItem* channelText;
    QString name;
    QString channel;

    QPixmap thumbnail;

    bool isHovered;
    bool showingSocketNames;
    // bool isSelected;

    QColor defaultBorderColor;
    QColor highlightBorderColor;
    QColor selectedBorderColor;

    // Modern OpenGL resources
    static QOpenGLShaderProgram* shaderProgram;
    static QOpenGLBuffer* vbo;
    static QOpenGLVertexArrayObject* vao;
    static bool glInitialized;
    static void initializeGL();
    static void cleanupGL();

public:
    QVector<PortPtr> inPorts;
    QVector<PortPtr> outPorts;
    explicit Node();
    static NodePtr create();

    const QString id() const { return _id; }
    void setId(const QString& id) { _id = id; }

    void setTextureId(GLuint id) { texId = id; }

    const QVector<PortPtr> getInPorts() const;
    const QVector<PortPtr> getOutPorts() const;

    void setName(QString name);
    void setChannel(QString ch);
    void setCenter(float x, float y);
    QPointF getCenter() const;
    void setThumbnail(const QPixmap& pixmap);

    void setShowSocketNames(bool show);

    void addInPort(QString name, const QString& label = QString());
    void addOutPort(QString name);
    // Makes the input ports match `ports`, in that order: existing ports
    // (by name) keep their connections, new ones are added, and ones not
    // listed are removed along with their connections.
    void setInPorts(const QList<PortSpec>& ports);
    // The same for output ports: kept by name, new ones added, the rest
    // removed with their connections.
    void setOutPorts(const QList<PortSpec>& ports);
    // A small tag in the title bar ("</>" for shader nodes); `error` draws
    // it in red.
    void setBadge(const QString& text, bool error = false);

    PortPtr getPortById(QString id);

    PortPtr getInPortByName(QString name);
    PortPtr getOutPortByName(QString name);

    QRectF boundingRect() const override;

    bool hovered() const { return isHovered; };

    virtual int type() const override { return (int)SceneItemType::Node; }
    virtual ~Node();

protected:
    void paint(QPainter* painter, QStyleOptionGraphicsItem const* option,
               QWidget* widget = 0) override;

    // void
    // mousePressEvent(QGraphicsSceneMouseEvent *event) override;

    // void
    // mouseMoveEvent(QGraphicsSceneMouseEvent *event) override;

    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;

    void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override;

    void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;

    // void
    // hoverMoveEvent(QGraphicsSceneHoverEvent *) override;

    // void
    // mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event) override;

    // signals:
    //     void selected(const NodePtr& node);
};

enum class PortType : int { Invalid = 0, In = 1, Out = 2 };

class Port : public QGraphicsObject, public QEnableSharedFromThis<Port> {
    QGraphicsTextItem* text;
    int _radius;
    QString _id;

public:
    // The node the port is on. Weak: the node owns its ports (inPorts,
    // outPorts), so a strong pointer back would keep both alive forever.
    // Null once the node is gone.
    QWeakPointer<Node> node;
    QVector<ConnectionPtr> connections;

    PortType portType;
    QString name;
    // What the node shows next to the port; the name when empty.
    QString label;
    bool missing = false;
    QString displayName() const { return label.isEmpty() ? name : label; }

    QString id() const;
    void setId(const QString& id) { _id = id; }

    int radius() const { return _radius; }

    void addConnection(ConnectionPtr con) { connections.append(con); }

    void removeConnection(ConnectionPtr con);

    Port(QGraphicsObject* parent);

    QRectF boundingRect() const override;

    QRectF actualRect() const;

    void setCenter(float x, float y);

    QVariant itemChange(GraphicsItemChange change, const QVariant& value);

    virtual int type() const override { return (int)SceneItemType::Port; }
    virtual ~Port();

protected:
    void paint(QPainter* painter, QStyleOptionGraphicsItem const* option,
               QWidget* widget = 0) override;
};

enum class ConnectionState { Dragging, Complete };

class Connection : public QGraphicsPathItem,
                   public QEnableSharedFromThis<Connection> {
    friend class Scene;

    QString _id;

public:
    ConnectionState connectState;

    PortPtr startPort;
    PortPtr endPort;

    QPointF pos1;
    QPointF pos2;

    double lineThickness = 4.0;

    virtual int type() const override { return (int)SceneItemType::Connection; }

public:
    explicit Connection();

    const QString id() const { return _id; }
    void setId(const QString& id) { _id = id; }

    void updatePositions();

    void updatePosFromPorts();
    void updatePathFromPositions();

    // Value member (was a raw QPainterPath* that leaked on every
    // updatePathFromPositions() call and was read uninitialized before the
    // first update).
    QPainterPath p;

    // virtual int type() const override;
    void paint(QPainter* painter, const QStyleOptionGraphicsItem* option,
               QWidget* widget) override;

    virtual ~Connection();
};

} // namespace nodegraph