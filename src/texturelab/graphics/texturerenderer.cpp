#include "texturerenderer.h"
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
#include <QOpenGLVertexArrayObject>
#include <QTimer>
// Qt6 only!!
#include <QOpenGLVersionFunctionsFactory>
// #include <QOpenGLPaintDevice>
// #include <QtGui/QOpenGLFunctions_3_3_Core>

#include "../props.h"
#include "../shaderinstancenode.h"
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

const int TEXTURE_SIZE = 1024;

// Test hook for the out-of-VRAM path. A dev box with a 6 GB card will never
// actually fail at 4K, so `TEXTURELAB_FBO_FAIL_ABOVE=2048` makes
// createNodeTexture() report failure above that size and lets the rollback,
// the dialog and the Sentry payload be exercised deterministically.
// Dev builds only — it must not be reachable in a release binary.
static bool shouldFailTextureAllocation(int resolution)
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

// https://github.com/cromop/mOffscreenRendering/blob/master/OGLWidget.cpp
// https://github.com/florianblume/Qt3D-OffscreenRenderer/blob/master/offscreensurfaceframegraph.h
// https://stackoverflow.com/questions/60515589/offscreen-render-with-qoffscreensurface-using-docker
void TextureRenderer::testRendering()
{
    // create shader
    QOpenGLShader* vshader = new QOpenGLShader(QOpenGLShader::Vertex);
    QOpenGLShader* fshader = new QOpenGLShader(QOpenGLShader::Fragment);
    auto program = new QOpenGLShaderProgram;

    QString vSource = R""""(
        #version 150 core

        in vec3 a_pos;
        in vec2 a_texCoord;

        out vec2 v_texCoord;

        void main()
        {
                v_texCoord = a_texCoord*vec2(1,1);
                gl_Position = vec4(a_pos,1);
        }
    )"""";

    QString fSource = R""""(
        #version 150 core

        in vec2 v_texCoord;

        out vec4 fragColor;

        void main()
        {
            vec4 col = vec4(v_texCoord.x, v_texCoord.y, 1.0, 1.0);

            fragColor = col;
        }
    )"""";

    if (!vshader->compileSourceCode(vSource)) {
        qDebug() << "VERTEX SHADER ERROR";
        qDebug() << vshader->log();
    }

    if (!fshader->compileSourceCode(fSource)) {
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

    // render quad (bind vbo, shader, vbo, etc)
    fbo->bind();
    gl->glViewport(0, 0, TEXTURE_SIZE, TEXTURE_SIZE);

    gl->glClearColor(0, 0, 0, 1);
    gl->glClearDepth(0);
    gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    vao->bind();

    program->bind();

    vbo->bind();
    gl->glEnableVertexAttribArray((int)VertexUsage::Position);
    gl->glEnableVertexAttribArray((int)VertexUsage::TexCoord0);
    gl->glVertexAttribPointer((int)VertexUsage::Position, 3, GL_FLOAT, GL_FALSE,
                              5 * sizeof(float), nullptr);
    gl->glVertexAttribPointer((int)VertexUsage::TexCoord0, 2, GL_FLOAT,
                              GL_FALSE, 5 * sizeof(float),
                              reinterpret_cast<void*>(3 * sizeof(float)));

    gl->glDrawArrays(GL_TRIANGLES, 0, 6);

    vbo->release();

    gl->glBindFramebuffer(GL_FRAMEBUFFER, ctx->defaultFramebufferObject());

    // grab pixels to pixmap
    auto img = fbo->toImage();
    img.save("./render.png");

    // save to desktop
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

    // simple setup
    gl->glViewport(0, 0, TEXTURE_SIZE, TEXTURE_SIZE);
    gl->glDisable(GL_BLEND);
    gl->glDisable(GL_DEPTH_TEST);
    gl->glDisable(GL_CULL_FACE);

    // setup vbo
    vao = new QOpenGLVertexArrayObject;
    if (vao->create())
        vao->bind();

    // setup vertex array
    QVector<float> data;
    // TRIANGLE 1
    data.append(-1);
    data.append(-1);
    data.append(0);

    data.append(0);
    data.append(0);

    data.append(1);
    data.append(-1);
    data.append(0);

    data.append(1);
    data.append(0);

    data.append(-1);
    data.append(1);
    data.append(0);

    data.append(0);
    data.append(1);

    // TRIANGLE 2
    data.append(-1);
    data.append(1);
    data.append(0);

    data.append(0);
    data.append(1);

    data.append(1);
    data.append(-1);
    data.append(0);

    data.append(1);
    data.append(0);

    data.append(1);
    data.append(1);
    data.append(0);

    data.append(1);
    data.append(1);

    vbo = new QOpenGLBuffer;
    vbo->create();
    vbo->bind();
    vbo->allocate(data.constData(), data.count() * sizeof(float));
    vbo->release();

    // create fbo
    // https://doc.qt.io/qt-6/qopenglframebufferobject.html
    // https://www.qt.io/blog/2015/09/21/using-modern-opengl-es-features-with-qopenglframebufferobject-in-qt-5-6
    QOpenGLFramebufferObjectFormat fboFormat;
    fboFormat.setInternalTextureFormat(GL_RGBA32F);
    fbo = new QOpenGLFramebufferObject(TEXTURE_SIZE, TEXTURE_SIZE, fboFormat);
    if (!fbo->isValid()) {
        qFatal("FBO could not be created");
    }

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
        for (const auto& node : allocatedNodes)
            freeNodeResources(node);
        allocatedNodes.clear();
        drainRetired();
        for (auto& entry : shaderPrograms)
            delete entry.program;
        shaderPrograms.clear();
        delete checkerProgram;
        checkerProgram = nullptr;
        if (GLsync old = rendersync::publish(nullptr))
            gl->glDeleteSync(old);

        if (fbo) {
            delete fbo;
            fbo = nullptr;
        }

        if (vbo) {
            vbo->destroy();
            delete vbo;
            vbo = nullptr;
        }

        if (vao) {
            vao->destroy();
            delete vao;
            vao = nullptr;
        }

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

void TextureRenderer::update()
{
    if (graphicsLost)
        return;
    if (!renderInFlight && !allocatedNodes.isEmpty())
        freeRemovedNodes();

    if (!project)
        return;

    const int requested = project->textureWidth;
    bool allocationFailed = false;

    // A previous attempt at this size already failed with nowhere to go.
    // Render what has textures (getNextUpdatableNode() skips the rest) and
    // only try allocating again once something has freed memory.
    const bool skipAllocation =
        failedAtResolution == requested &&
        int(project->nodes.size()) >= failedAtNodeCount;
    if (!skipAllocation)
        failedAtResolution = 0;

    // check for nodes that need updating and update
    for (auto& node : project->nodes) {
        if (skipAllocation)
            break;

        // Defensive: a null entry should never reach the map now that lookups
        // use .value() (Step 1), but guard the render loop regardless.
        if (!node)
            continue;

        if (!node->isGraphicsResourcesInitialized()) {
            // create texture
            if (!initializeNodeGraphicsResources(node)) {
                allocationFailed = true;
                break;
            }
        }

        // if the resolution has changed, resize texture
        // Deferred while a render is in flight: the texture/FBO being
        // replaced here may be captured as an input GLuint in the command
        // currently queued/executing on the worker thread. Once that
        // command completes, nodeRendered() re-invokes update(), which will
        // pick this resize back up.
        if (!renderInFlight &&
            (project->textureWidth != node->textureWidth ||
             project->textureHeight != node->textureHeight)) {
            if (!this->createNodeTexture(node)) {
                allocationFailed = true;
                break;
            }

            // clear pixmap and emit thumbnail changed?
        }
    }

    // @texture nodes render with their shader's current program; picking
    // it up here compiles a changed shader once for all of them.
    for (auto& node : project->nodes)
        if (node && node->isShaderInstance() && node->texture)
            node->shader = instanceProgram(node);

    if (allocationFailed) {
        // Out of VRAM part-way through the batch. Retreat to the last size we
        // know fits rather than leaving half the graph unallocated (and, before
        // this path existed, aborting the process outright).
        rollBackResolution(requested);
        return;
    }

    // Only a size every node actually holds is proven to fit. Skipped
    // allocation, or a resize deferred because a render is in flight, leaves
    // some nodes at the old size (or none), and recording `requested` then
    // would make a later failure "roll back" to a size that never fitted.
    const bool allAtRequested = std::all_of(
        project->nodes.begin(), project->nodes.end(),
        [&](const TextureNodePtr& n) {
            return !n || (n->texture && n->textureWidth == requested &&
                          n->textureHeight == project->textureHeight);
        });
    if (!skipAllocation && allAtRequested && lastGoodResolution != requested) {
        lastGoodResolution = requested;
        Telemetry::setTag("texture.resolution", std::to_string(requested));
    }

    if (!renderInFlight)
        this->queueNextNodeToRender();
}

void TextureRenderer::freeNodeResources(const TextureNodePtr& node)
{
    retire(node->texture);
    node->texture = nullptr;
    // A @texture node's program is its shader's, shared.
    if (!node->isShaderInstance())
        retire(node->shader);
    node->shader = nullptr;
    node->textureWidth = 0;
    node->textureHeight = 0;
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

void TextureRenderer::drainRetired()
{
    Q_ASSERT(!renderInFlight);
    qDeleteAll(retiredPrograms);
    retiredPrograms.clear();
    qDeleteAll(retiredTextures);
    retiredTextures.clear();
}

void TextureRenderer::rebuildNodeShader(const TextureNodePtr& node)
{
    if (!node || node->isShaderInstance())
        return;
    ctx->makeCurrent(surface);
    retire(node->shader);
    node->shader = buildShaderForNode(node);
    ctx->doneCurrent();
    node->isDirty = true;
}

void TextureRenderer::freeRemovedNodes()
{
    // Compared by object, not id: undoing a delete recreates the node as a
    // new object with the same id, and the old one is gone for good.
    // A node belongs to the active project or to any texture of the
    // document; switching textures must not free the other textures' renders.
    auto removed = [this](const TextureNodePtr& node) {
        if (project && project->nodes.value(node->id) == node)
            return false;
        for (const auto& t : textures)
            if (t && t->nodes.value(node->id) == node)
                return false;
        return true;
    };
    if (std::none_of(allocatedNodes.begin(), allocatedNodes.end(), removed))
        return;

    ctx->makeCurrent(surface);
    for (int i = allocatedNodes.size() - 1; i >= 0; --i) {
        if (removed(allocatedNodes[i])) {
            freeNodeResources(allocatedNodes[i]);
            allocatedNodes.removeAt(i);
        }
    }
    ctx->doneCurrent();
}

static constexpr int kMinResolution = 32;

void TextureRenderer::rollBackResolution(int requested)
{
    // Failed at the size already known to fit — a node added with VRAM full.
    // Don't downscale the whole project for that; stop retrying instead.
    if (lastGoodResolution == requested) {
        failedAtResolution = requested;
        failedAtNodeCount = int(project->nodes.size());
        if (!renderInFlight)
            this->queueNextNodeToRender();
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
    if (onLoad && !renderInFlight) {
        ctx->makeCurrent(surface);
        for (auto& node : project->nodes) {
            if (node && node->texture) {
                delete node->texture;
                node->texture = nullptr;
            }
        }
        ctx->doneCurrent();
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
        // skipped by getNextUpdatableNode() rather than dereferenced.
        bool fits = true;
        for (auto& node : project->nodes) {
            if (!node)
                continue;
            if (!node->texture || node->textureWidth != fallback ||
                node->textureHeight != fallback) {
                if (!this->createNodeTexture(node)) {
                    fits = false;
                    if (onLoad)
                        break;
                }
            }
            node->isDirty = true;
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
        this->queueNextNodeToRender();
}

void TextureRenderer::updateOld()
{
    if (!project)
        return;

    // check for nodes that need updating and update
    for (auto& node : project->nodes) {
        if (!node->isGraphicsResourcesInitialized()) {
            // create texture
            initializeNodeGraphicsResources(node);
        }

        // if the resolution has changed, resize texture
        if (project->textureWidth != node->textureWidth ||
            project->textureHeight != node->textureHeight) {
            // resize
            // resizeNodeTexture(node);
            node->textureWidth = project->textureWidth;
            node->textureHeight = project->textureHeight;
            QOpenGLFramebufferObjectFormat fboFormat;
            fboFormat.setInternalTextureFormat(GL_RGBA32F);
            node->texture = new QOpenGLFramebufferObject(
                node->textureWidth, node->textureHeight, fboFormat);

            // clear pixmap and emit thumbnail changed?
        }

        // if (node->needsUpdate()) {

        //     // process
        // }
    }

    ctx->makeCurrent(surface);
    // todo: use quota
    while (true) {
        auto nextNode = getNextUpdatableNode();
        if (!nextNode)
            break;

        qDebug() << "Rendering node: " << nextNode->id;
        renderNode(nextNode);

        nextNode->isDirty = false;

        // auto img = nextNode->texture->toImage();
        // emit thumbnailGenerated(nextNode->id,  QPixmap::fromImage(img));

        auto texId = nextNode->texture->texture();
        emit thumbnailGenerated(nextNode->id, texId, QPixmap());
    }

    ctx->doneCurrent();
}

bool TextureRenderer::initializeNodeGraphicsResources(
    const TextureNodePtr& node)
{
    if (!this->createNodeTexture(node))
        return false;

    if (node->isShaderInstance()) {
        node->shader = instanceProgram(node);
        return true;
    }

    // A node whose texture was freed by a resolution fallback keeps its
    // shader; rebuilding would leak the old one.
    if (!node->shader) {
        ctx->makeCurrent(surface);
        node->shader = buildShaderForNode(node);
        ctx->doneCurrent();
    }

    return true;
}

QImage TextureRenderer::readNodeImage(const TextureNodePtr& node)
{
    if (!node || !node->texture || node->textureWidth <= 0 ||
        node->textureHeight <= 0)
        return QImage();

    QOpenGLContext* previous = QOpenGLContext::currentContext();
    QSurface* previousSurface = previous ? previous->surface() : nullptr;

    ctx->makeCurrent(surface);
    rendersync::waitOnCurrentContext();
    QImage image(node->textureWidth, node->textureHeight,
                 QImage::Format_RGBA8888);
    gl->glBindTexture(GL_TEXTURE_2D, node->textureId());
    gl->glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                      image.bits());
    gl->glBindTexture(GL_TEXTURE_2D, 0);
    ctx->doneCurrent();

    if (previous && previousSurface)
        previous->makeCurrent(previousSurface);

    // OpenGL rows are bottom-up
    return image.mirrored(false, true);
}

QByteArray TextureRenderer::readNodePixels(const TextureNodePtr& node)
{
    if (!node || !node->texture || node->textureWidth <= 0 || node->textureHeight <= 0)
        return QByteArray();
    QOpenGLContext* previous = QOpenGLContext::currentContext();
    QSurface* previousSurface = previous ? previous->surface() : nullptr;
    ctx->makeCurrent(surface);
    rendersync::waitOnCurrentContext();
    QByteArray pixels(qsizetype(node->textureWidth) * node->textureHeight * 16, 0);
    gl->glBindTexture(GL_TEXTURE_2D, node->textureId());
    gl->glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, pixels.data());
    gl->glBindTexture(GL_TEXTURE_2D, 0);
    ctx->doneCurrent();
    if (previous && previousSurface)
        previous->makeCurrent(previousSurface);
    return pixels;
}

QStringList TextureRenderer::unfinishedNodes() const
{
    QStringList ids;
    if (!project)
        return ids;
    for (const auto& node : project->nodes)
        if (node && (node->isDirty || !node->texture))
            ids << node->id + " (" + node->typeName + ")";
    return ids;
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

bool TextureRenderer::createNodeTexture(const TextureNodePtr& node)
{
    ctx->makeCurrent(surface);

    // Callers only reach here when !renderInFlight, so this frees at once;
    // through retire() so that stays true if that ever changes.
    retire(node->texture);
    node->texture = nullptr;

    const int width = project->textureWidth;
    const int height = project->textureHeight;

    // Start from a clean slate so the GL_OUT_OF_MEMORY check below can only be
    // reporting on this allocation.
    while (gl->glGetError() != GL_NO_ERROR) {
    }

    // create fbo
    QOpenGLFramebufferObjectFormat fboFormat;
    fboFormat.setInternalTextureFormat(GL_RGBA32F);
    node->texture = new QOpenGLFramebufferObject(width, height, fboFormat);
    node->textureWidth = width;
    node->textureHeight = height;
    if (!allocatedNodes.contains(node))
        allocatedNodes.append(node);

    // Running out of VRAM shows up either as an incomplete FBO or as a
    // GL_OUT_OF_MEMORY left behind by the texture allocation, depending on the
    // driver. 4096x4096 RGBA32F is 256 MiB per node, so a graph of any size at
    // 4K will exhaust a 1-2 GB card — this used to qFatal() and take the whole
    // app down with an unreadable driver-side stack.
    const GLenum err = gl->glGetError();
    const bool failed = !node->texture->isValid() || err == GL_OUT_OF_MEMORY ||
                        shouldFailTextureAllocation(width);

    if (failed) {
        delete node->texture;
        node->texture = nullptr;

        const SystemInfo::GpuMemory mem = SystemInfo::queryGpuMemory();

        ctx->doneCurrent();

        Telemetry::captureException(
            "node texture allocation failed",
            {{"width", (int64_t)width},
             {"height", (int64_t)height},
             {"bytes_per_node", estimatedNodeTextureBytes(width)},
             {"node_count", (int64_t)(project ? project->nodes.size() : 0)},
             {"estimated_total_bytes",
              estimatedNodeTextureBytes(width) *
                  (int64_t)(project ? project->nodes.size() : 0)},
             {"gl_error", (int64_t)err},
             {"vram_known", mem.known},
             {"vram_total_mb", mem.known ? mem.totalKb / 1024 : (int64_t)-1},
             {"vram_available_mb",
              mem.known ? mem.availableKb / 1024 : (int64_t)-1}});

        qWarning("node texture allocation failed at %dx%d (glGetError 0x%04x)",
                 width, height, err);
        return false;
    }

    // make texture wrap
    gl->glBindTexture(GL_TEXTURE_2D, node->textureId());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    gl->glBindTexture(GL_TEXTURE_2D, 0);

    // This texture ID is shared into the render worker's context on another
    // thread; flush so its creation is visible there before it's used.
    gl->glFlush();

    ctx->doneCurrent();

    return true;
}

void TextureRenderer::renderNode(const TextureNodePtr& node)
{
    node->texture->bind();
    gl->glViewport(0, 0, node->textureWidth, node->textureHeight);

    gl->glClearColor(0, 0, 0, 1);
    gl->glClearDepth(0);
    gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    vao->bind();

    auto shader = node->shader;

    if (shader->isLinked()) {
        shader->bind();

        // clear all inputs
        int texIndex = 0;
        for (auto input : node->inputs) {
            gl->glActiveTexture(GL_TEXTURE0 + texIndex);
            gl->glBindTexture(GL_TEXTURE_2D, 0);

            // gl->glUniform1i(node->shader->uniformLocation(input), 0);
            shader->setUniformValue(input.toStdString().c_str(), 0);
            shader->setUniformValue(
                (input + "_connected").toStdString().c_str(), 0);

            texIndex++;
        }

        // pass inputs
        auto nodeInputs = getNodeInputs(node);
        texIndex = 0;
        for (auto nodeInput : nodeInputs) {
            gl->glActiveTexture(GL_TEXTURE0 + texIndex);
            // if (!nodeInput.node->texture->bind())
            //     qFatal("could not bind texture");
            gl->glBindTexture(GL_TEXTURE_2D,
                              nodeInput.node->texture->texture());

            auto name = nodeInput.name;
            // gl->glUniform1i(node->shader->uniformLocation(input), 0);
            shader->setUniformValue(name.toStdString().c_str(), texIndex);
            shader->setUniformValue((name + "_connected").toStdString().c_str(),
                                    1);

            texIndex++;
        }

        // pass seed
        shader->setUniformValue(
            "_seed", (GLfloat)(project->randomSeed + node->randomSeed));

        // texture size
        shader->setUniformValue(
            "_textureSize",
            QVector2D(project->textureWidth, project->textureHeight));

        // pass props
        for (auto prop : node->props) {
            auto propCString = ("prop_" + prop->name.toStdString());
            auto propName = propCString.c_str();
            // qDebug() << "glsl prop: " << propName;
            switch (prop->type) {
            case PropType::Int: {
                auto intVal = ((IntProp*)prop)->value;
                shader->setUniformValue(propName, (GLint)intVal);
            } break;
            case PropType::Float: {
                auto floatVal = ((FloatProp*)prop)->value;
                shader->setUniformValue(propName, (GLfloat)floatVal);
            } break;
            case PropType::Bool: {
                auto boolVal = ((BoolProp*)prop)->value;
                shader->setUniformValue(propName, (GLint)boolVal == true);
            } break;
            case PropType::Enum: {
                auto enumVal = ((EnumProp*)prop)->index;
                shader->setUniformValue(propName, (GLint)enumVal);
            } break;
            case PropType::Color: {
                auto colorVal = ((ColorProp*)prop)->value;
                shader->setUniformValue(
                    propName, QVector4D(colorVal.redF(), colorVal.greenF(),
                                        colorVal.blueF(), colorVal.alphaF()));
            } break;
            case PropType::Gradient:
                // todo: pass gradient
                break;
            }
        }

        // render triangles
        vbo->bind();
        gl->glEnableVertexAttribArray((int)VertexUsage::Position);
        gl->glEnableVertexAttribArray((int)VertexUsage::TexCoord0);
        gl->glVertexAttribPointer((int)VertexUsage::Position, 3, GL_FLOAT,
                                  GL_FALSE, 5 * sizeof(float), nullptr);
        gl->glVertexAttribPointer((int)VertexUsage::TexCoord0, 2, GL_FLOAT,
                                  GL_FALSE, 5 * sizeof(float),
                                  reinterpret_cast<void*>(3 * sizeof(float)));

        gl->glDrawArrays(GL_TRIANGLES, 0, 6);

        vbo->release();
    }

    vao->release();

    // gl->glBindFramebuffer(GL_FRAMEBUFFER,
    // ctx->defaultFramebufferObject());

    // grab pixels to pixmap
    // auto img = node->texture->toImage();
    // img.save(node->id + ".png");

    node->texture->release();
}

void TextureRenderer::initRenderWorker()
{
    renderWorker = new RenderWorker();
    renderWorker->initSurface();

    QObject::connect(renderWorker, &RenderWorker::nodeRendered, this,
                     &TextureRenderer::nodeRendered);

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

bool TextureRenderer::isRenderComplete() const
{
    if (!project || renderInFlight)
        return false;
    for (const auto& node : project->nodes)
        if (node && (node->isDirty || !node->texture))
            return false;
    return true;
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

void TextureRenderer::nodeRendered(const QString& nodeId, GLuint texId,
                                   quintptr fence)
{
    renderInFlight = false;
    if (checkGraphicsReset(nodeId)) {
        // The fence belongs to a dead context; don't wait on or delete it.
        return;
    }

    // The newest fence covers this render and every earlier one; views wait
    // on it before sampling. Free what the finished command was holding on to.
    if (!retiredPrograms.isEmpty() || !retiredTextures.isEmpty() || fence) {
        ctx->makeCurrent(surface);
        if (GLsync old = rendersync::publish(reinterpret_cast<GLsync>(fence)))
            gl->glDeleteSync(old);
        drainRetired();
        ctx->doneCurrent();
    }

    emit thumbnailGenerated(nodeId, texId, QPixmap());
    // update() re-checks pending resizes deferred while a render was in
    // flight, then queues the next node.
    this->update();
    if (project) {
        int total = project->nodes.size();
        int clean = 0;
        // update() may have just queued the next node, which is already
        // flagged clean. Counting it would report the graph finished while
        // its last node is still rendering, and the launcher thumbnail taken
        // on that signal would miss whatever channels that node feeds.
        for (const auto& n : project->nodes)
            if (!n->isDirty && !(renderInFlight && n->id == inFlightNodeId))
                clean++;
        emit renderProgress(clean, total);
    }
}

void TextureRenderer::queueNextNodeToRender()
{
    auto nextNode = getNextUpdatableNode();
    if (!!nextNode) {
        RenderCommand cmd;
        cmd.textureWidth = nextNode->textureWidth;
        cmd.textureHeight = nextNode->textureHeight;
        cmd.fboId = nextNode->texture->handle();
        cmd.textureId = nextNode->textureId();
        cmd.nodeId = nextNode->id;
        cmd.shaderId = nextNode->shader->programId();
        cmd.shaderLinked = nextNode->shader->isLinked();
        cmd.randomSeed = project->randomSeed + nextNode->randomSeed;

        // Custom renderer support
        cmd.renderer = nextNode->createRenderer();
        if (cmd.renderer) {
            cmd.renderData = nextNode->createRenderData();
        }

        // CPU processing support
        cmd.usesCpuProcessing = nextNode->usesCpuProcessing;
        // Keep the node alive for the lifetime of the command (it may still
        // be queued or mid-render on the worker thread if the node is
        // removed from the project in the meantime).
        cmd.nodePtr = nextNode;

        // Uniform names: a @texture node's ports and props are ids, its
        // shader's names are what the program declares.
        cmd.inputNames.clear();
        for (const auto& port : nextNode->inputs)
            cmd.inputNames.append(nextNode->inputUniformName(port));

        // inputs
        auto nodeInputs = getNodeInputs(nextNode);
        for (auto input : nodeInputs) {
            if (nextNode->isInputMissing(input.name))
                continue;
            RenderNodeInput rin;
            rin.nodeId = input.node->id;
            rin.inputName = nextNode->inputUniformName(input.name);
            rin.textureId = input.node->textureId();
            cmd.inputs.append(rin);
        }

        // props
        for (auto prop : nextNode->props) {
            RenderProp rnp;
            rnp.propName = nextNode->propUniformName(prop->name);
            rnp.propType = prop->type;
            rnp.textureId = 0;

            // Upload ImageProp textures to GPU on main thread
            if (prop->type == PropType::Image) {
                auto imageProp = (ImageProp*)prop;

                if (!imageProp->value.isNull()) {
                    ctx->makeCurrent(surface);
                    const bool uploading = imageProp->isTextureDirty() ||
                                           imageProp->getTextureId() == 0;
                    imageProp->updateTexture();

                    rnp.textureId = imageProp->getTextureId();

                    // Shared into the render worker's context on another
                    // thread. A flush isn't enough for the pixel data: the
                    // worker could sample the texture before the upload
                    // landed (a large image read as black or transparent).
                    if (uploading)
                        gl->glFinish();

                    ctx->doneCurrent();
                }
            }
            else {
                rnp.value = prop->getValue();
            }

            cmd.props.append(rnp);
        }

        QQueue<RenderCommand> queue;
        queue.enqueue(cmd);

        // pass to render worker to process
        renderWorker->setRenderQueue(queue);
        renderInFlight = true;
        inFlightNodeId = nextNode->id;

        // mark node as clean before rendering to avoid double-queuing
        nextNode->isDirty = false;

#ifdef RENDER_IN_MAIN_THREAD
        renderWorker->renderNextInQueue();
#endif
    }
}

QVector<NodeInput> TextureRenderer::getNodeInputs(const TextureNodePtr& node)
{
    QVector<NodeInput> inputs;
    for (auto con : project->connections) {
        if (con->rightNode == node) {
            inputs.append({con->leftNode, con->rightNodeInputName});
        }
    }

    return inputs;
}

TextureNodePtr TextureRenderer::getNextUpdatableNode() const
{
    // for each node, if node is dirty and all deps are
    // non-dirty the this is a valid node

    for (auto node : project->nodes) {
        if (!node)
            continue;

        if (!node->isDirty)
            continue;

        // A node whose texture/shader allocation failed has no FBO to render
        // into; queueNextNodeToRender() would dereference it. Skip rather than
        // crash — update() has already reported and rolled back.
        if (!node->isGraphicsResourcesInitialized())
            continue;

        auto hasCleanDeps = true;

        // we have a dirty node, check if all deps are clean
        auto deps = project->getNodeDependencies(node->id);
        for (auto dep : deps) {
            // A null dep means an input connection references a node that no
            // longer exists; treat it as not-yet-renderable rather than
            // dereferencing it.
            if (!dep || dep->isDirty) {
                hasCleanDeps = false;
                break;
            }
        }

        if (hasCleanDeps) {
            return node;
        }
    }

    return TextureNodePtr(nullptr);
}

QOpenGLShaderProgram*
TextureRenderer::buildShaderForNode(const TextureNodePtr& node)
{
    ctx->makeCurrent(surface);

    // Parented to the program so deleting it frees them too.
    auto program = new QOpenGLShaderProgram;
    QOpenGLShader* vshader = new QOpenGLShader(QOpenGLShader::Vertex, program);
    QOpenGLShader* fshader = new QOpenGLShader(QOpenGLShader::Fragment, program);

    // Build input/prop declaration lists for RenderResourceCache helpers
    QStringList inputNames = node->inputs;

    QList<QPair<QString, int>> propTypes;
    for (auto prop : node->props)
        propTypes.append({prop->name, (int)prop->type});

    QString fSource = RenderResourceCache::fragmentPreamble()
                    + RenderResourceCache::randomLib()
                    + RenderResourceCache::gradientLib()
                    + RenderResourceCache::curveLib()
                    + RenderResourceCache::generateInputDeclarations(inputNames)
                    + RenderResourceCache::generatePropDeclarations(propTypes)
                    + "#line 0\n"
                    + node->shaderSource;

    if (!vshader->compileSourceCode(RenderResourceCache::standardVertexSource())) {
        qDebug() << "VERTEX SHADER ERROR";
        qDebug() << vshader->log();
    }

    if (!fshader->compileSourceCode(fSource)) {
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

    ctx->doneCurrent();

    return program;
}
// --- shader textures -----------------------------------------------------------

namespace {
// Makes the renderer's context current for a scope and puts back whatever
// was current before (a widget's, usually), as readNodeImage does.
struct ContextScope {
    QOpenGLContext* previous;
    QSurface* previousSurface;
    QOpenGLContext* ctx;
    ContextScope(QOpenGLContext* c, QSurface* s) : ctx(c)
    {
        previous = QOpenGLContext::currentContext();
        previousSurface = previous ? previous->surface() : nullptr;
        if (previous != ctx)
            ctx->makeCurrent(s);
    }
    ~ContextScope()
    {
        if (previous == ctx)
            return;
        ctx->doneCurrent();
        if (previous && previousSurface)
            previous->makeCurrent(previousSurface);
    }
};
} // namespace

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
    auto* instance = static_cast<ShaderInstanceNode*>(node.data());
    auto shader = instance->shaderTexture.toStrongRef();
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
    bool hasErrors = false;
    for (const auto& p : problems)
        hasErrors |= p.severity == ShaderProblem::Error;
    if (!hasErrors) {
        problems += shadersource::validate(data.definition, data.code);
        for (const auto& p : problems)
            hasErrors |= p.severity == ShaderProblem::Error;
    }
    if (!hasErrors) {
        int codeLine = 0;
        const QString source =
            shadersource::assemble(data.definition, data.code, false, &codeLine);
        ContextScope scope(ctx, surface);
        QString log;
        if (auto* program = linkProgram(source, &log)) {
            retire(entry.program);
            entry.program = program;
        }
        else {
            // glslang passed but the driver didn't: a driver quirk. Show
            // what it said.
            problems += shadersource::parseDriverLog(log, codeLine);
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
