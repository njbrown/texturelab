#include "iblsampler.h"
#include "shadercache.h"
#include <cmath>

#define STB_IMAGE_IMPLEMENTATION
#include "gltf/stb_image.h"

#include <QFile>
#include <QOpenGLBuffer>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions>
#include <QOpenGLShader>
#include <QOpenGLShaderProgram>
#include <QOpenGLTexture>
#include <QOpenGLVertexArrayObject>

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

void createSampleCube(QOpenGLFunctions* gl)
{
    GLuint tex;
    gl->glGenTextures(1, &tex);
    gl->glBindTexture(GL_TEXTURE_CUBE_MAP, tex);

    for (unsigned int i = 0; i < 6; ++i) {
        gl->glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, 256,
                         256, 0, GL_RGB, GL_FLOAT, nullptr);
    }
    gl->glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S,
                        GL_CLAMP_TO_EDGE);
    gl->glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T,
                        GL_CLAMP_TO_EDGE);
    gl->glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R,
                        GL_CLAMP_TO_EDGE);
    gl->glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER,
                        GL_LINEAR_MIPMAP_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    gl->glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
}

IblSampler::IblSampler()
{
    shaderCache = new ShaderCache();
    shaderCache->addShaderFile("fullscreen.vert", ":assets/fullscreen.vert");
    shaderCache->addShaderFile("panorama_to_cubemap.frag",
                               ":assets/panorama_to_cubemap.frag");
    shaderCache->addShaderFile("ibl_filtering.frag",
                               ":assets/ibl_filtering.frag");
}

void IblSampler::releaseResources()
{
    delete framebuffer;
    framebuffer = nullptr;
    if (vao) {
        vao->destroy();
        delete vao;
        vao = nullptr;
    }
    if (vbo) {
        vbo->destroy();
        delete vbo;
        vbo = nullptr;
    }
    delete inputTexture;
    inputTexture = nullptr;

    for (GLuint* id : {&cubemapTextureID, &lambertianTextureID, &ggxTextureID,
                       &ggxLutTextureID}) {
        if (*id) {
            gl->glDeleteTextures(1, id);
            *id = 0;
        }
    }
}

void IblSampler::init(const QString& panoramaPath, const QByteArray& panoramaBytes)
{
    releaseResources();

    // THIS SOLVES THE ISSUE CAUSING BANDING TO SHOW
    // AROUND BRIGHT AREAS NEAR SEEMS IN LAMBERTIAN CUBEMAP!!!
    gl->glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

    mipmapLevels =
        std::floor(std::log2(this->textureSize)) + 1 - this->lowestMipLevel;

    framebuffer = new QOpenGLFramebufferObject(textureSize, textureSize);
    if (!framebuffer->isValid()) {
        qFatal("FBO could not be created");
    }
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

    this->loadPanorama(panoramaPath, panoramaBytes);

    // createSampleCube(gl);

    // cubemapTexture = this->createCubemap(true);
    // lambertianTexture = this->createCubemap(false);
    // ggxTexture = this->createCubemap(true);

    // ggxLutTexture = this->createLut();

    cubemapTextureID = this->createCubemap(true);
    lambertianTextureID = this->createCubemap(false);
    ggxTextureID = this->createCubemap(true);

    ggxLutTextureID = this->createLut();

    // ggxTexture->bind();
    // ggxTexture->generateMipMaps(0);
    // gl->glBindTexture(GL_TEXTURE_CUBE_MAP, ggxTexture->textureId());
    // gl->glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
}

void IblSampler::filterAll()
{
    this->panoramaToCubemap();
    this->cubeMapToLambertian();
    this->cubeMapToGGX();

    this->sampleGGXLut();
    // No Charlie (sheen) cubemap or LUT: no material uses sheen, and they
    // cost a full mip-chained cubemap per environment, filtered on the GUI
    // thread at load.
}

// stbi_loadf_from_memory
// https://stackoverflow.com/questions/32666824/qopengltexture-qt-from-raw-data-freeimage
void IblSampler::loadPanorama(const QString& path, const QByteArray& bytes)
{
    int width = 0, height = 0, numComponents = 0;
    QByteArray byteArray = bytes;
    if (byteArray.isEmpty()) {
        QFile file(path);
        if (file.open(QFile::ReadOnly))
            byteArray = file.readAll();
    }

    float* textureData = byteArray.isEmpty()
                             ? nullptr
                             : stbi_loadf_from_memory((unsigned char*)byteArray.constData(),
                                                      byteArray.length(), &width, &height,
                                                      &numComponents, 3);
    // Embedded files are untrusted: a bad one shows grey, it doesn't abort.
    static float grey[2 * 1 * 3] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
    const bool fallback = !textureData;
    if (fallback) {
        qWarning("Failed to load HDR panorama %s: %s", qPrintable(path),
                 stbi_failure_reason() ? stbi_failure_reason() : "no data");
        textureData = grey;
        width = 2;
        height = 1;
    }

    // qDebug() << "Loaded HDR:" << width << "x" << height
    //          << "components:" << numComponents;

    QOpenGLTexture* text = new QOpenGLTexture(QOpenGLTexture::Target2D);
    text->setMinMagFilters(QOpenGLTexture::LinearMipMapLinear,
                           QOpenGLTexture::Linear);
    text->setWrapMode(QOpenGLTexture::MirroredRepeat);
    text->create();

    // given some `width`, `height` and `data_ptr`
    text->setSize(width, height, 1);
    text->setFormat(QOpenGLTexture::RGB32F);
    text->allocateStorage();
    text->setData(QOpenGLTexture::RGB, QOpenGLTexture::Float32, textureData);

    // Free stb_image buffer after uploading to GPU
    if (!fallback)
        stbi_image_free(textureData);

    inputTexture = text;
}

// https://stackoverflow.com/questions/50666781/create-cubemap-from-qopenglframebuffer

// QOpenGLTexture* IblSampler::createCubemap(bool withMipmaps)
// {
//     auto cubemap = new QOpenGLTexture(QOpenGLTexture::TargetCubeMap);
//     cubemap->create();

//     if (withMipmaps)
//         cubemap->setMinMagFilters(QOpenGLTexture::LinearMipMapLinear,
//                                   QOpenGLTexture::Linear);
//     else
//         cubemap->setMinMagFilters(QOpenGLTexture::Linear,
//                                   QOpenGLTexture::Linear);

//     cubemap->setWrapMode(QOpenGLTexture::ClampToEdge);
//     cubemap->setSize(textureSize, textureSize, 1);

//     // cubemap->setMipLevels()
//     cubemap->setFormat(QOpenGLTexture::RGB16F);
//     cubemap->allocateStorage();

//     cubemap->generateMipMaps(0);
//     // cubemap->bind();
//     // gl->glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
//     // cubemap->release();
//     // cubemap->setMipBaseLevel(0);
//     // cubemap->setMipMaxLevel(11);

//     return cubemap;
// }

// QOpenGLTexture* IblSampler::createLut()
// {
//     auto texture = new QOpenGLTexture(QOpenGLTexture::Target2D);
//     texture->setMinMagFilters(QOpenGLTexture::Linear,
//     QOpenGLTexture::Linear);
//     texture->setWrapMode(QOpenGLTexture::ClampToEdge);
//     texture->create();

//     texture->setSize(textureSize, textureSize, 3);
//     // cubemap->setMipLevels()
//     texture->setFormat(QOpenGLTexture::RGBA32F);
//     texture->allocateStorage();

//     return texture;
// }

GLuint IblSampler::createCubemap(bool withMipmaps)
{
    GLuint tex;
    gl->glGenTextures(1, &tex);
    gl->glBindTexture(GL_TEXTURE_CUBE_MAP, tex);

    for (unsigned int i = 0; i < 6; ++i) {
        gl->glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB32F,
                         textureSize, textureSize, 0, GL_RGB, GL_FLOAT,
                         nullptr);
    }
    gl->glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S,
                        GL_CLAMP_TO_EDGE);
    gl->glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T,
                        GL_CLAMP_TO_EDGE);
    gl->glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R,
                        GL_CLAMP_TO_EDGE);

    if (withMipmaps)
        gl->glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER,
                            GL_LINEAR_MIPMAP_LINEAR);
    else
        gl->glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER,
                            GL_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    if (withMipmaps)
        gl->glGenerateMipmap(GL_TEXTURE_CUBE_MAP);

    return tex;
}

GLuint IblSampler::createLut()
{
    GLuint tex;
    gl->glGenTextures(1, &tex);
    gl->glBindTexture(GL_TEXTURE_2D, tex);

    gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, lutResolution, lutResolution,
                     0, GL_RGBA, GL_FLOAT, nullptr);

    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    return tex;
}

void IblSampler::panoramaToCubemap()
{

    auto vertSource = shaderCache->generateShaderSource("fullscreen.vert");
    auto fragSource =
        shaderCache->generateShaderSource("panorama_to_cubemap.frag");

    auto shader = createShader(vertSource, fragSource);

    // render each face
    for (int i = 0; i < 6; ++i) {
        gl->glBindFramebuffer(GL_FRAMEBUFFER, framebuffer->handle());
        gl->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                   GL_TEXTURE_CUBE_MAP_POSITIVE_X + i,
                                   cubemapTextureID, 0);

        gl->glViewport(0, 0, textureSize, textureSize);
        gl->glClearColor(1.0, 0, 0, 0);
        gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        shader->bind();
        inputTexture->bind(0);

        shader->setUniformValue("u_panorama", 0);
        shader->setUniformValue("u_currentFace", i);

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

    // gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    auto ctx = QOpenGLContext::currentContext();
    gl->glBindFramebuffer(GL_FRAMEBUFFER, ctx->defaultFramebufferObject());

    gl->glBindTexture(GL_TEXTURE_CUBE_MAP, cubemapTextureID);
    gl->glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
    gl->glBindTexture(GL_TEXTURE_CUBE_MAP, 0);

    delete shader;
}

QOpenGLShaderProgram* IblSampler::createShader(const QString& vertSource,
                                               const QString& fragSource)
{
    // Shaders parented to the program; callers delete the program after
    // their one-off pass.
    auto program = new QOpenGLShaderProgram;
    QOpenGLShader* vshader = new QOpenGLShader(QOpenGLShader::Vertex, program);
    QOpenGLShader* fshader = new QOpenGLShader(QOpenGLShader::Fragment, program);

    if (!vshader->compileSourceCode(vertSource)) {
        qDebug() << "VERTEX SHADER ERROR";
        qDebug() << vshader->log();
    }

    if (!fshader->compileSourceCode(fragSource)) {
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

    return program;
}

void IblSampler::applyFilter(int distribution, float roughness,
                             int targetMipLevel, int targetTexture,
                             int sampleCount, float lodBias)
{
    auto currentTextureSize = this->textureSize >> targetMipLevel;

    auto vertSource = shaderCache->generateShaderSource("fullscreen.vert");
    auto fragSource = shaderCache->generateShaderSource("ibl_filtering.frag");

    auto shader = createShader(vertSource, fragSource);

    // render each face
    for (int i = 0; i < 6; ++i) {
        gl->glBindFramebuffer(GL_FRAMEBUFFER, framebuffer->handle());
        gl->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                   GL_TEXTURE_CUBE_MAP_POSITIVE_X + i,
                                   targetTexture, targetMipLevel);

        gl->glBindTexture(GL_TEXTURE_CUBE_MAP, targetTexture);

        gl->glViewport(0, 0, currentTextureSize, currentTextureSize);
        gl->glClearColor(1, 0, 0, 0);
        gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        shader->bind();
        gl->glActiveTexture(GL_TEXTURE0);
        gl->glBindTexture(GL_TEXTURE_CUBE_MAP, cubemapTextureID);
        // cubemapTexture->bind(0);
        shader->setUniformValue("uCubeMap", 0);

        shader->setUniformValue("u_roughness", roughness);
        shader->setUniformValue("u_sampleCount", sampleCount);
        shader->setUniformValue("u_width", textureSize);
        shader->setUniformValue("u_lodBias", lodBias);
        shader->setUniformValue("u_distribution", distribution);
        shader->setUniformValue("u_currentFace", i);
        shader->setUniformValue("u_isGeneratingLUT", 0);
        shader->setUniformValue("u_floatTexture", 1);
        shader->setUniformValue("u_intensityScale", (GLfloat)intensityScale);

        vbo->bind();
        gl->glEnableVertexAttribArray((int)VertexUsage::Position);
        gl->glEnableVertexAttribArray((int)VertexUsage::TexCoord0);
        gl->glVertexAttribPointer((int)VertexUsage::Position, 3, GL_FLOAT,
                                  GL_FALSE, 5 * sizeof(float), nullptr);
        gl->glVertexAttribPointer((int)VertexUsage::TexCoord0, 2, GL_FLOAT,
                                  GL_FALSE, 5 * sizeof(float),
                                  reinterpret_cast<void*>(3 * sizeof(float)));

        gl->glDrawArrays(GL_TRIANGLES, 0, 3);

        vbo->release();
    }

    // gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    auto ctx = QOpenGLContext::currentContext();
    gl->glBindFramebuffer(GL_FRAMEBUFFER, ctx->defaultFramebufferObject());

    // One program per mip level per environment used to be leaked here.
    delete shader;
}

void IblSampler::cubeMapToLambertian()
{
    this->applyFilter(0, 0.0, 0, this->lambertianTextureID,
                      this->lambertianSampleCount);

    gl->glBindTexture(GL_TEXTURE_CUBE_MAP, lambertianTextureID);
    gl->glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
    gl->glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
}

void IblSampler::cubeMapToGGX()
{
    // qDebug() << "MIPMAP LEVELS: " << this->mipmapLevels;
    for (int currentMipLevel = 0; currentMipLevel < this->mipmapLevels;
         ++currentMipLevel) {
        auto roughness = ((float)currentMipLevel) / (this->mipmapLevels - 1.0);

        // qDebug() << "ROUGHNESS: " << roughness << " MIP" << currentMipLevel;
        this->applyFilter(1, roughness, currentMipLevel, this->ggxTextureID,
                          this->ggxSampleCount);
    }
}
void IblSampler::sampleLut(int distribution, int targetTextureId,
                           int currentTextureSize)
{
    auto vertSource = shaderCache->generateShaderSource("fullscreen.vert");
    auto fragSource = shaderCache->generateShaderSource("ibl_filtering.frag");

    auto shader = createShader(vertSource, fragSource);

    // render each face
    gl->glBindFramebuffer(GL_FRAMEBUFFER, framebuffer->handle());
    gl->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, targetTextureId, 0);

    gl->glViewport(0, 0, currentTextureSize, currentTextureSize);
    gl->glClearColor(0, 0, 0, 1);
    gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    shader->bind();
    // cubemapTexture->bind(0);
    gl->glActiveTexture(GL_TEXTURE0);
    gl->glBindTexture(GL_TEXTURE_CUBE_MAP, cubemapTextureID);
    shader->setUniformValue("uCubeMap", 0);

    shader->setUniformValue("u_roughness", 0.0f);
    shader->setUniformValue("u_sampleCount", 512);
    shader->setUniformValue("u_width", 0);
    shader->setUniformValue("u_lodBias", 0.0f);
    shader->setUniformValue("u_distribution", distribution);
    shader->setUniformValue("u_currentFace", 0);
    shader->setUniformValue("u_isGeneratingLUT", 1);
    shader->setUniformValue("u_floatTexture", 1);
    shader->setUniformValue("u_intensityScale", (GLfloat)intensityScale);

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

    // gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    auto ctx = QOpenGLContext::currentContext();
    gl->glBindFramebuffer(GL_FRAMEBUFFER, ctx->defaultFramebufferObject());

    delete shader;
}

// The LUT textures are allocated once in init(); allocating them again here
// leaked 2 x 16 MB per environment load.
void IblSampler::sampleGGXLut()
{
    this->sampleLut(1, this->ggxLutTextureID, this->lutResolution);
}


QVector3D brightestPanoramaDirection(const QByteArray& hdr)
{
    int width = 0, height = 0, components = 0;
    float* data = hdr.isEmpty() ? nullptr
                                : stbi_loadf_from_memory((const unsigned char*)hdr.constData(),
                                                         hdr.size(), &width, &height,
                                                         &components, 3);
    if (!data)
        return QVector3D();

    auto luminance = [&](int x, int y) {
        const float* p = data + 3 * (size_t(y) * width + x);
        return 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2];
    };

    // The brightest block (about 2.8 degrees at 1k) ...
    const int block = qMax(1, width / 128);
    float best = -1.0f;
    int bestX = 0, bestY = 0;
    for (int by = 0; by < height; by += block)
        for (int bx = 0; bx < width; bx += block) {
            float sum = 0.0f;
            int n = 0;
            for (int y = by; y < qMin(by + block, height); ++y)
                for (int x = bx; x < qMin(bx + block, width); ++x, ++n)
                    sum += luminance(x, y);
            if (n && sum / n > best) {
                best = sum / n;
                bestX = bx;
                bestY = by;
            }
        }
    // ... then the brightest pixel in it.
    float peak = -1.0f;
    int px = bestX, py = bestY;
    for (int y = bestY; y < qMin(bestY + block, height); ++y)
        for (int x = bestX; x < qMin(bestX + block, width); ++x)
            if (luminance(x, y) > peak) {
                peak = luminance(x, y);
                px = x;
                py = y;
            }
    stbi_image_free(data);

    // The inverse of panorama_to_cubemap.frag's dirToUV, rows top-down.
    const float u = (px + 0.5f) / width;
    const float v = (py + 0.5f) / height;
    const float phi = (u - 0.5f) * 2.0f * float(M_PI);
    const float theta = v * float(M_PI); // from straight up
    return QVector3D(std::cos(phi) * std::sin(theta), std::cos(theta),
                     std::sin(phi) * std::sin(theta))
        .normalized();
}

QVector3D rotatePanoramaDirection(const QVector3D& d, float rotationDegrees)
{
    // The shaders look up R * view, R = Renderer::envRotationMatrix(), so
    // content at panorama direction d is seen at R^T * d.
    const float rad = rotationDegrees * float(M_PI) / 180.0f;
    const float c = std::cos(rad), s = std::sin(rad);
    return QVector3D(c * d.x() - s * d.z(), d.y(), s * d.x() + c * d.z());
}
