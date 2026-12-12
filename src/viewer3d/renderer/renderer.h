#pragma once

#include <QList>
#include <QMatrix3x3>
#include <QMatrix4x4>
#include <QStringList>
#include <QVector3D>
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

    QStringList flags;
    bool needsUpdate = true;
};

class Renderer {
public:
    IblSampler* iblSampler;
    ShaderCache* shaderCache;
    QOpenGLFunctions* gl;
    QOpenGLShaderProgram* backgroundShader = nullptr;
    // One post program per tonemapper, built on first use.
    std::map<int, QOpenGLShaderProgram*> postShaders;
    // Punctual lights. The shader is built for their count, so changing the
    // count needs Material::needsUpdate (Viewer3D::setLights does that).
    QList<ViewLight> lights;

    // Yaw applied to the environment about the up axis, in degrees. Several
    // HDRIs face their darkest quarter at the default camera, so each sky
    // carries a rotation that turns its bright side towards the viewer.
    float envRotation = 0.0f;
    // Scales the image based lighting (0 turns it off).
    float envIntensity = 1.0f;

    void init(QOpenGLFunctions* gl);
    void loadEnvironment(const QString& path, float rotationDegrees = 0.0f);
    void setEnvironmentRotation(float degrees);
    // Yaw matrix handed to both the skybox and the IBL lookups so the
    // background and the lighting always agree.
    QMatrix3x3 envRotationMatrix() const;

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
    void renderPost(const ViewSettings& settings, GLuint sceneTexture,
                    bool checker);

private:
    QOpenGLShaderProgram* postShader(ViewSettings::Tonemapper tonemapper);
};

Mesh* loadMeshFromRc(const QString& path);
