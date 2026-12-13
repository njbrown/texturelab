#pragma once

#include "../props.h"
#include "noderenderer.h"
#include <QList>
#include <QMutex>
#include <QObject>
#include <QOpenGLFunctions>
#include <QQueue>
#include <QWaitCondition>
#include <QSharedPointer>
#include <atomic>
#include <memory>

class QOffscreenSurface;
class QOpenGLContext;
class QOpenGLFunctions_3_2_Core;
class QOpenGLVertexArrayObject;
class QOpenGLBuffer;
class QOpenGLShader;
class QOpenGLShaderProgram;
class QOpenGLFramebufferObject;

struct RenderNodeInput {
    QString nodeId;
    QString inputName;
    GLuint textureId;
};

struct RenderProp {
    QString propName;
    PropType::Value propType;
    QVariant value;
    GLuint textureId; // For ImageProp: pre-uploaded texture ID
};

struct RenderCommand {
    QString nodeId;

    // The first output's texture, and every output's, in port order.
    GLuint textureId;
    QStringList outputNames;
    QList<GLuint> outputTextureIds;
    GLuint shaderId;
    bool shaderLinked;

    GLuint fboId;

    int textureWidth;
    int textureHeight;
    float randomSeed;

    // Every input the node declares, connected or not. Uniform state lives on
    // the shader program, so an input left over from a previous render still
    // has its sampler and <name>_connected flag set: all declared inputs have
    // to be cleared each render, not just the connected ones.
    QStringList inputNames;

    // only the inputs that currently have a connection
    QList<RenderNodeInput> inputs;

    // props
    QList<RenderProp> props;

    // Custom rendering support (null = standard single-pass)
    std::shared_ptr<NodeTextureRenderer> renderer;
    std::shared_ptr<NodeRenderData> renderData;
};

class RenderWorker : public QObject {
    Q_OBJECT

    QOffscreenSurface* surface;
    QOpenGLContext* ctx;
    QOpenGLFunctions_3_2_Core* gl;
    QOpenGLVertexArrayObject* vao;
    QOpenGLBuffer* vbo;
    QOpenGLShader* vshader;
    QOpenGLShader* fshader;
    QOpenGLFramebufferObject* fbo;

    // use custom dbo that gets shared across render textures
    GLuint fboId;

    RenderResourceCache resourceCache;

    QMutex mutex;
    // Signalled when the queue gets work or the worker is killed, so run()
    // sleeps instead of spinning a core while idle.
    QWaitCondition queueChanged;
    std::atomic<bool> running;
    // Batches waiting, each rendered in one go (spec §A6.2): one
    // make-current and one fence for all its nodes.
    QQueue<QList<RenderCommand>> renderQueue;

    // Frees every GL object setup() created, then the context. Must run on
    // the thread that owns the context (the worker thread, at the end of
    // run(); or the GUI thread in RENDER_IN_MAIN_THREAD builds).
    void cleanup();

    void renderSinglePass(const RenderCommand& command);
    // Fences the commands issued so far, flushes and releases the context.
    GLsync fenceAndRelease();
    // Renders a batch in order (a node may read one rendered before it in
    // the same batch) and emits batchRendered.
    void processBatch(const QList<RenderCommand>& batch);

public:
    RenderWorker();
    ~RenderWorker();

    // Queues a batch of nodes to render, in order.
    void submitBatch(const QList<RenderCommand>& batch);
    void run();
    void kill();
    void processRenderCommand(const RenderCommand& command);
    void renderNextInQueue();

    // Must be called from main thread before run() - Windows requires surface creation on GUI thread
    void initSurface();
    QOpenGLContext* context() const { return ctx; }
    void setup();

private:
signals:
    // `fence` is the GLsync (as an integer, so it can cross threads in a
    // queued signal) marking the end of the batch's commands. The receiver
    // owns it.
    void batchRendered(quintptr fence);
};