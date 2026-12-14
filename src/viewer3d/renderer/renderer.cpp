#include "renderer.h"
#include "../gltf/gltf.cpp"
#include "../iblsampler.h"
#include "../shadercache.h"

#include <QFile>
#include <QtMath>
#include <cmath>
#include <iostream>

#include <QMatrix4x4>
#include <QOpenGLBuffer>
#include <QOpenGLContext>
#include <QOpenGLDebugLogger>
#include <QOpenGLExtraFunctions>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLTexture>
#include <QOpenGLVertexArrayObject>

#define TINYGLTF_IMPLEMENTATION
#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_INCLUDE_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#include "../gltf/tiny_gltf.h"

class MeshPrivate {
public:
    tinygltf::Primitive primitive;
    tinygltf::Accessor indexAccessor;
};

Mesh::~Mesh()
{
    // For glTF meshes, indexBuffer aliases one of the vbos entries (see
    // loadMeshFromRc), so delete it only if it isn't already owned by vbos.
    bool indexAliased = false;
    for (auto& kv : vbos) {
        if (kv.second == indexBuffer)
            indexAliased = true;
        delete kv.second;
    }
    if (indexBuffer && !indexAliased)
        delete indexBuffer;
    delete vao;
    // material is not owned by the mesh (shared, owned by Viewer3D) — not freed.
}

void Renderer::init(QOpenGLFunctions* gl)
{
    this->gl = gl;

    // init shader cache
    shaderCache = new ShaderCache();
    shaderCache->addShaderFile("animation.glsl", ":assets/animation.glsl");
    shaderCache->addShaderFile("brdf.glsl", ":assets/brdf.glsl");
    shaderCache->addShaderFile("functions.glsl", ":assets/functions.glsl");
    shaderCache->addShaderFile("iridiscence.glsl", ":assets/iridiscence.glsl");
    shaderCache->addShaderFile("ibl.glsl", ":assets/ibl.glsl");
    shaderCache->addShaderFile("material_info.glsl",
                               ":assets/material_info.glsl");
    shaderCache->addShaderFile("pbr.frag", ":assets/pbr.frag");
    shaderCache->addShaderFile("primitive.vert", ":assets/primitive.vert");
    shaderCache->addShaderFile("punctual.glsl", ":assets/punctual.glsl");
    shaderCache->addShaderFile("textures.glsl", ":assets/textures.glsl");
    shaderCache->addShaderFile("tonemapping.glsl", ":assets/tonemapping.glsl");
    shaderCache->addShaderFile("fullscreen.vert", ":assets/fullscreen.vert");
    shaderCache->addShaderFile("background.frag", ":assets/background.frag");
    shaderCache->addShaderFile("post.frag", ":assets/post.frag");
    shaderCache->addShaderFile("shadows.glsl", ":assets/shadows.glsl");
    shaderCache->addShaderFile("shadow.frag", ":assets/shadow.frag");
    shaderCache->addShaderFile("catcher.frag", ":assets/catcher.frag");
    shaderCache->addShaderFile("pick.frag", ":assets/pick.frag");

    // init ibls
    iblSampler = new IblSampler();
    iblSampler->gl = gl;
}

void Renderer::loadEnvironment(const QString& path, float rotationDegrees, const QByteArray& bytes)
{
    this->envRotation = rotationDegrees;
    iblSampler->init(path, bytes);
    iblSampler->filterAll();
}

void Renderer::setEnvironmentRotation(float degrees)
{
    this->envRotation = degrees;
}

QMatrix3x3 Renderer::envRotationMatrix() const
{
    const float rad = qDegreesToRadians(envRotation);
    const float c = std::cos(rad);
    const float s = std::sin(rad);

    // Row-major yaw about the up (Y) axis. The shaders apply it to the lookup
    // direction, which turns the environment itself by the same angle: content
    // sitting at azimuth a ends up seen at azimuth a + envRotation.
    const float values[9] = {c, 0.0f, s, 0.0f, 1.0f, 0.0f, -s, 0.0f, c};
    return QMatrix3x3(values);
}

void Renderer::renderMesh(Mesh* mesh, Material* material) {}

void Renderer::updateMaterial(Material* material)
{
    // Programs are shared through pbrPrograms, which owns them.
    material->shader = nullptr;

    // flags
    QStringList flags;

    // the default
    // todo: make this dynamic instead of using flags
    flags << "USE_IBL 1";

    // determine attribs from mesh
    flags << "HAS_NORMAL_VEC3 1";
    flags << "HAS_TEXCOORD_0_VEC2 1";
    flags << "HAS_TANGENT_VEC4 1";

    flags << "DEBUG_NONE 1"; // IMPORTANT!! caused many headaches..
    flags << "DEBUG DEBUG_NONE";

    if (material->albedoMapId != 0)
        flags << "HAS_BASE_COLOR_MAP 1";
    if (material->normalMapId != 0)
        flags << "HAS_NORMAL_MAP 1";
    if (material->metalnessMapId != 0)
        flags << "HAS_METALNESS_MAP 1";
    if (material->roughnessMapId != 0)
        flags << "HAS_ROUGHNESS_MAP 1";
    if (material->heightMapId != 0)
        flags << "HAS_HEIGHT_MAP 1";
    if (material->aoMapId != 0)
        flags << "HAS_OCCLUSION_MAP 1";
    if (material->alphaMapId != 0)
        flags << "HAS_ALPHA_MAP 1";
    // flags << "HAS_NORMAL_MAP 1";
    // flags << "HAS_ROUGHNESS_MAP 1";
    // flags << "HAS_METALNESS_MAP 1";
    // flags << "HAS_METALLIC_ROUGHNESS_MAP 1";
    // flags << "HAS_EMISSIVE_MAP 1";
    flags << "MATERIAL_METALLICROUGHNESS 1"; // MR mode

    flags << lightFlags();

    // blending
    flags << "ALPHAMODE_OPAQUE 0";
    flags << "ALPHAMODE_MASK 1";
    flags << "ALPHAMODE_BLEND 2";
    flags << "ALPHAMODE ALPHAMODE_BLEND";

    // Linear HDR out: the post pass tonemaps the model and the background
    // together (spec §C4), with exposure.
    flags << "LINEAR_OUTPUT 1";

    auto& cached = pbrPrograms[flags.join('|')];
    if (cached) {
        material->shader = cached;
        material->needsUpdate = false;
        return;
    }

    // build shader
    auto vertShader =
        shaderCache->generateShaderSource("primitive.vert", flags);
    auto fragShader = shaderCache->generateShaderSource("pbr.frag", flags);

    // qDebug() << "Generated shader with flags:" << flags;
    // qDebug() << fragShader;

    auto shader = new QOpenGLShaderProgram;
    shader->bind();
    shader->addShaderFromSourceCode(QOpenGLShader::Vertex, vertShader);
    shader->addShaderFromSourceCode(QOpenGLShader::Fragment, fragShader);

    shader->bindAttributeLocation("a_position", (int)VertexUsage::Position);
    shader->bindAttributeLocation("a_normal", (int)VertexUsage::Normal);
    shader->bindAttributeLocation("a_tangent", (int)VertexUsage::Tangent);
    shader->bindAttributeLocation("a_color_0", (int)VertexUsage::Color);
    shader->bindAttributeLocation("a_texcoord_0", (int)VertexUsage::TexCoord0);
    shader->bindAttributeLocation("a_texcoord_1", (int)VertexUsage::TexCoord1);

    shader->link();

    cached = shader;
    material->shader = shader;
    material->needsUpdate = false;
}

#define BUFFER_OFFSET(i) ((char*)NULL + (i))
bool loadGltfModel(tinygltf::Model& model, const QString& filename);

// https://github.com/syoyo/tinygltf/blob/release/examples/basic/main.cpp
Mesh* loadMeshFromRc(const QString& path)
{
    auto gl = QOpenGLContext::currentContext()->functions();

    tinygltf::Model model;
    if (!loadGltfModel(model, path)) {
        return nullptr;
    }

    // just convert the first mesh
    if (model.meshes.size() == 0)
        return nullptr;

    auto mesh = model.meshes[0];

    auto vao = new QOpenGLVertexArrayObject(nullptr);
    vao->create();
    vao->bind();

    std::map<int, QOpenGLBuffer*> vbos;

    // upload all model buffer views into GPU memory
    for (size_t i = 0; i < model.bufferViews.size(); ++i) {
        const tinygltf::BufferView& bufferView = model.bufferViews[i];
        if (bufferView.target == 0) { // TODO impl drawarrays
            std::cout << "WARN: bufferView.target is zero" << std::endl;
            continue; // Unsupported bufferView.
        }

        const tinygltf::Buffer& buffer = model.buffers[bufferView.buffer];
        std::cout << "bufferview.target " << bufferView.target << std::endl;

        // vertex or index buffer
        auto vbo = new QOpenGLBuffer((QOpenGLBuffer::Type)bufferView.target);
        vbo->create();
        vbo->bind();
        vbo->setUsagePattern(QOpenGLBuffer::StaticDraw);
        vbo->allocate(&buffer.data.at(0) + bufferView.byteOffset,
                      bufferView.byteLength);
        vbo->release();

        vbos[i] = vbo;
    }

    tinygltf::Primitive primitive = mesh.primitives[0];
    tinygltf::Accessor indexAccessor = model.accessors[primitive.indices];
    QList<VertexUsage> attribs;

    // assign vertex channels to buffers
    for (auto& attrib : primitive.attributes) {
        tinygltf::Accessor accessor = model.accessors[attrib.second];
        int byteStride =
            accessor.ByteStride(model.bufferViews[accessor.bufferView]);
        // glBindBuffer(GL_ARRAY_BUFFER, vbos[accessor.bufferView]);
        vbos[accessor.bufferView]->bind();

        int size = 1;
        if (accessor.type != TINYGLTF_TYPE_SCALAR) {
            size = accessor.type;
        }

        int vaa = -1;
        if (attrib.first.compare("POSITION") == 0)
            vaa = (int)VertexUsage::Position;
        if (attrib.first.compare("NORMAL") == 0)
            vaa = (int)VertexUsage::Normal;
        if (attrib.first.compare("TANGENT") == 0)
            vaa = (int)VertexUsage::Tangent;
        if (attrib.first.compare("TEXCOORD_0") == 0)
            vaa = (int)VertexUsage::TexCoord0;
        if (attrib.first.compare("TEXCOORD_1") == 0)
            vaa = (int)VertexUsage::TexCoord1;
        if (attrib.first.compare("TEXCOORD_2") == 0)
            vaa = (int)VertexUsage::TexCoord2;
        if (vaa > -1) {
            gl->glEnableVertexAttribArray(vaa);
            gl->glVertexAttribPointer(vaa, size, accessor.componentType,
                                      accessor.normalized ? GL_TRUE : GL_FALSE,
                                      byteStride,
                                      BUFFER_OFFSET(accessor.byteOffset));
            attribs.append((VertexUsage)vaa);
        }
        else
            std::cout << "vaa missing: " << attrib.first << std::endl;
    }

    vao->release();

    Mesh* finalMesh = new Mesh;
    finalMesh->vao = vao;
    finalMesh->vbos = vbos;
    finalMesh->attribs = attribs;

    finalMesh->indexBuffer = vbos.at(indexAccessor.bufferView);
    // finalMesh->primitive = primitive;
    // finalMesh->indexAccessor = indexAccessor;
    finalMesh->primitiveMode = primitive.mode;
    finalMesh->numElements = indexAccessor.count;
    finalMesh->indexType = indexAccessor.componentType;
    finalMesh->indexByteOffset = indexAccessor.byteOffset;

    return finalMesh;
}

// https://github.com/KhronosGroup/glTF-Sample-Viewer/blob/glTF-WebGL-PBR/mesh.js#L113
// https://github.com/KhronosGroup/glTF-Sample-Viewer/blob/master/source/Renderer/renderer.js
// Re-sends the enable state of every attribute array a mesh uses, right after
// its VAO is bound for a draw.
//
// On NVIDIA 535 (Linux) the GPU-side enable bit of an attribute of this VAO
// can go stale while glGetVertexAttribiv still reports it enabled. It happens
// when Qt's OpenGL paint engine, which drives the graph and 2D views in their
// own contexts on this thread and reserves attribute 2 for its opacity array,
// draws between two frames of ours in a particular interleaving (easy to hit
// while a project loads). The sphere then samples every map at the corner
// texel and renders as one flat colour. A disable/enable pair forces the
// state out again; a plain re-enable, a glVertexAttribPointer re-spec or a
// VAO rebind is elided as redundant and does not fix it.
static void reassertAttribArrays(QOpenGLFunctions* gl, const Mesh* mesh)
{
    for (VertexUsage usage : mesh->attribs) {
        gl->glDisableVertexAttribArray((int)usage);
        gl->glEnableVertexAttribArray((int)usage);
    }
}

void Renderer::renderGltfMesh(Mesh* mesh, Material* material,
                              const QVector3D& camPos,
                              const QMatrix4x4& worldMatrix,
                              const QMatrix4x4& viewMatrix,
                              const QMatrix4x4& projMatrix)
{
    if (!mesh || !material)
        return;

    // setup material
    auto mat = material;
    if (mat->needsUpdate) {
        this->updateMaterial(mat);
    }

    auto shader = mat->shader;
    shader->bind();

    QMatrix4x4 mvp;
    mvp.setToIdentity();
    mvp = projMatrix * viewMatrix * worldMatrix;

    auto modelInverse = worldMatrix.inverted();
    auto normalMatrix = modelInverse.transposed();

    shader->setUniformValue("u_ViewProjectionMatrix", projMatrix * viewMatrix);
    shader->setUniformValue("u_ModelMatrix", worldMatrix);
    shader->setUniformValue("u_NormalMatrix", normalMatrix);
    shader->setUniformValue("u_Exposure", 1.0f);
    shader->setUniformValue("u_Camera", camPos);

    // default mat props
    shader->setUniformValue("u_BaseColorFactor", material->albedo);
    // Match Three.js: factor 1.0 when map present, otherwise use material value
    shader->setUniformValue("u_MetallicFactor", material->metalnessMapId != 0
                                                    ? 1.0f
                                                    : material->metalness);
    shader->setUniformValue("u_RoughnessFactor", material->roughnessMapId != 0
                                                     ? 1.0f
                                                     : material->roughness);
    shader->setUniformValue("u_EmissiveStrength", 0.f);
    shader->setUniformValue("u_NormalScale", material->normalIntensity);
    // uv sets
    shader->setUniformValue("u_BaseColorUVSet", 0);
    shader->setUniformValue("u_NormalUVSet", 0);
    shader->setUniformValue("u_MetalnessUVSet", 0);
    shader->setUniformValue("u_RoughnessUVSet", 0);
    shader->setUniformValue("u_EmissiveUVSet", 0);
    shader->setUniformValue("u_MetallicRoughnessUVSet", 0);

    auto bindLinear = [&](GLuint texId) {
        gl->glBindTexture(GL_TEXTURE_2D, texId);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    };

    shader->setUniformValue("u_BaseColorSampler", 0);
    gl->glActiveTexture(GL_TEXTURE0);
    bindLinear(mat->albedoMapId);

    shader->setUniformValue("u_NormalSampler", 1);
    gl->glActiveTexture(GL_TEXTURE1);
    bindLinear(mat->normalMapId);

    shader->setUniformValue("u_MetalnessSampler", 2);
    gl->glActiveTexture(GL_TEXTURE2);
    bindLinear(mat->metalnessMapId);

    shader->setUniformValue("u_RoughnessSampler", 3);
    gl->glActiveTexture(GL_TEXTURE3);
    bindLinear(mat->roughnessMapId);

    shader->setUniformValue("u_HeightSampler", 4);
    gl->glActiveTexture(GL_TEXTURE4);
    bindLinear(mat->heightMapId);

    shader->setUniformValue("u_HeightScale", material->heightScale);
    shader->setUniformValue("u_UVTiling", material->tiling);
    shader->setUniformValue("u_IgnoreShadows", material->receiveShadows ? 0.0f : 1.0f);

    shader->setUniformValue("u_OcclusionSampler", 5);
    gl->glActiveTexture(GL_TEXTURE5);
    bindLinear(mat->aoMapId);
    shader->setUniformValue("u_OcclusionUVSet", 0);
    shader->setUniformValue("u_OcclusionStrength", 1.0f);

    shader->setUniformValue("u_AlphaSampler", 6);
    gl->glActiveTexture(GL_TEXTURE6);
    bindLinear(mat->alphaMapId);
    shader->setUniformValue("u_AlphaUVSet", 0);

    // albedo
    // mainProgram->setUniformValue("u_BaseColorFactor", mat->albedo);
    // shader->setUniformValue("u_BaseColorSampler", 0);
    // mat->albedoMap->bind(0);
    // shader->setUniformValue("u_NormalSampler", 1);
    // mat->normalMap->bind(1);
    // shader->setUniformValue("u_MetalnessSampler", 2);
    // mat->metalnessMap->bind(2);
    // shader->setUniformValue("u_RoughnessSampler", 3);
    // mat->roughnessMap->bind(3);

    // pbr maps - they start at 8
    // https://github.com/KhronosGroup/glTF-Sample-Viewer/blob/master/source/Renderer/renderer.js#L732
    shader->setUniformValue("u_LambertianEnvSampler", 8);
    // iblSampler->lambertianTexture->bind(8);
    gl->glActiveTexture(GL_TEXTURE0 + 8);
    gl->glBindTexture(GL_TEXTURE_CUBE_MAP, iblSampler->lambertianTextureID);
    shader->setUniformValue("u_GGXEnvSampler", 9);
    // iblSampler->ggxTexture->bind(9);
    gl->glActiveTexture(GL_TEXTURE0 + 9);
    gl->glBindTexture(GL_TEXTURE_CUBE_MAP, iblSampler->ggxTextureID);
    shader->setUniformValue("u_GGXLUT", 10);
    // iblSampler->ggxLutTexture->bind(10);
    gl->glActiveTexture(GL_TEXTURE0 + 10);
    gl->glBindTexture(GL_TEXTURE_2D, iblSampler->ggxLutTextureID);
    // Units 11 and 12 used to hold the Charlie (sheen) maps, which no
    // material reads. Free for shadow maps (spec §C4).

    shader->setUniformValue("u_MipCount", iblSampler->mipmapLevels);

    shader->setUniformValue("u_EnvRotation", envRotationMatrix());
    shader->setUniformValue("u_EnvIntensity", envIntensity);

    setLightUniforms(shader);

    drawMesh(mesh);
}

void Renderer::drawMesh(Mesh* mesh)
{
    mesh->vao->bind();
    reassertAttribArrays(gl, mesh);
    mesh->indexBuffer->bind();
    gl->glDrawElements(mesh->primitiveMode, mesh->numElements, mesh->indexType,
                       BUFFER_OFFSET(mesh->indexByteOffset));
    mesh->vao->release();
}

bool loadGltfModel(tinygltf::Model& model, const QString& filename)
{
    QFile file(filename);
    if (!file.open(QIODevice::ReadOnly)) {
        qDebug() << "filenot opened \n";
        return false;
    }

    auto text = file.readAll().toStdString();

    tinygltf::TinyGLTF loader;
    std::string err;
    std::string warn;

    bool res = loader.LoadASCIIFromString(&model, &err, &warn, text.c_str(),
                                          text.length(), "");
    // bool res = loader.LoadASCIIFromFile(&model, &err, &warn, text.c_str(),
    //                                     text.length());
    if (!warn.empty()) {
        std::cout << "WARN: " << warn << std::endl;
    }

    if (!err.empty()) {
        std::cout << "ERR: " << err << std::endl;
    }

    if (!res)
        std::cout << "Failed to load glTF: " << filename.toStdString()
                  << std::endl;
    else
        std::cout << "Loaded glTF: " << filename.toStdString() << std::endl;

    return res;
}

static QOpenGLShaderProgram* buildProgram(ShaderCache* cache, const QString& vert,
                                          const QString& frag, const QStringList& flags)
{
    auto* program = new QOpenGLShaderProgram();
    program->addShaderFromSourceCode(QOpenGLShader::Vertex,
                                     cache->generateShaderSource(vert, flags));
    program->addShaderFromSourceCode(QOpenGLShader::Fragment,
                                     cache->generateShaderSource(frag, flags));
    if (!program->link())
        qWarning() << "viewer3d: shader link failed:" << frag << program->log();
    return program;
}

void Renderer::renderBackground(const ViewSettings& settings,
                                const QMatrix4x4& viewMatrix,
                                const QMatrix4x4& projMatrix)
{
    if (!settings.hasEnvironmentBackground() || !iblSampler)
        return;
    if (!backgroundShader)
        backgroundShader =
            buildProgram(shaderCache, "fullscreen.vert", "background.frag", {});

    const bool blurred = settings.background == ViewSettings::Background::Blurred;
    const GLuint cubemap = blurred ? iblSampler->ggxTextureID : iblSampler->cubemapTextureID;
    const float maxLod = qMax(0, iblSampler->mipmapLevels - 1);
    const float lod = blurred ? qBound(0.0f, settings.backgroundBlur, 1.0f) * maxLod : 0.0f;

    // The view's rotation only: the sky is infinitely far away.
    QMatrix4x4 rotation(viewMatrix.toGenericMatrix<3, 3>());
    const QMatrix4x4 invViewProj = (projMatrix * rotation).inverted();

    backgroundShader->bind();
    backgroundShader->setUniformValue("u_invViewProj", invViewProj);
    backgroundShader->setUniformValue("u_envRotation", envRotationMatrix());
    backgroundShader->setUniformValue("u_lod", lod);
    backgroundShader->setUniformValue("u_intensity", settings.environmentIntensity);
    backgroundShader->setUniformValue("u_environmentMap", 0);
    gl->glActiveTexture(GL_TEXTURE0);
    gl->glBindTexture(GL_TEXTURE_CUBE_MAP, cubemap);

    gl->glDisable(GL_DEPTH_TEST);
    gl->glDepthMask(GL_FALSE);
    gl->glDrawArrays(GL_TRIANGLES, 0, 3);
    gl->glDepthMask(GL_TRUE);
    gl->glEnable(GL_DEPTH_TEST);
    backgroundShader->release();
}

QOpenGLShaderProgram* Renderer::postShader(ViewSettings::Tonemapper tonemapper)
{
    auto& program = postShaders[int(tonemapper)];
    if (program)
        return program;
    QStringList flags;
    switch (tonemapper) {
    case ViewSettings::Tonemapper::Aces:
        // What the model always used, now for the background too.
        flags << "TONEMAP_ACES_HILL_EXPOSURE_BOOST 1";
        break;
    case ViewSettings::Tonemapper::Neutral:
        flags << "TONEMAP_KHR_PBR_NEUTRAL 1";
        break;
    case ViewSettings::Tonemapper::None:
        flags << "TONEMAP_NONE 1";
        break;
    }
    program = buildProgram(shaderCache, "fullscreen.vert", "post.frag", flags);
    return program;
}

static QVector3D displayColor(const QColor& c)
{
    return QVector3D(c.redF(), c.greenF(), c.blueF());
}

void Renderer::renderPost(const ViewSettings& settings, GLuint sceneTexture, bool checker,
                          const QRectF& tile, bool sharpen)
{
    auto* program = postShader(settings.tonemapper);
    int mode = 0;
    switch (settings.background) {
    case ViewSettings::Background::Color:
        mode = 1;
        break;
    case ViewSettings::Background::Gradient:
        mode = 2;
        break;
    case ViewSettings::Background::Transparent:
        mode = 3;
        break;
    default:
        break;
    }

    program->bind();
    program->setUniformValue("u_scene", 0);
    program->setUniformValue("u_background", mode);
    program->setUniformValue("u_color", displayColor(settings.backgroundColor));
    program->setUniformValue("u_gradientTop", displayColor(settings.gradientTop));
    program->setUniformValue("u_gradientBottom", displayColor(settings.gradientBottom));
    program->setUniformValue("u_checker", checker);
    program->setUniformValue("u_tile", QVector4D(tile.x(), tile.y(), tile.width(), tile.height()));
    program->setUniformValue("u_Exposure", float(std::pow(2.0, settings.exposure)));
    program->setUniformValue("u_vignette", qBound(0.0f, settings.vignette, 1.0f));
    program->setUniformValue("u_sharpen", sharpen ? qBound(0.0f, settings.sharpen, 1.0f) : 0.0f);
    gl->glActiveTexture(GL_TEXTURE0);
    gl->glBindTexture(GL_TEXTURE_2D, sceneTexture);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    gl->glDisable(GL_DEPTH_TEST);
    gl->glDisable(GL_BLEND);
    gl->glDrawArrays(GL_TRIANGLES, 0, 3);
    program->release();
}

// ---------------------------------------------------------------------------
// Lights and shadows (spec §C4)

#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_TEXTURE_COMPARE_MODE
#define GL_TEXTURE_COMPARE_MODE 0x884C
#endif
#ifndef GL_TEXTURE_COMPARE_FUNC
#define GL_TEXTURE_COMPARE_FUNC 0x884D
#endif
#ifndef GL_COMPARE_REF_TO_TEXTURE
#define GL_COMPARE_REF_TO_TEXTURE 0x884E
#endif

int Renderer::countShadowCasters(const QList<ViewLight>& lights)
{
    int count = 0;
    for (const ViewLight& light : lights)
        if (light.castsShadow())
            ++count;
    return qMin(count, int(MaxShadowCasters));
}

void Renderer::setLights(const QList<ViewLight>& newLights)
{
    lights = newLights;
    lightShadows.clear();
    int next = 0;
    for (const ViewLight& light : lights)
        lightShadows << (light.castsShadow() && next < MaxShadowCasters ? next++ : -1);
}

QStringList Renderer::lightFlags() const
{
    QStringList flags;
    if (lights.isEmpty())
        return flags;
    flags << "USE_PUNCTUAL 1";
    flags << QString("LIGHT_COUNT %1").arg(lights.size());
    const int shadows = countShadowCasters(lights);
    if (shadows > 0)
        flags << QString("SHADOW_COUNT %1").arg(shadows);
    // Point lights' slots hold cube maps.
    for (int i = 0; i < lights.size(); ++i) {
        const int slot = lightShadows.value(i, -1);
        if (slot >= 0 && lights[i].type == ViewLight::Type::Point)
            flags << QString("SHADOW_CUBE%1 1").arg(slot);
    }
    return flags;
}

void Renderer::setLightUniforms(QOpenGLShaderProgram* shader)
{
    for (int i = 0; i < lights.size(); ++i) {
        const ViewLight& light = lights[i];
        const QString n = QString("u_Lights[%1].").arg(i);
        auto set = [&](const char* field, const auto& value) {
            shader->setUniformValue((n + field).toLatin1().constData(), value);
        };
        set("direction", light.direction.normalized());
        // The shader's "unlimited" is a negative range.
        set("range", light.range > 0.0f ? light.range : -1.0f);
        set("color", light.color);
        set("intensity", light.intensity);
        set("position", light.position);
        const float outer = qBound(1.0f, light.outerAngle, 89.0f);
        const float inner = qBound(0.0f, light.innerAngle, outer - 0.5f);
        set("innerConeCos", float(std::cos(qDegreesToRadians(inner))));
        set("outerConeCos", float(std::cos(qDegreesToRadians(outer))));
        set("type", int(light.type));
        const int shadow = i < lightShadows.size() ? lightShadows[i] : -1;
        set("shadow", shadow < shadowMaps.size() ? shadow : -1);
    }

    const int count = countShadowCasters(lights);
    for (int k = 0; k < count && k < shadowMaps.size(); ++k) {
        const ShadowMap& map = shadowMaps[k];
        shader->setUniformValue(QString("u_ShadowMap%1").arg(k).toLatin1().constData(),
                                ShadowUnit + k);
        gl->glActiveTexture(GL_TEXTURE0 + ShadowUnit + k);
        gl->glBindTexture(map.cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D, map.texture);
        shader->setUniformValue(QString("u_ShadowLight[%1]").arg(k).toLatin1().constData(),
                                map.light);
        shader->setUniformValue(QString("u_ShadowMatrix[%1]").arg(k).toLatin1().constData(),
                                map.matrix);
        shader->setUniformValue(QString("u_ShadowParams[%1]").arg(k).toLatin1().constData(),
                                map.params);
        shader->setUniformValue(
            QString("u_ShadowPerspective[%1]").arg(k).toLatin1().constData(), map.perspective);
    }
    gl->glActiveTexture(GL_TEXTURE0);
}

static QStringList meshFlags()
{
    return {"HAS_NORMAL_VEC3 1", "HAS_TEXCOORD_0_VEC2 1", "HAS_TANGENT_VEC4 1"};
}

static void bindMeshAttributes(QOpenGLShaderProgram* shader)
{
    shader->bindAttributeLocation("a_position", (int)VertexUsage::Position);
    shader->bindAttributeLocation("a_normal", (int)VertexUsage::Normal);
    shader->bindAttributeLocation("a_tangent", (int)VertexUsage::Tangent);
    shader->bindAttributeLocation("a_texcoord_0", (int)VertexUsage::TexCoord0);
}

QOpenGLShaderProgram* Renderer::meshProgram(std::map<int, QOpenGLShaderProgram*>& cache,
                                           bool displaced, const QString& frag,
                                           const QStringList& extraFlags, int key)
{
    auto& program = cache[key >= 0 ? key : int(displaced)];
    if (program)
        return program;
    QStringList flags = meshFlags() + extraFlags;
    if (displaced)
        flags << "HAS_HEIGHT_MAP 1";
    program = new QOpenGLShaderProgram();
    program->addShaderFromSourceCode(QOpenGLShader::Vertex,
                                     shaderCache->generateShaderSource("primitive.vert", flags));
    program->addShaderFromSourceCode(QOpenGLShader::Fragment,
                                     shaderCache->generateShaderSource(frag, flags));
    bindMeshAttributes(program);
    if (!program->link())
        qWarning() << "viewer3d: program link failed:" << frag << program->log();
    return program;
}

QOpenGLShaderProgram* Renderer::depthProgram(bool displaced, bool cube)
{
    return meshProgram(depthPrograms, displaced, "shadow.frag",
                       cube ? QStringList{"POINT_SHADOW 1"} : QStringList{},
                       int(displaced) | (cube ? 2 : 0));
}

void Renderer::releaseShadowMaps()
{
    auto* extra = QOpenGLContext::currentContext()->extraFunctions();
    for (ShadowMap& map : shadowMaps) {
        extra->glDeleteFramebuffers(1, &map.fbo);
        gl->glDeleteTextures(1, &map.texture);
    }
    shadowMaps.clear();
}

// A shadow map's matrices: the light's view and projection, fitted around
// the caster's bounding sphere, with the depth range stretched to reach the
// floor so it can receive.
static bool fitShadow(const ViewLight& light, const QVector3D& center, float radius,
                      const ViewFloor& floor, QMatrix4x4& view, QMatrix4x4& proj,
                      float& texelScale, int resolution)
{
    const QVector3D dir = light.direction.lengthSquared() > 0 ? light.direction.normalized()
                                                              : QVector3D(0, -1, 0);
    const QVector3D up = std::abs(dir.y()) > 0.99f ? QVector3D(0, 0, 1) : QVector3D(0, 1, 0);

    QVector3D eye;
    if (light.type == ViewLight::Type::Directional)
        eye = center - dir * radius * 4.0f;
    else
        eye = light.position;
    view.setToIdentity();
    view.lookAt(eye, eye + dir, up);

    // Depth range: the caster's sphere and the floor's corners, as seen
    // along the light (distance in front of the eye).
    float nearest = -(view.map(center).z()) - radius;
    float farthest = -(view.map(center).z()) + radius;
    if (floor.enabled) {
        const float h = floor.size * 0.5f;
        for (float x : {-h, h})
            for (float z : {-h, h}) {
                const float d = -view.map(QVector3D(x, floor.height, z)).z();
                nearest = qMin(nearest, d);
                farthest = qMax(farthest, d);
            }
    }
    if (farthest <= 0.0f)
        return false; // everything is behind the light

    proj.setToIdentity();
    if (light.type == ViewLight::Type::Directional) {
        const float margin = radius * 0.02f;
        proj.ortho(-radius, radius, -radius, radius, nearest - margin, farthest + margin);
        texelScale = 2.0f * radius / resolution;
    }
    else {
        const float outer = qBound(1.0f, light.outerAngle, 89.0f);
        // A little wider than the cone, so the filter has texels at its edge.
        const float fov = qMin(170.0f, outer * 2.0f + 4.0f);
        // Near as far out as it can be (depth precision), but never past
        // the caster.
        const float nearPlane = qMax(0.05f, nearest * 0.9f);
        proj.perspective(fov, 1.0f, nearPlane, farthest * 1.02f + 0.01f);
        texelScale = 2.0f * std::tan(qDegreesToRadians(fov * 0.5f)) / resolution;
    }
    return true;
}

void Renderer::renderShadowMaps(const QList<DrawItem>& items, const QVector3D& center,
                                float radius, const ViewFloor& floor)
{
    auto* extra = QOpenGLContext::currentContext()->extraFunctions();
    const int count = countShadowCasters(lights);

    // One map per casting light; rebuild a target only when its size changes.
    while (shadowMaps.size() > count) {
        ShadowMap map = shadowMaps.takeLast();
        extra->glDeleteFramebuffers(1, &map.fbo);
        gl->glDeleteTextures(1, &map.texture);
    }
    while (shadowMaps.size() < count)
        shadowMaps << ShadowMap();

    // The casters, into whatever target is bound.
    auto drawCasters = [&](const QMatrix4x4& viewProj, bool cube, const QVector4D& lightPos) {
        // Both faces cast (planes are open); the offset and the receiver's
        // bias keep surfaces from shadowing themselves.
        gl->glEnable(GL_DEPTH_TEST);
        gl->glDepthFunc(GL_LESS);
        gl->glDisable(GL_CULL_FACE);
        gl->glDisable(GL_BLEND);
        gl->glEnable(GL_POLYGON_OFFSET_FILL);
        gl->glPolygonOffset(1.5f, 2.0f);
        for (const DrawItem& item : items) {
            if (!item.mesh || !item.castShadows)
                continue;
            const Material* material = item.material;
            const bool displaced = material && material->heightMapId != 0;
            auto* program = depthProgram(displaced, cube);
            program->bind();
            program->setUniformValue("u_ViewProjectionMatrix", viewProj);
            program->setUniformValue("u_ModelMatrix", item.world);
            program->setUniformValue("u_NormalMatrix", item.world.inverted().transposed());
            if (cube)
                program->setUniformValue("u_ShadowLight", lightPos);
            if (displaced) {
                program->setUniformValue("u_HeightSampler", 4);
                program->setUniformValue("u_HeightScale", material->heightScale);
                program->setUniformValue("u_UVTiling", material->tiling);
                gl->glActiveTexture(GL_TEXTURE4);
                gl->glBindTexture(GL_TEXTURE_2D, material->heightMapId);
                gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                gl->glActiveTexture(GL_TEXTURE0);
            }
            drawMesh(item.mesh);
            program->release();
        }
        gl->glDisable(GL_POLYGON_OFFSET_FILL);
    };
    auto clearDepth = [&]() {
        gl->glDepthMask(GL_TRUE);
        gl->glClearDepthf(1.0f);
        gl->glClear(GL_DEPTH_BUFFER_BIT);
    };

    int slot = 0;
    for (int i = 0; i < lights.size() && slot < count; ++i) {
        if (lightShadows.value(i, -1) != slot)
            continue;
        const ViewLight& light = lights[i];
        ShadowMap& map = shadowMaps[slot++];
        const bool cube = light.type == ViewLight::Type::Point;
        // Cube faces are smaller: six of them, and each covers 90 degrees.
        const int size = cube ? qBound(128, light.shadow.resolution / 2, 1024)
                              : qBound(256, light.shadow.resolution, 2048);
        if (map.size != size || map.cube != cube) {
            if (map.fbo) {
                extra->glDeleteFramebuffers(1, &map.fbo);
                gl->glDeleteTextures(1, &map.texture);
            }
            const GLenum target = cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
            gl->glGenTextures(1, &map.texture);
            gl->glBindTexture(target, map.texture);
            if (cube)
                for (int face = 0; face < 6; ++face)
                    gl->glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_DEPTH_COMPONENT24,
                                     size, size, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
            else
                gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, size, size, 0,
                                 GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
            // Linear plus comparison: each lookup is a 2x2 PCF already.
            gl->glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            gl->glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            gl->glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            gl->glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            if (cube)
                gl->glTexParameteri(target, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
            gl->glTexParameteri(target, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
            gl->glTexParameteri(target, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
            gl->glBindTexture(target, 0);

            extra->glGenFramebuffers(1, &map.fbo);
            extra->glBindFramebuffer(GL_FRAMEBUFFER, map.fbo);
            extra->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                          cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X : GL_TEXTURE_2D,
                                          map.texture, 0);
            const GLenum none = GL_NONE;
            extra->glDrawBuffers(1, &none);
            extra->glReadBuffer(GL_NONE);
            if (extra->glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                qWarning() << "viewer3d: shadow map target incomplete";
            map.size = size;
            map.cube = cube;
        }

        extra->glBindFramebuffer(GL_FRAMEBUFFER, map.fbo);
        gl->glViewport(0, 0, size, size);

        if (cube) {
            // Far enough for the casters and the floor; distances are
            // stored over it.
            float farthest = (center - light.position).length() + radius;
            if (floor.enabled) {
                const float h = floor.size * 0.5f;
                for (float x : {-h, h})
                    for (float z : {-h, h})
                        farthest = qMax(farthest,
                                        (QVector3D(x, floor.height, z) - light.position).length());
            }
            const float farPlane = farthest * 1.02f + 0.01f;
            map.light = QVector4D(light.position, farPlane);
            map.params = QVector4D(qMax(0.0f, light.shadow.softness), 1.0f / size,
                                   qMax(0.0f, light.shadow.bias), 2.0f / size);
            map.perspective = 1.0f;
            map.matrix.setToIdentity();

            QMatrix4x4 proj;
            proj.perspective(90.0f, 1.0f, qMin(0.05f, farPlane * 0.01f), farPlane);
            // The GL cube map face order and orientation.
            static const QVector3D dirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0},
                                              {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
            static const QVector3D ups[6] = {{0, -1, 0}, {0, -1, 0}, {0, 0, 1},
                                             {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};
            for (int face = 0; face < 6; ++face) {
                extra->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                              GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, map.texture, 0);
                clearDepth();
                QMatrix4x4 view;
                view.lookAt(light.position, light.position + dirs[face], ups[face]);
                drawCasters(proj * view, true, map.light);
            }
            continue;
        }

        QMatrix4x4 view, proj;
        float texelScale = 0.0f;
        const bool inFront = fitShadow(light, center, radius, floor, view, proj, texelScale, size);
        QMatrix4x4 bias;
        bias.translate(0.5f, 0.5f, 0.5f);
        bias.scale(0.5f);
        map.matrix = bias * proj * view;
        map.params = QVector4D(qMax(0.0f, light.shadow.softness), 1.0f / size,
                               qMax(0.0f, light.shadow.bias), texelScale);
        map.perspective = light.type == ViewLight::Type::Directional ? 0.0f : 1.0f;
        map.light = QVector4D();
        clearDepth();
        if (inFront)
            drawCasters(proj * view, false, QVector4D());
    }
    extra->glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::renderCatcher(Mesh* plane, const ViewFloor& floor, const QMatrix4x4& viewMatrix,
                             const QMatrix4x4& projMatrix)
{
    if (!plane || !floor.enabled || floor.opacity <= 0.0f)
        return;
    const QStringList flags = meshFlags() + lightFlags();
    const QString key = flags.join('|');
    auto& program = catcherPrograms[key];
    if (!program) {
        program = new QOpenGLShaderProgram();
        program->addShaderFromSourceCode(
            QOpenGLShader::Vertex, shaderCache->generateShaderSource("primitive.vert", flags));
        program->addShaderFromSourceCode(
            QOpenGLShader::Fragment, shaderCache->generateShaderSource("catcher.frag", flags));
        bindMeshAttributes(program);
        if (!program->link())
            qWarning() << "viewer3d: catcher program link failed:" << program->log();
    }

    QMatrix4x4 world;
    world.translate(0.0f, floor.height, 0.0f);
    world.scale(floor.size, 1.0f, floor.size);

    program->bind();
    program->setUniformValue("u_ViewProjectionMatrix", projMatrix * viewMatrix);
    program->setUniformValue("u_ModelMatrix", world);
    program->setUniformValue("u_NormalMatrix", world.inverted().transposed());
    program->setUniformValue("u_LambertianEnvSampler", 8);
    gl->glActiveTexture(GL_TEXTURE0 + 8);
    gl->glBindTexture(GL_TEXTURE_CUBE_MAP, iblSampler->lambertianTextureID);
    program->setUniformValue("u_EnvRotation", envRotationMatrix());
    program->setUniformValue("u_EnvIntensity", envIntensity);
    program->setUniformValue("u_Opacity", qBound(0.0f, floor.opacity, 1.0f));
    setLightUniforms(program);

    // Darken what's behind, and add coverage to alpha (premultiplied).
    gl->glEnable(GL_DEPTH_TEST);
    gl->glDepthMask(GL_FALSE);
    gl->glDisable(GL_CULL_FACE);
    gl->glEnable(GL_BLEND);
    QOpenGLContext::currentContext()->extraFunctions()->glBlendFuncSeparate(
        GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    drawMesh(plane);
    gl->glDisable(GL_BLEND);
    gl->glDepthMask(GL_TRUE);
    program->release();
}

Renderer::PickHit Renderer::pick(const QList<DrawItem>& items, Mesh* plane,
                                 const ViewFloor& floor, const QMatrix4x4& viewProj,
                                 const QSize& size, const QPoint& pixel)
{
    PickHit hit;
    if (size.isEmpty())
        return hit;
    auto* extra = QOpenGLContext::currentContext()->extraFunctions();

    // A 1 x 1 target, with the projection zoomed onto the pixel: the clip
    // space is scaled about the pixel's centre so it fills the viewport.
    const float cx = (pixel.x() + 0.5f) / size.width() * 2.0f - 1.0f;
    const float cy = 1.0f - (pixel.y() + 0.5f) / size.height() * 2.0f;
    const QMatrix4x4 zoom(size.width(), 0, 0, -size.width() * cx, //
                          0, size.height(), 0, -size.height() * cy, //
                          0, 0, 1, 0, //
                          0, 0, 0, 1);
    const QMatrix4x4 pickViewProj = zoom * viewProj;

    GLuint fbo = 0, color = 0, depth = 0;
    gl->glGenTextures(1, &color);
    gl->glBindTexture(GL_TEXTURE_2D, color);
    gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 1, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl->glGenRenderbuffers(1, &depth);
    gl->glBindRenderbuffer(GL_RENDERBUFFER, depth);
    gl->glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 1, 1);
    extra->glGenFramebuffers(1, &fbo);
    extra->glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    extra->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    extra->glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);

    gl->glViewport(0, 0, 1, 1);
    gl->glEnable(GL_DEPTH_TEST);
    gl->glDepthFunc(GL_LESS);
    gl->glDepthMask(GL_TRUE);
    gl->glDisable(GL_CULL_FACE);
    gl->glDisable(GL_BLEND);

    float values[2][4] = {};
    for (int mode = 0; mode < 2; ++mode) {
        gl->glClearColor(0, 0, 0, 0);
        gl->glClearDepthf(1.0f);
        gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        auto draw = [&](Mesh* m, const QMatrix4x4& world, const Material* material, float id) {
            const bool displaced = material && material->heightMapId != 0;
            auto* program = meshProgram(pickPrograms, displaced, "pick.frag");
            program->bind();
            program->setUniformValue("u_ViewProjectionMatrix", pickViewProj);
            program->setUniformValue("u_ModelMatrix", world);
            program->setUniformValue("u_NormalMatrix", world.inverted().transposed());
            program->setUniformValue("u_ObjectId", id);
            program->setUniformValue("u_Mode", mode);
            if (displaced) {
                program->setUniformValue("u_HeightSampler", 4);
                program->setUniformValue("u_HeightScale", material->heightScale);
                program->setUniformValue("u_UVTiling", material->tiling);
                gl->glActiveTexture(GL_TEXTURE4);
                gl->glBindTexture(GL_TEXTURE_2D, material->heightMapId);
                gl->glActiveTexture(GL_TEXTURE0);
            }
            drawMesh(m);
            program->release();
        };
        // Ids: items from 1, the floor after them.
        for (int i = 0; i < items.size(); ++i)
            if (items[i].mesh)
                draw(items[i].mesh, items[i].world, items[i].material, float(i + 1));
        if (plane && floor.enabled) {
            QMatrix4x4 world;
            world.translate(0.0f, floor.height, 0.0f);
            world.scale(floor.size, 1.0f, floor.size);
            draw(plane, world, nullptr, float(items.size() + 1));
        }
        gl->glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, values[mode]);
    }

    extra->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    extra->glDeleteFramebuffers(1, &fbo);
    gl->glDeleteRenderbuffers(1, &depth);
    gl->glDeleteTextures(1, &color);

    const int id = qRound(values[0][3]);
    if (id >= 1 && id <= items.size()) {
        hit.object = 1;
        hit.index = id - 1;
    }
    else if (id == items.size() + 1) {
        hit.object = 2;
    }
    if (hit.object != 0) {
        hit.position = QVector3D(values[0][0], values[0][1], values[0][2]);
        hit.normal = QVector3D(values[1][0], values[1][1], values[1][2]).normalized();
    }
    return hit;
}
