#include "viewer3d.h"
#include "rendersync.h"
#include <QMatrix4x4>
#include <QOpenGLWindow>
#include <QQuaternion>
#include <QVector3D>

#include <QFile>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QtMath>
#include <cmath>
#include <QOpenGLBuffer>
#include <QOpenGLContext>
#include <QOpenGLDebugLogger>
#include <QOpenGLFramebufferObject>
#include <QOpenGLExtraFunctions>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLTexture>
#include <QOpenGLVertexArrayObject>
#include <QPropertyAnimation>
#include <QSequentialAnimationGroup>
#include <QTimer>

#include <iostream>

#include "iblsampler.h"
#include "shadercache.h"

#include "geometry/geometry.h"
#include "renderer/renderer.h"

// Environment used when the host app doesn't pick one. The rotation turns the
// HDRI's bright side towards the default camera; see View3DWidget's env list.
static const char* kFallbackEnvPath = ":env/studio_kontrast_03_1k.hdr";
static const float kFallbackEnvRotation = 160.0f;

QOpenGLShaderProgram* createMainShader();
QOpenGLBuffer* loadMesh();
Mesh* loadMeshFromRc(const QString& path);
void renderGltfMesh(Mesh* mesh);

Viewer3D::Viewer3D() : QOpenGLWidget()
{
    // QOpenGLContext* context = new QOpenGLContext;
    // context->setFormat(QSurfaceFormat::defaultFormat());
    // context->create();
    // this->setContext(context);

    Q_INIT_RESOURCE(viewerassets);

    // Plain data, no GL needed: created here so set*Texture() calls that
    // arrive before the widget is first shown (and initializeGL runs) are
    // kept rather than dereferencing null. The shader is built on first
    // paint since needsUpdate starts true.
    material = new Material();
}

Viewer3D::~Viewer3D()
{
    if (isValid()) {
        makeCurrent();
        viewTargets.release();
        doneCurrent();
    }
}

void Viewer3D::Targets::release()
{
    delete scene;
    delete resolve;
    scene = nullptr;
    resolve = nullptr;
    size = QSize();
}

void Viewer3D::reRender() { this->update(); }

void Viewer3D::setViewSettings(const ViewSettings& newSettings)
{
    if (settings == newSettings)
        return;
    settings = newSettings;
    update();
}

void Viewer3D::initializeGL()
{
    gl = QOpenGLContext::currentContext()->functions();
    gl->initializeOpenGLFunctions();

    QOpenGLContext* ctx = QOpenGLContext::currentContext();
    QOpenGLDebugLogger* logger = new QOpenGLDebugLogger(this);
    logger->initialize();
    QObject::connect(logger, &QOpenGLDebugLogger::messageLogged,
                     [=](const QOpenGLDebugMessage& debugMessage) {
                         qDebug() << debugMessage;
                     });

    logger->startLogging();

    vao = new QOpenGLVertexArrayObject;
    if (vao->create())
        vao->bind();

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

    // mainProgram = createMainShader();

    // mesh = loadMesh();
    // gltfMesh = loadMeshFromRc(":assets/cube.gltf");
    gltfMesh = createSphere(this->gl, 2, 1000, 1000);

    gl->glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);

    // setup matrices
    worldMatrix.setToIdentity();

    viewMatrix.setToIdentity();
    viewMatrix.lookAt(QVector3D(0, 5, -5), QVector3D(), QVector3D(0, 1, 0));

    projMatrix.setToIdentity();
    projMatrix.perspective(45, this->width() / (float)this->height(), 1.0,
                           1000);

    // iblSampler = new IblSampler();
    // iblSampler->gl = gl;
    // iblSampler->init(":assets/panorama.hdr");
    // iblSampler->filterAll();

    renderer = new Renderer();
    renderer->init(this->gl);
    renderer->lights = pendingLights;
    // A model picked before the first paint.
    if (currentModelType != QLatin1String("sphere")) {
        const QString type = currentModelType;
        currentModelType.clear();
        doneCurrent();
        setModel(type);
        makeCurrent();
    }
    loadedEnvPath = defaultEnvPath.isEmpty() ? QString(kFallbackEnvPath) : defaultEnvPath;
    renderer->loadEnvironment(loadedEnvPath,
                              defaultEnvPath.isEmpty() ? kFallbackEnvRotation : defaultEnvRotation);
}

void Viewer3D::setDefaultEnvironment(const QString path, float rotation)
{
    this->defaultEnvPath = path;
    this->defaultEnvRotation = rotation;
}

#ifndef GL_TEXTURE_CUBE_MAP_SEAMLESS
#define GL_TEXTURE_CUBE_MAP_SEAMLESS 0x884F
#endif

bool Viewer3D::ensureTargets(Targets& targets, const QSize& size)
{
    const int samples = settings.msaaSamples > 1 ? qMin(settings.msaaSamples, maxSamples) : 0;
    if (targets.scene && targets.size == size && targets.samples == samples)
        return true;
    targets.release();

    QOpenGLFramebufferObjectFormat format;
    format.setAttachment(QOpenGLFramebufferObject::Depth);
    format.setInternalTextureFormat(GL_RGBA16F);
    format.setSamples(samples);
    targets.scene = new QOpenGLFramebufferObject(size, format);

    QOpenGLFramebufferObjectFormat resolveFormat;
    resolveFormat.setInternalTextureFormat(GL_RGBA16F);
    targets.resolve = new QOpenGLFramebufferObject(size, resolveFormat);

    targets.size = size;
    targets.samples = samples;
    if (!targets.scene->isValid() || !targets.resolve->isValid()) {
        targets.release();
        return false;
    }
    return true;
}

QMatrix4x4 Viewer3D::projectionFor(const QSize& size) const
{
    QMatrix4x4 proj;
    // Near and far follow the distance, so zooming in doesn't clip.
    const float nearPlane = qMax(0.01f, (zoom - meshRadius * 2.0f) * 0.5f);
    proj.perspective(fov, size.width() / float(qMax(1, size.height())), qMin(nearPlane, 1.0f),
                     zoom * 20.0f + 1000.0f);
    return proj;
}

void Viewer3D::renderScene(Targets& targets, const QMatrix4x4& proj)
{
    // The material textures come from the texture render worker on another
    // context; wait (GPU side) for its latest commands before sampling them.
    rendersync::waitOnCurrentContext();

    buildView();
    renderer->envIntensity =
        settings.environmentLighting ? settings.environmentIntensity : 0.0f;

    targets.scene->bind();
    gl->glViewport(0, 0, targets.size.width(), targets.size.height());
    gl->glClearDepthf(1.0);
    // Alpha 0: whatever the model doesn't cover is background, which is
    // either drawn next (environment) or composited by post.
    gl->glClearColor(0, 0, 0, 0);
    gl->glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    gl->glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

    vao->bind();
    renderer->renderBackground(settings, viewMatrix, proj);

    gl->glEnable(GL_DEPTH_TEST);
    gl->glDepthFunc(GL_LESS);

    // render gltf mesh, double-sided: draw the back faces first and the
    // front faces second so alpha-blended fragments composite back-to-front.
    // Alpha accumulates as coverage, so the result is premultiplied over a
    // transparent background. Only blend with an alpha map: blending under
    // MSAA made captures differ by a bit between runs (NVIDIA), and an
    // opaque surface doesn't need it.
    const bool blend = material->alphaMapId != 0 || material->albedo.w() < 1.0f;
    if (blend) {
        gl->glEnable(GL_BLEND);
        QOpenGLContext::currentContext()->extraFunctions()->glBlendFuncSeparate(
            GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }
    gl->glEnable(GL_CULL_FACE);

    if (gltfMesh && meshVisible) {
        gl->glCullFace(GL_FRONT);
        renderer->renderGltfMesh(gltfMesh, material, camPos, worldMatrix, viewMatrix, proj);

        gl->glCullFace(GL_BACK);
        renderer->renderGltfMesh(gltfMesh, material, camPos, worldMatrix, viewMatrix, proj);
    }

    gl->glDisable(GL_CULL_FACE);
    gl->glDisable(GL_BLEND);
    vao->bind();

    // MSAA resolve (a plain copy when there's no multisampling).
    QOpenGLFramebufferObject::blitFramebuffer(targets.resolve, targets.scene);
}

void Viewer3D::paintGL()
{
    const QSize size = (QSizeF(this->size()) * devicePixelRatioF()).toSize();
    if (size.isEmpty() || !ensureTargets(viewTargets, size))
        return;

    renderScene(viewTargets, projectionFor(size));

    // Present: tonemap into the widget.
    gl->glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());
    gl->glViewport(0, 0, size.width(), size.height());
    vao->bind();
    renderer->renderPost(settings, viewTargets.resolve->texture(), true);
}

QImage Viewer3D::renderImage(const QSize& outSize, int supersampling, bool opaque)
{
    if (!renderer || outSize.isEmpty())
        return QImage();
    supersampling = qBound(1, supersampling, 4);
    const QSize size = outSize * supersampling;

    makeCurrent();
    const ViewSettings saved = settings;
    if (opaque && settings.background == ViewSettings::Background::Transparent)
        settings.background = ViewSettings::Background::Color;

    QImage image;
    Targets targets;
    if (ensureTargets(targets, size)) {
        renderScene(targets, projectionFor(size));

        QOpenGLFramebufferObject output(size); // RGBA8
        output.bind();
        gl->glViewport(0, 0, size.width(), size.height());
        vao->bind();
        renderer->renderPost(settings, targets.resolve->texture(), false);

        image = QImage(size, QImage::Format_RGBA8888);
        gl->glPixelStorei(GL_PACK_ALIGNMENT, 4);
        gl->glReadPixels(0, 0, size.width(), size.height(), GL_RGBA, GL_UNSIGNED_BYTE,
                         image.bits());
        image = image.mirrored();
        output.release();
    }
    targets.release();
    settings = saved;
    doneCurrent();

    if (!image.isNull() && supersampling > 1) {
        // Average in premultiplied space so transparent edges don't darken.
        image = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied)
                    .scaled(outSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                    .convertToFormat(QImage::Format_RGBA8888);
    }
    return image;
}

void Viewer3D::resizeGL(int, int)
{
    // The projection and the targets follow the size each frame.
}

void Viewer3D::mousePressEvent(QMouseEvent* e)
{
    prevPos = e->pos();

    if (e->button() == Qt::LeftButton) {
        leftMouseDown = true;
    }
    if (e->button() == Qt::MiddleButton) {
        middleMouseDown = true;
    }
    // Ctrl + right drag spins the environment, as the 0.4.1 changelog says;
    // Shift + right drag, which shipped first, keeps working.
    if (e->button() == Qt::RightButton &&
        (e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))) {
        envDragActive = true;
    }
}
void Viewer3D::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton) {
        leftMouseDown = false;
    }
    if (e->button() == Qt::MiddleButton) {
        middleMouseDown = false;
    }
    if (e->button() == Qt::RightButton) {
        envDragActive = false;
    }
}
void Viewer3D::mouseMoveEvent(QMouseEvent* e)
{
    auto diff = e->pos() - prevPos;
    prevPos = e->pos();

    if (envDragActive) {
        // Spin the environment about the up axis, in the same sense the
        // scene appears to turn during a camera orbit, so dragging feels
        // like grabbing the sky itself.
        if (renderer) {
            renderer->setEnvironmentRotation(renderer->envRotation +
                                             diff.x() * dragSpeed);
            emit environmentRotated(renderer->envRotation);
            this->update();
        }
        return;
    }

    if (leftMouseDown) {
        yaw += -diff.x() * dragSpeed;
        pitch = qBound(-89.0f, pitch + diff.y() * dragSpeed, 89.0f);
        emit cameraChanged();
        this->update();
    }
    else if (middleMouseDown) {
        // Pan: move the target in the view plane, as far as the pointer
        // moved at the target's depth.
        const float perPixel =
            2.0f * zoom * std::tan(qDegreesToRadians(fov) / 2.0f) / qMax(1, height());
        const auto rotation = QQuaternion::fromEulerAngles(pitch, yaw, 0);
        const QVector3D right = rotation.rotatedVector(QVector3D(-1, 0, 0));
        const QVector3D up = rotation.rotatedVector(QVector3D(0, 1, 0));
        center += (-right * diff.x() + up * diff.y()) * perPixel;
        emit cameraChanged();
        this->update();
    }
}

void Viewer3D::wheelEvent(QWheelEvent* e)
{
    // Proportional, so it feels the same near and far; clamped so the
    // camera can't pass through the model or lose it.
    const float steps = e->angleDelta().y() / 120.0f;
    zoom = qBound(meshRadius * 1.1f, zoom * std::pow(0.9f, steps), meshRadius * 40.0f);
    emit cameraChanged();
    this->update();
}

void Viewer3D::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_F && e->modifiers() == Qt::NoModifier) {
        frameModel();
        return;
    }
    QOpenGLWidget::keyPressEvent(e);
}

Viewer3D::Camera Viewer3D::camera() const
{
    return {yaw, pitch, zoom, center, fov};
}

void Viewer3D::setCamera(const Camera& camera)
{
    yaw = camera.yaw;
    pitch = qBound(-89.0f, camera.pitch, 89.0f);
    zoom = qMax(0.01f, camera.distance);
    center = camera.target;
    fov = qBound(5.0f, camera.fov, 120.0f);
    update();
}

void Viewer3D::frameModel()
{
    center = QVector3D(0, 0, 0);
    // Fit the bounding sphere, with a little room.
    zoom = meshRadius / std::sin(qDegreesToRadians(fov) / 2.0f) * 1.1f;
    emit cameraChanged();
    update();
}

void Viewer3D::setLights(const QList<ViewLight>& lights)
{
    if (!renderer) {
        pendingLights = lights;
        return;
    }
    if (lights.size() != renderer->lights.size())
        material->needsUpdate = true;
    renderer->lights = lights;
    update();
}

void Viewer3D::setModelVisible(bool visible)
{
    meshVisible = visible;
    update();
}

void Viewer3D::buildView()
{
    QVector3D view(0, 0, -zoom);
    // auto rot = QMatrix4x4::rotate();
    auto rot = QQuaternion::fromEulerAngles(pitch, yaw, 0);
    auto eyePos = rot.rotatedVector(view);

    // offset by center
    eyePos += center;
    camPos = eyePos;

    viewMatrix.setToIdentity();
    viewMatrix.lookAt(eyePos, center, QVector3D(0, 1, 0));
}

QOpenGLShaderProgram* createMainShader()
{
    QOpenGLShader* vshader = new QOpenGLShader(QOpenGLShader::Vertex);
    QOpenGLShader* fshader = new QOpenGLShader(QOpenGLShader::Fragment);
    auto program = new QOpenGLShaderProgram;

    QString vSource = R""""(
        #version 150 core

        in vec3 a_pos;
        in vec3 a_normal;
        in vec3 a_tangent;
        in vec2 a_texCoord;

        uniform mat4 worldMatrix;
        uniform mat4 viewMatrix;
        uniform mat4 projMatrix;

        out vec2 v_texCoord;

        void main()
        {
                v_texCoord = a_texCoord*vec2(1,1);
                vec4 v_pos = projMatrix * viewMatrix * worldMatrix * vec4(a_pos, 1.0);
                gl_Position = v_pos;
        }
    )"""";

    QString fSource = R""""(
        #version 150 core

        in vec2 v_texCoord;
        out vec4 fragColor;

        uniform sampler2D diffuse;

        void main()
        {
            fragColor = texture(diffuse, v_texCoord);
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
    program->bindAttributeLocation("a_normal", (int)VertexUsage::Normal);
    program->bindAttributeLocation("a_tangent", (int)VertexUsage::Tangent);
    program->bindAttributeLocation("a_color", (int)VertexUsage::Color);
    program->bindAttributeLocation("a_texCoord", (int)VertexUsage::TexCoord0);
    program->bindAttributeLocation("a_texCoord1", (int)VertexUsage::TexCoord1);

    if (!program->link()) {
        qDebug() << "SHADER LINK ERROR";
        qDebug() << program->log();

        return nullptr;
    }

    return program;
}

QOpenGLBuffer* loadMesh()
{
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

    auto vbo = new QOpenGLBuffer;
    vbo->create();
    vbo->bind();
    vbo->allocate(data.constData(), data.count() * sizeof(float));
    vbo->release();

    return vbo;
}

QOpenGLTexture* Viewer3D::loadTexture(const QString& path)
{
    QImage image(path);
    auto tex = new QOpenGLTexture(image);
    tex->setMinMagFilters(QOpenGLTexture::LinearMipMapLinear,
                          QOpenGLTexture::Linear);
    tex->generateMipMaps();

    return tex;
}

GLuint Viewer3D::loadTextureId(const QString& path)
{
    QImage image(path);
    auto tex = new QOpenGLTexture(image);
    tex->setMinMagFilters(QOpenGLTexture::LinearMipMapLinear,
                          QOpenGLTexture::Linear);
    tex->generateMipMaps();

    return tex->textureId();
}

// The PBR shader is specialised on which maps are present (HAS_*_MAP flags),
// not on their texture ids, which are bound per frame. Only rebuild it when a
// map appears or disappears; a new id for an existing map (every re-render of
// a channel's node) used to recompile the whole shader on the GUI thread.
void Viewer3D::assignMap(GLuint& slot, GLuint texId)
{
    if ((slot != 0) != (texId != 0))
        this->material->needsUpdate = true;
    slot = texId;
}

void Viewer3D::setAlbedoTexture(GLuint texId)
{
    assignMap(this->material->albedoMapId, texId);
}

void Viewer3D::clearAlbedoTexture()
{
    assignMap(this->material->albedoMapId, 0);
}

void Viewer3D::setNormalTexture(GLuint texId)
{
    assignMap(this->material->normalMapId, texId);
}

void Viewer3D::clearNormalTexture()
{
    assignMap(this->material->normalMapId, 0);
}

void Viewer3D::setMetalnessTexture(GLuint texId)
{
    assignMap(this->material->metalnessMapId, texId);
}

void Viewer3D::clearMetalnessTexture()
{
    assignMap(this->material->metalnessMapId, 0);
}

void Viewer3D::setRoughnessTexture(GLuint texId)
{
    assignMap(this->material->roughnessMapId, texId);
}

void Viewer3D::clearRoughnessTexture()
{
    assignMap(this->material->roughnessMapId, 0);
}

void Viewer3D::setHeightTexture(GLuint texId)
{
    assignMap(this->material->heightMapId, texId);
}

void Viewer3D::clearHeightTexture()
{
    assignMap(this->material->heightMapId, 0);
}

void Viewer3D::setHeightScale(float scale)
{
    // A uniform, read every frame; no shader rebuild needed.
    this->material->heightScale = scale;
}

void Viewer3D::setAoTexture(GLuint texId)
{
    assignMap(this->material->aoMapId, texId);
}

void Viewer3D::clearAoTexture()
{
    assignMap(this->material->aoMapId, 0);
}

void Viewer3D::setAlphaTexture(GLuint texId)
{
    assignMap(this->material->alphaMapId, texId);
}

void Viewer3D::clearAlphaTexture()
{
    assignMap(this->material->alphaMapId, 0);
}

void Viewer3D::clearTextures()
{
    this->clearAlbedoTexture();
    this->clearNormalTexture();
    this->clearMetalnessTexture();
    this->clearRoughnessTexture();
    this->clearHeightTexture();
    this->clearAoTexture();
    this->clearAlphaTexture();
}

void Viewer3D::resetCamera()
{
    zoom = 7;
    yaw = 0;
    pitch = 0;
    center = QVector3D(0, 0, 0);
    emit cameraChanged();
    this->update();
}

void Viewer3D::loadEnvironment(const QString path, float rotation)
{
    // Filtering an environment takes a while: only when it changes.
    if (renderer && path == loadedEnvPath) {
        setEnvironmentRotation(rotation);
        return;
    }
    if (!renderer) {
        // Not initialised yet: initializeGL loads the default instead.
        setDefaultEnvironment(path, rotation);
        return;
    }
    // IBL filtering issues GL calls; they must hit this widget's context.
    makeCurrent();
    renderer->loadEnvironment(path, rotation);
    loadedEnvPath = path;
    doneCurrent();
    this->update();
}

void Viewer3D::setEnvironmentRotation(float rotation)
{
    if (!renderer)
        defaultEnvRotation = rotation;
    if (renderer) {
        renderer->setEnvironmentRotation(rotation);
        this->update();
    }
}

void Viewer3D::setModel(const QString& requested)
{
    const QString modelType = requested.isEmpty() ? QStringLiteral("sphere") : requested;
    if (modelType == currentModelType)
        return;
    currentModelType = modelType;
    // Bounding radii, for framing and the zoom range.
    if (modelType.startsWith("plane"))
        meshRadius = 2.83f;
    else if (modelType == "cube")
        meshRadius = 1.74f;
    else if (modelType == "cylinder")
        meshRadius = 1.42f;
    else
        meshRadius = 2.0f;
    // Before the first paint: initializeGL builds it.
    if (!renderer)
        return;

    // Bind OpenGL context
    makeCurrent();

    // Build the new mesh into a local first; only swap in (and free the old
    // one) once creation succeeds, so a failed allocation can't leave gltfMesh
    // null or delete the current mesh prematurely.
    Mesh* newMesh = nullptr;
    if (modelType == "sphere") {
        newMesh = createSphere(this->gl, 2, 1000, 1000);
    }
    else if (modelType == "plane_xy") {
        // Create a subdivided plane in XY orientation
        newMesh = createPlane(this->gl, 4, 4, 1000, 1000, PlaneOrientation::XY);
    }
    else if (modelType == "plane_yz") {
        // Create a subdivided plane in YZ orientation
        newMesh = createPlane(this->gl, 4, 4, 1000, 1000, PlaneOrientation::YZ);
    }
    else if (modelType == "plane_xz") {
        // Create a subdivided plane in XZ orientation
        newMesh = createPlane(this->gl, 4, 4, 1000, 1000, PlaneOrientation::XZ);
    }
    else if (modelType == "cylinder") {
        // Create a cylinder with height subdivisions for displacement mapping
        newMesh = createCylinder(this->gl, 1, 1, 2, 1000, 1000, 0.1f, 16);
    }
    else if (modelType == "cube") {
        // Create a subdivided cube
        newMesh = createCube(this->gl, 2, 2, 2, 1000, 1000, 1000);
    }
    else if (modelType == "cubesphere") {
        // CubeSphere - a sphere with low segments for a more cubic look
        newMesh = createSphere(this->gl, 2, 8, 8);
    }
    else {
        // Default to sphere
        newMesh = createSphere(this->gl, 2, 1000, 1000);
    }

    if (newMesh) {
        delete gltfMesh;
        gltfMesh = newMesh;
    }

    // Release OpenGL context
    doneCurrent();

    this->update();
}