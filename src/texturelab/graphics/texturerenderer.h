#pragma once

#include <QOpenGLContext>
#include <QPixmap>
#include <QSharedPointer>
#include <QThread>
#include <QHash>
#include <QList>

#include "../systeminfo.h"

#include <cstdint>

class QOffscreenSurface;
class QOpenGLContext;
class QOpenGLFunctions_3_2_Core;
class QOpenGLVertexArrayObject;
class QOpenGLBuffer;
class QOpenGLShader;
class QOpenGLShaderProgram;
class QOpenGLFramebufferObject;

class RenderWorker;
class TextureProject;
typedef QSharedPointer<TextureProject> TextureProjectPtr;
class TextureNode;
typedef QSharedPointer<TextureNode> TextureNodePtr;
struct ShaderProblem;

struct NodeInput {
    TextureNodePtr node;
    QString name;
};

// https://stackoverflow.com/questions/31323749/easiest-way-for-offscreen-rendering-with-qopenglwidget
class TextureRenderer : public QObject {
    Q_OBJECT

    QOpenGLFunctions_3_2_Core* gl;
    QOpenGLVertexArrayObject* vao;
    QOpenGLBuffer* vbo;
    QOpenGLShader* vshader;
    QOpenGLShader* fshader;
    QOpenGLFramebufferObject* fbo;

    QThread* renderThread;
    RenderWorker* renderWorker;

    // True from the moment a RenderCommand is handed to the worker until its
    // nodeRendered() callback fires. GUI-thread only. While true, node
    // textures/FBOs must not be resized/recreated: their GLuints may be
    // captured as inputs in the in-flight command.
    bool renderInFlight = false;

    // The node that in-flight command renders. It's marked clean when queued
    // (to avoid double-queuing), so progress must not count it as done yet.
    QString inFlightNodeId;

    // The last resolution every node was successfully allocated at. A failed
    // resize (4K on a small-VRAM GPU is the case that prompted this) rolls the
    // project back to it instead of aborting the process.
    int lastGoodResolution = 0;

    // Every node this renderer has allocated a texture or shader for. Nodes
    // removed from the project are freed by update(); the rest when the
    // renderer is destroyed (project switch). Without this, each open leaked
    // every node's FBO — RGBA32F at 2K is 64 MB a node.
    QList<TextureNodePtr> allocatedNodes;

    // Frees `node`'s texture and shader (through the retire list). Context
    // must be current.
    void freeNodeResources(const TextureNodePtr& node);

    // GL objects replaced or freed while a render was in flight. The queued
    // command holds them by GLuint (shader program, input textures, the
    // output FBO), so deleting them then would let the worker use a dead or
    // recycled name. They're deleted once the command completes.
    QList<QOpenGLShaderProgram*> retiredPrograms;
    QList<QOpenGLFramebufferObject*> retiredTextures;
    // Deletes now if nothing is in flight, else defers. Context must be
    // current.
    void retire(QOpenGLShaderProgram* program);
    void retire(QOpenGLFramebufferObject* texture);
    // Deletes everything deferred. Context current, nothing in flight.
    void drainRetired();
    // Frees nodes that have left the project. Only safe with nothing in
    // flight: the in-flight command may hold their textures as inputs.
    void freeRemovedNodes();

    // One program per shader texture, shared by every node using it (spec
    // §B3.3). `program` is the last one that compiled: a failed compile
    // keeps it, so the nodes keep rendering while the code is being typed.
    struct ShaderProgram {
        quint64 revision = 0;
        QOpenGLShaderProgram* program = nullptr;
        bool ok = false;
        QList<ShaderProblem> problems;
    };
    QHash<QString, ShaderProgram> shaderPrograms; // by shader texture id
    // Magenta and black: a shader node with nothing that ever compiled.
    QOpenGLShaderProgram* checkerProgram = nullptr;
    QOpenGLShaderProgram* errorProgram();
    // The program a @texture node renders with right now. Compiles first if
    // its shader changed.
    QOpenGLShaderProgram* instanceProgram(const TextureNodePtr& node);
    // Links a full fragment source with the standard vertex shader. Null
    // and the driver's log in `log` when it fails. Context must be current.
    QOpenGLShaderProgram* linkProgram(const QString& fragmentSource, QString* log);

    // Set when allocation failed and there was nowhere to fall back to (the
    // smallest size, or a node added at the current size with VRAM already
    // full). update() stops retrying until the resolution changes or a node is
    // removed; retrying on every update() leaked and spammed Sentry.
    int failedAtResolution = 0;
    int failedAtNodeCount = 0;

public:
    TextureRenderer();
    ~TextureRenderer();
    void setup();
    // The texture to render. Switching keeps every other texture's node
    // textures (those in setTextures), so switching back shows them at once
    // and only re-renders what changed.
    void setProject(TextureProjectPtr project);
    // Every texture of the open document. Nodes in none of them (and not in
    // the active project) are freed on the next update().
    void setTextures(const QList<TextureProjectPtr>& textures);
    void update();
    void updateOld();

    // Every node rendered with its current inputs and props, and nothing in
    // flight: what's in the textures is what the graph describes.
    bool isRenderComplete() const;
    // The GPU was reset (graphicsReset() was emitted): nothing renders
    // anymore, but nothing crashes either.
    bool isGraphicsLost() const { return graphicsLost; }
    void testRendering();

    // False when the node's texture could not be allocated.
    bool initializeNodeGraphicsResources(const TextureNodePtr& node);
    // False when the FBO could not be allocated — almost always the GPU being
    // out of memory for a w*h*16-byte RGBA32F target per node.
    bool createNodeTexture(const TextureNodePtr& node);
    void renderNode(const TextureNodePtr& node);

    // Free/total VRAM as the driver reports it, queried on this renderer's own
    // context. Callers on the GUI thread generally have no context current, and
    // SystemInfo::queryGpuMemory() needs one — going through here rather than
    // relying on whichever context a widget happened to leave bound.
    SystemInfo::GpuMemory queryGpuMemory();

    // Replaces the node's shader program with a fresh build of its current
    // source (shader textures recompile through this, spec M4). The old
    // program is retired, not deleted, if a render may still be using it.
    void rebuildNodeShader(const TextureNodePtr& node);

    // Compiles a shader texture if its code or interface changed since the
    // last compile, and emits shaderCompiled. Validation (glslang, as
    // WebGL2 GLSL ES 3.00 and GLSL 1.50) comes first; the driver only sees
    // code that passed.
    void compileShader(const TextureProjectPtr& shader);
    // The last compile's outcome (true before the first one).
    bool shaderCompiledOk(const QString& textureId) const;
    QList<ShaderProblem> shaderProblems(const QString& textureId) const;

    // How many GL objects are waiting on the in-flight render (tests).
    int retiredCount() const
    {
        return int(retiredPrograms.size() + retiredTextures.size());
    }
    bool isRenderInFlight() const { return renderInFlight; }

    // Reads a node's current texture back as 8-bit RGBA, top row first.
    // Makes the renderer's context current (restoring the caller's), so it's
    // safe from any GUI-thread code. Null image if the node has no texture.
    QImage readNodeImage(const TextureNodePtr& node);
    // The node's texture exactly as it is: RGBA32F, bottom row first. Empty
    // if the node has no texture.
    QByteArray readNodePixels(const TextureNodePtr& node);
    // Ids of the active texture's nodes still waiting to render.
    QStringList unfinishedNodes() const;

    // Bytes of VRAM one node's texture needs at the given square resolution.
    // RGBA32F: 4 channels x 4 bytes.
    static int64_t estimatedNodeTextureBytes(int resolution)
    {
        return (int64_t)resolution * resolution * 16;
    }

    TextureProjectPtr project;
    QList<TextureProjectPtr> textures;
    QOffscreenSurface* surface;
    QOpenGLContext* ctx;
    // glGetGraphicsResetStatus, when the driver has GL_ARB_robustness.
    GLenum(QOPENGLF_APIENTRYP resetStatus)() = nullptr;
    bool graphicsLost = false;
    bool checkGraphicsReset(const QString& nodeId);

private:
    // Retreat to lastGoodResolution after a failed allocation batch — or, when
    // nothing has fitted yet (a large file just opened), halve until it fits —
    // re-allocate there, and emit resolutionChangeFailed().
    void rollBackResolution(int requested);

    void initRenderWorker();
    void nodeRendered(const QString& nodeId, GLuint texId, quintptr fence);
    void queueNextNodeToRender();

    QVector<NodeInput> getNodeInputs(const TextureNodePtr& node);
    TextureNodePtr getNextUpdatableNode() const;
    QOpenGLShaderProgram* buildShaderForNode(const TextureNodePtr& node);

signals:
    // A shader texture was compiled. On failure the nodes using it keep
    // their last good program (or the error checker).
    void shaderCompiled(const QString& textureId, bool ok,
                        const QList<ShaderProblem>& problems);
    void thumbnailGenerated(const QString& nodeId, GLuint texId,
                            const QPixmap& pixmap);
    void renderProgress(int clean, int total);
    // The context was lost to a GPU reset (spec §B6) after rendering
    // `nodeId`, the prime suspect. Rendering stops; the views keep what
    // they last showed.
    void graphicsReset(const QString& nodeId);

    // The project could not be allocated at `requested`; it has been rolled
    // back to `fallback` and is rendering normally again. GraphWidget uses this
    // to tell the user and put the resolution picker back. `onLoad` is true
    // when no size had fitted yet, i.e. the project was opened too large.
    void resolutionChangeFailed(int requested, int fallback, bool onLoad);
};

// note: there's no specified fbo limit
// https://stackoverflow.com/a/41164761
class NodeTexture {
public:
    // texture id
    int width;
    int height;

    QPixmap thumbnail;
};