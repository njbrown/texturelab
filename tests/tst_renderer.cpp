// The texture renderer end to end on a real GL context: rendering a file,
// the retire list (GL objects outlive the render that may use them) and the
// worker -> views fence (spec M0 item 4).
//
// Needs an OpenGL 3.2 core context. On a headless CI runner, run it under
// xvfb with Mesa; it skips if no context can be made.

#include "graphics/texturerenderer.h"
#include "models.h"
#include "project.h"
#include "rendersync.h"

#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions_3_2_Core>
#include <QOpenGLVersionFunctionsFactory>
#include <QSurfaceFormat>
#include <QtTest>

namespace {

TextureProjectPtr load(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return Project::loadTextureFromJson(QJsonDocument::fromJson(f.readAll()).object());
}

bool renderToCompletion(TextureRenderer& r, int timeoutMs = 30000)
{
    QElapsedTimer t;
    t.start();
    r.update();
    while (!r.isRenderComplete() && t.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    return r.isRenderComplete();
}

} // namespace

class TestRenderer : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void rendersAFile();
    void retiresProgramsUntilTheRenderCompletes();
    void publishesAFenceAfterEachRender();
};

void TestRenderer::initTestCase()
{
    // The "offscreen" and "minimal" platform plugins can't give the render
    // worker its 3.2 core context.
    const QString platform = QGuiApplication::platformName();
    if (platform == "offscreen" || platform == "minimal")
        QSKIP("needs a real GL platform (xcb under xvfb in CI), not " +
              platform.toUtf8());
    QOffscreenSurface surface;
    surface.create();
    QOpenGLContext probe;
    probe.setShareContext(QOpenGLContext::globalShareContext());
    if (!QOpenGLContext::globalShareContext() || !probe.create() ||
        probe.format().version() < qMakePair(3, 2) ||
        !probe.makeCurrent(&surface) ||
        !QOpenGLVersionFunctionsFactory::get<QOpenGLFunctions_3_2_Core>(&probe))
        QSKIP("no shared OpenGL 3.2 core context on this platform (use xcb/xvfb)");
    probe.doneCurrent();
}

void TestRenderer::rendersAFile()
{
    auto project = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Copper.texture");
    QVERIFY(project);
    project->textureWidth = project->textureHeight = 128;
    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    auto albedo = project->getNodeById(project->textureChannels[TextureChannel::Albedo]);
    QImage image = renderer.readNodeImage(albedo);
    QCOMPARE(image.size(), QSize(128, 128));
    // Copper's albedo is a flat copper colour.
    const QColor c = image.pixelColor(64, 64);
    QVERIFY2(c.red() > 180 && c.green() > 110 && c.blue() < 80,
             qPrintable(c.name()));
}

void TestRenderer::retiresProgramsUntilTheRenderCompletes()
{
    auto project = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Copper.texture");
    QVERIFY(project);
    project->textureWidth = project->textureHeight = 128;
    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));

    // Dirty one node and start rendering it: now a command is in flight that
    // holds node's program by id.
    auto node = project->nodes.first();
    node->isDirty = true;
    renderer.update();
    QVERIFY(renderer.isRenderInFlight());

    // Recompiling mid-render must not delete the program the worker may be
    // using: it waits on the retire list...
    renderer.rebuildNodeShader(node);
    QCOMPARE(renderer.retiredCount(), 1);
    QVERIFY(node->shader && node->shader->isLinked());

    // ...until that render completes, and then the node renders again with
    // the new program.
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.retiredCount(), 0);
    QVERIFY(!node->isDirty);

    // With nothing in flight, it's freed at once.
    renderer.rebuildNodeShader(node);
    QCOMPARE(renderer.retiredCount(), 0);
    QVERIFY(renderToCompletion(renderer));
}

void TestRenderer::publishesAFenceAfterEachRender()
{
    auto project = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Copper.texture");
    QVERIFY(project);
    project->textureWidth = project->textureHeight = 64;
    {
        TextureRenderer renderer;
        renderer.setProject(project);
        QVERIFY(renderToCompletion(renderer));
        GLsync fence = rendersync::latest();
        QVERIFY(fence);

        // A view's context (shared, as the app's views are) can wait on it.
        QOffscreenSurface surface;
        surface.create();
        QOpenGLContext view;
        view.setShareContext(QOpenGLContext::globalShareContext());
        QVERIFY(view.create());
        QVERIFY(view.makeCurrent(&surface));
        rendersync::waitOnCurrentContext();
        view.doneCurrent();

        // A newer render replaces (and frees) it.
        project->nodes.first()->isDirty = true;
        QVERIFY(renderToCompletion(renderer));
        QVERIFY(rendersync::latest());
        QVERIFY(rendersync::latest() != fence);
    }
    // The renderer clears it when it goes (project switch).
    QVERIFY(!rendersync::latest());
}

int main(int argc, char** argv)
{
    // As the app sets up GL (main.cpp).
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    QSurfaceFormat format;
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setVersion(3, 2);
    QSurfaceFormat::setDefaultFormat(format);
    QGuiApplication app(argc, argv);
    TestRenderer test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_renderer.moc"
