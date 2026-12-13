#pragma once

#include <QPointer>

#include <QGraphicsItem>
#include <QGraphicsView>
#include <QMainWindow>
#include <QToolBar>
#include <QWidget>
#include <QOpenGLShaderProgram>
#include <QOpenGLBuffer>
#include <QOpenGLVertexArrayObject>

class QWidget;
class QWheelEvent;
class QKeyEvent;
class QMouseEvent;
class QPainter;
class QWheelEvent;
class QShowEvent;
class QGraphicsScene;
class QStyleOptionGraphicsItem;
class TextureRenderer;

class TextureProject;
class TextureNode;
typedef QSharedPointer<TextureProject> TextureProjectPtr;
typedef QSharedPointer<TextureNode> TextureNodePtr;
class View2DGraph;

class NodePreviewGraphicsItem;

class View2DWidget : public QMainWindow {
    Q_OBJECT

    TextureNodePtr node;
    QToolBar* toolbar;
    bool showTiled = false;
    // non-owning; null while MainWindow swaps renderers
    TextureRenderer* renderer = nullptr;
    // Other renderers whose nodes can be shown (the shader preview's).
    QList<QPointer<TextureRenderer>> followed;
    // The renderer holding the selected node's texture, if any.
    TextureRenderer* rendererForNode() const;
    // Shows the selected node's current texture.
    void refreshTexture();

public:
    View2DWidget();

    void setSelectedNode(const TextureNodePtr& node);
    void clearSelection();
    TextureNodePtr selectedNode() const { return node; }

    void setTextureRenderer(TextureRenderer* renderer);
    // Also refresh on another renderer's renders (the shader preview's).
    void followRenderer(TextureRenderer* renderer);

    void reRenderNode();

    View2DGraph* graph = nullptr;

    virtual ~View2DWidget();

private:
    void showToast(const QString& message, int duration = 2000);

public slots:
    void saveTextureAsImage();
    void toggleTileView();
    void recenterView();
    void copyTextureToClipboard();
};

class View2DGraph : public QGraphicsView {
    Q_OBJECT

    TextureNodePtr node;
    QGraphicsScene* _scene;

public:
    View2DGraph(QWidget* parent);

    void scaleUp();
    void scaleDown();

    void setSelectedNode(const TextureNodePtr& node);
    // The texture the preview shows (0 for none yet).
    void setPreviewTexture(GLuint texture);
    void updatePreview();
    void clearSelection();

    NodePreviewGraphicsItem* preview = nullptr;

protected:
    // view manipulation
    void wheelEvent(QWheelEvent* event) override;
    // void keyPressEvent(QKeyEvent* event) override;
    // void keyReleaseEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

    void drawBackground(QPainter* painter, const QRectF& r) override;

private:
    QPointF _clickPos;
};

class NodePreviewGraphicsItem : public QGraphicsItem {
    TextureNodePtr node;
    // The node's output texture, from its renderer.
    GLuint texture = 0;
    bool tiled = false;
    
    // Modern OpenGL resources
    QOpenGLShaderProgram* shaderProgram = nullptr;
    QOpenGLBuffer* vbo = nullptr;
    QOpenGLVertexArrayObject* vao = nullptr;
    bool glInitialized = false;

public:
    NodePreviewGraphicsItem();
    ~NodePreviewGraphicsItem();
    void setNode(const TextureNodePtr& node);
    void setTexture(GLuint texture) { this->texture = texture; }
    void clearNode();
    void setTiled(bool tiled);
    QRectF boundingRect() const override;

protected:
    void paint(QPainter* painter, QStyleOptionGraphicsItem const* option,
               QWidget* widget = 0) override;

private:
    void initializeGL();
    void cleanupGL();
};