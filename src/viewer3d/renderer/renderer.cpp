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

    // init ibls
    iblSampler = new IblSampler();
    iblSampler->gl = gl;
}

void Renderer::loadEnvironment(const QString& path, float rotationDegrees)
{
    this->envRotation = rotationDegrees;
    iblSampler->init(path);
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
    // Called from paintGL with the context current, so free it now;
    // deleteLater() could run with no (or another) context current.
    delete material->shader;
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

    // Enable punctual lighting (matches Three.js) - toggleable
    if (this->usePunctualLights) {
        flags << "USE_PUNCTUAL 1";
        flags << "LIGHT_COUNT 3";
    }

    // blending
    flags << "ALPHAMODE_OPAQUE 0";
    flags << "ALPHAMODE_MASK 1";
    flags << "ALPHAMODE_BLEND 2";
    flags << "ALPHAMODE ALPHAMODE_BLEND";

    // Linear HDR out: the post pass tonemaps the model and the background
    // together (spec §C4), with exposure.
    flags << "LINEAR_OUTPUT 1";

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

    // Setup punctual lights (matches Three.js setupLighting) - conditional
    if (this->usePunctualLights) {
        // Three.js uses brightness = 2 multiplier
        // Back light: 0.225 * 2 = 0.45 at (2.6, 1, 3)
        shader->setUniformValue("u_Lights[0].direction", QVector3D(0, 0, 0));
        shader->setUniformValue("u_Lights[0].range", -1.0f); // unlimited
        shader->setUniformValue("u_Lights[0].color",
                                QVector3D(1, 1, 1)); // white
        shader->setUniformValue("u_Lights[0].intensity", 0.45f);
        shader->setUniformValue("u_Lights[0].position",
                                QVector3D(2.6f, 1.0f, 3.0f));
        shader->setUniformValue("u_Lights[0].innerConeCos", 0.0f);
        shader->setUniformValue("u_Lights[0].outerConeCos", 0.0f);
        shader->setUniformValue("u_Lights[0].type", 0); // Directional

        // Key light: 0.375 * 2 = 0.75 at (-2, -1, 0)
        shader->setUniformValue("u_Lights[1].direction", QVector3D(0, 0, 0));
        shader->setUniformValue("u_Lights[1].range", -1.0f);
        shader->setUniformValue("u_Lights[1].color", QVector3D(1, 1, 1));
        shader->setUniformValue("u_Lights[1].intensity", 0.75f);
        shader->setUniformValue("u_Lights[1].position",
                                QVector3D(-2.0f, -1.0f, 0.0f));
        shader->setUniformValue("u_Lights[1].innerConeCos", 0.0f);
        shader->setUniformValue("u_Lights[1].outerConeCos", 0.0f);
        shader->setUniformValue("u_Lights[1].type", 0);

        // Fill light: 0.75 * 2 = 1.5 at (3, 3, 2)
        shader->setUniformValue("u_Lights[2].direction", QVector3D(0, 0, 0));
        shader->setUniformValue("u_Lights[2].range", -1.0f);
        shader->setUniformValue("u_Lights[2].color", QVector3D(1, 1, 1));
        shader->setUniformValue("u_Lights[2].intensity", 1.5f);
        shader->setUniformValue("u_Lights[2].position",
                                QVector3D(3.0f, 3.0f, 2.0f));
        shader->setUniformValue("u_Lights[2].innerConeCos", 0.0f);
        shader->setUniformValue("u_Lights[2].outerConeCos", 0.0f);
        shader->setUniformValue("u_Lights[2].type", 0);
    }

    // render mesh
    mesh->vao->bind();
    reassertAttribArrays(gl, mesh);
    // tinygltf::Primitive primitive = mesh->primitive;
    // tinygltf::Accessor indexAccessor = mesh->indexAccessor;

    // glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, vbos.at(indexAccessor.bufferView));
    mesh->indexBuffer->bind();

    // gl->glEnableVertexAttribArray((int)VertexUsage::Position);
    // gl->glEnableVertexAttribArray((int)VertexUsage::Normal);
    // gl->glEnableVertexAttribArray((int)VertexUsage::Tangent);
    // gl->glEnableVertexAttribArray((int)VertexUsage::TexCoord0);

    // glDrawElements(primitive.mode, indexAccessor.count,
    //                indexAccessor.componentType,
    //                BUFFER_OFFSET(indexAccessor.byteOffset));

    glDrawElements(mesh->primitiveMode, mesh->numElements, mesh->indexType,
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

void Renderer::renderPost(const ViewSettings& settings, GLuint sceneTexture, bool checker)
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
    program->setUniformValue("u_Exposure", float(std::pow(2.0, settings.exposure)));
    gl->glActiveTexture(GL_TEXTURE0);
    gl->glBindTexture(GL_TEXTURE_2D, sceneTexture);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    gl->glDisable(GL_DEPTH_TEST);
    gl->glDisable(GL_BLEND);
    gl->glDrawArrays(GL_TRIANGLES, 0, 3);
    program->release();
}
