#include "texturerenderer.h"
#include "renderutil.h"
#include <glformat.h>
#include "rendersync.h"
#include <algorithm>
#include "noderenderer.h"
#include "renderworker.h"
// #include "../models.h"

// https://forum.qt.io/topic/84779/how-to-create-a-qoffscreensurface-correctly/4
// #include <QGLFramebufferObject>
#include <QImage>
#include <QOffscreenSurface>
#include <QOpenGLBuffer>
#include <QOpenGLContext>
#include <QOpenGLDebugLogger>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions_3_2_Core>
#include <QOpenGLShader>
#include <QOpenGLTexture>
#include <QOpenGLPixelTransferOptions>
#include <QOpenGLVertexArrayObject>
#include <QTimer>
#include <QCryptographicHash>
#include <functional>
#include <optional>
// Qt6 only!!
#include <QOpenGLVersionFunctionsFactory>
// #include <QOpenGLPaintDevice>
// #include <QtGui/QOpenGLFunctions_3_3_Core>

#include "../props.h"
#include "../textureinstancenode.h"
#include "../shadertexture.h"
#include "../systeminfo.h"
#include "../telemetry.h"
#include "models.h"

// #define RENDER_IN_MAIN_THREAD

enum class VertexUsage : int {
    Position = 0,
    Color = 1,
    TexCoord0 = 2,
    TexCoord1 = 3,
    TexCoord2 = 4,
    TexCoord3 = 5,
    Normal = 6,
    Tangent = 7,
    Count = 8
};

// Test hook for the out-of-VRAM path. A dev box with a 6 GB card will never
// actually fail at 4K, so `TEXTURELAB_FBO_FAIL_ABOVE=2048` makes
// createNodeTexture() report failure above that size and lets the rollback,
// the dialog and the Sentry payload be exercised deterministically.
// Dev builds only — it must not be reachable in a release binary.
bool shouldFailTextureAllocation(int resolution)
{
#ifdef TEXTURELAB_DEV_BUILD
    static const int threshold = []() {
        bool ok = false;
        const int value =
            qEnvironmentVariableIntValue("TEXTURELAB_FBO_FAIL_ABOVE", &ok);
        return ok ? value : 0;
    }();
    return threshold > 0 && resolution > threshold;
#else
    Q_UNUSED(resolution);
    return false;
#endif
}

void TextureRenderer::setup()
{
    // create surface
    surface = new QOffscreenSurface();
    // QSurfaceFormat format = QSurfaceFormat::defaultFormat();
    // format.setMajorVersion(3);
    // format.setMinorVersion(2);

    QSurfaceFormat format;
    format.setDepthBufferSize(32);
    format.setMajorVersion(3);
    format.setMinorVersion(2);
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setSamples(1);
    format.setSwapInterval(0);
#ifdef TEXTURELAB_DEV_BUILD
    format.setOption(QSurfaceFormat::DebugContext);
#endif
    format = glformat::robust(format);

    surface->setFormat(format);
    surface->create();

    // create context
    ctx = new QOpenGLContext();
    // https://doc.qt.io/qt-6/qopenglcontext.html#globalShareContext
    auto* globalContext = QOpenGLContext::globalShareContext();
    ctx->setShareContext(globalContext);
    ctx->setFormat(format);
    if (!ctx->create()) {
        qFatal("unable to create surface!");
    }

    ctx->makeCurrent(surface);

    // A reset is reported through this; the contexts were created with
    // reset notification (glformat.h).
    using ResetStatusFn = GLenum(QOPENGLF_APIENTRYP)();
    resetStatus = reinterpret_cast<ResetStatusFn>(ctx->getProcAddress("glGetGraphicsResetStatus"));
    if (!resetStatus)
        resetStatus = reinterpret_cast<ResetStatusFn>(ctx->getProcAddress("glGetGraphicsResetStatusARB"));

    // https://doc-snapshots.qt.io/qt6-dev/gui-changes-qt6.html
    gl = QOpenGLVersionFunctionsFactory::get<QOpenGLFunctions_3_2_Core>(ctx);
    if (!gl) {
        qFatal("Could not obtain required OpenGL context version");
    }

#ifdef TEXTURELAB_DEV_BUILD
    // Debug context (and so this logger) only exists in dev builds.
    QOpenGLDebugLogger* logger = new QOpenGLDebugLogger();
    if (logger->initialize()) {
        QObject::connect(logger, &QOpenGLDebugLogger::messageLogged,
                         [](const QOpenGLDebugMessage& debugMessage) {
                             qDebug() << debugMessage;
                         });
        logger->startLogging();
    }
#endif

    gl->initializeOpenGLFunctions();

    // Our context is current here and this is the GUI thread, so this is the
    // one place guaranteed to be able to ask the driver what hardware we're on.
    SystemInfo::reportGpuContext();

    this->initRenderWorker();
}

TextureRenderer::TextureRenderer() { this->setup(); }

TextureRenderer::~TextureRenderer()
{
    // Stop and clean up render worker thread
    if (renderWorker) {
        renderWorker->kill();
    }

#ifndef RENDER_IN_MAIN_THREAD
    if (renderThread) {
        renderThread->quit();
        renderThread->wait();
        delete renderThread;
        renderThread = nullptr;
    }
#endif

    if (renderWorker) {
        delete renderWorker;
        renderWorker = nullptr;
    }

    // Clean up OpenGL resources (must have context current)
    if (ctx && surface) {
        ctx->makeCurrent(surface);

        // The worker has stopped, so no command can still be using these.
        renderInFlight = false;
        inFlight.clear();
        for (auto& graph : graphs)
            for (auto& rn : graph.nodes)
                freeRenderNode(rn);
        graphs.clear();
        for (auto* image : imageTextures)
            retire(image);
        imageTextures.clear();
        drainRetired();
        // Every node released its program above; anything left is a leak
        // in the bookkeeping, but still ours to free.
        for (auto& entry : programCache)
            delete entry.program;
        programCache.clear();
        for (auto& entry : shaderPrograms)
            delete entry.program;
        shaderPrograms.clear();
        delete checkerProgram;
        checkerProgram = nullptr;
        delete copyProgram;
        copyProgram = nullptr;
        releaseTransients();
        qDeleteAll(transientFree);
        transientFree.clear();
        if (GLsync old = rendersync::publish(nullptr))
            gl->glDeleteSync(old);

        ctx->doneCurrent();
    }

    // Clean up context and surface
    if (ctx) {
        delete ctx;
        ctx = nullptr;
    }

    if (surface) {
        surface->destroy();
        delete surface;
        surface = nullptr;
    }
}

void TextureRenderer::setProject(TextureProjectPtr project)
{
    if (this->project == project)
        return;
    this->project = project;
    // Allocation history is per texture: another one may fit where this one
    // failed, or not.
    lastGoodResolution = 0;
    failedAtResolution = 0;
    failedAtNodeCount = 0;
}

void TextureRenderer::setTextures(const QList<TextureProjectPtr>& textures)
{
    this->textures = textures;
}


// --- render graphs ---------------------------------------------------------------


RenderGraph& TextureRenderer::graphFor(const TextureProjectPtr& project)
{
    auto it = graphs.find(project.data());
    // A graph left behind by a texture that's gone, at an address a new one
    // now has: it isn't this texture's.
    if (it != graphs.end() && it->project.toStrongRef() != project) {
        ContextScope scope(ctx, surface);
        for (auto& rn : it->nodes)
            freeRenderNode(rn);
        graphs.erase(it);
        it = graphs.end();
    }
    if (it == graphs.end()) {
        it = graphs.insert(project.data(), RenderGraph());
        it->project = project;
    }
    return *it;
}

RenderNode* TextureRenderer::renderNodeFor(const TextureNodePtr& node)
{
    return const_cast<RenderNode*>(std::as_const(*this).renderNodeFor(node));
}

const RenderNode* TextureRenderer::renderNodeFor(const TextureNodePtr& node) const
{
    if (!node)
        return nullptr;
    // The active texture first: that's where nearly every lookup lands.
    if (project) {
        auto g = graphs.constFind(project.data());
        if (g != graphs.constEnd()) {
            auto it = g->nodes.constFind(node->id);
            if (it != g->nodes.constEnd() && it->bound == node.data())
                return &*it;
        }
    }
    for (const auto& graph : graphs) {
        auto it = graph.nodes.constFind(node->id);
        if (it != graph.nodes.constEnd() && it->bound == node.data())
            return &*it;
    }
    return nullptr;
}

void TextureRenderer::bind(RenderNode& rn, const TextureNodePtr& node)
{
    rn.id = node->id;
    rn.node = node;
    rn.bound = node.data();
    // Whatever the old object rendered, this one renders again.
    rn.renderedRevision = 0;
}

void TextureRenderer::freeRenderNode(RenderNode& rn)
{
    for (auto* fbo : rn.outputs)
        retire(fbo);
    rn.outputs.clear();
    rn.ports.clear();
    rn.width = rn.height = 0;
    releaseProgram(rn);
    rn.program = nullptr;
    rn.renderedRevision = 0;
    if (rn.expansion) {
        releaseExpansion(*rn.expansion);
        rn.expansion.reset();
    }
    rn.memoKey.clear();
}

void TextureRenderer::update()
{
    if (graphicsLost)
        return;
    if (!renderInFlight && !graphs.isEmpty())
        freeRemovedNodes();

    if (!project)
        return;

    RenderGraph& graph = graphFor(project);
    const int requested = project->textureWidth;
    bool allocationFailed = false;

    // A previous attempt at this size already failed with nowhere to go.
    // Render what has textures (nextBatch() skips the rest) and only try
    // allocating again once something has freed memory.
    const bool skipAllocation =
        failedAtResolution == requested &&
        int(project->nodes.size()) >= failedAtNodeCount;
    if (!skipAllocation)
        failedAtResolution = 0;

    for (const auto& node : project->nodes) {
        // Defensive: a null entry should never reach the map, but guard the
        // render loop regardless.
        if (!node)
            continue;
        RenderNode& rn = graph.nodes[node->id];
        if (rn.bound != node.data())
            bind(rn, node);

        if (skipAllocation)
            continue;

        if (!rn.output()) {
            if (!initializeNodeGraphicsResources(rn, node, project)) {
                allocationFailed = true;
                break;
            }
        }
        // if the resolution has changed, resize texture
        // Deferred while a render is in flight: the texture/FBO being
        // replaced here may be captured as an input GLuint in the batch
        // currently queued/executing on the worker thread. Once that batch
        // completes, batchRendered() re-invokes update(), which will pick
        // this resize back up.
        // The same for a node whose outputs changed (a shader's interface).
        else if (!renderInFlight && (project->textureWidth != rn.width ||
                                     project->textureHeight != rn.height ||
                                     rn.ports != portsOf(*node))) {
            if (!createNodeTexture(rn, node)) {
                allocationFailed = true;
                break;
            }
        }
        // A built-in node's source changing (it doesn't, after init, for any
        // node in the libraries) gets its program from the cache again.
        else if (!node->isTextureInstance() && rn.programSource != node->shaderSource) {
            ContextScope scope(ctx, surface);
            acquireProgram(rn, node, project);
        }
    }

    // @texture nodes render with their shader's current program; picking
    // it up here compiles a changed shader once for all of them.
    for (const auto& node : project->nodes) {
        if (!node || !node->isTextureInstance())
            continue;
        auto it = graph.nodes.find(node->id);
        if (it != graph.nodes.end() && it->output())
            it->program = instanceProgram(node);
    }

    if (allocationFailed) {
        // Out of VRAM part-way through. Retreat to the last size we know
        // fits rather than leaving half the graph unallocated (and, before
        // this path existed, aborting the process outright).
        rollBackResolution(requested);
        return;
    }

    // Only a size every node actually holds is proven to fit. Skipped
    // allocation, or a resize deferred because a render is in flight, leaves
    // some nodes at the old size (or none), and recording `requested` then
    // would make a later failure "roll back" to a size that never fitted.
    const bool allAtRequested = std::all_of(
        project->nodes.begin(), project->nodes.end(), [&](const TextureNodePtr& n) {
            if (!n)
                return true;
            const RenderNode& rn = graph.nodes[n->id];
            return rn.output() && rn.width == requested &&
                   rn.height == project->textureHeight;
        });
    if (!skipAllocation && allAtRequested && lastGoodResolution != requested) {
        lastGoodResolution = requested;
        Telemetry::setTag("texture.resolution", std::to_string(requested));
    }

    for (const auto& t : backgroundTextures)
        if (t && t != project && textures.contains(t))
            prepareBackground(t);

    if (!renderInFlight)
        queueNextBatch();
}

bool TextureRenderer::prepareBackground(const TextureProjectPtr& texture)
{
    if (backgroundFailedAt.value(texture.data(), 0) == texture->textureWidth)
        return false;
    backgroundFailedAt.remove(texture.data());
    RenderGraph& graph = graphFor(texture);
    for (const auto& node : texture->nodes) {
        if (!node)
            continue;
        RenderNode& rn = graph.nodes[node->id];
        if (rn.bound != node.data())
            bind(rn, node);
        bool ok = true;
        if (!rn.output())
            ok = initializeNodeGraphicsResources(rn, node, texture);
        else if (!renderInFlight &&
                 (texture->textureWidth != rn.width || texture->textureHeight != rn.height ||
                  rn.ports != portsOf(*node)))
            ok = createNodeTexture(rn, node, texture);
        else if (!node->isTextureInstance() && rn.programSource != node->shaderSource) {
            ContextScope scope(ctx, surface);
            acquireProgram(rn, node, texture);
        }
        if (!ok) {
            // Doesn't fit next to the active texture: it shows what it has.
            backgroundFailedAt.insert(texture.data(), texture->textureWidth);
            return false;
        }
        if (node->isTextureInstance() && rn.output())
            rn.program = instanceProgram(node);
    }
    return true;
}

void TextureRenderer::setBackgroundTextures(const QList<TextureProjectPtr>& list)
{
    if (backgroundTextures == list)
        return;
    backgroundTextures = list;
    update();
}

bool TextureRenderer::isTextureRenderComplete(const TextureProjectPtr& texture) const
{
    if (!texture)
        return false;
    for (const auto& f : inFlight)
        if (f.owner == texture)
            return false;
    return graphs.contains(texture.data()) && staleNodes(texture).isEmpty();
}

void TextureRenderer::retire(QOpenGLShaderProgram* program)
{
    if (!program)
        return;
    if (renderInFlight)
        retiredPrograms.append(program);
    else
        delete program;
}

void TextureRenderer::retire(QOpenGLFramebufferObject* texture)
{
    if (!texture)
        return;
    if (renderInFlight)
        retiredTextures.append(texture);
    else
        delete texture;
}

void TextureRenderer::retire(QOpenGLTexture* image)
{
    if (!image)
        return;
    if (renderInFlight)
        retiredImages.append(image);
    else
        delete image;
}

void TextureRenderer::drainRetired()
{
    Q_ASSERT(!renderInFlight);
    qDeleteAll(retiredPrograms);
    retiredPrograms.clear();
    qDeleteAll(retiredTextures);
    retiredTextures.clear();
    qDeleteAll(retiredImages);
    retiredImages.clear();
}

void TextureRenderer::rebuildNodeShader(const TextureNodePtr& node)
{
    RenderNode* rn = renderNodeFor(node);
    if (!rn || node->isTextureInstance() || rn->programKey.isEmpty())
        return;
    ContextScope scope(ctx, surface);
    const QByteArray key = rn->programKey;
    CachedProgram& entry = programCache[key];
    retire(entry.program);
    entry.program = buildProgram(fragmentSourceFor(node));
    // Every node sharing the program moves to the new one.
    for (auto& graph : graphs)
        for (auto& other : graph.nodes)
            if (other.programKey == key)
                other.program = entry.program;
    node->markDirty();
}

void TextureRenderer::freeRemovedNodes()
{
    // A texture's render state stays while the texture is the active one or
    // in the document; switching textures must not free the other
    // textures' renders.
    auto inDocument = [this](const TextureProject* p) {
        if (project && project.data() == p)
            return true;
        for (const auto& t : textures)
            if (t && t.data() == p)
                return true;
        return false;
    };

    // Look first, so nothing happens (no context switch) when nothing left.
    bool work = false;
    for (auto it = graphs.cbegin(); it != graphs.cend() && !work; ++it) {
        const auto owner = it->project.toStrongRef();
        if (!owner || owner.data() != it.key() || !inDocument(it.key())) {
            work = true;
            break;
        }
        for (const auto& rn : it->nodes) {
            if (owner->nodes.value(rn.id).data() != rn.bound) {
                work = true;
                break;
            }
        }
    }
    if (!work && imageTextures.isEmpty())
        return;

    ContextScope scope(ctx, surface);
    for (auto it = graphs.begin(); it != graphs.end();) {
        const auto owner = it->project.toStrongRef();
        if (!owner || owner.data() != it.key() || !inDocument(it.key())) {
            for (auto& rn : it->nodes)
                freeRenderNode(rn);
            it = graphs.erase(it);
            continue;
        }
        // Ids, not objects: undoing a delete recreates the node as a new
        // object with the same id, and keeps its textures.
        for (auto n = it->nodes.begin(); n != it->nodes.end();) {
            const auto node = owner->nodes.value(n->id);
            if (!node) {
                freeRenderNode(*n);
                n = it->nodes.erase(n);
                continue;
            }
            if (node.data() != n->bound)
                bind(*n, node);
            ++n;
        }
        ++it;
    }
    freeUnusedImages();
}

// --- programs ----------------------------------------------------------------------

QString TextureRenderer::fragmentSourceFor(const TextureNodePtr& node) const
{
    QList<QPair<QString, int>> propTypes;
    for (auto prop : node->props)
        propTypes.append({prop->name, (int)prop->type});

    return RenderResourceCache::fragmentPreamble() + RenderResourceCache::randomLib() +
           RenderResourceCache::gradientLib() + RenderResourceCache::curveLib() +
           RenderResourceCache::generateInputDeclarations(node->inputs) +
           RenderResourceCache::generatePropDeclarations(propTypes) + "#line 0\n" +
           node->shaderSource;
}

QOpenGLShaderProgram* TextureRenderer::buildProgram(const QString& fragmentSource)
{
    // Parented to the program so deleting it frees them too.
    auto program = new QOpenGLShaderProgram;
    QOpenGLShader* vshader = new QOpenGLShader(QOpenGLShader::Vertex, program);
    QOpenGLShader* fshader = new QOpenGLShader(QOpenGLShader::Fragment, program);

    if (!vshader->compileSourceCode(RenderResourceCache::standardVertexSource())) {
        qDebug() << "VERTEX SHADER ERROR";
        qDebug() << vshader->log();
    }

    if (!fshader->compileSourceCode(fragmentSource)) {
        qDebug() << "FRAGMENT SHADER ERROR";
        qDebug() << fshader->log();
    }

    program->removeAllShaders();
    program->addShader(vshader);
    program->addShader(fshader);

    program->bindAttributeLocation("a_pos", (int)VertexUsage::Position);
    program->bindAttributeLocation("a_color", (int)VertexUsage::Color);
    program->bindAttributeLocation("a_texCoord", (int)VertexUsage::TexCoord0);

    if (!program->link()) {
        qDebug() << "SHADER LINK ERROR";
        qDebug() << program->log();
    }

    // Shared into the render worker's context on another thread; flush so
    // the link is visible there before glUseProgram() is called on it.
    gl->glFlush();
    return program;
}

void TextureRenderer::acquireProgram(RenderNode& rn, const TextureNodePtr& node,
                                     const TextureProjectPtr& project)
{
    const QString source = fragmentSourceFor(node);
    // v2 and v3 blend share a type name but not their code: the source hash
    // is what tells them apart.
    const QByteArray key =
        (project ? project->libraryVersion : QString()).toUtf8() + '|' +
        node->typeName.toUtf8() + '|' +
        QCryptographicHash::hash(source.toUtf8(), QCryptographicHash::Sha1).toHex();
    rn.programSource = node->shaderSource;
    if (rn.program && rn.programKey == key)
        return;
    releaseProgram(rn);
    CachedProgram& entry = programCache[key];
    if (!entry.program)
        entry.program = buildProgram(source);
    entry.refs++;
    rn.program = entry.program;
    rn.programKey = key;
}

void TextureRenderer::releaseProgram(RenderNode& rn)
{
    if (rn.programKey.isEmpty())
        return;
    auto it = programCache.find(rn.programKey);
    if (it != programCache.end() && --it->refs <= 0) {
        retire(it->program);
        programCache.erase(it);
    }
    rn.programKey.clear();
    rn.programSource.clear();
    rn.program = nullptr;
}

// --- image textures ------------------------------------------------------------------

namespace {
QString imageKey(const ImageProp* prop)
{
    // Assets are content-addressed: one id, one image. An image that isn't
    // an asset (none should reach here) is keyed by the QImage itself.
    return prop->assetId.isEmpty()
               ? QStringLiteral("qimage:") + QString::number(prop->value.cacheKey())
               : prop->assetId;
}
} // namespace

GLuint TextureRenderer::imageTexture(ImageProp* prop, bool* uploaded)
{
    if (prop->value.isNull())
        return 0;
    const QString key = imageKey(prop);
    if (auto* texture = imageTextures.value(key))
        return texture->textureId();

    // 16-bit images (spec §A10 phase 5) keep their precision: RGBA16, which
    // the node FBOs (float) carry through. Everything else as 8-bit RGBA.
    QOpenGLTexture* texture = nullptr;
    if (prop->value.depth() == 64 || prop->value.format() == QImage::Format_Grayscale16) {
        const QImage upload =
            prop->value.convertToFormat(QImage::Format_RGBA64).mirrored(false, true);
        texture = new QOpenGLTexture(QOpenGLTexture::Target2D);
        texture->setSize(upload.width(), upload.height());
        texture->setFormat(QOpenGLTexture::RGBA16_UNorm);
        texture->setMipLevels(1);
        texture->allocateStorage(QOpenGLTexture::RGBA, QOpenGLTexture::UInt16);
        QOpenGLPixelTransferOptions options;
        options.setAlignment(8);
        options.setRowLength(int(upload.bytesPerLine() / 8));
        texture->setData(QOpenGLTexture::RGBA, QOpenGLTexture::UInt16, upload.constBits(), &options);
    }
    else {
        const QImage upload = prop->value.format() == QImage::Format_RGBA8888
                                  ? prop->value
                                  : prop->value.convertToFormat(QImage::Format_RGBA8888);
        texture = new QOpenGLTexture(upload.mirrored(false, true));
    }
    texture->setMinificationFilter(QOpenGLTexture::Nearest);
    texture->setMagnificationFilter(QOpenGLTexture::Nearest);
    texture->setWrapMode(QOpenGLTexture::Repeat);
    imageTextures.insert(key, texture);
    if (uploaded)
        *uploaded = true;
    return texture->textureId();
}

void TextureRenderer::freeUnusedImages()
{
    if (imageTextures.isEmpty())
        return;
    QSet<QString> used;
    auto collect = [&](const TextureProjectPtr& t) {
        if (!t)
            return;
        for (const auto& node : t->nodes) {
            if (!node)
                continue;
            for (auto* prop : node->props)
                if (prop->type == PropType::Image)
                    if (auto* image = static_cast<ImageProp*>(prop); !image->value.isNull())
                        used.insert(imageKey(image));
        }
    };
    collect(project);
    for (const auto& t : textures)
        collect(t);
    for (auto it = imageTextures.begin(); it != imageTextures.end();) {
        if (used.contains(it.key())) {
            ++it;
            continue;
        }
        retire(it.value());
        it = imageTextures.erase(it);
    }
}

// --- allocation --------------------------------------------------------------------

static constexpr int kMinResolution = 32;

bool TextureRenderer::initializeNodeGraphicsResources(RenderNode& rn,
                                                      const TextureNodePtr& node,
                                                      const TextureProjectPtr& owner)
{
    if (!createNodeTexture(rn, node, owner))
        return false;

    if (node->isTextureInstance()) {
        rn.program = instanceProgram(node);
        return true;
    }

    // A node whose texture was freed by a resolution fallback keeps its
    // program.
    if (!rn.program) {
        ContextScope scope(ctx, surface);
        acquireProgram(rn, node, owner ? owner : project);
    }
    return true;
}

// --- render state queries ------------------------------------------------------------

GLuint TextureRenderer::nodeTexture(const TextureNodePtr& node, const QString& port) const
{
    const RenderNode* rn = renderNodeFor(node);
    auto* fbo = rn ? rn->output(port.isEmpty() ? port : node->resolveOutput(port)) : nullptr;
    return fbo ? fbo->texture() : 0;
}

QOpenGLFramebufferObject* TextureRenderer::nodeFramebuffer(const TextureNodePtr& node,
                                                           const QString& port) const
{
    const RenderNode* rn = renderNodeFor(node);
    return rn ? rn->output(port.isEmpty() ? port : node->resolveOutput(port)) : nullptr;
}

QOpenGLShaderProgram* TextureRenderer::nodeProgram(const TextureNodePtr& node) const
{
    const RenderNode* rn = renderNodeFor(node);
    return rn ? rn->program : nullptr;
}

QList<RenderInputState> TextureRenderer::currentInputs(const RenderGraph& graph,
                                                       const TextureNodePtr& node) const
{
    QList<RenderInputState> inputs;
    const auto owner = graph.project.toStrongRef();
    if (!owner)
        return inputs;
    for (const auto& con : owner->connections) {
        if (con->rightNode != node || !con->leftNode)
            continue;
        RenderInputState in;
        in.port = con->rightNodeInputName;
        in.upstreamId = con->leftNode->id;
        in.upstreamPort = con->leftNodeOutputName;
        auto up = graph.nodes.constFind(in.upstreamId);
        if (up != graph.nodes.constEnd() && up->bound == con->leftNode.data())
            in.generation = up->generation;
        inputs.append(in);
    }
    return inputs;
}

namespace {
// Connections into each node, in the project's connection order.
QHash<const TextureNode*, QList<ConnectionPtr>> inputConnections(const TextureProject& p)
{
    QHash<const TextureNode*, QList<ConnectionPtr>> map;
    for (const auto& con : p.connections)
        if (con->rightNode)
            map[con->rightNode.data()].append(con);
    return map;
}
} // namespace

QSet<QString> TextureRenderer::staleNodes(const TextureProjectPtr& project) const
{
    QSet<QString> stale;
    if (!project)
        return stale;
    auto g = graphs.constFind(project.data());
    if (g == graphs.constEnd()) {
        for (const auto& node : project->nodes)
            if (node)
                stale.insert(node->id);
        return stale;
    }
    const RenderGraph& graph = *g;
    const auto connections = inputConnections(*project);

    // 0 unvisited, 1 visiting, 2 clean, 3 stale. Visiting guards a cyclic
    // graph (which can't be made in the editor, but a file can hold one).
    QHash<QString, int> state;
    std::function<bool(const TextureNodePtr&)> isStale = [&](const TextureNodePtr& node) {
        int& s = state[node->id];
        if (s == 1)
            return true;
        if (s >= 2)
            return s == 3;
        s = 1;
        bool result = false;
        auto it = graph.nodes.constFind(node->id);
        if (it == graph.nodes.constEnd() || it->bound != node.data() || !it->hasResources() ||
            it->generation == 0 || it->renderedRevision == 0 ||
            it->renderedRevision != node->revision ||
            it->renderedWidth != project->textureWidth ||
            it->renderedHeight != project->textureHeight || it->ports != portsOf(*node))
            result = true;
        // A graph texture used here changed (spec §A6.2 "Propagation").
        if (!result) {
            if (auto used = usedGraph(node))
                result = it->renderedSignature != textureSignature(used);
        }

        QList<RenderInputState> inputs;
        for (const auto& con : connections.value(node.data())) {
            const auto& left = con->leftNode;
            if (!left)
                continue;
            // Upstream in this texture and needing a render: so does this.
            if (project->nodes.value(left->id) == left && isStale(left))
                result = true;
            RenderInputState in;
            in.port = con->rightNodeInputName;
            in.upstreamId = left->id;
            in.upstreamPort = con->leftNodeOutputName;
            auto up = graph.nodes.constFind(in.upstreamId);
            if (up != graph.nodes.constEnd() && up->bound == left.data())
                in.generation = up->generation;
            inputs.append(in);
        }
        if (!result && it != graph.nodes.constEnd() && inputs != it->renderedInputs)
            result = true;

        state[node->id] = result ? 3 : 2;
        return result;
    };
    for (const auto& node : project->nodes)
        if (node && isStale(node))
            stale.insert(node->id);
    return stale;
}

bool TextureRenderer::isNodeClean(const TextureNodePtr& node) const
{
    if (!node)
        return false;
    for (const auto& f : inFlight)
        if (f.node == node.data())
            return false;
    // Ask about it as if its texture were the active one.
    for (const auto& graph : graphs) {
        auto it = graph.nodes.constFind(node->id);
        if (it == graph.nodes.constEnd() || it->bound != node.data())
            continue;
        const auto owner = graph.project.toStrongRef();
        return owner && !staleNodes(owner).contains(node->id);
    }
    return false;
}

int TextureRenderer::batchLimit(int width, int height)
{
    const qint64 pixels = qMax<qint64>(1, qint64(width) * height);
    return int(qBound(qint64(1), qint64(16) * 1024 * 1024 / pixels, qint64(16)));
}

QList<TextureNodePtr> TextureRenderer::nextBatch(const TextureProjectPtr& project,
                                                int limit) const
{
    QList<TextureNodePtr> batch;
    if (!project)
        return batch;
    auto g = graphs.constFind(project.data());
    if (g == graphs.constEnd())
        return batch;
    const RenderGraph& graph = *g;
    const QSet<QString> stale = staleNodes(project);
    if (stale.isEmpty())
        return batch;
    const auto connections = inputConnections(*project);

    // In the project's node order, the first node whose inputs are all clean
    // or earlier in the batch; then again from the top, until the batch is
    // full or nothing more is ready. Restarting from the top keeps the order
    // nodes rendered in before batching, one at a time: a custom renderer
    // may leave an input texture's sampling parameters changed, so order
    // can show in the pixels.
    QSet<QString> inBatch;
    bool added = true;
    while (added && batch.size() < limit) {
        added = false;
        for (const auto& node : project->nodes) {
            if (!node || !stale.contains(node->id) || inBatch.contains(node->id))
                continue;
            // A node whose texture/program allocation failed has no FBO to
            // render into. Skip rather than crash — update() has already
            // reported and rolled back.
            auto it = graph.nodes.constFind(node->id);
            if (it == graph.nodes.constEnd() || it->bound != node.data() ||
                !it->hasResources())
                continue;
            bool ready = true;
            for (const auto& con : connections.value(node.data())) {
                const auto& left = con->leftNode;
                // A null dep means an input connection references a node
                // that no longer exists; not renderable.
                if (!left) {
                    ready = false;
                    break;
                }
                if (stale.contains(left->id) && project->nodes.value(left->id) == left &&
                    !inBatch.contains(left->id)) {
                    ready = false;
                    break;
                }
            }
            if (!ready)
                continue;
            batch.append(node);
            inBatch.insert(node->id);
            added = true;
            break;
        }
    }
    return batch;
}

QStringList TextureRenderer::unfinishedNodes() const
{
    QStringList ids;
    if (!project)
        return ids;
    const QSet<QString> stale = staleNodes(project);
    for (const auto& node : project->nodes)
        if (node && stale.contains(node->id))
            ids << node->id + " (" + node->typeName + ")";
    return ids;
}

bool TextureRenderer::isRenderComplete() const
{
    if (!project || renderInFlight)
        return false;
    return staleNodes(project).isEmpty();
}

// --- read back -----------------------------------------------------------------------

QImage TextureRenderer::readNodeImage(const TextureNodePtr& node, const QString& port)
{
    const QString resolved = port.isEmpty() || !node ? port : node->resolveOutput(port);
    const RenderNode* rn = renderNodeFor(node);
    if (!rn || !rn->output(resolved) || rn->width <= 0 || rn->height <= 0)
        return QImage();

    ContextScope scope(ctx, surface);
    rendersync::waitOnCurrentContext();
    QImage image(rn->width, rn->height, QImage::Format_RGBA8888);
    gl->glBindTexture(GL_TEXTURE_2D, rn->output(resolved)->texture());
    gl->glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, image.bits());
    gl->glBindTexture(GL_TEXTURE_2D, 0);

    // OpenGL rows are bottom-up
    return image.mirrored(false, true);
}

QByteArray TextureRenderer::readNodePixels(const TextureNodePtr& node, const QString& port)
{
    const QString resolved = port.isEmpty() || !node ? port : node->resolveOutput(port);
    const RenderNode* rn = renderNodeFor(node);
    if (!rn || !rn->output(resolved) || rn->width <= 0 || rn->height <= 0)
        return QByteArray();
    ContextScope scope(ctx, surface);
    rendersync::waitOnCurrentContext();
    QByteArray pixels(qsizetype(rn->width) * rn->height * 16, 0);
    gl->glBindTexture(GL_TEXTURE_2D, rn->output(resolved)->texture());
    gl->glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, pixels.data());
    gl->glBindTexture(GL_TEXTURE_2D, 0);
    return pixels;
}

// --- the worker ------------------------------------------------------------------------

void TextureRenderer::batchRendered(quintptr fence)
{
    renderInFlight = false;
    // The batch's inner instance textures are free for the next one.
    releaseTransients();
    const QList<InFlightNode> done = inFlight;
    inFlight.clear();

    // The batch's prime suspect: the node a simulated reset names, else
    // the first one.
    QString suspect = done.isEmpty() ? QString() : done.first().id;
    const QByteArray simulated = qgetenv("TEXTURELAB_SIMULATE_GPU_RESET");
    for (const auto& d : done)
        if (!simulated.isEmpty() && d.id.toUtf8() == simulated)
            suspect = d.id;
    if (checkGraphicsReset(suspect)) {
        // The fence belongs to a dead context; don't wait on or delete it.
        return;
    }

    // The newest fence covers this batch and every earlier one; views wait
    // on it before sampling. Free what the finished batch was holding on to.
    if (retiredCount() > 0 || fence) {
        ContextScope scope(ctx, surface);
        if (GLsync old = rendersync::publish(reinterpret_cast<GLsync>(fence)))
            gl->glDeleteSync(old);
        drainRetired();
    }

    // Thumbnails and the views follow the active texture; a background
    // texture's batch is announced once.
    QList<TextureProjectPtr> backgroundDone;
    for (const auto& d : done) {
        if (d.owner == project)
            emit thumbnailGenerated(d.id, d.texture, QPixmap());
        else if (d.owner && !backgroundDone.contains(d.owner))
            backgroundDone.append(d.owner);
    }
    for (const auto& t : backgroundDone)
        emit backgroundTextureRendered(t);
    // update() re-checks pending resizes deferred while a render was in
    // flight, then queues the next batch.
    update();
    if (project) {
        // The batch update() may have just queued counts as rendered in the
        // render graph, but isn't yet. Counting it would report the graph
        // finished while its last nodes are still rendering, and the
        // launcher thumbnail taken on that signal would miss whatever
        // channels they feed.
        const QSet<QString> stale = staleNodes(project);
        QSet<QString> pending;
        for (const auto& f : inFlight)
            if (f.owner == project)
                pending.insert(f.id);
        const int total = int(project->nodes.size());
        int clean = 0;
        for (const auto& n : project->nodes)
            if (n && !stale.contains(n->id) && !pending.contains(n->id))
                clean++;
        emit renderProgress(clean, total);
    }
}

RenderCommand TextureRenderer::nodeCommand(const TextureNodePtr& node,
                                           const TextureProjectPtr& owner,
                                           QOpenGLShaderProgram* program,
                                           const QStringList& ports,
                                           const QList<GLuint>& outputs,
                                           const QList<QPair<QString, GLuint>>& inputs,
                                           int width, int height,
                                           std::optional<ContextScope>& scope, bool* uploaded)
{
    RenderCommand cmd;
    cmd.textureWidth = width;
    cmd.textureHeight = height;
    cmd.fboId = 0;
    cmd.textureId = outputs.value(0);
    cmd.outputNames = ports;
    cmd.outputTextureIds = outputs;
    cmd.nodeId = node->id;
    cmd.shaderId = program ? program->programId() : 0;
    cmd.shaderLinked = program && program->isLinked();
    cmd.randomSeed = owner->randomSeed + node->randomSeed;

    // Custom renderer support
    cmd.renderer = node->createRenderer();
    if (cmd.renderer)
        cmd.renderData = node->createRenderData();

    // Uniform names: a @texture node's ports and props are ids, its
    // shader's names are what the program declares.
    for (const auto& port : node->inputs)
        cmd.inputNames.append(node->inputUniformName(port));
    for (const auto& [port, texture] : inputs) {
        RenderNodeInput rin;
        rin.nodeId = QString();
        rin.inputName = node->inputUniformName(port);
        rin.textureId = texture;
        cmd.inputs.append(rin);
    }

    for (auto prop : node->props) {
        RenderProp rnp;
        rnp.propName = node->propUniformName(prop->name);
        rnp.propType = prop->type;
        rnp.textureId = 0;
        if (prop->type == PropType::Image) {
            auto* image = static_cast<ImageProp*>(prop);
            if (!image->value.isNull()) {
                if (!scope)
                    scope.emplace(ctx, surface);
                rnp.textureId = imageTexture(image, uploaded);
            }
        }
        else {
            rnp.value = prop->getValue();
        }
        cmd.props.append(rnp);
    }
    return cmd;
}

void TextureRenderer::queueNextBatch()
{
    if (!project)
        return;
    // The active texture first; the textures scenes show once it's done.
    TextureProjectPtr owner = project;
    QList<TextureNodePtr> batch =
        nextBatch(owner, batchLimit(owner->textureWidth, owner->textureHeight));
    for (int i = 0; batch.isEmpty() && i < backgroundTextures.size(); ++i) {
        const auto& t = backgroundTextures[i];
        if (!t || t == project || !textures.contains(t) || !graphs.contains(t.data()))
            continue;
        owner = t;
        batch = nextBatch(owner, batchLimit(owner->textureWidth, owner->textureHeight));
    }
    if (batch.isEmpty())
        return;

    RenderGraph& graph = graphFor(owner);
    QList<RenderCommand> commands;
    bool uploaded = false;
    std::optional<ContextScope> scope;

    for (const auto& node : batch) {
        RenderNode& rn = graph.nodes[node->id];

        // A graph texture used as a node: its whole expansion, in this
        // batch (spec §A6.2).
        if (usedGraph(node)) {
            const int before = int(commands.size());
            QString error;
            const bool ok =
                instanceCommands(rn, node, owner, commands, scope, &uploaded, &error);
            const QString previous = instanceErrors.value(node.data());
            if (ok)
                instanceErrors.remove(node.data());
            else
                instanceErrors.insert(node.data(), error);
            if (previous != (ok ? QString() : error))
                emit instanceErrorChanged(node->id, ok ? QString() : error);
            if (!ok)
                commands.erase(commands.begin() + before, commands.end());
            rn.renderedRevision = node->revision;
            rn.renderedInputs = currentInputs(graph, node);
            rn.renderedWidth = rn.width;
            rn.renderedHeight = rn.height;
            rn.renderedSignature = textureSignature(usedGraph(node));
            rn.generation = ++generationCounter;
            inFlight.append({node->id, rn.output()->texture(), node.data(), owner});
            continue;
        }

        QList<QPair<QString, GLuint>> inputs;
        // Inputs, by the connections into this node. Upstream nodes earlier
        // in the batch are already claimed, so their generation is the one
        // this render will see.
        for (const auto& con : owner->connections) {
            if (con->rightNode != node || !con->leftNode)
                continue;
            if (node->isInputMissing(con->rightNodeInputName))
                continue;
            auto up = graph.nodes.constFind(con->leftNode->id);
            // An output the upstream node no longer has is no input.
            if (up == graph.nodes.constEnd() || up->bound != con->leftNode.data() ||
                !up->outputs.value(con->leftNodeOutputName))
                continue;
            inputs.append({con->rightNodeInputName,
                           up->outputs.value(con->leftNodeOutputName)->texture()});
        }
        QList<GLuint> outputs;
        for (const auto& port : rn.ports)
            outputs.append(rn.outputs.value(port)->texture());
        RenderCommand cmd = nodeCommand(node, owner, rn.program, rn.ports, outputs, inputs,
                                        rn.width, rn.height, scope, &uploaded);
        commands.append(cmd);

        // Claimed now, so it isn't queued twice; progress doesn't count it
        // until the batch is back.
        rn.renderedRevision = node->revision;
        rn.renderedInputs = currentInputs(graph, node);
        rn.renderedWidth = rn.width;
        rn.renderedHeight = rn.height;
        rn.generation = ++generationCounter;
        inFlight.append({node->id, cmd.textureId, node.data(), owner});
    }

    // Image textures are shared into the render worker's context on another
    // thread. A flush isn't enough for the pixel data: the worker could
    // sample the texture before the upload landed (a large image read as
    // black or transparent).
    if (uploaded)
        gl->glFinish();
    scope.reset();

    renderWorker->submitBatch(commands);
    renderInFlight = true;

#ifdef RENDER_IN_MAIN_THREAD
    renderWorker->renderNextInQueue();
#endif
}

bool TextureRenderer::createNodeTexture(RenderNode& rn, const TextureNodePtr& node,
                                        const TextureProjectPtr& ownerOrNull)
{
    const TextureProjectPtr owner = ownerOrNull ? ownerOrNull : project;
    ContextScope scope(ctx, surface);

    // Callers only reach here when !renderInFlight, so this frees at once;
    // through retire() so that stays true if that ever changes.
    for (auto* old : rn.outputs)
        retire(old);
    rn.outputs.clear();
    rn.ports.clear();
    rn.width = rn.height = 0;
    // What the old textures held is gone with them.
    rn.renderedRevision = 0;

    const int width = owner->textureWidth;
    const int height = owner->textureHeight;
    // A node always renders somewhere, even one that (briefly, while a
    // shader's interface is edited) has no outputs.
    const QStringList ports = portsOf(*node);

    // Start from a clean slate so the GL_OUT_OF_MEMORY check below can only be
    // reporting on this allocation.
    while (gl->glGetError() != GL_NO_ERROR) {
    }

    QMap<QString, QOpenGLFramebufferObject*> made;
    bool failed = false;
    GLenum err = GL_NO_ERROR;
    for (const auto& port : ports) {
        QOpenGLFramebufferObjectFormat fboFormat;
        fboFormat.setInternalTextureFormat(GL_RGBA32F);
        auto* fbo = new QOpenGLFramebufferObject(width, height, fboFormat);
        made.insert(port, fbo);

        // Running out of VRAM shows up either as an incomplete FBO or as a
        // GL_OUT_OF_MEMORY left behind by the texture allocation, depending
        // on the driver. 4096x4096 RGBA32F is 256 MiB per output, so a graph
        // of any size at 4K will exhaust a 1-2 GB card — this used to
        // qFatal() and take the whole app down with an unreadable
        // driver-side stack.
        err = gl->glGetError();
        if (!fbo->isValid() || err == GL_OUT_OF_MEMORY || shouldFailTextureAllocation(width)) {
            failed = true;
            break;
        }
    }

    if (failed) {
        qDeleteAll(made);

        const SystemInfo::GpuMemory mem = SystemInfo::queryGpuMemory();

        Telemetry::captureException(
            "node texture allocation failed",
            {{"width", (int64_t)width},
             {"height", (int64_t)height},
             {"bytes_per_node", estimatedNodeTextureBytes(width)},
             {"node_count", (int64_t)owner->nodes.size()},
             {"estimated_total_bytes",
              estimatedNodeTextureBytes(width) * (int64_t)owner->nodes.size()},
             {"gl_error", (int64_t)err},
             {"vram_known", mem.known},
             {"vram_total_mb", mem.known ? mem.totalKb / 1024 : (int64_t)-1},
             {"vram_available_mb",
              mem.known ? mem.availableKb / 1024 : (int64_t)-1}});

        qWarning("node texture allocation failed at %dx%d (glGetError 0x%04x)",
                 width, height, err);
        return false;
    }

    rn.outputs = made;
    rn.ports = ports;
    rn.width = width;
    rn.height = height;

    // make texture wrap
    for (auto* fbo : std::as_const(made)) {
        gl->glBindTexture(GL_TEXTURE_2D, fbo->texture());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    }
    gl->glBindTexture(GL_TEXTURE_2D, 0);

    // These texture IDs are shared into the render worker's context on
    // another thread; flush so their creation is visible there before
    // they're used.
    gl->glFlush();

    return true;
}

void TextureRenderer::rollBackResolution(int requested)
{
    // Failed at the size already known to fit — a node added with VRAM full.
    // Don't downscale the whole project for that; stop retrying instead.
    if (lastGoodResolution == requested) {
        failedAtResolution = requested;
        failedAtNodeCount = int(project->nodes.size());
        if (!renderInFlight)
            queueNextBatch();
        return;
    }

    // Nothing has fitted yet: the project was opened (or created) at a size
    // this GPU can't hold, so there's no known-good size. Halve until
    // everything allocates.
    const bool onLoad = lastGoodResolution <= 0;

    // Free the textures the failed batch did manage to allocate first, so
    // they don't crowd out the smaller ones. Only safe with nothing in flight
    // (an in-flight command may hold one as an input); that's always the case
    // on load, since nothing has rendered yet.
    RenderGraph& graph = graphFor(project);
    if (onLoad && !renderInFlight) {
        ContextScope scope(ctx, surface);
        for (auto& rn : graph.nodes) {
            for (auto* fbo : rn.outputs)
                retire(fbo);
            rn.outputs.clear();
            rn.ports.clear();
            rn.width = rn.height = 0;
            rn.renderedRevision = 0;
        }
    }

    int fallback = onLoad ? requested / 2 : lastGoodResolution;
    while (fallback >= kMinResolution) {
        project->textureWidth = fallback;
        project->textureHeight = fallback;

        Telemetry::breadcrumb(
            "render", "resolution rolled back after allocation failure",
            {{"requested", (int64_t)requested},
             {"fallback", (int64_t)fallback},
             {"node_count", (int64_t)project->nodes.size()}});

        // Re-allocate everything at the fallback size. A node whose texture
        // was freed on the way up gets it back here; one that still fails is
        // skipped by nextBatch() rather than dereferenced.
        bool fits = true;
        for (auto& node : project->nodes) {
            if (!node)
                continue;
            RenderNode& rn = graph.nodes[node->id];
            if (rn.bound != node.data())
                bind(rn, node);
            if (!rn.output() || rn.width != fallback || rn.height != fallback) {
                if (!createNodeTexture(rn, node)) {
                    fits = false;
                    if (onLoad)
                        break;
                }
                else if (node->isTextureInstance()) {
                    rn.program = instanceProgram(node);
                }
                else if (!rn.program) {
                    ContextScope scope(ctx, surface);
                    acquireProgram(rn, node, project);
                }
            }
        }

        if (fits || !onLoad)
            break;
        fallback /= 2;
    }

    if (fallback < kMinResolution) {
        // Not even the smallest size fits. Leave the graph unrendered; the
        // captureException in createNodeTexture() has already reported why.
        project->textureWidth = requested;
        project->textureHeight = requested;
        failedAtResolution = requested;
        failedAtNodeCount = int(project->nodes.size());
        return;
    }

    lastGoodResolution = fallback;
    Telemetry::setTag("texture.resolution", std::to_string(fallback));

    emit resolutionChangeFailed(requested, fallback, onLoad);

    if (!renderInFlight)
        queueNextBatch();
}

SystemInfo::GpuMemory TextureRenderer::queryGpuMemory()
{
    // Same save/restore dance as handleExport(): the caller may be inside a
    // widget's paint or event handling with its own context bound.
    QOpenGLContext* previous = QOpenGLContext::currentContext();
    QSurface* previousSurface = previous ? previous->surface() : nullptr;

    ctx->makeCurrent(surface);
    const SystemInfo::GpuMemory mem = SystemInfo::queryGpuMemory();
    ctx->doneCurrent();

    if (previous && previousSurface)
        previous->makeCurrent(previousSurface);

    return mem;
}

void TextureRenderer::initRenderWorker()
{
    renderWorker = new RenderWorker();
    renderWorker->initSurface();

    QObject::connect(renderWorker, &RenderWorker::batchRendered, this,
                     &TextureRenderer::batchRendered);

#ifdef RENDER_IN_MAIN_THREAD
    // ensure it creates its own context and resources on main thread
    renderWorker->setup();
#else
    renderThread = new QThread();

    renderWorker->moveToThread(renderThread);
    // Created on this thread by initSurface(); made current on the render
    // thread only.
    renderWorker->context()->moveToThread(renderThread);

    QObject::connect(renderThread, &QThread::started, renderWorker,
                     &RenderWorker::run);

    renderThread->start();
#endif
}

bool TextureRenderer::checkGraphicsReset(const QString& nodeId)
{
    if (graphicsLost)
        return true;
    // Tests can't reset a GPU on demand: TEXTURELAB_SIMULATE_GPU_RESET=<node
    // id> takes the reset path after that node renders.
    const QByteArray simulated = qgetenv("TEXTURELAB_SIMULATE_GPU_RESET");
    bool lost = !simulated.isEmpty() && simulated == nodeId.toUtf8();
    if (!lost) {
        // makeCurrent fails on a context that was lost.
        if (!ctx->makeCurrent(surface))
            lost = true;
        else {
            lost = resetStatus && resetStatus() != GL_NO_ERROR;
            ctx->doneCurrent();
        }
    }
    if (!lost)
        return false;

    graphicsLost = true;
    Telemetry::breadcrumb("render.reset",
                          "GPU reset after rendering " + nodeId.toStdString());
    emit graphicsReset(nodeId);
    return true;
}

// --- shader textures -----------------------------------------------------------


QOpenGLShaderProgram* TextureRenderer::linkProgram(const QString& fragmentSource,
                                                   QString* log)
{
    auto program = new QOpenGLShaderProgram;
    bool ok = program->addShaderFromSourceCode(
        QOpenGLShader::Vertex, RenderResourceCache::standardVertexSource());
    ok = ok && program->addShaderFromSourceCode(QOpenGLShader::Fragment,
                                                fragmentSource);
    program->bindAttributeLocation("a_pos", (int)VertexUsage::Position);
    program->bindAttributeLocation("a_color", (int)VertexUsage::Color);
    program->bindAttributeLocation("a_texCoord", (int)VertexUsage::TexCoord0);
    // A multi-output shader's fragment outputs, in its output order (GLSL
    // 1.50 has no layout(location)). Names a program lacks are ignored.
    if (ok)
        for (int i = 0; i < ShaderDefinition::kMaxOutputs; ++i)
            gl->glBindFragDataLocation(program->programId(), GLuint(i),
                                       shadersource::fragOutputName(i).toLatin1().constData());
    ok = ok && program->link();
    if (!ok) {
        if (log)
            *log = program->log();
        delete program;
        return nullptr;
    }
    // Used from the render worker's context: make the link visible there.
    gl->glFlush();
    return program;
}

QOpenGLShaderProgram* TextureRenderer::errorProgram()
{
    if (!checkerProgram) {
        ContextScope scope(ctx, surface);
        checkerProgram = linkProgram(QStringLiteral(R"(#version 150 core
in vec2 v_texCoord;
out vec4 fragColor;
void main() {
    vec2 cell = floor(v_texCoord * 8.0);
    float on = mod(cell.x + cell.y, 2.0);
    fragColor = mix(vec4(0.0, 0.0, 0.0, 1.0), vec4(1.0, 0.0, 1.0, 1.0), on);
}
)"),
                                     nullptr);
    }
    return checkerProgram;
}

QOpenGLShaderProgram* TextureRenderer::instanceProgram(const TextureNodePtr& node)
{
    // A graph texture renders through its expansion; its own program only
    // copies (memo hits).
    if (usedGraph(node))
        return passThroughProgram();
    auto* instance = static_cast<TextureInstanceNode*>(node.data());
    auto shader = instance->boundTexture.toStrongRef();
    if (!shader || !shader->shader)
        return errorProgram();
    compileShader(shader);
    auto* program = shaderPrograms.value(shader->textureId).program;
    return program ? program : errorProgram();
}

void TextureRenderer::compileShader(const TextureProjectPtr& shader)
{
    if (!shader || !shader->shader)
        return;
    const ShaderTextureData& data = *shader->shader;
    ShaderProgram& entry = shaderPrograms[shader->textureId];
    if (entry.program && entry.revision == data.revision)
        return;
    if (!entry.program && entry.revision == data.revision && entry.revision != 0)
        return; // failed at this revision already
    entry.revision = data.revision;

    QList<ShaderProblem> problems = data.loadProblems;
    if (problems.isEmpty())
        problems = data.definition.validate();
    problems += data.includeProblems;
    bool hasErrors = false;
    for (const auto& p : problems)
        hasErrors |= p.severity == ShaderProblem::Error;
    if (!hasErrors) {
        problems += shadersource::validate(data.definition, data.code, data.includes);
        for (const auto& p : problems)
            hasErrors |= p.severity == ShaderProblem::Error;
    }
    if (!hasErrors) {
        int codeLine = 0;
        QList<IncludeSpan> spans;
        const QString source = shadersource::assemble(data.definition, data.code, false,
                                                      &codeLine, data.includes, &spans);
        ContextScope scope(ctx, surface);
        QString log;
        if (auto* program = linkProgram(source, &log)) {
            retire(entry.program);
            entry.program = program;
        }
        else {
            // glslang passed but the driver didn't: a driver quirk. Show
            // what it said.
            problems += shadersource::parseDriverLog(log, codeLine, spans);
            hasErrors = true;
        }
    }
    entry.ok = !hasErrors;
    entry.problems = problems;
    emit shaderCompiled(shader->textureId, entry.ok, problems);
}

bool TextureRenderer::shaderCompiledOk(const QString& textureId) const
{
    auto it = shaderPrograms.find(textureId);
    return it == shaderPrograms.end() || it->ok;
}

QList<ShaderProblem> TextureRenderer::shaderProblems(const QString& textureId) const
{
    return shaderPrograms.value(textureId).problems;
}
