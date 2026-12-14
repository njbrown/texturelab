#pragma once

#include <QList>
#include <QRectF>
#include <QMatrix3x3>
#include <QMatrix4x4>
#include <QStringList>
#include <QVector2D>
#include <QVector3D>
#include <QVector4D>
#include <map>

#include "../viewsettings.h"

class QOpenGLVertexArrayObject;
class QOpenGLBuffer;
class Material;
class QOpenGLFunctions;
class QOpenGLTexture;
class QOpenGLShaderProgram;
class IblSampler;
class ShaderCache;

typedef unsigned int GLuint;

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

enum class MeshType { Generated, Gltf };

class MeshPrivate;
class Mesh {
public:
    Mesh() = default;
    // Frees the owned GL objects (vao, vbos, indexBuffer). Defined in
    // renderer.cpp where those types are complete.
    ~Mesh();
    // Owns raw GL pointers; non-copyable to avoid double-free.
    Mesh(const Mesh&) = delete;
    Mesh& operator=(const Mesh&) = delete;

    QOpenGLVertexArrayObject* vao = nullptr;
    std::map<int, QOpenGLBuffer*> vbos;
    QList<VertexUsage> attribs;

    QOpenGLBuffer* indexBuffer = nullptr;
    // int elementCount;
    int numElements = 0;
    int indexByteOffset;
    int primitiveMode; // GL_TRIANGLES
    int indexType;     // most likely GL_INT or GL_UNSIGNED_INT

    // transformation props
    QMatrix4x4 transform;
    QMatrix3x3 normalMatrix;
    Material* material = nullptr;

    // determines how to render (for now)
    // in the future, all meshes should be rendered the same
    MeshType meshType;
};

struct Material {
    QOpenGLShaderProgram* shader = nullptr;

    GLuint albedoMapId = 0;
    GLuint normalMapId = 0;
    GLuint metalnessMapId = 0;
    GLuint roughnessMapId = 0;
    GLuint heightMapId = 0;
    GLuint aoMapId = 0;
    GLuint alphaMapId = 0;

    // QOpenGLTexture* albedoMap = nullptr;
    // QOpenGLTexture* normalMap = nullptr;
    // QOpenGLTexture* metalnessMap = nullptr;
    // QOpenGLTexture* roughnessMap = nullptr;
    // QOpenGLTexture* heightMap = nullptr;
    // QOpenGLTexture* aoMap = nullptr;
    // QOpenGLTexture* emissiveMap = nullptr;
    // QOpenGLTexture* alphaMap = nullptr;

    QVector4D albedo = QVector4D(1, 1, 1, 1);
    float metalness = 0.0; // Three.js default
    float normalIntensity = 1.0;
    float roughness = 0.5;   // Three.js default
    float heightScale = 0.1; // Three.js displacementScale
    float alpha = 1.0;
    QVector3D emission = QVector3D(1, 1, 1);
    // Repeats of the maps across the surface.
    QVector2D tiling = QVector2D(1, 1);
    bool receiveShadows = true;

    QStringList flags;
    bool needsUpdate = true;
};

// One object of the scene, as the passes draw it.
struct DrawItem {
    Mesh* mesh = nullptr;
    Material* material = nullptr;
    QMatrix4x4 world;
    bool castShadows = true;
};

class Renderer {
public:
    IblSampler* iblSampler;
    ShaderCache* shaderCache;
    QOpenGLFunctions* gl;
    QOpenGLShaderProgram* backgroundShader = nullptr;
    // One post program per tonemapper, built on first use.
    std::map<int, QOpenGLShaderProgram*> postShaders;
    // Punctual lights. The shader is built for their count and the count of
    // shadow casters, so changing either needs Material::needsUpdate
    // (Viewer3D::setLights does that). Set with setLights().
    QList<ViewLight> lights;
    // Per light, the index of its shadow map, -1 for none.
    QList<int> lightShadows;

    // At most this many lights cast shadows (spec §C4); the rest light
    // without. Each map takes a texture unit from 11 up.
    static constexpr int MaxShadowCasters = 4;
    static constexpr int ShadowUnit = 11;
    // A light's depth map, and how to look it up.
    struct ShadowMap {
        GLuint fbo = 0;
        GLuint texture = 0;
        int size = 0;
        QMatrix4x4 matrix;  // world -> texture space (0..1)
        QVector4D params;   // see shadows.glsl
        float perspective = 0.0f;
        // A point light's: a depth cube map of distance over far.
        bool cube = false;
        QVector4D light; // xyz: position, w: far
    };
    QList<ShadowMap> shadowMaps;
    // Depth programs, keyed by displaced (1) and point light (2).
    std::map<int, QOpenGLShaderProgram*> depthPrograms;
    // Pick programs, keyed by whether the mesh is displaced.
    std::map<int, QOpenGLShaderProgram*> pickPrograms;
    // Shadow catcher programs, keyed by their flags.
    std::map<QString, QOpenGLShaderProgram*> catcherPrograms;
    // PBR programs, keyed by their flags: objects with the same maps share
    // one.
    std::map<QString, QOpenGLShaderProgram*> pbrPrograms;

    // Yaw applied to the environment about the up axis, in degrees. Several
    // HDRIs face their darkest quarter at the default camera, so each sky
    // carries a rotation that turns its bright side towards the viewer.
    float envRotation = 0.0f;
    // Scales the image based lighting (0 turns it off).
    float envIntensity = 1.0f;

    void init(QOpenGLFunctions* gl);
    void loadEnvironment(const QString& path, float rotationDegrees = 0.0f,
                         const QByteArray& bytes = QByteArray());
    void setEnvironmentRotation(float degrees);
    // Yaw matrix handed to both the skybox and the IBL lookups so the
    // background and the lighting always agree.
    QMatrix3x3 envRotationMatrix() const;

    void setLights(const QList<ViewLight>& lights);
    int shadowCount() const { return int(shadowMaps.size()); }
    // How many of these lights get a shadow map.
    static int countShadowCasters(const QList<ViewLight>& lights);

    // Renders the shadow maps of the casting lights: the casting items
    // (displaced like the visible ones) seen from each light. Bounds are the
    // casters' sphere; the floor is a receiver, so the depth range includes
    // it. Leaves the framebuffer unbound.
    void renderShadowMaps(const QList<DrawItem>& items, const QVector3D& center, float radius,
                          const ViewFloor& floor);
    void releaseShadowMaps();

    // The shadow catcher floor, blended over the bound target. plane is a
    // 1 x 1 plane in XZ.
    void renderCatcher(Mesh* plane, const ViewFloor& floor, const QMatrix4x4& viewMatrix,
                       const QMatrix4x4& projMatrix);

    // What's under a pixel of a view: 1 an item (`index`), 2 the floor, 0
    // nothing; with the world position and normal there. pixel is in device
    // pixels, from the top left of a view of `size`.
    struct PickHit {
        int object = 0;
        int index = -1;
        QVector3D position;
        QVector3D normal;
    };
    PickHit pick(const QList<DrawItem>& items, Mesh* plane, const ViewFloor& floor,
                 const QMatrix4x4& viewProj, const QSize& size, const QPoint& pixel);

    void renderMesh(Mesh* mesh, Material* material);
    void updateMaterial(Material* material);

    void renderGltfMesh(Mesh* mesh, Material* material, const QVector3D& camPos,
                        const QMatrix4x4& worldMatrix,
                        const QMatrix4x4& viewMatrix,
                        const QMatrix4x4& projMatrix);

    // The environment behind the model, into the bound (HDR) target. Draws
    // nothing for the flat and transparent modes, which post composites.
    void renderBackground(const ViewSettings& settings,
                          const QMatrix4x4& viewMatrix,
                          const QMatrix4x4& projMatrix);

    // Tonemaps the resolved HDR texture into the bound target, compositing a
    // flat background. checker: a transparent background shows a
    // checkerboard (on screen) instead of writing alpha (captures).
    // tile: the part of the whole image being drawn (render tiles), in 0..1
    // with y up.
    // sharpen: apply the sharpen here (the screen); captures sharpen their
    // final, downsampled pixels instead (Viewer3D::renderImage).
    void renderPost(const ViewSettings& settings, GLuint sceneTexture, bool checker,
                    const QRectF& tile = QRectF(0, 0, 1, 1), bool sharpen = false);

private:
    QOpenGLShaderProgram* postShader(ViewSettings::Tonemapper tonemapper);
    QOpenGLShaderProgram* depthProgram(bool displaced, bool cube);
    QOpenGLShaderProgram* meshProgram(std::map<int, QOpenGLShaderProgram*>& cache, bool displaced,
                                      const QString& frag, const QStringList& extraFlags = {},
                                      int key = -1);
    // The light flags (USE_PUNCTUAL, LIGHT_COUNT, SHADOW_COUNT).
    QStringList lightFlags() const;
    // Light uniforms and the shadow maps, for a bound program.
    void setLightUniforms(QOpenGLShaderProgram* shader);
    // Draws a mesh's triangles; its VAO is bound and released here.
    void drawMesh(Mesh* mesh);
};

Mesh* loadMeshFromRc(const QString& path);
