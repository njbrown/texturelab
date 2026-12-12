#pragma once

#include <QMatrix4x4>
#include <QOpenGLWidget>
#include <QVector3D>

#include <QImage>
#include <QOpenGLBuffer>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLTexture>
#include <QOpenGLVertexArrayObject>
#include <QPropertyAnimation>
#include <QSequentialAnimationGroup>
#include <QTimer>

#include "viewsettings.h"

class QOpenGLFramebufferObject;
class QOpenGLTexture;
class QOpenGLShaderProgram;
class QOpenGLBuffer;
class QOpenGLVertexArrayObject;
class Mesh;
class ShaderCache;

class IblSampler;
class Material;
class Renderer;

class Viewer3D : public QOpenGLWidget {
    Q_OBJECT

    // The offscreen targets of one frame size: the multisampled HDR scene
    // and its single-sample resolve (spec §C4 steps 2-3).
    struct Targets {
        QOpenGLFramebufferObject* scene = nullptr;
        QOpenGLFramebufferObject* resolve = nullptr;
        QSize size;
        int samples = 0;
        void release();
    };
    Targets viewTargets;
    int maxSamples = 0;
    ViewSettings settings;

    QOpenGLTexture* texture = nullptr;
    QOpenGLShaderProgram* mainProgram = nullptr;
    QOpenGLBuffer* mesh = nullptr;
    QOpenGLVertexArrayObject* vao = nullptr;

    // Initialized to nullptr: these are only assigned in initializeGL() (first
    // paint), but setProject()/clearTextures() can run earlier (from the
    // MainWindow constructor). Without this, the null-guards in clear*Texture()
    // dereference uninitialized garbage and crash. See viewer3d.cpp clear*.
    Renderer* renderer = nullptr;
    Material* material = nullptr;
    Mesh* gltfMesh = nullptr;
    QString defaultEnvPath;
    float defaultEnvRotation = 0.0f;

    QOpenGLFunctions* gl = nullptr;

    int m_projMatrixLoc = 0;
    int m_camMatrixLoc = 0;
    int m_worldMatrixLoc = 0;
    int m_myMatrixLoc = 0;
    int m_lightPosLoc = 0;

    QMatrix4x4 projMatrix;
    QMatrix4x4 viewMatrix;
    QMatrix4x4 worldMatrix;

    // QVector3D m_eye;
    // QVector3D m_target = {0, 0, -1};

    // orbit camera: around `center`, `zoom` away
    float zoom = 7;
    QPoint prevPos;
    QVector3D center = {0, 0, 0};
    QVector3D camPos = {0, 0, 0};
    float yaw = 0;
    float pitch = 0;
    float fov = 45.0f;
    float dragSpeed = 0.25f;
    // The current mesh's bounding radius, for framing and the zoom range.
    float meshRadius = 2.0f;
    bool meshVisible = true;
    // Lights set before the renderer exists (first paint).
    QList<ViewLight> pendingLights;
    QString currentModelType = QStringLiteral("sphere");
    QString loadedEnvPath;

    bool leftMouseDown = false;
    bool middleMouseDown = false;
    // Ctrl (or Shift) + right drag: rotates the environment instead of the
    // camera.
    bool envDragActive = false;

    IblSampler* iblSampler;
    ShaderCache* shaderCache;

protected:
    void initializeGL();
    void paintGL();
    void resizeGL(int w, int h);

    // trackball events
    void mousePressEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

    void buildView();
    QMatrix4x4 projectionFor(const QSize& size) const;
    bool ensureTargets(Targets& targets, const QSize& size);
    // Draws the scene into targets and resolves it. The context is current.
    void renderScene(Targets& targets, const QMatrix4x4& proj);

    void assignMap(GLuint& slot, GLuint texId);
    QOpenGLTexture* loadTexture(const QString& path);
    GLuint loadTextureId(const QString& path);
    // void renderMesh(Mesh* mesh);
    void renderGltfMesh(Mesh* mesh);

public:
    Viewer3D();
    ~Viewer3D() override;

    const ViewSettings& viewSettings() const { return settings; }
    void setViewSettings(const ViewSettings& settings);

    // The current view rendered offscreen at `size` (device pixels), drawn
    // at size x supersampling and downsampled. Straight alpha, RGBA8888;
    // transparent where the background is Transparent, unless opaque is
    // set (it then uses the flat background colour). Null on failure.
    // Deterministic: the same view and settings give the same pixels.
    QImage renderImage(const QSize& size, int supersampling = 1, bool opaque = false);

    void reRender();

    // public functions exposed to main app
    void setAlbedoTexture(GLuint texId);
    void clearAlbedoTexture();
    void setNormalTexture(GLuint texId);
    void clearNormalTexture();
    void setMetalnessTexture(GLuint texId);
    void clearMetalnessTexture();
    void setRoughnessTexture(GLuint texId);
    void clearRoughnessTexture();
    void setHeightTexture(GLuint texId);
    void clearHeightTexture();
    void setHeightScale(float scale);
    void setAoTexture(GLuint texId);
    void clearAoTexture();
    void setAlphaTexture(GLuint texId);
    void clearAlphaTexture();
    void resetMaterial();

    void clearTextures();
    void resetCamera();

    // The orbit camera: yaw and pitch in degrees around `target`, at
    // `distance`, with a vertical field of view in degrees.
    struct Camera {
        float yaw = 0, pitch = 0, distance = 7;
        QVector3D target;
        float fov = 45;
    };
    Camera camera() const;
    void setCamera(const Camera& camera);
    // Centres the mesh and fits it in view (F).
    void frameModel();

    void setLights(const QList<ViewLight>& lights);
    void setModelVisible(bool visible);
    // rotation is a yaw in degrees about the up axis, used to turn the lit
    // side of the HDRI towards the camera.
    void loadEnvironment(const QString path, float rotation = 0.0f);
    void setEnvironmentRotation(float rotation);
    void setModel(const QString& modelType);

    // sets env to use on load
    void setDefaultEnvironment(const QString path, float rotation = 0.0f);

signals:
    // The user orbited, panned, zoomed or framed.
    void cameraChanged();
    // The user turned the environment (Ctrl/Shift + right drag); degrees.
    void environmentRotated(float rotation);
};