// The texture renderer end to end on a real GL context: rendering a file,
// the retire list (GL objects outlive the render that may use them) and the
// worker -> views fence (spec M0 item 4).
//
// Needs an OpenGL 3.2 core context. On a headless CI runner, run it under
// xvfb with Mesa; it skips if no context can be made.

#include "exporter.h"
#include <QTemporaryDir>
#include <glformat.h>
#include "graphics/texturerenderer.h"
#include "graphics/noderenderer.h"
#include "graphinputnode.h"
#include "models.h"
#include "project.h"
#include "libraries/library.h"
#include "package/assetstore.h"
#include "props.h"
#include "undo/documentcommands.h"
#include "undo/extracttexturecommand.h"
#include "variables.h"
#include "textureinstancenode.h"
#include "shadertexture.h"
#include <QUndoStack>
#include "rendersync.h"

#include <QBuffer>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions_3_2_Core>
#include <QOpenGLVersionFunctionsFactory>
#include <QSurfaceFormat>
#include "shaderconvert.h"
#include "shaderpreview.h"
#include "libraries/libversion.h"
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

// A document with one graph holding a @texture node that uses a shader
// returning prop_tint. The node is the albedo channel.
struct ShaderScene {
    TextureDocumentPtr doc;
    TextureProjectPtr graph;
    TextureProjectPtr shader;
    TextureNodePtr node;
};

ShaderScene makeShaderScene(const QString& code)
{
    ShaderScene s;
    s.graph = TextureProject::createEmpty();
    s.graph->textureWidth = s.graph->textureHeight = 64;
    s.doc = TextureDocument::wrap(s.graph);

    ShaderDefinition def;
    ShaderParam tint;
    tint.id = "p_tint";
    tint.name = "tint";
    tint.type = PropType::Color;
    tint.defaultValue = QJsonObject{{"r", 1.0}, {"g", 0.0}, {"b", 0.0}, {"a", 1.0}};
    def.params.append(tint);
    def.outputs = shadersource::filterTemplateDefinition().outputs;
    s.shader = Project::createShaderTexture(def.toJson(), code);
    s.shader->name = "Tint";
    s.doc->insertTexture(1, s.shader);

    auto* inst = new TextureInstanceNode();
    inst->refTextureId = s.shader->textureId;
    s.node = TextureNodePtr(inst);
    s.graph->addNode(s.node);
    s.graph->textureChannels[TextureChannel::Albedo] = ChannelRef(s.node->id);
    return s;
}

const QString kTintCode = QStringLiteral("vec4 process(vec2 uv)\n{\n    return prop_tint;\n}\n");

// Two outputs, each cleared to its own colour by a custom renderer: a red,
// b blue (spec A-3b).
struct ClearOutputsRenderer : NodeTextureRenderer {
    void render(NodeRenderContext& ctx, const NodeRenderData&) override
    {
        const QList<QColor> colours{Qt::red, Qt::blue, Qt::green};
        for (int i = 0; i < ctx.outputTextureIds.size(); ++i) {
            ctx.cache->bindFboToTexture(ctx.outputTextureIds[i]);
            ctx.gl->glViewport(0, 0, ctx.textureWidth, ctx.textureHeight);
            const QColor c = colours.value(i);
            ctx.gl->glClearColor(c.redF(), c.greenF(), c.blueF(), 1.0f);
            ctx.gl->glClear(GL_COLOR_BUFFER_BIT);
        }
    }
};

struct TwoOutputNode : TextureNode {
    TwoOutputNode()
    {
        typeName = "test_two_outputs";
        outputs = {"a", "b"};
        setShaderSource("vec4 process(vec2 uv) { return vec4(0.0); }");
    }
    std::shared_ptr<NodeTextureRenderer> createRenderer() override
    {
        return std::make_shared<ClearOutputsRenderer>();
    }
    std::shared_ptr<NodeRenderData> createRenderData() override
    {
        return std::make_shared<NodeRenderData>();
    }
};


// A document with a host graph and a graph texture "Tile" used in it
// (spec §A6): Tile's outputs, top to bottom, are "albedo" (a colour node
// driven by the exposed variable "tint", red), "noise" (gradient noise) and
// "mask" (its graph input "mask", a colour input). The host holds one
// @texture node using Tile.
struct GraphScene {
    TextureDocumentPtr doc;
    TextureProjectPtr host;
    TextureProjectPtr child;
    TextureNodePtr instance;
    TextureVariablePtr tint;
};

TextureNodePtr addNode(const TextureProjectPtr& t, const QString& type, const QString& id,
                       float y = 0)
{
    auto node = t->library->createNode(type);
    node->id = id;
    node->pos = QVector2D(0, y);
    t->addNode(node);
    return node;
}

TextureNodePtr addInstance(const TextureProjectPtr& host, const TextureProjectPtr& used,
                           const QString& id)
{
    auto* inst = new TextureInstanceNode();
    inst->refTextureId = used->textureId;
    inst->id = id;
    TextureNodePtr node(inst);
    host->addNode(node);
    return node;
}

GraphScene makeGraphScene()
{
    GraphScene s;
    s.host = TextureProject::createEmpty();
    s.host->name = "Host";
    s.host->textureWidth = s.host->textureHeight = 64;
    s.doc = TextureDocument::wrap(s.host);
    s.child = TextureProject::createEmpty();
    s.child->name = "Tile";
    s.child->textureWidth = s.child->textureHeight = 64;
    s.doc->insertTexture(1, s.child);

    auto color = addNode(s.child, "color", "c_color");
    color->setProp("color", QColor(255, 0, 0));
    auto albedo = addNode(s.child, "output", "o_albedo", 0);
    albedo->setProp("name", "albedo");
    s.child->addConnection(color, albedo, "image");

    auto noise = addNode(s.child, "gradientnoise", "c_noise");
    auto noiseOut = addNode(s.child, "output", "o_noise", 100);
    noiseOut->setProp("name", "noise");
    s.child->addConnection(noise, noiseOut, "image");

    auto input = addNode(s.child, "@graphinput", "i_mask", 200);
    input->setProp("name", "mask");
    auto maskOut = addNode(s.child, "output", "o_mask", 200);
    maskOut->setProp("name", "mask");
    s.child->addConnection(input, maskOut, "image");

    s.tint = TextureVariable::createFromProp(color->props.value("color"), "tint", "Tint");
    s.tint->links.append(VariableLink{"c_color", "color"});
    s.child->variables.append(s.tint);

    s.instance = addInstance(s.host, s.child, "inst");
    return s;
}

QColor at(TextureRenderer& r, const TextureNodePtr& node, const QString& port = QString())
{
    return r.readNodeImage(node, port).pixelColor(20, 20);
}

// Float RGBA of a node's output, top row first (readNodePixels is bottom-up).
struct FloatImage {
    QByteArray data;
    int w = 0, h = 0;
    float at(int x, int y, int c = 0) const
    {
        x = ((x % w) + w) % w;
        y = ((y % h) + h) % h;
        const float* p = reinterpret_cast<const float*>(data.constData());
        return p[4 * (size_t(h - 1 - y) * w + x) + c];
    }
};

FloatImage readFloat(TextureRenderer& r, const TextureNodePtr& node, int size)
{
    return {r.readNodePixels(node), size, size};
}

// How smoothly an image wraps around: the mean first and second differences
// of channel R across the left/right (or top/bottom) seam, against the same
// means across the middle of the image and over its whole interior. A tiling
// texture's seam is just another place in it; a jump there shows in the
// first difference, a mirror crease (the same value either side, opposite
// slopes) in the second. The middle is half a tile from the seam, so a
// pattern repeating a whole number of times lines up the same way there.
struct SeamStats {
    double seamD1 = 0, seamD2 = 0, refD1 = 0, refD2 = 0;
    bool tiles() const { return seamD1 <= 3 * refD1 + 1e-4 && seamD2 <= 3 * refD2 + 1e-4; }
    QString describe() const
    {
        return QString("d1 seam %1 reference %2, d2 seam %3 reference %4")
            .arg(seamD1).arg(refD1).arg(seamD2).arg(refD2);
    }
};

SeamStats seamStats(const FloatImage& img, bool acrossX)
{
    const int n = acrossX ? img.w : img.h;
    const int lines = acrossX ? img.h : img.w;
    auto v = [&](int line, int i) { return acrossX ? img.at(i, line) : img.at(line, i); };
    // Between i - 1 and i (wrapping).
    auto d1 = [&](int line, int i) { return std::abs(v(line, i) - v(line, i - 1)); };
    auto d2 = [&](int line, int i) {
        return std::max(std::abs(v(line, i - 2) - 2 * v(line, i - 1) + v(line, i)),
                        std::abs(v(line, i - 1) - 2 * v(line, i) + v(line, i + 1)));
    };
    double interiorD1 = 0, interiorD2 = 0, middleD1 = 0, middleD2 = 0;
    SeamStats s;
    for (int line = 0; line < lines; line++) {
        s.seamD1 += d1(line, 0);
        s.seamD2 += d2(line, 0);
        middleD1 += d1(line, n / 2);
        middleD2 += d2(line, n / 2);
        for (int i = 2; i < n - 1; i++) {
            interiorD1 += d1(line, i);
            interiorD2 += d2(line, i);
        }
    }
    s.seamD1 /= lines;
    s.seamD2 /= lines;
    s.refD1 = std::max(middleD1 / lines, interiorD1 / (double(lines) * (n - 3)));
    s.refD2 = std::max(middleD2 / lines, interiorD2 / (double(lines) * (n - 3)));
    return s;
}
} // namespace

class TestRenderer : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void rendersAFile();
    void scopedTextureParamsPutBackWhatWasThere();
    void intermediatePoolKeepsRecentResolutions();
    void retiresProgramsUntilTheRenderCompletes();
    void publishesAFenceAfterEachRender();
    void switchingTexturesKeepsRenders();
    void removedTextureIsFreed();
    void rendersBackgroundTexturesAfterTheActiveOne();
    void rendersAnImageAsset();
    void clearingAndRestoringAnImageRendersTheSame();
    void rendersAShaderInstance();
    void failedCompileKeepsTheLastGoodResult();
    void brokenShaderRendersTheErrorChecker();
    void everyParamTypeRendersOnTheDriver();
    void convertedNodesMatchPixelForPixel();
    void standalonePreviewUsesPreviewSources();
    void contextsAskForResetNotification();
    void nodesOfOneTypeShareAProgram();
    void rendersInBatches();
    void recreatedNodeKeepsItsTexture();
    void anImageIsUploadedOnce();
    void gpuResetStopsRenderingAndNamesTheNode();
    void rendersEveryOutputOfANode();
    void graphInputPreviewsByKind();
    void rendersAFourOutputShader();
    void sixteenBitImagesKeepTheirPrecision();
    void libraryEditsRecompileTheirShaders();
    void graphInstanceRendersItsTexture();
    void graphInstanceOverridesAndSeedOffset();
    void identicalGraphInstancesRenderOnce();
    void childEditsReachTheHost();
    void nestedGraphInstancesRender();
    void expansionBombsAreRefused();
    void textureFromSelectionRendersTheSame();
    void floodFillV2KeepsOnePixelIslands();
    void perlin3dWoodAndMarbleTile();
    void bricks2BricksKeepOneHeightAcrossTheSeam();
    void tileSamplerV4WrapsEveryInstance();
    void tileSamplerV4ReadsItsMapsAtTheInstance();
    void tileSamplerV4SmoothsSmallStamps();
    void mapRangeV4ClampsWhenAsked();
    void bevelV4MeasuresRoundTheTile();
    void distanceTransformV4MeasuresRoundTheTile();
    void tileSamplerV4TurnsEveryOtherStamp();
    void stripesV4SmoothsItsEdgesAndLeansEitherWay();
    void directionalScratchesV4GoAnyWayAndTile();
    void v4NodesRenderAsTheirPredecessorsWhenSetTo();
    void strandsGrowUpFromTheRootAndStayInside();
    void strandsKeepTheirThicknessAndFadeWhenThin();
    void exportsMatchTheReadback();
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
    auto albedo = project->getNodeById(project->textureChannels[TextureChannel::Albedo].node);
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
    node->markDirty();
    renderer.update();
    QVERIFY(renderer.isRenderInFlight());

    // Recompiling mid-render must not delete the program the worker may be
    // using: it waits on the retire list...
    renderer.rebuildNodeShader(node);
    QCOMPARE(renderer.retiredCount(), 1);
    QVERIFY(renderer.nodeProgram(node) && renderer.nodeProgram(node)->isLinked());

    // ...until that render completes, and then the node renders again with
    // the new program.
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.retiredCount(), 0);
    QVERIFY(renderer.isNodeClean(node));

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
        project->nodes.first()->markDirty();
        QVERIFY(renderToCompletion(renderer));
        QVERIFY(rendersync::latest());
        QVERIFY(rendersync::latest() != fence);
    }
    // The renderer clears it when it goes (project switch).
    QVERIFY(!rendersync::latest());
}

// Spec M2 gate: "switching textures keeps renders". One renderer serves the
// whole document; going back to a texture shows its results without
// rendering anything again.
void TestRenderer::switchingTexturesKeepsRenders()
{
    auto copper = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Copper.texture");
    auto sand = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Sand.texture");
    QVERIFY(copper && sand);
    for (const auto& t : {copper, sand})
        t->textureWidth = t->textureHeight = 128;
    TextureRenderer renderer;
    renderer.setTextures({copper, sand});

    renderer.setProject(copper);
    QVERIFY(renderToCompletion(renderer));
    auto albedo = copper->getNodeById(copper->textureChannels[TextureChannel::Albedo].node);
    const QImage before = renderer.readNodeImage(albedo);
    QHash<QString, QOpenGLFramebufferObject*> textures;
    for (const auto& n : copper->nodes)
        textures.insert(n->id, renderer.nodeFramebuffer(n));

    renderer.setProject(sand);
    QVERIFY(renderToCompletion(renderer));

    // Back to copper: complete straight away, same textures, same pixels.
    QSignalSpy progress(&renderer, &TextureRenderer::renderProgress);
    renderer.setProject(copper);
    renderer.update();
    QVERIFY(renderer.isRenderComplete());
    QVERIFY(!renderer.isRenderInFlight());
    QCOMPARE(progress.count(), 0);
    for (const auto& n : copper->nodes)
        QCOMPARE(renderer.nodeFramebuffer(n), textures.value(n->id));
    QCOMPARE(renderer.readNodeImage(albedo), before);

    // An edit there renders again.
    albedo->markDirty();
    QVERIFY(renderToCompletion(renderer));
}

// Spec §C3: a scene object bound to a texture that isn't the one being
// edited still shows it, rendered once the active texture is done.
void TestRenderer::rendersBackgroundTexturesAfterTheActiveOne()
{
    auto copper = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Copper.texture");
    auto sand = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Sand.texture");
    QVERIFY(copper && sand);
    copper->textureWidth = copper->textureHeight = 64;
    sand->textureWidth = sand->textureHeight = 32;
    TextureRenderer renderer;
    renderer.setTextures({copper, sand});
    renderer.setProject(copper);

    QSignalSpy thumbs(&renderer, &TextureRenderer::thumbnailGenerated);
    QSignalSpy background(&renderer, &TextureRenderer::backgroundTextureRendered);
    renderer.setBackgroundTextures({sand});
    QElapsedTimer t;
    t.start();
    while (!(renderer.isRenderComplete() && renderer.isTextureRenderComplete(sand)) &&
           t.elapsed() < 30000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    QVERIFY(renderer.isTextureRenderComplete(sand));
    QVERIFY(renderer.isRenderComplete());
    QVERIFY(background.count() > 0);
    QCOMPARE(background.first().first().value<TextureProjectPtr>(), sand);

    // Thumbnails only for the active texture's nodes.
    QSet<QString> thumbIds;
    for (const auto& args : thumbs)
        thumbIds.insert(args.first().toString());
    for (const auto& id : thumbIds)
        QVERIFY(copper->nodes.contains(id));

    // At its own size, with the same pixels as rendering it actively.
    auto albedo = sand->getNodeById(sand->textureChannels[TextureChannel::Albedo].node);
    const QImage image = renderer.readNodeImage(albedo);
    QCOMPARE(image.size(), QSize(32, 32));
    TextureRenderer reference;
    reference.setTextures({sand});
    reference.setProject(sand);
    QVERIFY(renderToCompletion(reference));
    QCOMPARE(image, reference.readNodeImage(albedo));

    // An edit to it renders again, in the background.
    albedo->markDirty();
    QVERIFY(!renderer.isTextureRenderComplete(sand));
    renderer.update();
    t.restart();
    while (!renderer.isTextureRenderComplete(sand) && t.elapsed() < 30000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    QVERIFY(renderer.isTextureRenderComplete(sand));
}

void TestRenderer::removedTextureIsFreed()
{
    auto copper = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Copper.texture");
    auto sand = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Sand.texture");
    QVERIFY(copper && sand);
    for (const auto& t : {copper, sand})
        t->textureWidth = t->textureHeight = 64;
    TextureRenderer renderer;
    renderer.setTextures({copper, sand});
    renderer.setProject(sand);
    QVERIFY(renderToCompletion(renderer));
    renderer.setProject(copper);
    QVERIFY(renderToCompletion(renderer));

    // Sand deleted from the document: its nodes' textures go on the next
    // update, copper's stay.
    renderer.setTextures({copper});
    QVERIFY(renderToCompletion(renderer));
    for (const auto& n : sand->nodes)
        QVERIFY(!renderer.nodeTexture(n));
    for (const auto& n : copper->nodes)
        QVERIFY(renderer.nodeTexture(n));
}

// An image node showing an asset, its image set after the node was first
// queued (what dropping an image from the Project panel does).
void TestRenderer::rendersAnImageAsset()
{
    // 16 bits per channel, as a scan or an ImageMagick gradient often is.
    QImage source(32, 32, QImage::Format_RGBA64);
    source.fill(QColor(255, 128, 0));
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    QVERIFY(source.save(&buffer, "PNG"));
    const QString id = AssetStore::instance().addImageBytes(png);
    QVERIFY(!id.isEmpty());
    QCOMPARE(AssetStore::instance().info(id).bitDepth, 16);
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = 64;
    auto node = project->library->createNode("image");
    project->addNode(node);
    TextureRenderer renderer;
    renderer.setProject(project);
    renderer.update(); // queued with no image yet
    node->props["image"]->setValue(AssetStore::refForId(id));
    project->markNodeAsDirty(node);
    QVERIFY(renderToCompletion(renderer));
    const QColor c = renderer.readNodeImage(node).pixelColor(32, 32);
    QVERIFY2(c.red() > 240 && c.green() > 100 && c.green() < 160 && c.blue() < 20,
             qPrintable(c.name(QColor::HexArgb)));
}

// Delete an image with "Delete and Clear Uses", then undo: the texture
// renders exactly as before.
void TestRenderer::clearingAndRestoringAnImageRendersTheSame()
{
    auto doc = Project::loadDocumentFile(QStringLiteral(TEXTURELAB_FIXTURES_DIR) +
                                         "/legacy/images.texture");
    QVERIFY(doc);
    auto t = doc->entryTexture();
    t->textureWidth = t->textureHeight = 64;
    TextureRenderer renderer;
    renderer.setTextures(doc->textures);
    renderer.setProject(t);
    QVERIFY(renderToCompletion(renderer));
    QMap<QString, QImage> before;
    for (const auto& n : t->nodes)
        before.insert(n->id, renderer.readNodeImage(n));

    const QStringList ids = doc->assetIds();
    QVERIFY(!ids.isEmpty());
    QUndoStack stack;
    stack.push(new RemoveAssetsCommand(doc, ids, "Delete Images"));
    QVERIFY(renderToCompletion(renderer));
    stack.undo();
    QVERIFY(renderToCompletion(renderer));
    for (const auto& n : t->nodes)
        QVERIFY2(renderer.readNodeImage(n) == before.value(n->id), qPrintable(n->typeName));
}

void TestRenderer::rendersAShaderInstance()
{
    auto s = makeShaderScene(kTintCode);
    s.node->setProp("p_tint", QColor(0, 0, 255));
    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.graph);
    QSignalSpy compiled(&renderer, &TextureRenderer::shaderCompiled);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(compiled.size(), 1);
    QVERIFY(compiled[0][1].toBool());
    QCOMPARE(renderer.readNodeImage(s.node).pixelColor(32, 32), QColor(0, 0, 255));

    // Two nodes share one compiled program.
    auto* second = new TextureInstanceNode();
    second->refTextureId = s.shader->textureId;
    TextureNodePtr node2(second);
    s.graph->addNode(node2);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(compiled.size(), 1);
    QCOMPARE(renderer.nodeProgram(node2), renderer.nodeProgram(s.node));
    QCOMPARE(renderer.readNodeImage(node2).pixelColor(32, 32), QColor(255, 0, 0));
}

void TestRenderer::failedCompileKeepsTheLastGoodResult()
{
    auto s = makeShaderScene(kTintCode);
    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.graph);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.readNodeImage(s.node).pixelColor(8, 8), QColor(255, 0, 0));

    QSignalSpy compiled(&renderer, &TextureRenderer::shaderCompiled);
    s.doc->setShaderCode(s.shader, "vec4 process(vec2 uv)\n{\n    return prop_tnit;\n}\n");
    QVERIFY(!renderer.isNodeClean(s.node));
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(compiled.size(), 1);
    QVERIFY(!compiled[0][1].toBool());
    const auto problems = compiled[0][2].value<QList<ShaderProblem>>();
    QVERIFY(!problems.isEmpty());
    QCOMPARE(problems.first().line, 3);
    // Still the last good program's output.
    QCOMPARE(renderer.readNodeImage(s.node).pixelColor(8, 8), QColor(255, 0, 0));

    // Fixed: renders the new code.
    s.doc->setShaderCode(s.shader, "vec4 process(vec2 uv)\n{\n    return vec4(0.0, 1.0, 0.0, 1.0);\n}\n");
    QVERIFY(renderToCompletion(renderer));
    QVERIFY(renderer.shaderCompiledOk(s.shader->textureId));
    QCOMPARE(renderer.readNodeImage(s.node).pixelColor(8, 8), QColor(0, 255, 0));
}

// Each parameter type the Interface panel adds, used in code, compiles and
// links on the real driver, not only in glslang.
void TestRenderer::everyParamTypeRendersOnTheDriver()
{
    auto s = makeShaderScene("vec4 process(vec2 uv) { return prop_tint; }");
    auto def = s.shader->shader->definition;
    for (auto type : {PropType::Float, PropType::Int, PropType::Bool, PropType::Enum,
                      PropType::Gradient, PropType::Curve, PropType::Image, PropType::String})
        def.params.append(def.newParam(type));
    s.doc->setShaderDefinition(s.shader, def);
    s.doc->setShaderCode(
        s.shader,
        "vec4 process(vec2 uv)\n"
        "{\n"
        "    vec4 c = prop_tint;\n"
        "    c.rgb *= vec3(prop_amount) * 2.0 * float(prop_amount2);\n"
        "    if (prop_enabled) c.b = 1.0;\n"
        "    if (prop_mode == 1) c.g = 1.0;\n"
        "    c.rgb *= sampleGradient(prop_gradient, 1.0) * evalCurve(prop_curve, 1.0);\n"
        "    c.a = 1.0 - texture(prop_image, uv).a * 0.0;\n"
        "    return c;\n"
        "}\n");
    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.graph);
    QSignalSpy compiled(&renderer, &TextureRenderer::shaderCompiled);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(compiled.size(), 1);
    QStringList text;
    for (const auto& p : compiled[0][2].value<QList<ShaderProblem>>())
        text << QString("%1: %2").arg(p.line).arg(p.message);
    QVERIFY2(compiled[0][1].toBool(), qPrintable(text.join("\n")));
    // Red tint, amount 0.5 * 2 * 1, default gradient and curve end at white
    // and 1: still red.
    const QColor c = renderer.readNodeImage(s.node).pixelColor(32, 32);
    QCOMPARE(c.red(), 255);
}

// Convert to Custom Shader (spec §B3.5, M5 gate): for every single-pass
// library node, a @texture node using the converted shader, fed the same
// inputs and holding the same (non-default) values, renders the same pixels.
void TestRenderer::convertedNodesMatchPixelForPixel()
{
    for (auto version : {LibVersion::V2, LibVersion::V3, LibVersion::V4}) {
        Library* lib = libraryForVersion(version);
        auto graph = TextureProject::createEmpty(lib);
        graph->textureWidth = graph->textureHeight = 128;
        auto doc = TextureDocument::wrap(graph);

        // Two different signals to feed inputs.
        QList<TextureNodePtr> sources;
        for (const QString& type : {QStringLiteral("gradientnoise"), QStringLiteral("cell")}) {
            auto src = lib->createNode(type);
            QVERIFY2(src, qPrintable(type));
            src->id = "src_" + type;
            graph->addNode(src);
            sources.append(src);
        }

        QList<QPair<TextureNodePtr, TextureNodePtr>> pairs;
        for (const auto& name : lib->items.keys()) {
            auto node = lib->createNode(name);
            if (!shaderconvert::unsupportedReason(node).isEmpty())
                continue;
            node->id = "lib_" + name;
            node->randomSeed = 7;
            // Off the defaults, so overrides carry them over.
            for (auto* prop : node->props) {
                if (prop->type == PropType::Float) {
                    auto* f = static_cast<FloatProp*>(prop);
                    f->value = f->minValue + 0.37 * (f->maxValue - f->minValue);
                }
                else if (prop->type == PropType::Int) {
                    auto* i = static_cast<IntProp*>(prop);
                    i->value = i->minValue + (i->maxValue - i->minValue) / 3;
                }
                else if (prop->type == PropType::Bool) {
                    auto* b = static_cast<BoolProp*>(prop);
                    b->value = !b->value;
                }
            }
            graph->addNode(node);
            for (int i = 0; i < node->inputs.size(); ++i)
                graph->addConnection(sources[i % sources.size()], node, node->inputs[i]);

            auto conversion = shaderconvert::fromNode(node, lib->createNode(name));
            auto shader = Project::createShaderTexture(conversion.definition.toJson(),
                                                       conversion.code);
            shader->name = name;
            doc->insertTexture(int(doc->textures.size()), shader);
            auto instance = shaderconvert::makeInstance(conversion, node, shader->textureId);
            instance->id = "shd_" + name;
            graph->addNode(instance);
            for (int i = 0; i < node->inputs.size(); ++i)
                graph->addConnection(sources[i % sources.size()], instance,
                                     conversion.inputIds.value(node->inputs[i]));
            doc->bindInstance(graph, instance);
            pairs.append({node, instance});
        }
        QVERIFY(pairs.size() > 20);

        TextureRenderer renderer;
        renderer.setTextures(doc->textures);
        renderer.setProject(graph);
        QVERIFY(renderToCompletion(renderer, 120000));

        QStringList failures;
        for (const auto& [node, instance] : pairs) {
            if (!renderer.shaderCompiledOk(
                    static_cast<TextureInstanceNode*>(instance.data())->refTextureId)) {
                failures << node->typeName + ": didn't compile";
                continue;
            }
            const QImage a = renderer.readNodeImage(node);
            const QImage b = renderer.readNodeImage(instance);
            if (a.isNull() || a.size() != b.size()) {
                failures << node->typeName + ": no image";
                continue;
            }
            int differing = 0;
            for (int y = 0; y < a.height(); ++y)
                for (int x = 0; x < a.width(); ++x)
                    differing += a.pixel(x, y) != b.pixel(x, y);
            if (differing)
                failures << QString("%1: %2 pixels differ").arg(node->typeName).arg(differing);
        }
        QVERIFY2(failures.isEmpty(),
                 qPrintable(QString("v%1\n").arg(int(version)) + failures.join("\n")));
    }
}

// Standalone preview (spec §B4.3): with no graph using the shader, its
// inputs are fed from the preview sources in shader.json.
void TestRenderer::standalonePreviewUsesPreviewSources()
{
    auto def = shadersource::filterTemplateDefinition();
    PreviewSource blue;
    blue.kind = PreviewSource::Color;
    blue.color = QColor(0, 0, 255);
    def.setPreviewSource("i_image", blue);
    auto shader = Project::createShaderTexture(
        def.toJson(), "vec4 process(vec2 uv)\n{\n    return image_connected ? texture(image, uv) : vec4(1.0, 0.0, 0.0, 1.0);\n}\n");
    QScopedPointer<Library> lib(createLibraryForVersion(LibVersion::V3));
    auto preview = shaderpreview::build(shader, lib.data(), 64);
    QVERIFY(preview.graph);
    QCOMPARE(preview.graph->nodes.size(), 2);
    QVERIFY(static_cast<TextureInstanceNode*>(preview.node.data())->isBound());

    TextureRenderer renderer;
    renderer.setProject(preview.graph);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.readNodeImage(preview.node).pixelColor(32, 32), QColor(0, 0, 255));

    // No source: the input isn't connected.
    def.setPreviewSource("i_image", PreviewSource());
    shader->shader->definition = def;
    auto bare = shaderpreview::build(shader, lib.data(), 64);
    QCOMPARE(bare.graph->nodes.size(), 1);
    TextureRenderer renderer2;
    renderer2.setProject(bare.graph);
    QVERIFY(renderToCompletion(renderer2));
    QCOMPARE(renderer2.readNodeImage(bare.node).pixelColor(32, 32), QColor(255, 0, 0));
}

void TestRenderer::brokenShaderRendersTheErrorChecker()
{
    auto s = makeShaderScene("vec4 process(vec2 uv) { return nonsense; }");
    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.graph);
    QVERIFY(renderToCompletion(renderer));
    QVERIFY(!renderer.shaderCompiledOk(s.shader->textureId));
    const QImage image = renderer.readNodeImage(s.node);
    // 8x8 cells of magenta and black.
    QSet<QRgb> colors;
    for (int i = 0; i < 64; i += 8)
        colors.insert(image.pixelColor(i + 4, 4).rgb());
    QVERIFY(colors.contains(QColor(255, 0, 255).rgb()));
    QVERIFY(colors.contains(QColor(0, 0, 0).rgb()));
}

// Spec §B6: contexts are robust where the driver allows. Every context
// shares one group, so they must all ask for the same reset strategy.
void TestRenderer::contextsAskForResetNotification()
{
    QVERIFY(QSurfaceFormat::defaultFormat().testOption(QSurfaceFormat::ResetNotification));
    // The renderer's context (robust too) was created and shares with the
    // global one, which a mismatched strategy would make the driver refuse.
    auto project = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Copper.texture");
    QVERIFY(project);
    project->textureWidth = project->textureHeight = 64;
    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    QVERIFY(!renderer.isGraphicsLost());
}

// A reset (simulated: a GPU can't be reset on demand) stops rendering
// instead of crashing, and names the node that was rendering.
void TestRenderer::gpuResetStopsRenderingAndNamesTheNode()
{
    auto project = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Copper.texture");
    QVERIFY(project);
    project->textureWidth = project->textureHeight = 64;
    // The albedo node renders in any full pass, and something else
    // (what it depends on, at least) before it.
    const QString victim = project->textureChannels[TextureChannel::Albedo].node;
    QVERIFY(!victim.isEmpty());
    qputenv("TEXTURELAB_SIMULATE_GPU_RESET", victim.toUtf8());
    struct Restore {
        ~Restore() { qunsetenv("TEXTURELAB_SIMULATE_GPU_RESET"); }
    } restore;

    TextureRenderer renderer;
    QSignalSpy reset(&renderer, &TextureRenderer::graphicsReset);
    QSignalSpy rendered(&renderer, &TextureRenderer::thumbnailGenerated);
    renderer.setProject(project);
    renderer.update();

    QTRY_COMPARE_WITH_TIMEOUT(reset.count(), 1, 10000);
    QCOMPARE(reset.first().first().toString(), victim);
    QVERIFY(renderer.isGraphicsLost());
    // Nothing renders after it, and asking again doesn't restart it.
    const int after = rendered.count();
    for (const auto& node : project->nodes)
        node->markDirty();
    renderer.update();
    QTest::qWait(200);
    QCOMPARE(rendered.count(), after);
    QVERIFY(!renderer.isRenderComplete());
    QCOMPARE(reset.count(), 1);
}

// Spec §A6.2: one program per generated source, not per node.
void TestRenderer::nodesOfOneTypeShareAProgram()
{
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = 64;
    auto a = project->library->createNode("blend");
    auto b = project->library->createNode("blend");
    auto c = project->library->createNode("perlinnoise");
    for (const auto& n : {a, b, c})
        project->addNode(n);
    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    QVERIFY(renderer.nodeProgram(a));
    QCOMPARE(renderer.nodeProgram(a), renderer.nodeProgram(b));
    QVERIFY(renderer.nodeProgram(c) != renderer.nodeProgram(a));
    QCOMPARE(renderer.cachedProgramCount(), 2);

    // The last node using a program takes it with it.
    project->removeNode(c->id);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.cachedProgramCount(), 1);
}

// Spec M6: the worker renders several nodes per command, so a graph takes
// far fewer round trips than it has nodes.
void TestRenderer::rendersInBatches()
{
    auto project = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Copper.texture");
    QVERIFY(project);
    project->textureWidth = project->textureHeight = 128;
    TextureRenderer renderer;
    QSignalSpy progress(&renderer, &TextureRenderer::renderProgress);
    QSignalSpy rendered(&renderer, &TextureRenderer::thumbnailGenerated);
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    // Every node reports its render...
    QCOMPARE(rendered.count(), int(project->nodes.size()));
    // ...in fewer batches than nodes, and the last report is complete.
    QVERIFY2(progress.count() < project->nodes.size(),
             qPrintable(QString::number(progress.count())));
    QCOMPARE(progress.last()[0].toInt(), int(project->nodes.size()));

    // An edit re-renders the node and what's downstream of it, nothing else.
    rendered.clear();
    auto albedo = project->getNodeById(project->textureChannels[TextureChannel::Albedo].node);
    project->markNodeAsDirty(albedo);
    QVERIFY(renderToCompletion(renderer));
    QStringList ids;
    for (const auto& args : rendered)
        ids << args[0].toString();
    QVERIFY(ids.contains(albedo->id));
    QVERIFY(ids.size() < project->nodes.size());
}

// Spec §A6.2: render state is by id. Undoing a delete recreates the node
// as a new object with the same id; it keeps its texture and renders again.
void TestRenderer::recreatedNodeKeepsItsTexture()
{
    auto project = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Copper.texture");
    QVERIFY(project);
    project->textureWidth = project->textureHeight = 64;
    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    auto old = project->getNodeById(project->textureChannels[TextureChannel::Albedo].node);
    auto* fbo = renderer.nodeFramebuffer(old);
    QVERIFY(fbo);
    const QImage before = renderer.readNodeImage(old);

    // The same node, as a new object (what undo does).
    auto copy = project->library->createNode(old->typeName);
    copy->id = old->id;
    copy->randomSeed = old->randomSeed;
    for (auto it = old->props.begin(); it != old->props.end(); ++it)
        copy->props[it.key()]->setValue(it.value()->getValue());
    project->nodes[old->id] = copy;
    for (const auto& con : project->connections)
        if (con->rightNode == old)
            con->rightNode = copy;

    QVERIFY(!renderer.nodeFramebuffer(copy)); // not bound until update()
    QSignalSpy rendered(&renderer, &TextureRenderer::thumbnailGenerated);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.nodeFramebuffer(copy), fbo);
    QVERIFY(!renderer.nodeFramebuffer(old));
    bool renderedAgain = false;
    for (const auto& args : rendered)
        renderedAgain |= args[0].toString() == copy->id;
    QVERIFY(renderedAgain);
    QCOMPARE(renderer.readNodeImage(copy), before);
}

// Spec §A7.6: image textures belong to the renderer, by asset: one upload
// however many nodes use the image, freed with the last of them.
void TestRenderer::anImageIsUploadedOnce()
{
    QImage source(8, 8, QImage::Format_RGBA8888);
    source.fill(QColor(10, 200, 30));
    const QString id = AssetStore::instance().addImage(source);
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = 32;
    auto a = project->library->createNode("image");
    auto b = project->library->createNode("image");
    for (const auto& n : {a, b}) {
        n->props["image"]->setValue(AssetStore::refForId(id));
        project->addNode(n);
    }
    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.imageTextureCount(), 1);
    QCOMPARE(renderer.readNodeImage(a).pixelColor(4, 4), QColor(10, 200, 30));
    QCOMPARE(renderer.readNodeImage(b).pixelColor(4, 4), QColor(10, 200, 30));

    project->removeNode(a->id);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.imageTextureCount(), 1);
    b->props["image"]->setValue(QString());
    project->markNodeAsDirty(b);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.imageTextureCount(), 0);
}

// A node with several outputs renders each to its own texture; a connection
// reads the output it names, a channel shows the port it names, and a port
// the node drops is freed (spec A-3b).
void TestRenderer::rendersEveryOutputOfANode()
{
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = 16;
    auto split = TextureNodePtr(new TwoOutputNode());
    split->id = "split";
    project->addNode(split);
    auto out = project->library->createNode("output");
    project->addNode(out);
    auto con = project->addConnection(split, "b", out, out->inputs.value(0));
    project->textureChannels[TextureChannel::Albedo] = ChannelRef("split", "a");

    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    QVERIFY(renderer.nodeTexture(split, "a"));
    QVERIFY(renderer.nodeTexture(split, "b"));
    QVERIFY(renderer.nodeTexture(split, "a") != renderer.nodeTexture(split, "b"));
    QCOMPARE(renderer.nodeTexture(split), renderer.nodeTexture(split, "a"));
    QCOMPARE(renderer.readNodeImage(split, "a").pixelColor(8, 8), QColor(Qt::red));
    QCOMPARE(renderer.readNodeImage(split, "b").pixelColor(8, 8), QColor(Qt::blue));
    QCOMPARE(renderer.readNodeImage(out).pixelColor(8, 8), QColor(Qt::blue));
    const auto& channel = project->textureChannels[TextureChannel::Albedo];
    QCOMPARE(renderer.readNodeImage(project->getNodeById(channel.node), channel.port)
                 .pixelColor(8, 8),
             QColor(Qt::red));

    // Rewired to the other output: the downstream node re-renders.
    project->removeConnection(con->id);
    project->addConnection(split, "a", out, out->inputs.value(0));
    QVERIFY(!renderer.isNodeClean(out));
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.readNodeImage(out).pixelColor(8, 8), QColor(Qt::red));

    // A third port, then back to one: textures follow the port list.
    split->outputs = {"a", "b", "c"};
    split->markDirty();
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.readNodeImage(split, "c").pixelColor(8, 8), QColor(Qt::green));
    split->outputs = {"a"};
    split->markDirty();
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.nodeTexture(split, "b"), GLuint(0));
    QCOMPARE(renderer.nodeTexture(split, "c"), GLuint(0));
    QCOMPARE(renderer.readNodeImage(split, "a").pixelColor(8, 8), QColor(Qt::red));
}

// Viewed on its own, a texture shows each graph input's preview: black for a
// colour, mid grey for a grayscale, a flat normal, the colour set, or what's
// connected to its preview input.
void TestRenderer::graphInputPreviewsByKind()
{
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = 16;
    QList<TextureNodePtr> inputs;
    for (int kind = 0; kind < 4; ++kind) {
        auto n = project->library->createNode(GraphInputNode::kTypeName);
        QVERIFY(n);
        n->props["kind"]->setValue(qMin(kind, 2));
        if (kind == 3) {
            n->props["useFallback"]->setValue(true);
            n->props["fallback"]->setValue(QColor(200, 40, 10));
        }
        project->addNode(n);
        inputs << n;
    }
    // Test content plugged into the preview input wins over the kind and
    // the colour set.
    auto content = project->library->createNode("color");
    content->props["color"]->setValue(QColor(20, 90, 220));
    project->addNode(content);
    project->addConnection(content, inputs[3], "preview");

    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    auto near = [](const QColor& a, const QColor& b) {
        return qAbs(a.red() - b.red()) <= 1 && qAbs(a.green() - b.green()) <= 1 &&
               qAbs(a.blue() - b.blue()) <= 1 && a.alpha() == b.alpha();
    };
    const QList<QColor> expected{QColor(0, 0, 0), QColor(128, 128, 128),
                                 QColor(128, 128, 255), QColor(20, 90, 220)};
    for (int i = 0; i < 4; ++i) {
        const QColor got = renderer.readNodeImage(inputs[i]).pixelColor(8, 8);
        QVERIFY2(near(got, expected[i]), qPrintable(QString("kind %1: %2").arg(i).arg(got.name(QColor::HexArgb))));
    }
}

// A shader with four outputs writes them in one pass, each to its own
// port; "output" means the first; connections follow an output by id through
// a reorder, and a removed output's connection is kept as a missing port
// (spec B-4, §B3.6).
void TestRenderer::rendersAFourOutputShader()
{
    auto s = makeShaderScene(QStringLiteral(
        "void process(vec2 uv)\n{\n"
        "    out_a = vec4(1.0, 0.0, 0.0, 1.0);\n"
        "    out_b = vec4(0.0, 1.0, 0.0, 1.0);\n"
        "    out_c = vec4(0.0, 0.0, 1.0, 1.0);\n"
        "    out_d = vec4(0.25, 0.5, 0.75, 1.0) * 2.0;\n}\n"));
    ShaderDefinition def = s.shader->shader->definition;
    def.outputs.clear();
    for (const QString& name : {"a", "b", "c", "d"}) {
        ShaderPort out;
        out.id = "o_" + name;
        out.name = name;
        def.outputs.append(out);
    }
    s.doc->setShaderDefinition(s.shader, def);
    QCOMPARE(s.node->outputs, QStringList({"o_a", "o_b", "o_c", "o_d"}));
    // The channel set in makeShaderScene said "output": the first.
    QCOMPARE(s.graph->textureChannels[TextureChannel::Albedo].port, QString("o_a"));

    auto out = s.graph->library->createNode("output");
    s.graph->addNode(out);
    s.graph->addConnection(s.node, "o_c", out, out->inputs.value(0));

    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.graph);
    QSignalSpy compiled(&renderer, &TextureRenderer::shaderCompiled);
    QVERIFY(renderToCompletion(renderer));
    QVERIFY2(compiled.size() == 1 && compiled[0][1].toBool(), "the shader compiles");
    auto at = [&](const TextureNodePtr& n, const QString& port) {
        return renderer.readNodeImage(n, port).pixelColor(32, 32);
    };
    QCOMPARE(at(s.node, "o_a"), QColor(255, 0, 0));
    QCOMPARE(at(s.node, "o_b"), QColor(0, 255, 0));
    QCOMPARE(at(s.node, "o_c"), QColor(0, 0, 255));
    QCOMPARE(at(s.node, "o_d"), QColor(128, 255, 255)); // clamped
    QCOMPARE(at(s.node, "output"), QColor(255, 0, 0));
    QCOMPARE(at(out, QString()), QColor(0, 0, 255));

    // Reordered: c is still c.
    std::swap(def.outputs[0], def.outputs[2]);
    s.doc->setShaderDefinition(s.shader, def);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(at(s.node, "o_c"), QColor(0, 0, 255));
    QCOMPARE(at(s.node, "o_a"), QColor(255, 0, 0));
    QCOMPARE(at(out, QString()), QColor(0, 0, 255));

    // c removed (and the code with it): the connection stays, drawn missing.
    def.outputs.removeAt(0);
    s.doc->setShaderCode(s.shader, QStringLiteral(
        "void process(vec2 uv)\n{\n"
        "    out_a = vec4(1.0, 0.0, 0.0, 1.0);\n"
        "    out_b = vec4(0.0, 1.0, 0.0, 1.0);\n"
        "    out_d = vec4(1.0);\n}\n"));
    s.doc->setShaderDefinition(s.shader, def);
    QCOMPARE(s.node->missingOutputs(), QStringList({"o_c"}));
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.nodeTexture(s.node, "o_c"), GLuint(0));
    QCOMPARE(at(s.node, "o_b"), QColor(0, 255, 0));
}

// Shared shader libraries (§B3.4): a shader renders with what it includes,
// and editing the library recompiles it.
void TestRenderer::libraryEditsRecompileTheirShaders()
{
    auto s = makeShaderScene(QStringLiteral(
        "vec4 process(vec2 uv) { return vec4(tint(), 1.0); }\n"));
    s.doc->insertShaderLibrary(0, ShaderLibrary{"base", "float level() { return 1.0; }\n", {}});
    s.doc->insertShaderLibrary(1, ShaderLibrary{"colors", "vec3 tint() { return vec3(level(), 0.0, 0.0); }\n", {"base"}});
    ShaderDefinition def = s.shader->shader->definition;
    def.includes = {"colors"};
    s.doc->setShaderDefinition(s.shader, def);

    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.graph);
    QVERIFY(renderToCompletion(renderer));
    QVERIFY2(renderer.shaderCompiledOk(s.shader->textureId), "compiles with its includes");
    auto at = [&]() { return renderer.readNodeImage(s.node, QString()).pixelColor(16, 16); };
    QCOMPARE(at(), QColor(255, 0, 0));

    // An edit to the included library's dependency.
    s.doc->setShaderLibraryCode("base", "float level() { return 0.0; }\n");
    s.doc->setShaderLibraryCode("colors", "vec3 tint() { return vec3(level(), 1.0, 0.0); }\n");
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(at(), QColor(0, 255, 0));

    // A library error is the shader's error, on the library's line.
    s.doc->setShaderLibraryCode("colors", "vec3 tint() {\n  return vec3(1.0)\n}\n");
    QVERIFY(renderToCompletion(renderer));
    QVERIFY(!renderer.shaderCompiledOk(s.shader->textureId));
    const auto problems = renderer.shaderProblems(s.shader->textureId);
    QVERIFY(!problems.isEmpty());
    QCOMPARE(problems.first().library, QStringLiteral("colors"));
}

// A 16-bit PNG (spec §A10 phase 5): values between two 8-bit steps reach
// the node's output as they are.
void TestRenderer::sixteenBitImagesKeepTheirPrecision()
{
    QImage source(8, 8, QImage::Format_RGBA64);
    // 1000/65535 = 0.01526: 8-bit would make it 4/255 = 0.01569.
    source.fill(QColor(QRgba64::fromRgba64(1000, 30000, 65535 - 77, 65535)));
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    QVERIFY(source.save(&buffer, "PNG"));
    const QString id = AssetStore::instance().addImageBytes(png);
    QCOMPARE(AssetStore::instance().info(id).bitDepth, 16);

    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = 32;
    auto node = project->library->createNode("image");
    project->addNode(node);
    node->props["image"]->setValue(AssetStore::refForId(id));
    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    const QByteArray pixels = renderer.readNodePixels(node);
    QVERIFY(!pixels.isEmpty());
    const float* px = reinterpret_cast<const float*>(pixels.constData()) + (16 * 32 + 16) * 4;
    QVERIFY2(qAbs(px[0] - 1000.0f / 65535.0f) < 2e-5f, qPrintable(QString::number(px[0], 'g', 8)));
    QVERIFY2(qAbs(px[1] - 30000.0f / 65535.0f) < 2e-5f, qPrintable(QString::number(px[1], 'g', 8)));
    QVERIFY2(qAbs(px[2] - (65535.0f - 77) / 65535.0f) < 2e-5f, qPrintable(QString::number(px[2], 'g', 8)));
}

// A graph texture used as a node renders what the texture renders on its
// own (spec §A6.2, at seed offset 0), port by port; its graph input reads
// what the host wires into the port, else the input's default.
void TestRenderer::graphInstanceRendersItsTexture()
{
    auto s = makeGraphScene();
    QCOMPARE(s.instance->title, QString("Tile"));
    QCOMPARE(s.instance->outputs, QStringList({"o_albedo", "o_noise", "o_mask"}));
    QCOMPARE(s.instance->inputs, QStringList({"i_mask"}));
    QCOMPARE(s.instance->props.keys(), QStringList({s.tint->id}));

    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.child);
    QVERIFY(renderToCompletion(renderer));
    const QImage childNoise = renderer.readNodeImage(s.child->nodes.value("o_noise"));

    renderer.setProject(s.host);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.instanceError(s.instance), QString());
    QCOMPARE(at(renderer, s.instance, "o_albedo"), QColor(255, 0, 0));
    QCOMPARE(renderer.readNodeImage(s.instance, "o_noise"), childNoise);
    // "output" means the first output.
    QCOMPARE(at(renderer, s.instance, "output"), QColor(255, 0, 0));
    QCOMPARE(at(renderer, s.instance, "o_mask"), QColor(0, 0, 0));

    auto green = addNode(s.host, "color", "h_green");
    green->setProp("color", QColor(0, 255, 0));
    s.host->addConnection(green, s.instance, "i_mask");
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(at(renderer, s.instance, "o_mask"), QColor(0, 255, 0));

    // Downstream of an instance port, like any node.
    auto out = addNode(s.host, "output", "h_out");
    s.host->addConnection(s.instance, "o_mask", out, "image");
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(at(renderer, out), QColor(0, 255, 0));
}

// Overrides drive the exposed variable inside the instance only; the seed
// offset reseeds it (spec §A6.1, §A6.2).
void TestRenderer::graphInstanceOverridesAndSeedOffset()
{
    auto s = makeGraphScene();
    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.host);
    QVERIFY(renderToCompletion(renderer));
    const QImage noise = renderer.readNodeImage(s.instance, "o_noise");

    s.instance->props.value(s.tint->id)->setValue(QColor(0, 0, 255));
    s.instance->markDirty();
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(at(renderer, s.instance, "o_albedo"), QColor(0, 0, 255));
    QVERIFY(static_cast<TextureInstanceNode*>(s.instance.data())->overrides().contains(s.tint->id));
    QCOMPARE(s.tint->value().value<QColor>(), QColor(255, 0, 0)); // the child's is its own

    s.instance->randomSeed = 3;
    s.instance->markDirty();
    QVERIFY(renderToCompletion(renderer));
    QVERIFY(renderer.readNodeImage(s.instance, "o_noise") != noise);
    s.instance->randomSeed = 0;
    s.instance->markDirty();
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.readNodeImage(s.instance, "o_noise"), noise);
}

// N identical instances render once and share the result (spec §A6.2).
void TestRenderer::identicalGraphInstancesRenderOnce()
{
    auto s = makeGraphScene();
    auto second = addInstance(s.host, s.child, "inst2");
    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.host);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.instanceRenders, 1);
    QCOMPARE(renderer.instanceMemoHits, 1);
    for (const QString& port : {"o_albedo", "o_noise", "o_mask"})
        QCOMPARE(renderer.readNodeImage(second, port), renderer.readNodeImage(s.instance, port));

    // Different values: a render of its own.
    second->props.value(s.tint->id)->setValue(QColor(0, 0, 255));
    second->markDirty();
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.instanceRenders, 2);
    QCOMPARE(at(renderer, second, "o_albedo"), QColor(0, 0, 255));
    QCOMPARE(at(renderer, s.instance, "o_albedo"), QColor(255, 0, 0));
}

// Editing the used texture re-renders every instance of it; a default
// changed in the texture reaches instances that don't override it.
void TestRenderer::childEditsReachTheHost()
{
    auto s = makeGraphScene();
    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.host);
    QVERIFY(renderToCompletion(renderer));
    const QImage noise = renderer.readNodeImage(s.instance, "o_noise");

    auto childNoise = s.child->nodes.value("c_noise");
    auto* scale = childNoise->props.value("scale");
    QVERIFY(scale);
    scale->setValue(scale->getValue().toDouble() * 2 + 1);
    s.child->markNodeAsDirty(childNoise);
    renderer.update();
    QVERIFY(!renderer.isNodeClean(s.instance));
    QVERIFY(renderToCompletion(renderer));
    QVERIFY(renderer.readNodeImage(s.instance, "o_noise") != noise);

    s.tint->setValue(QColor(0, 255, 0));
    s.child->applyVariable(s.tint);
    s.doc->graphEdited(s.child);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(at(renderer, s.instance, "o_albedo"), QColor(0, 255, 0));
}

// A graph texture using another: flattened into one render, the middle
// texture's graph input feeding the inner one's.
void TestRenderer::nestedGraphInstancesRender()
{
    auto s = makeGraphScene();
    auto middle = TextureProject::createEmpty();
    middle->name = "Middle";
    s.doc->insertTexture(2, middle);
    auto input = addNode(middle, "@graphinput", "m_in");
    input->setProp("name", "tint in");
    auto inner = addInstance(middle, s.child, "m_tile");
    middle->addConnection(input, inner, "i_mask");
    auto out = addNode(middle, "output", "m_out");
    out->setProp("name", "out");
    middle->addConnection(inner, "o_mask", out, "image");

    auto blue = addNode(s.host, "color", "h_blue");
    blue->setProp("color", QColor(0, 0, 255));
    auto outer = addInstance(s.host, middle, "outer");
    s.host->addConnection(blue, outer, "m_in");
    QCOMPARE(s.doc->nestingDepth(middle), 1);

    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.host);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.instanceError(outer), QString());
    QCOMPARE(at(renderer, outer, "m_out"), QColor(0, 0, 255));
}

// 10 instances per texture, 4 levels deep, is 10,000 nodes: refused with a
// message, without rendering any of it (spec §A6.2).
void TestRenderer::expansionBombsAreRefused()
{
    auto s = makeGraphScene();
    TextureProjectPtr previous = s.child;
    for (int level = 0; level < 4; ++level) {
        auto t = TextureProject::createEmpty();
        t->name = QString("Level %1").arg(level);
        s.doc->insertTexture(int(s.doc->textures.size()), t);
        for (int i = 0; i < 10; ++i)
            addInstance(t, previous, QString("n%1").arg(i));
        auto out = addNode(t, "output", "out");
        t->addConnection(t->nodes.value("n0"), out, "image");
        previous = t;
    }
    auto bomb = addInstance(s.host, previous, "bomb");
    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.host);
    QSignalSpy errors(&renderer, &TextureRenderer::instanceErrorChanged);
    QVERIFY(renderToCompletion(renderer));
    QVERIFY2(renderer.instanceError(bomb).contains("5000"), qPrintable(renderer.instanceError(bomb)));
    QCOMPARE(errors.size(), 1);
    QCOMPARE(renderer.instanceRenders, 1); // only the plain instance
}


// Create Texture from Selection (spec §A8): the host renders the same
// through the new texture, its variable still drives the moved node, and
// undo puts everything back.
void TestRenderer::textureFromSelectionRendersTheSame()
{
    auto host = TextureProject::createEmpty();
    host->name = "Host";
    host->textureWidth = host->textureHeight = 64;
    auto doc = TextureDocument::wrap(host);

    auto noise = addNode(host, "gradientnoise", "h_noise", 0);
    auto tint = addNode(host, "color", "h_tint", 100);
    tint->setProp("color", QColor(255, 0, 0));
    auto mask = addNode(host, "color", "h_mask", 200);
    mask->setProp("color", QColor(128, 128, 128));
    auto blend = addNode(host, "blend", "h_blend", 100);
    host->addConnection(noise, blend, "colorA");
    host->addConnection(tint, blend, "colorB");
    host->addConnection(mask, blend, "opacity");
    auto out = addNode(host, "output", "h_out", 100);
    host->addConnection(blend, out, "image");
    auto out2 = addNode(host, "output", "h_out2", 0);
    host->addConnection(noise, out2, "image");
    auto var = TextureVariable::createFromProp(tint->props.value("color"), "tint", "Tint");
    var->links.append(VariableLink{"h_tint", "color"});
    host->variables << var;
    host->textureChannels[TextureChannel::Albedo] = ChannelRef("h_blend");

    TextureRenderer renderer;
    renderer.setTextures(doc->textures);
    renderer.setProject(host);
    QVERIFY(renderToCompletion(renderer));
    const QImage before = renderer.readNodeImage(out);
    const QImage before2 = renderer.readNodeImage(out2);

    QUndoStack stack;
    auto* command = new ExtractTextureCommand(doc.data(), host, {}, nullptr,
                                              {"h_noise", "h_tint", "h_blend", "h_out"},
                                              "Part");
    QVERIFY(command->isValid());
    auto part = command->texture();
    const QString instanceId = command->instanceId();
    stack.push(command);

    QVERIFY(doc->textures.contains(part));
    QCOMPARE(host->nodes.size(), 4); // mask, both outputs, the instance
    auto instance = host->getNodeById(instanceId);
    QVERIFY(instance && instance->isTextureInstance());
    auto* bound = static_cast<TextureInstanceNode*>(instance.data());
    QVERIFY(bound->isBound() && bound->refersToGraph());
    QCOMPARE(bound->inputs.size(), 1);  // the mask
    QCOMPARE(bound->outputs.size(), 2); // the blend and the noise
    QVERIFY(bound->props.contains(var->id));
    QCOMPARE(part->variables.size(), 1);
    QVERIFY(part->variables.first()->exposed);
    QCOMPARE(host->textureChannels.value(TextureChannel::Albedo).node, instanceId);
    QCOMPARE(var->links.size(), 1);
    QCOMPARE(var->links.first().nodeId, instanceId);

    renderer.setTextures(doc->textures);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.instanceError(instance), QString());
    QCOMPARE(renderer.readNodeImage(out), before);
    QCOMPARE(renderer.readNodeImage(out2), before2);

    // The host's variable reaches the moved node through the instance.
    var->setValue(QColor(0, 0, 255));
    host->applyVariable(var);
    QVERIFY(renderToCompletion(renderer));
    QVERIFY(renderer.readNodeImage(out) != before);
    QCOMPARE(renderer.readNodeImage(out2), before2);
    var->setValue(QColor(255, 0, 0));
    host->applyVariable(var);

    stack.undo();
    QVERIFY(!doc->textures.contains(part));
    QCOMPARE(host->nodes.size(), 6);
    QCOMPARE(host->connections.size(), 5);
    QCOMPARE(host->textureChannels.value(TextureChannel::Albedo).node, QString("h_blend"));
    QCOMPARE(var->links.size(), 1);
    QCOMPARE(var->links.first().nodeId, QString("h_tint"));
    renderer.setTextures(doc->textures);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.readNodeImage(out), before);

    stack.redo();
    renderer.setTextures(doc->textures);
    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(renderer.readNodeImage(out), before);
}



// The guard borrows a texture's sampling and gives back what it had, not
// the pool's defaults: an input can be an image with REPEAT and mips.
// Switching between open textures of different sizes reuses each size's
// intermediates rather than rebuilding them; only the least recently used
// resolution is dropped once there are too many.
void TestRenderer::intermediatePoolKeepsRecentResolutions()
{
    QOffscreenSurface surface;
    surface.create();
    QOpenGLContext context;
    context.setShareContext(QOpenGLContext::globalShareContext());
    QVERIFY(context.create());
    QVERIFY(context.makeCurrent(&surface));
    auto* gl = QOpenGLVersionFunctionsFactory::get<QOpenGLFunctions_3_2_Core>(&context);
    QVERIFY(gl);

    RenderResourceCache cache;
    cache.init(gl, 0);
    // One render: its intermediates, then all of them back to the pool.
    auto render = [&](int size, int count) {
        cache.trimPool(size, size);
        QList<GLuint> ids;
        for (int i = 0; i < count; ++i)
            ids.append(cache.acquireTexture(size, size));
        cache.releaseAllTextures();
        return ids;
    };

    const QList<GLuint> at64 = render(64, 2);
    render(48, 1);
    QCOMPARE(cache.pooledTextureCount(), 3);
    // Back to 64: the same textures, nothing new allocated.
    QCOMPARE(render(64, 2), at64);
    QCOMPARE(cache.pooledTextureCount(), 3);
    QCOMPARE(cache.pooledResolutions().size(), 2);

    // A third and a fourth resolution: 48, now the least recently used,
    // goes; 64 stays.
    render(40, 1);
    QCOMPARE(cache.pooledResolutions().size(), 3);
    render(24, 1);
    const QList<QSize> kept = cache.pooledResolutions();
    QCOMPARE(kept.size(), RenderResourceCache::kMaxPoolResolutions);
    QVERIFY(kept.contains(QSize(64, 64)));
    QVERIFY(!kept.contains(QSize(48, 48)));
    QCOMPARE(cache.pooledTextureCount(), 4);
    QCOMPARE(render(64, 2), at64);

    cache.cleanup();
    QCOMPARE(cache.pooledTextureCount(), 0);
    context.doneCurrent();
}

void TestRenderer::scopedTextureParamsPutBackWhatWasThere()
{
    QOffscreenSurface surface;
    surface.create();
    QOpenGLContext context;
    context.setShareContext(QOpenGLContext::globalShareContext());
    QVERIFY(context.create());
    QVERIFY(context.makeCurrent(&surface));
    auto* gl = QOpenGLVersionFunctionsFactory::get<QOpenGLFunctions_3_2_Core>(&context);
    QVERIFY(gl);

    GLuint tex = 0;
    gl->glGenTextures(1, &tex);
    gl->glBindTexture(GL_TEXTURE_2D, tex);
    gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_MIRRORED_REPEAT);
    gl->glBindTexture(GL_TEXTURE_2D, 0);

    auto param = [&](GLenum name) {
        GLint v = 0;
        gl->glBindTexture(GL_TEXTURE_2D, tex);
        gl->glGetTexParameteriv(GL_TEXTURE_2D, name, &v);
        gl->glBindTexture(GL_TEXTURE_2D, 0);
        return v;
    };
    {
        ScopedTextureParams guard(gl, tex, GL_NEAREST, GL_NEAREST, GL_CLAMP_TO_EDGE);
        QCOMPARE(param(GL_TEXTURE_MIN_FILTER), GL_NEAREST);
        QCOMPARE(param(GL_TEXTURE_WRAP_S), GL_CLAMP_TO_EDGE);
    }
    QCOMPARE(param(GL_TEXTURE_MIN_FILTER), GL_LINEAR_MIPMAP_LINEAR);
    QCOMPARE(param(GL_TEXTURE_MAG_FILTER), GL_LINEAR);
    QCOMPARE(param(GL_TEXTURE_WRAP_S), GL_REPEAT);
    QCOMPARE(param(GL_TEXTURE_WRAP_T), GL_MIRRORED_REPEAT);
    gl->glDeleteTextures(1, &tex);
    context.doneCurrent();
}

// A one-pixel-wide island is an island: its bbox is measured inclusively
// (one pixel is 1/size wide), so it isn't dropped as having no width.
void TestRenderer::floodFillV2KeepsOnePixelIslands()
{
    // A 1x32 line at column 10, a 2x2 block at (30, 30) and a lone pixel
    // at (50, 50), in 64x64 texel coordinates (y down, as read back).
    auto s = makeShaderScene(QStringLiteral(
        "vec4 process(vec2 uv)\n{\n"
        "    vec2 p = floor(vec2(uv.x, 1.0 - uv.y) * 64.0);\n"
        "    bool on = (p.x == 10.0 && p.y >= 8.0 && p.y < 40.0)\n"
        "           || (p.x >= 30.0 && p.x < 32.0 && p.y >= 30.0 && p.y < 32.0)\n"
        "           || (p.x == 50.0 && p.y == 50.0);\n"
        "    return on ? vec4(1.0) : vec4(0.0, 0.0, 0.0, 1.0);\n}\n"));
    auto fill = s.graph->library->createNode("floodfillv2");
    s.graph->addNode(fill);
    s.graph->addConnection(s.node, "output", fill, "image");

    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.graph);
    QVERIFY(renderToCompletion(renderer));
    const FloatImage img = readFloat(renderer, fill, 64);
    QCOMPARE(img.data.size(), 64 * 64 * 16);

    // Background is zero.
    for (int c = 0; c < 4; c++)
        QCOMPARE(img.at(5, 5, c), 0.0f);
    // The line: 1 x 32 pixels.
    for (int y : {8, 20, 39}) {
        QCOMPARE(img.at(10, y, 2), 1.0f / 64);
        QCOMPARE(img.at(10, y, 3), 32.0f / 64);
    }
    QCOMPARE(img.at(10, 7, 2), 0.0f);
    QCOMPARE(img.at(11, 20, 2), 0.0f);
    // The block: 2 x 2.
    QCOMPARE(img.at(31, 31, 2), 2.0f / 64);
    QCOMPARE(img.at(31, 31, 3), 2.0f / 64);
    // The lone pixel: 1 x 1.
    QCOMPARE(img.at(50, 50, 2), 1.0f / 64);
    QCOMPARE(img.at(50, 50, 3), 1.0f / 64);
}

// Wood and Marble are built on top of the tiling noise and must tile too:
// no crease (Wood's rings mirrored at the seam) and no jump (Marble's veins
// flipped by an odd scale), across either seam.
void TestRenderer::perlin3dWoodAndMarbleTile()
{
    const int size = 256;
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = size;
    auto wood = addNode(project, "perlinnoise3d", "wood");
    wood->setProp("output_mode", 3);
    wood->setProp("scale", 3);
    auto marble = addNode(project, "perlinnoise3d", "marble");
    marble->setProp("output_mode", 4);
    marble->setProp("scale", 3);
    // One octave of noise: the finer ones would bury a crease in their own
    // pixel-to-pixel detail. A Z slice off the noise lattice, or the noise
    // flattens along the lattice lines (the seam is one) and Marble's veins
    // bunch up there.
    for (const auto& node : {wood, marble}) {
        node->setProp("octaves", 1);
        node->setProp("z_offset", 0.5);
    }

    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    for (const auto& node : {wood, marble}) {
        const FloatImage img = readFloat(renderer, node, size);
        QCOMPARE(img.data.size(), size * size * 16);
        for (bool acrossX : {true, false}) {
            const SeamStats st = seamStats(img, acrossX);
            QVERIFY2(st.tiles(), qPrintable(node->id + (acrossX ? " left/right: " : " top/bottom: ") +
                                            st.describe()));
        }
    }
}

// Running bond: a brick is one height wherever it is, including the brick
// the left/right seam cuts through on staggered rows — its two halves hash
// to the same id. Offset 1.0 shifts staggered rows by a whole brick, so ids
// there run one past the last column and must wrap too.
void TestRenderer::bricks2BricksKeepOneHeightAcrossTheSeam()
{
    const int size = 256;
    const int cols = 6, rows = 6;
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = size;
    auto bricks = addNode(project, "bricks2", "bricks");
    bricks->setProp("columns", cols);
    bricks->setProp("rows", rows);
    bricks->setProp("heightVariance", 1.0);
    bricks->setProp("mortarWidth", 0.0); // every pixel is brick

    TextureRenderer renderer;
    renderer.setProject(project);
    for (double offset : {0.25, 0.5, 1.0}) {
        bricks->setProp("offset", offset);
        QVERIFY(renderToCompletion(renderer));
        const FloatImage img = readFloat(renderer, bricks, size);
        QCOMPARE(img.data.size(), size * size * 16);
        int seamBricks = 0;
        for (int y = 0; y < size; y++) {
            // The shader's own row/stagger maths (uv.y is bottom-up).
            const double posY = (size - 1 - y + 0.5) / size * rows;
            const bool staggered = posY * 0.5 - std::floor(posY * 0.5) > 0.5;
            auto cell = [&](int x) {
                const double posX = (x + 0.5) / size * cols + (staggered ? offset : 0.0);
                return int(std::floor(posX)) % cols;
            };
            // x and x + 1 in the same brick (x = size - 1 pairs with 0).
            for (int x = 0; x < size; x++) {
                const int next = (x + 1) % size;
                if (cell(x) != cell(next))
                    continue;
                if (next == 0)
                    seamBricks++;
                QVERIFY2(img.at(x, y) == img.at(next, y),
                         qPrintable(QString("offset %1, row %2, x %3: %4 vs %5")
                                        .arg(offset).arg(y).arg(x)
                                        .arg(img.at(x, y)).arg(img.at(next, y))));
            }
        }
        // Fractional offsets cut the staggered rows' bricks at the seam.
        if (offset < 1.0)
            QVERIFY(seamBricks > 0);
    }
}

// The editor's export (float readback, converted on the CPU) writes the same
// bytes as the CLI and the web runtime (8-bit GL readback, Math.round):
// rounded to the nearest step, not truncated.
// One white square, half a tile wide, thrown half a tile in a random
// direction and turned: wherever it lands, across an edge or a corner, all of
// it has to come back in on the other side. v2's Tile Sampler lost the part
// that crossed one of the corners.
void TestRenderer::tileSamplerV4WrapsEveryInstance()
{
    const int size = 128;
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = size;
    auto white = addNode(project, "color", "white");
    auto sampler = addNode(project, "tilesampler", "sampler");
    project->addConnection(white, sampler, "image");
    sampler->setProp("rows", 1);
    sampler->setProp("columns", 1);
    sampler->setProp("scale", 0.5);

    TextureRenderer renderer;
    renderer.setProject(project);
    auto coverage = [&]() {
        const FloatImage img = readFloat(renderer, sampler, size);
        double sum = 0;
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
                sum += img.at(x, y);
        return sum / (size * size);
    };

    QVERIFY(renderToCompletion(renderer));
    QCOMPARE(readFloat(renderer, sampler, size).data.size(), size * size * 16);
    const double centred = coverage();
    QVERIFY2(qAbs(centred - 0.25) < 0.01, qPrintable(QString::number(centred)));

    sampler->setProp("posRand", 0.5);
    sampler->setProp("rotRand", 1.0);
    for (int seed = 1; seed <= 8; seed++) {
        sampler->randomSeed = seed;
        sampler->markDirty();
        QVERIFY(renderToCompletion(renderer));
        const double thrown = coverage();
        QVERIFY2(qAbs(thrown - centred) < 0.01,
                 qPrintable(QString("seed %1: %2 of the tile, %3 when centred")
                                .arg(seed).arg(thrown).arg(centred)));
    }

    // Larger than the tile: it overlaps its own copies and covers everything.
    sampler->setProp("scale", 1.6);
    QVERIFY(renderToCompletion(renderer));
    QVERIFY2(coverage() > 0.999, qPrintable(QString::number(coverage())));
}

// Thirty hard stripes drawn a quarter of their size are finer than the
// pixels. Smoothed, each pixel is the average of the stripes it covers, a
// grey; read at one point, as v2 did and an upgraded graph still does, each
// pixel is whichever stripe that point fell on.
void TestRenderer::tileSamplerV4SmoothsSmallStamps()
{
    const int size = 128;
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = size;
    auto stripes = addNode(project, "stripes", "stripes");
    stripes->setProp("stripes", 30);
    stripes->setProp("smooth", false); // a stamp of hard black and white
    auto sampler = addNode(project, "tilesampler", "sampler");
    project->addConnection(stripes, sampler, "image");
    sampler->setProp("rows", 4);
    sampler->setProp("columns", 4);

    TextureRenderer renderer;
    renderer.setProject(project);
    struct Tally { double mean; double flat; };
    auto tally = [&]() {
        const FloatImage img = readFloat(renderer, sampler, size);
        double sum = 0;
        int flat = 0;
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++) {
                const float v = img.at(x, y);
                sum += v;
                flat += v < 0.01f || v > 0.99f;
            }
        return Tally{sum / (size * size), double(flat) / (size * size)};
    };

    QVERIFY(sampler->hasProp("smooth"));
    QVERIFY(renderToCompletion(renderer));
    const Tally smooth = tally();
    QVERIFY2(qAbs(smooth.mean - 0.5) < 0.05, qPrintable(QString::number(smooth.mean)));
    QVERIFY2(smooth.flat < 0.05, qPrintable(QString::number(smooth.flat)));

    sampler->setProp("smooth", false);
    QVERIFY(renderToCompletion(renderer));
    const Tally point = tally();
    QVERIFY2(point.flat > 0.999, qPrintable(QString::number(point.flat)));
}

// Four instances in a row over a map that runs left to right. Each takes the
// map's value under its own centre, as intensity and as colour. v2 read the
// Intensity map half a tile away and had no colour.
void TestRenderer::tileSamplerV4ReadsItsMapsAtTheInstance()
{
    auto s = makeShaderScene(QStringLiteral(
        "vec4 process(vec2 uv)\n{\n    return vec4(uv.x, 1.0 - uv.x, 0.25, 1.0);\n}\n"));
    auto white = s.graph->library->createNode("color");
    s.graph->addNode(white);
    auto make = [&](const QString& id, const QString& mapInput) {
        auto sampler = s.graph->library->createNode("tilesampler");
        sampler->id = id;
        s.graph->addNode(sampler);
        s.graph->addConnection(white, sampler, "image");
        s.graph->addConnection(s.node, "output", sampler, mapInput);
        sampler->setProp("rows", 1);
        sampler->setProp("columns", 4);
        sampler->setProp("scale", 0.5);
        return sampler;
    };
    auto byIntensity = make("by_intensity", "intensity");
    auto byColor = make("by_color", "color");

    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.graph);
    QVERIFY(renderToCompletion(renderer));
    const FloatImage intensity = readFloat(renderer, byIntensity, 64);
    const FloatImage colour = readFloat(renderer, byColor, 64);
    QCOMPARE(intensity.data.size(), 64 * 64 * 16);
    QCOMPARE(colour.data.size(), 64 * 64 * 16);
    for (int k = 0; k < 4; k++) {
        const double centre = (k + 0.5) / 4;
        const int x = int(centre * 64), y = 32;
        // within a texel of the map's value at the centre
        QVERIFY2(qAbs(intensity.at(x, y) - centre) < 0.02,
                 qPrintable(QString("instance %1: intensity %2").arg(k).arg(intensity.at(x, y))));
        QVERIFY2(qAbs(colour.at(x, y, 0) - centre) < 0.02 &&
                     qAbs(colour.at(x, y, 1) - (1 - centre)) < 0.02 &&
                     qAbs(colour.at(x, y, 2) - 0.25) < 0.02,
                 qPrintable(QString("instance %1: colour %2 %3 %4").arg(k)
                                .arg(colour.at(x, y, 0)).arg(colour.at(x, y, 1)).arg(colour.at(x, y, 2))));
        // and nothing between the instances
        QCOMPARE(intensity.at(int((k + 1.0) / 4 * 64) % 64, y), 0.0f);
    }
}

void TestRenderer::mapRangeV4ClampsWhenAsked()
{
    auto s = makeShaderScene(QStringLiteral(
        "vec4 process(vec2 uv)\n{\n    return vec4(vec3(uv.x), 1.0);\n}\n"));
    auto make = [&](const QString& id, bool clamp, double outMin, double outMax) {
        auto range = s.graph->library->createNode("maprange");
        range->id = id;
        s.graph->addNode(range);
        s.graph->addConnection(s.node, "output", range, "color");
        range->setProp("in_min", 0.4);
        range->setProp("in_max", 0.6);
        range->setProp("out_min", outMin);
        range->setProp("out_max", outMax);
        range->setProp("clamp", clamp);
        return range;
    };
    auto loose = make("loose", false, 0.2, 0.8);
    auto clamped = make("clamped", true, 0.2, 0.8);
    auto inverted = make("inverted", true, 0.8, 0.2); // an inverted range clamps too

    TextureRenderer renderer;
    renderer.setTextures(s.doc->textures);
    renderer.setProject(s.graph);
    QVERIFY(renderToCompletion(renderer));
    const FloatImage a = readFloat(renderer, loose, 64);
    const FloatImage b = readFloat(renderer, clamped, 64);
    const FloatImage c = readFloat(renderer, inverted, 64);
    QCOMPARE(c.data.size(), 64 * 64 * 16);
    // As before: values run past both ends of the output range, as far as
    // 0 and 1, where every node's output stops.
    QCOMPARE(a.at(4, 32), 0.0f);
    QCOMPARE(a.at(60, 32), 1.0f);
    // Clamped: they stop at the output range.
    QCOMPARE(b.at(4, 32), 0.2f);
    QCOMPARE(b.at(60, 32), 0.8f);
    QCOMPARE(c.at(4, 32), 0.8f);
    QCOMPARE(c.at(60, 32), 0.2f);
    // Inside the range the two agree.
    QCOMPARE(b.at(32, 32), a.at(32, 32));
}

// A hexagon bevelled and then moved so the tile's edges cut it, against the
// same hexagon moved first and bevelled after. With Tiling the two agree:
// the bevel goes round the seam. Without, as in v3, the cut pieces are
// bevelled as if nothing lay past the image's edge.
void TestRenderer::bevelV4MeasuresRoundTheTile()
{
    const int size = 128;
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = size;
    auto shape = addNode(project, "polygon", "shape");
    shape->setProp("radius", 0.6);
    auto move = [&](const TextureNodePtr& from, const char* id) {
        auto moved = addNode(project, "transform2d", id);
        moved->setProp("translateX", 0.42);
        moved->setProp("translateY", 0.3);
        moved->setProp("clamp", false);
        project->addConnection(from, moved, "image");
        return moved;
    };
    auto bevelOf = [&](const TextureNodePtr& from, const char* id) {
        auto bevel = addNode(project, "bevelv2", id);
        bevel->setProp("distance", 60.0);
        project->addConnection(from, bevel, "image");
        return bevel;
    };
    auto reference = move(bevelOf(shape, "bevelled"), "reference");
    auto cut = move(shape, "cut");
    auto tiling = bevelOf(cut, "tiling");
    auto plain = bevelOf(cut, "plain");
    QVERIFY(tiling->hasProp("tiling"));
    plain->setProp("tiling", false);

    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    const FloatImage want = readFloat(renderer, reference, size);
    auto furthest = [&](const TextureNodePtr& node) {
        const FloatImage got = readFloat(renderer, node, size);
        float worst = 0;
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
                worst = qMax(worst, qAbs(got.at(x, y) - want.at(x, y)));
        return worst;
    };
    QVERIFY2(furthest(tiling) < 0.02f, qPrintable(QString::number(furthest(tiling))));
    QVERIFY2(furthest(plain) > 0.15f, qPrintable(QString::number(furthest(plain))));
}

void TestRenderer::distanceTransformV4MeasuresRoundTheTile()
{
    // The same check as the bevel's: a shape moved so that it is cut by the
    // tile's edges must get the field the whole shape gets, moved.
    const int size = 128;
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = size;
    auto shape = addNode(project, "polygon", "shape");
    shape->setProp("radius", 0.6);
    auto move = [&](const TextureNodePtr& from, const char* id) {
        auto moved = addNode(project, "transform2d", id);
        moved->setProp("translateX", 0.42);
        moved->setProp("translateY", 0.3);
        moved->setProp("clamp", false);
        project->addConnection(from, moved, "image");
        return moved;
    };
    auto fieldOf = [&](const TextureNodePtr& from, const char* id) {
        auto field = addNode(project, "distancetransform", id);
        field->setProp("spread", 0.4);
        project->addConnection(from, field, "mask");
        return field;
    };
    auto reference = move(fieldOf(shape, "field"), "reference");
    auto cut = move(shape, "cut");
    auto tiling = fieldOf(cut, "tiling");
    auto plain = fieldOf(cut, "plain");
    QVERIFY(tiling->hasProp("tiling"));
    plain->setProp("tiling", false);

    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    const FloatImage want = readFloat(renderer, reference, size);
    auto furthest = [&](const TextureNodePtr& node) {
        const FloatImage got = readFloat(renderer, node, size);
        float worst = 0;
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
                worst = qMax(worst, qAbs(got.at(x, y) - want.at(x, y)));
        return worst;
    };
    QVERIFY2(furthest(tiling) < 0.03f, qPrintable(QString::number(furthest(tiling))));
    QVERIFY2(furthest(plain) > 0.15f, qPrintable(QString::number(furthest(plain))));
}

void TestRenderer::tileSamplerV4TurnsEveryOtherStamp()
{
    // A flat bar, 4 x 4. Just right of a cell's centre is on the bar while it
    // lies flat; just above the centre is on it once it is turned 90 degrees.
    const int size = 128;
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = size;
    auto square = addNode(project, "polygon", "square");
    square->setProp("sides", 4);
    square->setProp("radius", 1.0);
    auto bar = addNode(project, "transform2d", "bar");
    bar->setProp("scaleY", 0.2);
    project->addConnection(square, bar, "image");
    auto sampler = addNode(project, "tilesampler", "sampler");
    project->addConnection(bar, sampler, "image");
    sampler->setProp("rows", 4);
    sampler->setProp("columns", 4);
    QVERIFY(sampler->hasProp("alternate"));

    TextureRenderer renderer;
    renderer.setProject(project);
    // true where the bar in cell (column, row) stands upright
    auto upright = [&](const FloatImage& img, int column, int row, bool* clear) {
        const int cx = column * 32 + 16, cy = row * 32 + 16;
        const float beside = img.at(cx + 9, cy), above = img.at(cx, cy + 9);
        *clear = (beside > 0.9f) != (above > 0.9f);
        return above > 0.9f;
    };
    struct Case { int mode; const char* name; };
    for (const Case& c : {Case{0, "none"}, Case{1, "checker"}, Case{2, "rows"}, Case{3, "columns"}}) {
        sampler->setProp("alternate", c.mode);
        QVERIFY(renderToCompletion(renderer));
        const FloatImage img = readFloat(renderer, sampler, size);
        int turned = 0;
        for (int row = 0; row < 4; row++)
            for (int column = 0; column < 4; column++) {
                bool clear = false;
                const bool up = upright(img, column, row, &clear);
                QVERIFY2(clear, c.name);
                turned += up;
                // the same answer for a cell's diagonal neighbour in a checker,
                // its row in "rows", its column in "columns"
                bool clear2 = false;
                if (c.mode == 1)
                    QCOMPARE(upright(img, (column + 1) % 4, (row + 1) % 4, &clear2), up);
                if (c.mode == 2)
                    QCOMPARE(upright(img, (column + 1) % 4, row, &clear2), up);
                if (c.mode == 3)
                    QCOMPARE(upright(img, column, (row + 1) % 4, &clear2), up);
            }
        QCOMPARE(turned, c.mode == 0 ? 0 : 8);
    }

    // Alternate Rotation is how far: half a turn leaves a bar looking the same.
    sampler->setProp("alternate", 1);
    sampler->setProp("altRot", 180.0);
    QVERIFY(renderToCompletion(renderer));
    const FloatImage half = readFloat(renderer, sampler, size);
    for (int row = 0; row < 4; row++)
        for (int column = 0; column < 4; column++) {
            bool clear = false;
            QVERIFY(!upright(half, column, row, &clear));
        }
}

void TestRenderer::stripesV4SmoothsItsEdgesAndLeansEitherWay()
{
    const int size = 128;
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = size;
    auto make = [&](const char* id, bool smooth, bool reverse) {
        auto node = addNode(project, "stripes", id);
        node->setProp("stripes", 5);
        node->setProp("shift", 3);
        node->setProp("width", 0.35);
        node->setProp("smooth", smooth);
        node->setProp("reverse", reverse);
        return node;
    };
    auto hard = make("hard", false, false);
    auto smooth = make("smooth", true, false);
    auto reversed = make("reversed", true, true);

    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    const FloatImage h = readFloat(renderer, hard, size);
    const FloatImage s = readFloat(renderer, smooth, size);
    const FloatImage r = readFloat(renderer, reversed, size);

    double hardMean = 0, smoothMean = 0, mirrored = 0;
    int hardBetween = 0, smoothBetween = 0, far = 0;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            const float a = h.at(x, y), b = s.at(x, y);
            hardMean += a;
            smoothMean += b;
            hardBetween += a > 0.02f && a < 0.98f;
            smoothBetween += b > 0.02f && b < 0.98f;
            // the smooth stripe is the hard one with its edge pixels shaded
            far += qAbs(a - b) > 0.5f + 1e-3f;
            // leaning the other way is the same picture upside down
            mirrored = qMax(mirrored, double(qAbs(r.at(x, y) - s.at(x, size - 1 - y))));
        }
    const double n = double(size) * size;
    QCOMPARE(hardBetween, 0);
    QVERIFY2(smoothBetween > size, qPrintable(QString::number(smoothBetween)));
    QCOMPARE(far, 0);
    QVERIFY2(qAbs(hardMean - smoothMean) / n < 0.01, qPrintable(QString::number((hardMean - smoothMean) / n)));
    QVERIFY2(mirrored < 0.05, qPrintable(QString::number(mirrored)));
    for (bool acrossX : {true, false}) {
        const auto st = seamStats(s, acrossX);
        QVERIFY2(st.tiles(), qPrintable(st.describe()));
    }
}

void TestRenderer::directionalScratchesV4GoAnyWayAndTile()
{
    const int size = 256;
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = size;
    auto make = [&](const char* id, int angle, int directions) {
        auto node = addNode(project, "directionalscratches", id);
        node->setProp("angle", angle);
        node->setProp("count", 60);
        node->setProp("density", 0.8);
        node->setProp("length", 0.25);
        node->setProp("width", 0.5);
        node->setProp("directions", directions);
        return node;
    };
    auto flat = make("flat", 0, 8);
    auto any = make("any", 4, 12);
    auto few = make("few", 4, 2);

    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));

    // How much of the image's change is along x: all of a horizontal
    // scratch's edges face up and down, so nearly none of it.
    auto alongX = [&](const FloatImage& img, double* ink) {
        double dx = 0, dy = 0, sum = 0;
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++) {
                dx += qAbs(img.at(x + 1, y) - img.at(x, y));
                dy += qAbs(img.at(x, y + 1) - img.at(x, y));
                sum += img.at(x, y);
            }
        *ink = sum / (double(size) * size);
        return dx / (dx + dy);
    };
    double flatInk = 0, anyInk = 0, fewInk = 0;
    const double flatShare = alongX(readFloat(renderer, flat, size), &flatInk);
    const FloatImage anyImage = readFloat(renderer, any, size);
    const double anyShare = alongX(anyImage, &anyInk);
    alongX(readFloat(renderer, few, size), &fewInk);
    QVERIFY2(flatShare < 0.15, qPrintable(QString::number(flatShare)));
    QVERIFY2(anyShare > 0.35 && anyShare < 0.65, qPrintable(QString::number(anyShare)));
    QVERIFY2(anyInk > 0.02, qPrintable(QString::number(anyInk)));
    // more directions, more scratches
    QVERIFY2(anyInk > 2 * fewInk && fewInk > 0.002,
             qPrintable(QString("%1 %2").arg(anyInk).arg(fewInk)));
    for (bool acrossX : {true, false}) {
        const auto st = seamStats(anyImage, acrossX);
        QVERIFY2(st.tiles(), qPrintable(st.describe()));
    }
}

void TestRenderer::v4NodesRenderAsTheirPredecessorsWhenSetTo()
{
    // Stripes with Smooth Edges off, Directional Scratches at a fixed angle
    // and Distance Transform with Tiling off are the v3 library's nodes,
    // pixel for pixel: that is what an upgraded graph gets.
    const int size = 96;
    struct Built { TextureProjectPtr project; QList<TextureNodePtr> nodes; };
    auto build = [&](LibVersion version) {
        Built b;
        b.project = TextureProject::createEmpty(libraryForVersion(version));
        b.project->textureWidth = b.project->textureHeight = size;
        auto stripes = addNode(b.project, "stripes", "stripes");
        stripes->setProp("stripes", 7);
        stripes->setProp("shift", 2);
        stripes->setProp("width", 0.4);
        auto scratches = addNode(b.project, "directionalscratches", "scratches");
        scratches->setProp("angle", 1);
        scratches->setProp("layers", 3);
        scratches->setProp("waviness", 0.4);
        auto shape = addNode(b.project, "polygon", "shape");
        shape->setProp("radius", 0.9);
        auto field = addNode(b.project, "distancetransform", "field");
        b.project->addConnection(shape, field, "mask");
        if (version == LibVersion::V4) {
            stripes->setProp("smooth", false);
            field->setProp("tiling", false);
        }
        b.nodes = {stripes, scratches, field};
        return b;
    };
    Built v3 = build(LibVersion::V3), v4 = build(LibVersion::V4);
    QVERIFY(!v3.nodes[0]->hasProp("smooth"));
    QVERIFY(!v3.nodes[1]->hasProp("directions"));
    QVERIFY(!v3.nodes[2]->hasProp("tiling"));
    TextureRenderer old, current;
    old.setProject(v3.project);
    current.setProject(v4.project);
    QVERIFY(renderToCompletion(old));
    QVERIFY(renderToCompletion(current));
    for (int i = 0; i < v3.nodes.size(); i++)
        QVERIFY2(readFloat(old, v3.nodes[i], size).data == readFloat(current, v4.nodes[i], size).data,
                 qPrintable(v3.nodes[i]->id));
}

void TestRenderer::strandsGrowUpFromTheRootAndStayInside()
{
    const int size = 128;
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = size;
    auto strands = addNode(project, "strands", "strands");

    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    const FloatImage img = readFloat(renderer, strands, size);
    QCOMPARE(img.data.size(), size * size * 16);

    // Black all round the edge: a stamp that leaves nothing behind.
    for (int i = 0; i < size; i++) {
        QCOMPARE(img.at(i, 0), 0.0f);
        QCOMPARE(img.at(i, size - 1), 0.0f);
        QCOMPARE(img.at(0, i), 0.0f);
        QCOMPARE(img.at(size - 1, i), 0.0f);
    }
    // The root is at the bottom and the value climbs to the tips.
    auto brightest = [&](int y) {
        float m = 0;
        for (int x = 0; x < size; x++)
            m = qMax(m, img.at(x, y));
        return m;
    };
    const float nearRoot = brightest(size * 7 / 8), nearTip = brightest(size * 2 / 8);
    QVERIFY2(nearRoot > 0.05f && nearTip > nearRoot + 0.2f,
             qPrintable(QString("root %1 tip %2").arg(nearRoot).arg(nearTip)));

    // Another seed, another clump.
    strands->randomSeed = strands->randomSeed + 5;
    strands->markDirty();
    QVERIFY(renderToCompletion(renderer));
    QVERIFY(readFloat(renderer, strands, size).data != img.data);
}

// A strand's thickness is measured across it, so one that leans covers more
// of each row of pixels than an upright one, by the slant; and strands
// thinner than a pixel come out faint, not as dotted lines at half strength.
void TestRenderer::strandsKeepTheirThicknessAndFadeWhenThin()
{
    const int size = 256;
    auto project = TextureProject::createEmpty();
    project->textureWidth = project->textureHeight = size;
    auto strand = addNode(project, "strands", "strand");
    strand->setProp("count", 1);
    strand->setProp("width", 0.1);
    strand->setProp("thickness", 1.0);
    strand->setProp("taper", 0.0);
    strand->setProp("softness", 0.0);
    strand->setProp("rootValue", 1.0);
    strand->setProp("lengthRand", 0.0);
    strand->setProp("bendRand", 0.0);
    strand->setProp("valueRand", 0.0);

    TextureRenderer renderer;
    renderer.setProject(project);
    // Nine tenths of the way up, where a strand bent all the way leans by 0.9.
    const int row = int(size * (1.0 - (0.05 + 0.9 * 0.9)));
    auto rowSum = [&]() {
        const FloatImage img = readFloat(renderer, strand, size);
        double sum = 0;
        for (int x = 0; x < size; x++)
            sum += img.at(x, row);
        return sum;
    };
    QVERIFY(renderToCompletion(renderer));
    const double upright = rowSum();
    QVERIFY2(qAbs(upright - 0.1 * size) < 1.0, qPrintable(QString::number(upright)));

    strand->setProp("bend", 1.0);
    QVERIFY(renderToCompletion(renderer));
    const double leaning = rowSum();
    const double slant = std::sqrt(1.0 + 0.9 * 0.9);
    QVERIFY2(qAbs(leaning / upright - slant) < 0.06,
             qPrintable(QString("%1 upright, %2 leaning").arg(upright).arg(leaning)));

    // Sixty-four strands a tenth of a pixel wide.
    strand->setProp("bend", 0.0);
    strand->setProp("count", 64);
    strand->setProp("width", 0.9);
    strand->setProp("thickness", 0.03);
    QVERIFY(renderToCompletion(renderer));
    const FloatImage thin = readFloat(renderer, strand, size);
    float brightest = 0;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++)
            brightest = qMax(brightest, thin.at(x, y));
    QVERIFY2(brightest > 0.0f && brightest < 0.3f, qPrintable(QString::number(brightest)));
}

void TestRenderer::exportsMatchTheReadback()
{
    auto project = load(QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples/Copper.texture");
    QVERIFY(project);
    project->textureWidth = project->textureHeight = 128;
    TextureRenderer renderer;
    renderer.setProject(project);
    QVERIFY(renderToCompletion(renderer));
    TextureNodePtr noise;
    for (const auto& node : project->nodes)
        if (node->typeName == QLatin1String("fractalnoise"))
            noise = node;
    QVERIFY(noise);

    const QImage readback = renderer.readNodeImage(noise);
    QVERIFY(!readback.isNull());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath("noise.png");
    renderer.ctx->makeCurrent(renderer.surface);
    Exporter exporter;
    const ExportResult result =
        exporter.exportTexture(renderer.nodeFramebuffer(noise), path, 0, 0);
    renderer.ctx->doneCurrent();
    QVERIFY2(result.success, qPrintable(result.errorMessage));

    const QImage exported = QImage(path).convertToFormat(QImage::Format_RGBA8888);
    QCOMPARE(exported.size(), readback.size());
    int differing = 0;
    for (int y = 0; y < exported.height(); ++y)
        if (memcmp(exported.constScanLine(y), readback.constScanLine(y),
                   size_t(exported.width()) * 4) != 0)
            ++differing;
    QCOMPARE(differing, 0);
}

int main(int argc, char** argv)
{
    // As the app sets up GL (main.cpp).
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    // Same as the app (main.cpp): 3.2 core with reset notification.
    QSurfaceFormat::setDefaultFormat(glformat::core32());
    QGuiApplication app(argc, argv);
    TestRenderer test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_renderer.moc"
