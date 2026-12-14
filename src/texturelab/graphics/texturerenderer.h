#pragma once

#include <QOpenGLContext>
#include <QPixmap>
#include <QSharedPointer>
#include <QThread>
#include <QHash>
#include <QList>
#include <QSet>

#include "../systeminfo.h"
#include "rendergraph.h"

#include <cstdint>
#include <optional>

#include "renderworker.h"

struct ContextScope;

class QOffscreenSurface;
class QOpenGLContext;
class QOpenGLFunctions_3_2_Core;
class QOpenGLVertexArrayObject;
class QOpenGLBuffer;
class QOpenGLShader;
class QOpenGLShaderProgram;
class QOpenGLFramebufferObject;
class QOpenGLTexture;
class ImageProp;

class RenderWorker;
class TextureProject;
typedef QSharedPointer<TextureProject> TextureProjectPtr;
class TextureNode;
typedef QSharedPointer<TextureNode> TextureNodePtr;
struct ShaderProblem;

// https://stackoverflow.com/questions/31323749/easiest-way-for-offscreen-rendering-with-qopenglwidget
class TextureRenderer : public QObject {
    Q_OBJECT

    QOpenGLFunctions_3_2_Core* gl;

    QThread* renderThread;
    RenderWorker* renderWorker;

    // True from the moment a batch is handed to the worker until its
    // batchRendered() callback fires. GUI-thread only. While true, node
    // textures/FBOs must not be resized/recreated: their GLuints may be
    // captured as inputs in the in-flight batch.
    bool renderInFlight = false;

    // The nodes of the in-flight batch, in render order. They count as
    // rendered from the moment they're queued (to avoid double-queuing), so
    // progress must not count them as done yet.
    struct InFlightNode {
        QString id;
        GLuint texture = 0;
        const TextureNode* node = nullptr;
        // The texture it belongs to: the active one, or a background one.
        TextureProjectPtr owner;
    };
    QList<InFlightNode> inFlight;

    // The last resolution every node was successfully allocated at. A failed
    // resize (4K on a small-VRAM GPU is the case that prompted this) rolls the
    // project back to it instead of aborting the process.
    int lastGoodResolution = 0;

    // Render state of every texture this renderer has rendered, by project.
    // A texture's graph goes when it leaves the document (setTextures); a
    // node's entry when the node leaves its texture.
    QHash<const TextureProject*, RenderGraph> graphs;
    RenderGraph& graphFor(const TextureProjectPtr& project);
    // The render node of `node`, if it's bound to that object (a node
    // recreated by undo isn't until the next update()).
    RenderNode* renderNodeFor(const TextureNodePtr& node);
    const RenderNode* renderNodeFor(const TextureNodePtr& node) const;
    // Points `rn` at `node` (same id): a new object renders again.
    static void bind(RenderNode& rn, const TextureNodePtr& node);

    // Frees a render node's textures and its program reference (through
    // the retire lists). Context must be current.
    void freeRenderNode(RenderNode& rn);

    // GL objects replaced or freed while a render was in flight. The queued
    // batch holds them by GLuint (shader program, input textures, the output
    // FBO, image textures), so deleting them then would let the worker use a
    // dead or recycled name. They're deleted once the batch completes.
    QList<QOpenGLShaderProgram*> retiredPrograms;
    QList<QOpenGLFramebufferObject*> retiredTextures;
    QList<QOpenGLTexture*> retiredImages;
    // Deletes now if nothing is in flight, else defers. Context must be
    // current.
    void retire(QOpenGLShaderProgram* program);
    void retire(QOpenGLFramebufferObject* texture);
    void retire(QOpenGLTexture* image);
    // Deletes everything deferred. Context current, nothing in flight.
    void drainRetired();
    // Frees render state of nodes and textures that have left the document,
    // and rebinds nodes recreated with the same id. Only safe with nothing in
    // flight: the in-flight batch may hold their textures as inputs.
    void freeRemovedNodes();

    // Built-in node programs, shared by every node with the same generated
    // source (spec §A6.2): keyed by library version, type name and a hash of
    // the full fragment source. Freed when the last node using one goes.
    struct CachedProgram {
        QOpenGLShaderProgram* program = nullptr;
        int refs = 0;
    };
    QHash<QByteArray, CachedProgram> programCache;
    // Points `rn` at the cached program for `node`'s current source,
    // building it on first use. Context must be current.
    void acquireProgram(RenderNode& rn, const TextureNodePtr& node,
                        const TextureProjectPtr& project);
    void releaseProgram(RenderNode& rn);
    QString fragmentSourceFor(const TextureNodePtr& node) const;
    // Compiles and links a node program. Context must be current.
    QOpenGLShaderProgram* buildProgram(const QString& fragmentSource);
    // Every render bumps this; a node's generation is the value at its
    // last render, so downstream nodes see a re-rendered input.
    quint64 generationCounter = 0;

    // Image prop textures, by asset id (the GPU side of the AssetStore, spec
    // §A7.6): an image used by many nodes is uploaded once. Freed when no
    // node of the document uses it anymore.
    QHash<QString, QOpenGLTexture*> imageTextures;
    // The texture for an image prop, uploaded on first use. 0 for none.
    // `uploaded` is set when this call uploaded it. Context must be current.
    GLuint imageTexture(ImageProp* prop, bool* uploaded);
    void freeUnusedImages();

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

    // --- graph textures used as nodes (spec §A6.2) ---
    // A graph instance renders in one batch: a copy of the used texture,
    // with the instance's values in its exposed variables, flattened (with
    // every texture it uses in turn) into commands whose inner textures are
    // transient. Only the instance's outputs persist.
    struct FlatSource {
        int item = -1;   // an item of the flattening, or
        GLuint external = 0; // a texture from outside it (an input)
        QString port;
        bool isValid() const { return item >= 0 || external != 0; }
    };
    struct FlatItem {
        TextureNodePtr node;
        TextureProjectPtr owner;
        InstanceExpansion* expansion = nullptr;
        QList<QPair<QString, FlatSource>> inputs; // port, source
        QStringList ports;
        QMap<QString, GLuint> fixedTargets; // port -> texture it renders into
    };
    struct Flattening {
        QList<FlatItem> items;
        int limit = 0;
        bool tooBig = false;
        QString error;
    };
    // The most nodes a texture may expand into (spec §A6.3).
    static constexpr int kMaxExpandedNodes = 5000;
    // The used texture's signature: what its render depends on, through
    // the textures it uses. Empty for a missing one.
    QByteArray textureSignature(const TextureProjectPtr& texture, int depth = 0) const;
    // The graph texture an instance node renders, or null.
    TextureProjectPtr usedGraph(const TextureNodePtr& node) const;
    // Brings `exp` up to date for `node` (in `owner`): re-copies the used
    // texture when it changed, and writes the node's values into the copy.
    bool syncExpansion(InstanceExpansion& exp, const TextureNodePtr& node,
                       const TextureProjectPtr& owner);
    // Flattens `exp`'s copy into `flat`, given what feeds its graph inputs.
    // Returns where each of its output nodes' results end up.
    QHash<QString, FlatSource> flatten(Flattening& flat, InstanceExpansion& exp,
                                       const QHash<QString, FlatSource>& inputs, int depth);
    void releaseExpansion(InstanceExpansion& exp);
    // How many nodes rendering `node` takes (with nested instances).
    int expandedCount(const TextureNodePtr& node, int depth = 0) const;
    // The instance's memo key: identical ones (same texture, values, seed,
    // size and inputs) share one render.
    QByteArray memoKeyFor(const RenderGraph& graph, const TextureNodePtr& node,
                          const TextureProjectPtr& owner) const;
    // Rendered results by memo key: where to copy them from.
    QHash<QByteArray, QPair<const TextureProject*, QString>> memo;
    // Commands rendering a graph instance (or copying a memoised render of
    // it) into `rn`'s outputs. False with `error` set when it can't render.
    bool instanceCommands(RenderNode& rn, const TextureNodePtr& node,
                          const TextureProjectPtr& owner, QList<RenderCommand>& out,
                          std::optional<ContextScope>& scope, bool* uploaded,
                          QString* error);
    // Inner textures of the instance being queued: in use, and free for
    // reuse. All of them are free again once its batch is back.
    QList<QOpenGLFramebufferObject*> transientFree;
    QList<QOpenGLFramebufferObject*> transientUsed;
    QOpenGLFramebufferObject* acquireTransient(int width, int height);
    void releaseTransients();
    // Copies a texture (graph instance memo hits).
    QOpenGLShaderProgram* copyProgram = nullptr;
    QOpenGLShaderProgram* passThroughProgram();
    // Why each instance couldn't render (by node), for the graph.
    QHash<const TextureNode*, QString> instanceErrors;
    // The command rendering `node` into `outputs` (port -> texture) with
    // `inputs` (port -> texture) and `program`.
    RenderCommand nodeCommand(const TextureNodePtr& node, const TextureProjectPtr& owner,
                              QOpenGLShaderProgram* program, const QStringList& ports,
                              const QList<GLuint>& outputs,
                              const QList<QPair<QString, GLuint>>& inputs, int width,
                              int height, std::optional<ContextScope>& scope, bool* uploaded);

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
    // Textures to keep rendered besides the active one (the ones scenes
    // show, spec §C3 "Channels are rendered live"), in priority order. They
    // render when the active texture has nothing left to render, and
    // backgroundTextureRendered() follows each batch of theirs. Only those
    // also in setTextures() render.
    void setBackgroundTextures(const QList<TextureProjectPtr>& textures);
    const QList<TextureProjectPtr>& backgroundTextureList() const { return backgroundTextures; }
    // Every node of `texture` rendered with its current inputs and none in
    // flight.
    bool isTextureRenderComplete(const TextureProjectPtr& texture) const;
    void update();

    // Every node rendered with its current inputs and props, and nothing in
    // flight: what's in the textures is what the graph describes.
    bool isRenderComplete() const;
    // The GPU was reset (graphicsReset() was emitted): nothing renders
    // anymore, but nothing crashes either.
    bool isGraphicsLost() const { return graphicsLost; }

    // --- render state of a node (spec §A7.1) ---
    // The node's output texture, 0 until it has one.
    // An empty port is the node's first output.
    GLuint nodeTexture(const TextureNodePtr& node, const QString& port = QString()) const;
    QOpenGLFramebufferObject* nodeFramebuffer(const TextureNodePtr& node,
                                              const QString& port = QString()) const;
    // The program the node renders with (shared between nodes).
    QOpenGLShaderProgram* nodeProgram(const TextureNodePtr& node) const;
    // Rendered with its current revision and inputs (and so is everything
    // upstream). A node of a texture that isn't the active one is clean if
    // it was when that texture was last rendered and nothing changed since.
    bool isNodeClean(const TextureNodePtr& node) const;
    // How many programs the built-in nodes share (tests).
    int cachedProgramCount() const { return int(programCache.size()); }
    // Image textures held (tests).
    int imageTextureCount() const { return int(imageTextures.size()); }

    // Free/total VRAM as the driver reports it, queried on this renderer's own
    // context. Callers on the GUI thread generally have no context current, and
    // SystemInfo::queryGpuMemory() needs one — going through here rather than
    // relying on whichever context a widget happened to leave bound.
    SystemInfo::GpuMemory queryGpuMemory();

    // Replaces the node's program (and so every node sharing it) with a
    // fresh build of its current source. The old program is retired, not
    // deleted, if a render may still be using it.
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
        return int(retiredPrograms.size() + retiredTextures.size() +
                   retiredImages.size());
    }
    bool isRenderInFlight() const { return renderInFlight; }

    // Reads a node's current texture back as 8-bit RGBA, top row first.
    // Makes the renderer's context current (restoring the caller's), so it's
    // safe from any GUI-thread code. Null image if the node has no texture.
    QImage readNodeImage(const TextureNodePtr& node, const QString& port = QString());
    // The node's texture exactly as it is: RGBA32F, bottom row first. Empty
    // if the node has no texture.
    QByteArray readNodePixels(const TextureNodePtr& node, const QString& port = QString());
    // Ids of the active texture's nodes still waiting to render.
    QStringList unfinishedNodes() const;
    // Why a graph texture used as a node can't render ("" when it can):
    // it expands into too many nodes (spec §A6.2), or its textures didn't
    // fit in memory.
    QString instanceError(const TextureNodePtr& node) const
    {
        return instanceErrors.value(node.data());
    }
    // Graph instances rendered from scratch and copied from an identical
    // one, since the renderer started (tests).
    int instanceRenders = 0;
    int instanceMemoHits = 0;

    // Bytes of VRAM one node's texture needs at the given square resolution.
    // RGBA32F: 4 channels x 4 bytes.
    static int64_t estimatedNodeTextureBytes(int resolution)
    {
        return (int64_t)resolution * resolution * 16;
    }

    TextureProjectPtr project;
    QList<TextureProjectPtr> textures;
    QList<TextureProjectPtr> backgroundTextures;
    // Background textures whose allocation failed at this size: not retried
    // until their size changes.
    QHash<const TextureProject*, int> backgroundFailedAt;
    QOffscreenSurface* surface;
    QOpenGLContext* ctx;
    // glGetGraphicsResetStatus, when the driver has GL_ARB_robustness.
    GLenum(QOPENGLF_APIENTRYP resetStatus)() = nullptr;
    bool graphicsLost = false;
    bool checkGraphicsReset(const QString& nodeId);

private:
    // False when the node's texture could not be allocated.
    bool initializeNodeGraphicsResources(RenderNode& rn, const TextureNodePtr& node,
                                         const TextureProjectPtr& owner);
    // False when the FBO could not be allocated — almost always the GPU being
    // out of memory for a w*h*16-byte RGBA32F target per node.
    // At `owner`'s size (the active texture's when null).
    bool createNodeTexture(RenderNode& rn, const TextureNodePtr& node,
                           const TextureProjectPtr& owner = TextureProjectPtr());
    // Allocates and binds a background texture's nodes. False when they
    // don't fit.
    bool prepareBackground(const TextureProjectPtr& texture);

    // The inputs `node` would render with now.
    QList<RenderInputState> currentInputs(const RenderGraph& graph,
                                          const TextureNodePtr& node) const;
    // Every node of the active texture that needs rendering: stale itself
    // (new revision, inputs or size, never rendered) or downstream of one.
    QSet<QString> staleNodes(const TextureProjectPtr& project) const;
    // The next nodes to render, in order: each one's inputs are clean or
    // earlier in the list. At most `limit`.
    QList<TextureNodePtr> nextBatch(const TextureProjectPtr& owner, int limit) const;
    // How many nodes one batch may hold at this resolution: 16 at 1K and
    // below, fewer above, so a batch stays well under a frame's worth of GPU
    // time at any size.
    static int batchLimit(int width, int height);

    // Retreat to lastGoodResolution after a failed allocation batch — or, when
    // nothing has fitted yet (a large file just opened), halve until it fits —
    // re-allocate there, and emit resolutionChangeFailed().
    void rollBackResolution(int requested);

    void initRenderWorker();
    void batchRendered(quintptr fence);
    void queueNextBatch();

signals:
    // A graph instance couldn't render, or can again (`message` empty).
    void instanceErrorChanged(const QString& nodeId, const QString& message);
    // A shader texture was compiled. On failure the nodes using it keep
    // their last good program (or the error checker).
    void shaderCompiled(const QString& textureId, bool ok,
                        const QList<ShaderProblem>& problems);
    void thumbnailGenerated(const QString& nodeId, GLuint texId,
                            const QPixmap& pixmap);
    void renderProgress(int clean, int total);
    // A batch of a background texture's nodes finished rendering.
    void backgroundTextureRendered(const TextureProjectPtr& texture);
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
