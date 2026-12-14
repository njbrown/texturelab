#pragma once

#include <QList>
#include <QMap>
#include <QHash>
#include <QPair>
#include <QSize>
#include <QOpenGLFunctions>
#include <QString>
#include <QStringList>
#include <memory>

class QOpenGLFunctions_3_2_Core;
class QOpenGLVertexArrayObject;
class QOpenGLBuffer;
class QOpenGLShaderProgram;

// Input texture binding passed to custom renderers
struct NodeInputBinding {
    QString name;
    GLuint textureId;
};

// Base class for node-specific render data.
// Nodes subclass this to carry parameters to the render thread.
// Must not reference GPU resources — only plain values.
struct NodeRenderData {
    virtual ~NodeRenderData() = default;
};

// Worker-owned GPU resource pool.
// Manages intermediate textures and compiled shaders.
// All methods must be called on the render thread with GL context active.
class RenderResourceCache {
public:
    RenderResourceCache() = default;

    void init(QOpenGLFunctions_3_2_Core* glFuncs, GLuint fboId);
    void cleanup();

    // The parameters every texture in the pipeline is expected to carry.
    // Node shaders sample at exact texel centres, so NEAREST is the correct
    // default; CLAMP_TO_EDGE is the default because shaders that want to tile
    // fract() their own coordinates.
    static void applyDefaultTextureParams(QOpenGLFunctions_3_2_Core* gl,
                                          GLuint textureId);

    // --- Intermediate textures ---
    // Pooled textures are reset to the default parameters on acquire, so a
    // renderer can never inherit filtering or wrapping left behind by whoever
    // used the texture last.
    GLuint acquireTexture(int width, int height);

    // Called before each custom render with its output resolution. Pooled
    // textures belong to the output resolution they were last used at, so
    // smaller per-pass sizes (Auto Levels' reduction chain) go with it.
    // Free textures of the kMaxPoolResolutions most recently used
    // resolutions are kept, while those of resolutions other than the
    // current one stay under kOtherResolutionsBudget bytes; the least
    // recently used go first. Switching between open textures of different
    // sizes then reuses their pools instead of rebuilding them.
    void trimPool(int width, int height);
    static constexpr int kMaxPoolResolutions = 3;
    static constexpr qint64 kOtherResolutionsBudget = 512ll * 1024 * 1024;

    // For tests: pooled textures (free or in use), and the resolutions they
    // belong to.
    int pooledTextureCount() const { return int(texturePool.size()); }
    QList<QSize> pooledResolutions() const;
    void releaseTexture(GLuint textureId);
    void releaseAllTextures();

    // --- Shader cache (raw GLSL) ---
    GLuint getOrCompileShader(const QString& key,
                              const QString& vertexSource,
                              const QString& fragmentSource);

    // --- Shader cache (node-style with standard wrapping) ---
    // Wraps processSource with random lib, gradient lib, input/prop declarations.
    // propTypes: list of (name, PropType::Value as int) pairs.
    GLuint compileNodeShader(const QString& key,
                             const QString& processSource,
                             const QStringList& inputNames,
                             const QList<QPair<QString, int>>& propTypes);

    // --- FBO ---
    GLuint fboId() const { return m_fboId; }
    void bindFboToTexture(GLuint textureId);

    // Standard vertex shader source (shared across all node shaders)
    static QString standardVertexSource();

    // Shader source building blocks — public so other renderers can reuse them
    static QString fragmentPreamble();
    static QString randomLib();
    static QString gradientLib();
    static QString curveLib();
    static QString generateInputDeclarations(const QStringList& inputNames);
    static QString generatePropDeclarations(
        const QList<QPair<QString, int>>& propTypes);

private:
    QOpenGLFunctions_3_2_Core* gl = nullptr;
    GLuint m_fboId = 0;

    struct CachedTexture {
        GLuint id = 0;
        int width = 0;
        int height = 0;
        bool inUse = false;
        // The output resolution it was last acquired for.
        QSize resolution;
    };
    QList<CachedTexture> texturePool;
    // The output resolution of the render in progress, and when each
    // resolution was last rendered at (a counter, bigger is more recent).
    QSize poolResolution;
    quint64 poolTick = 0;
    QHash<QSize, quint64> resolutionLastUsed;

    QMap<QString, QOpenGLShaderProgram*> shaderCache;
};

// View into the worker's GL state, passed to renderers at render time.
// Provides helpers for common rendering operations.
struct NodeRenderContext {
    QOpenGLFunctions_3_2_Core* gl;
    RenderResourceCache* cache;

    // The first output; every output, in the node's port order.
    GLuint outputTextureId;
    QList<GLuint> outputTextureIds;
    int textureWidth;
    int textureHeight;
    float randomSeed;

    QList<NodeInputBinding> inputs;

    QOpenGLVertexArrayObject* vao;
    QOpenGLBuffer* vbo;

    // Set by useShader() when given a program that failed to build.
    bool shaderFailed = false;

    // Texture bound to the named input, or 0 if it isn't connected. Use this
    // rather than indexing `inputs`: their order follows the project's
    // connection map, not the node's input declaration order.
    GLuint inputTexture(const QString& name) const;

    // Bind shader, set viewport, set _textureSize and _seed uniforms
    void useShader(GLuint programId);

    // Bind a texture to a sampler uniform
    void bindTexture(GLuint programId, const QString& uniformName,
                     GLuint textureId, int unit);

    // Draw a fullscreen quad using the currently bound shader
    void drawQuad();
};

// Temporarily re-parameterises a texture — LINEAR for bilinear taps, REPEAT
// for wrapping, a mipmap filter for cone taps — and puts the pipeline defaults
// back as they were when it goes out of scope (not the pool's defaults: an
// input may be an image or another renderer's texture with its own).
//
// Prefer this over hand-written glTexParameteri pairs. Input textures belong
// to the node upstream and outlive the renderer that borrowed them, so a
// missed restore silently changes how some unrelated node is sampled later;
// with the guard the restore cannot be skipped, including on an early return.
class ScopedTextureParams {
public:
    ScopedTextureParams(QOpenGLFunctions_3_2_Core* glFuncs, GLuint textureId,
                        GLint minFilter, GLint magFilter,
                        GLint wrap = GL_CLAMP_TO_EDGE);
    ~ScopedTextureParams();

    ScopedTextureParams(const ScopedTextureParams&) = delete;
    ScopedTextureParams& operator=(const ScopedTextureParams&) = delete;

private:
    QOpenGLFunctions_3_2_Core* gl;
    GLuint tex;
    GLint saved[4] = {GL_NEAREST, GL_NEAREST, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
};

// Abstract base for custom node renderers.
// Subclass this to implement multi-pass or custom rendering logic.
// The worker delegates to render() instead of the standard single-pass path.
class NodeTextureRenderer {
public:
    virtual ~NodeTextureRenderer() = default;

    // Called on the render thread with full GL context.
    // Must write final result to context.outputTextureId.
    virtual void render(NodeRenderContext& context,
                        const NodeRenderData& data) = 0;
};
