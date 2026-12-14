#pragma once

#include <QOpenGLContext>
#include <QVector3D>

class QOpenGLFramebufferObject;
class QOpenGLFunctions;
class QOpenGLTexture;
class QOpenGLBuffer;
class QOpenGLVertexArrayObject;
class ShaderCache;
class QOpenGLShaderProgram;

// reference:
// https://github.com/KhronosGroup/glTF-Sample-Viewer/blob/master/source/ibl_sampler.js

class IblSampler {
public:
    QOpenGLFunctions* gl;

    int textureSize = 256;
    int ggxSampleCount = 1024;
    int lambertianSampleCount = 2048;
    float lodBias = 0.0;
    int lowestMipLevel = 4;
    int lutResolution = 1024;
    float intensityScale = 1.0;

    int mipmapLevels = -1;

    // QOpenGLTexture* lambertianTexture;
    // QOpenGLTexture* ggxTexture;
    GLuint lambertianTextureID = 0;
    GLuint ggxTextureID = 0;

    // QOpenGLTexture* ggxLutTexture;
    GLuint ggxLutTextureID = 0;

    QOpenGLTexture* inputTexture = nullptr;
    // QOpenGLTexture* cubemapTexture;
    // GLuint inputTextureID;
    GLuint cubemapTextureID = 0;

    QOpenGLFramebufferObject* framebuffer = nullptr;
    QOpenGLVertexArrayObject* vao = nullptr;
    QOpenGLBuffer* vbo = nullptr;

    // Frees everything init() allocated (~70 MB of float cubemaps and LUTs).
    // Called at the start of init(), so switching environments doesn't stack
    // a new set on top of the old. GL context must be current.
    void releaseResources();

    ShaderCache* shaderCache;

    IblSampler();

    // `bytes` when given (an embedded .hdr), else the file at `path`.
    // Unreadable data gives a plain grey panorama rather than failing.
    void loadPanorama(const QString& path, const QByteArray& bytes = QByteArray());

    // QOpenGLTexture* createCubemap(bool withMipmaps);
    // QOpenGLTexture* createLut();
    GLuint createCubemap(bool withMipmaps);
    GLuint createLut();

    // generation functions
    void panoramaToCubemap();
    void cubeMapToLambertian();
    void cubeMapToGGX();

    void sampleGGXLut();

    void applyFilter(int distribution, float roughness, int targetMipLevel,
                     int targetTexture, int sampleCount, float lodBias = 0.0);
    void sampleLut(int distribution, int targetTextureId,
                   int currentTextureSize);

    void init(const QString& panoramaPath, const QByteArray& panoramaBytes = QByteArray());

    QOpenGLShaderProgram* createShader(const QString& vertSource,
                                       const QString& fragSource);

    void filterAll();
};
// Where the brightest spot of an equirectangular HDR panorama (e.g. the sun)
// sits, as a unit direction from the centre in the panorama's own frame (+Y
// up), before any environment rotation. The panorama is averaged in small
// blocks first, so a lone hot pixel doesn't win over the sun's disc. A null
// vector if the bytes don't decode.
QVector3D brightestPanoramaDirection(const QByteArray& hdr);

// Turns a panorama direction by an environment rotation (degrees, as
// Viewer3D::loadEnvironment takes it): where that spot appears in the scene.
QVector3D rotatePanoramaDirection(const QVector3D& direction, float rotationDegrees);
