// Multi-texture documents (spec Part A phase 2, milestone M2): the document
// model, its undoable commands, the Project panel's asset operations, saving
// N textures, and export names.

#include "document.h"
#include "exportnames.h"
#include "libraries/library.h"
#include "libraries/libversion.h"
#include "models.h"
#include "package/assetstore.h"
#include "package/tlab.h"
#include "clipboard.h"
#include "project.h"
#include "props.h"
#include "textureinstancenode.h"
#include "undo/documentcommands.h"
#include "telemetry.h"
#include "undo/extracttexturecommand.h"
#include "iblsampler.h"

#include <QBuffer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUndoStack>
#include <QtMath>
#include <QtTest>
#include <cmath>

namespace {

QByteArray png(int w, int h, QColor color)
{
    QImage image(w, h, QImage::Format_RGBA8888);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

QString addPng(QColor color, int size = 4)
{
    return AssetStore::instance().addImageBytes(png(size, size, color));
}

ImageProp* imageProp(const TextureProjectPtr& t, const QString& nodeId)
{
    return static_cast<ImageProp*>(t->nodes.value(nodeId)->props.value("image"));
}

// A texture with one image node "img" showing `assetId`, plus an output.
TextureProjectPtr textureWithImage(const QString& name, const QString& assetId)
{
    auto t = TextureProject::createEmpty();
    t->name = name;
    auto image = t->library->createNode("image");
    image->id = "img";
    t->addNode(image);
    imageProp(t, "img")->setAsset(assetId);
    auto output = t->library->createNode("output");
    output->id = "out";
    t->addNode(output);
    t->addConnection(image, output, output->inputs.value(0));
    t->textureChannels[TextureChannel::Albedo] = ChannelRef("out");
    return t;
}

TextureDocumentPtr twoTextureDocument(const QString& imageA, const QString& imageB)
{
    auto doc = TextureDocument::create();
    doc->name = "Bricks";
    doc->textures << textureWithImage("Wall", imageA) << textureWithImage("Mortar", imageB);
    doc->ensureTextureIds();
    return doc;
}

} // namespace

class TestDocument : public QObject {
    Q_OBJECT

private slots:
    void wrapGivesOneTexture();
    void nodeDeletesItsProps();
    void sharedLibraryPerVersion();
    void sceneTemplates();
    void sceneCoverIsSavedInTheFile();
    void instanceEnumOffersOnlyEnabledOptions();
    void extractRefusesASelectionThatLoopsOutside();
    void telemetryScrubsPaths();
    void ensureTextureIdsMakesThemUnique();
    void uniqueTextureNames();
    void savesAndOpensSeveralTextures();
    void entryTextureRoundTrips();
    void legacyFileIsOneTexture();
    void textureCommandsUndo();
    void removingEntryTextureMovesEntry();
    void importedImagesAreKept();
    void replaceImageUpdatesEveryUse();
    void deleteImageClearsUsesUndoably();
    void removeUnusedKeepsUsed();
    void renameImageIsSaved();
    void exportNamesAreUniqueAcrossTextures();
    void exportNamesExpandTokens();

    // Presentation scenes (M3)
    void newDocumentHasImplicitPreview();
    void implicitPreviewIsNotSaved();
    void editedScenesRoundTrip();
    void sceneKeepsUnknownKeys();
    void sceneEditsUndoAndMerge();
    void addAndRemoveScenes();
    void cameraAndLightAnglesRoundTrip();
    void objectsCamerasAndRenderRoundTrip();
    void olderScenesReadAsOneObject();
    void floorSnapsUnderTheLowestObject();
    void sceneMeshRefsArePerObject();
    void orbitingIsKeptAcrossEdits();
    void lightsShadowsAndFloorRoundTrip();
    void graphInstanceTakesTheInterface();
    void graphInstancesRoundTrip();
    void graphInstanceCyclesAreRefused();
    void graphInstanceNestingIsCapped();
    void graphInstanceDriftHeals();
    void pastedInstancesBringTheirTextures();
};

namespace {
int deletedProps = 0;
struct CountedProp : FloatProp {
    ~CountedProp() override { ++deletedProps; }
};
} // namespace

// A node owns its props and groups; a @texture node also frees the props an
// earlier bind replaced, and nothing is freed twice (ASan builds check that).
void TestDocument::nodeDeletesItsProps()
{
    deletedProps = 0;
    {
        TextureNodePtr node(new TextureNode());
        auto* group = node->createGroup("g");
        for (const char* name : {"a", "b", "c"}) {
            auto* prop = new CountedProp();
            prop->name = name;
            node->props.insert(name, prop);
        }
        group->add(node->props.value("a"));
    }
    QCOMPARE(deletedProps, 3);

    auto t = TextureProject::createEmpty();
    auto instance = t->library->createNode(TextureInstanceNode::kTypeName);
    QVERIFY(instance);
    auto* p = new CountedProp();
    p->name = "x";
    instance->props.insert("x", p);
    // Retires "x"; the node still frees it.
    static_cast<TextureInstanceNode*>(instance.data())->setOverrides(QJsonObject());
    QVERIFY(instance->props.isEmpty());
    deletedProps = 0;
    instance.clear();
    QCOMPARE(deletedProps, 1);
}

// Every project at a version uses the one library for it.
void TestDocument::sharedLibraryPerVersion()
{
    QCOMPARE(libraryForVersion(LibVersion::V1), libraryForVersion(LibVersion::V2));
    QVERIFY(libraryForVersion(LibVersion::V2) != libraryForVersion(LibVersion::V3));
    QVERIFY(libraryForVersion(LibVersion::V3) != libraryForVersion(LibVersion::V4));
    QCOMPARE(TextureProject::createEmpty()->library, libraryForVersion(LibVersion::V4));
    QCOMPARE(TextureProject::createEmpty()->libraryVersion, QStringLiteral("v4"));
    auto a = Project::loadTextureFromJson(QJsonObject{{"libraryVersion", "v3"}});
    auto b = Project::loadTextureFromJson(QJsonObject{{"libraryVersion", "v3"}});
    QVERIFY(a && b);
    QCOMPARE(a->library, b->library);
}

void TestDocument::wrapGivesOneTexture()
{
    auto t = TextureProject::createEmpty();
    t->name = "Solo";
    t->exportFilePattern = "${name}";
    auto doc = TextureDocument::wrap(t);
    QCOMPARE(doc->textures.size(), 1);
    QCOMPARE(doc->entryTexture(), t);
    QVERIFY(tlab::isValidTextureId(t->textureId));
    QCOMPARE(doc->exportFilePattern, QString("${name}"));
}

void TestDocument::ensureTextureIdsMakesThemUnique()
{
    auto doc = TextureDocument::create();
    auto a = TextureProject::createEmpty(), b = TextureProject::createEmpty(),
         c = TextureProject::createEmpty();
    a->textureId = "tex_same";
    b->textureId = "tex_same";  // a duplicate (a copy pasted in, say)
    c->textureId = "../escape"; // not usable as an entry name
    doc->textures << a << b << c;
    doc->ensureTextureIds();
    QCOMPARE(a->textureId, QString("tex_same"));
    QVERIFY(b->textureId != a->textureId);
    QVERIFY(tlab::isValidTextureId(b->textureId));
    QVERIFY(tlab::isValidTextureId(c->textureId));
    QCOMPARE(doc->entryTextureId, a->textureId);
}

void TestDocument::uniqueTextureNames()
{
    auto doc = TextureDocument::create();
    auto a = TextureProject::createEmpty();
    a->name = "Brick";
    doc->textures << a;
    QCOMPARE(doc->uniqueTextureName("Mortar"), QString("Mortar"));
    QCOMPARE(doc->uniqueTextureName("brick"), QString("brick 2"));
    auto b = TextureProject::createEmpty();
    b->name = "Brick 2";
    doc->textures << b;
    QCOMPARE(doc->uniqueTextureName("Brick 2"), QString("Brick 3"));
    // Renaming a texture to its own name isn't a clash.
    QCOMPARE(doc->uniqueTextureName("Brick", a), QString("Brick"));
    QCOMPARE(doc->uniqueTextureName("  "), QString("Texture"));
}

void TestDocument::savesAndOpensSeveralTextures()
{
    const QString red = addPng(Qt::red), blue = addPng(Qt::blue);
    auto doc = twoTextureDocument(red, blue);
    doc->textures[1]->textureWidth = doc->textures[1]->textureHeight = 512;
    doc->textures[1]->libraryVersion = "v3";
    doc->exportFilePattern = "${project}_${texture}_${name}";

    auto written = tlab::write(*doc, {}, "test");
    QVERIFY2(written.ok, qPrintable(written.error));
    // Both images go in, once each.
    QCOMPARE(written.assetNames.size(), 2);

    auto read = tlab::readBytes(written.bytes);
    QVERIFY2(read.ok, qPrintable(read.error));
    QCOMPARE(read.textures.size(), 2);
    auto again = Project::loadDocument(read);
    QCOMPARE(again->textures.size(), 2);
    for (int i = 0; i < 2; ++i) {
        const auto& before = doc->textures[i];
        const auto& after = again->textures[i];
        QCOMPARE(after->textureId, before->textureId);
        QCOMPARE(after->name, before->name);
        QCOMPARE(Project::saveTextureJson(after), Project::saveTextureJson(before));
    }
    QCOMPARE(again->textures[1]->textureWidth, 512);
    QCOMPARE(imageProp(again->textures[1], "img")->assetId, blue);
    QCOMPARE(again->exportFilePattern, QString("${project}_${texture}_${name}"));

    // Writing what was read changes nothing.
    auto rewritten = tlab::write(*again, {}, "test");
    QCOMPARE(rewritten.bytes, written.bytes);
}

void TestDocument::entryTextureRoundTrips()
{
    auto doc = twoTextureDocument(addPng(Qt::red), addPng(Qt::blue));
    doc->setEntryTexture(doc->textures[1]->textureId);
    auto read = tlab::readBytes(tlab::write(*doc, {}, "test").bytes);
    QVERIFY(read.ok);
    QCOMPARE(read.entryTextureId, doc->textures[1]->textureId);
    QCOMPARE(read.entryIndex, 1);
    QCOMPARE(read.name, QString("Mortar"));
    auto again = Project::loadDocument(read);
    QCOMPARE(again->entryTexture()->name, QString("Mortar"));
    // Panel order is the file's order, not entry first.
    QCOMPARE(again->textures[0]->name, QString("Wall"));
}

void TestDocument::legacyFileIsOneTexture()
{
    const QByteArray legacy = R"({"libraryVersion":"v3","nodes":[],"connections":[]})";
    auto read = tlab::readBytes(legacy);
    QVERIFY(read.ok);
    QCOMPARE(read.textures.size(), 1);
    auto doc = Project::loadDocument(read);
    QCOMPARE(doc->textures.size(), 1);
    QVERIFY(!doc->package.fromPackage);
    QVERIFY(tlab::isValidTextureId(doc->entryTexture()->textureId));
}

void TestDocument::textureCommandsUndo()
{
    auto doc = twoTextureDocument(addPng(Qt::red), addPng(Qt::blue));
    QUndoStack stack;
    QSignalSpy added(doc.data(), &TextureDocument::textureAdded);
    QSignalSpy removed(doc.data(), &TextureDocument::textureRemoved);

    auto extra = TextureProject::createEmpty();
    extra->name = doc->uniqueTextureName("Wall");
    stack.push(new AddTextureCommand(doc, extra, 1));
    QCOMPARE(doc->textures.size(), 3);
    QCOMPARE(doc->textures[1], extra);
    QCOMPARE(extra->name, QString("Wall 2"));
    QVERIFY(tlab::isValidTextureId(extra->textureId));
    QCOMPARE(added.count(), 1);

    stack.push(new RenameTextureCommand(doc, extra, "Grout"));
    QCOMPARE(extra->name, QString("Grout"));

    auto mortar = doc->textures[2];
    stack.push(new RemoveTextureCommand(doc, mortar));
    QCOMPARE(doc->textures.size(), 2);
    QCOMPARE(removed.count(), 1);

    stack.undo(); // mortar back, where it was
    QCOMPARE(doc->textures.size(), 3);
    QCOMPARE(doc->textures[2], mortar);
    stack.undo(); // rename
    QCOMPARE(extra->name, QString("Wall 2"));
    stack.undo(); // add
    QCOMPARE(doc->textures.size(), 2);
    QVERIFY(!doc->textures.contains(extra));
    stack.redo();
    QCOMPARE(doc->textures[1], extra);
    // The same object, so its id and graph survive.
    QVERIFY(tlab::isValidTextureId(extra->textureId));
}

void TestDocument::removingEntryTextureMovesEntry()
{
    auto doc = twoTextureDocument(addPng(Qt::red), addPng(Qt::blue));
    auto wall = doc->textures[0];
    QCOMPARE(doc->entryTexture(), wall);
    QUndoStack stack;
    stack.push(new RemoveTextureCommand(doc, wall));
    QCOMPARE(doc->entryTexture()->name, QString("Mortar"));
    stack.undo();
    QCOMPARE(doc->entryTexture(), wall);

    stack.push(new SetEntryTextureCommand(doc, doc->textures[1]->textureId));
    QCOMPARE(doc->entryTexture()->name, QString("Mortar"));
    stack.undo();
    QCOMPARE(doc->entryTexture(), wall);
}

void TestDocument::importedImagesAreKept()
{
    auto doc = twoTextureDocument(addPng(Qt::red), addPng(Qt::blue));
    const QString spare = addPng(Qt::green, 8);
    QUndoStack stack;
    stack.push(new ImportAssetsCommand(doc, {{spare, "spare.png"}}));
    QVERIFY(doc->isProjectAsset(spare));
    QCOMPARE(doc->assetName(spare), QString("spare.png"));
    QVERIFY(doc->assetIds().contains(spare));
    QVERIFY(!doc->usedAssetIds().contains(spare));

    // Unused, but imported on purpose: saved (spec §A4).
    auto written = tlab::write(*doc, {}, "test");
    QVERIFY(written.assetNames.contains(spare));
    auto again = Project::loadDocument(tlab::readBytes(written.bytes));
    QVERIFY(again->isProjectAsset(spare));
    QCOMPARE(again->assetName(spare), QString("spare.png"));

    stack.undo();
    QVERIFY(!doc->hasAssetEntry(spare));
    QVERIFY(!tlab::write(*doc, {}, "test").assetNames.contains(spare));
}

void TestDocument::replaceImageUpdatesEveryUse()
{
    const QString red = addPng(Qt::red), blue = addPng(Qt::blue),
                  green = addPng(Qt::green, 16);
    auto doc = twoTextureDocument(red, blue);
    auto wall = doc->textures[0], mortar = doc->textures[1];
    // Red is used in both textures, by a variable and a preset too.
    imageProp(mortar, "img")->setAsset(red);
    auto var = TextureVariable::createFromProp(imageProp(wall, "img"), "albedo", "Albedo");
    QVERIFY(var);
    wall->variables << var;
    VariablePreset preset;
    preset.id = "p1";
    preset.name = "Default";
    preset.values.insert(var->id, AssetStore::refForId(red));
    wall->variablePresets << preset;
    QCOMPARE(doc->findAssetRefs(red).size(), 4);

    doc->setAssetEntry(red, QJsonObject{{"name", "red.png"}, {"origin", "auto"}});
    QSignalSpy refsChanged(doc.data(), &TextureDocument::assetRefsChanged);
    QUndoStack stack;
    // The revision before, so we can see the node marked for re-render.
    const quint64 revision = wall->nodes["img"]->revision;
    stack.push(new ReplaceAssetCommand(doc, red, green, "green.png"));

    QCOMPARE(imageProp(wall, "img")->assetId, green);
    QCOMPARE(imageProp(mortar, "img")->assetId, green);
    QVERIFY(!imageProp(wall, "img")->value.isNull());
    QCOMPARE(imageProp(wall, "img")->value.width(), 16);
    QCOMPARE(static_cast<ImageProp*>(var->prop)->assetId, green);
    QCOMPARE(wall->variablePresets[0].values.value(var->id).toString(),
             AssetStore::refForId(green));
    QVERIFY(wall->nodes["img"]->revision != revision);
    QCOMPARE(refsChanged.count(), 1);
    QVERIFY(doc->findAssetRefs(red).isEmpty());
    QCOMPARE(doc->assetName(green), QString("green.png"));
    QVERIFY(!doc->hasAssetEntry(red));

    stack.undo();
    QCOMPARE(imageProp(wall, "img")->assetId, red);
    QCOMPARE(imageProp(mortar, "img")->assetId, red);
    QCOMPARE(static_cast<ImageProp*>(var->prop)->assetId, red);
    QCOMPARE(wall->variablePresets[0].values.value(var->id).toString(),
             AssetStore::refForId(red));
    QCOMPARE(doc->assetName(red), QString("red.png"));
    QVERIFY(!doc->hasAssetEntry(green));
    // Blue was never involved.
    QCOMPARE(doc->findAssetRefs(blue).size(), 0); // mortar now uses red
}

void TestDocument::deleteImageClearsUsesUndoably()
{
    const QString red = addPng(Qt::red), blue = addPng(Qt::blue);
    auto doc = twoTextureDocument(red, blue);
    doc->setAssetEntry(red, QJsonObject{{"name", "red.png"}, {"origin", "project"}});
    QUndoStack stack;
    stack.push(new RemoveAssetsCommand(doc, {red}, "Delete Image"));
    QVERIFY(imageProp(doc->textures[0], "img")->assetId.isEmpty());
    QVERIFY(!doc->assetIds().contains(red));
    QCOMPARE(imageProp(doc->textures[1], "img")->assetId, blue);
    QVERIFY(!tlab::write(*doc, {}, "test").assetNames.contains(red));

    stack.undo();
    QCOMPARE(imageProp(doc->textures[0], "img")->assetId, red);
    QVERIFY(doc->isProjectAsset(red));
    QCOMPARE(doc->assetName(red), QString("red.png"));
}

void TestDocument::removeUnusedKeepsUsed()
{
    const QString red = addPng(Qt::red), blue = addPng(Qt::blue),
                  spare = addPng(Qt::yellow);
    auto doc = twoTextureDocument(red, blue);
    doc->setAssetEntry(spare, QJsonObject{{"origin", "project"}});
    QStringList unused;
    const auto used = doc->usedAssetIds();
    for (const auto& id : doc->assetIds())
        if (!used.contains(id))
            unused << id;
    QCOMPARE(unused, QStringList{spare});
    QUndoStack stack;
    stack.push(new RemoveAssetsCommand(doc, unused, "Remove Unused Images"));
    QCOMPARE(doc->assetIds().size(), 2);
    QCOMPARE(imageProp(doc->textures[0], "img")->assetId, red);
    stack.undo();
    QVERIFY(doc->assetIds().contains(spare));
}

void TestDocument::renameImageIsSaved()
{
    const QString red = addPng(Qt::red);
    auto doc = twoTextureDocument(red, red);
    QUndoStack stack;
    stack.push(new RenameAssetCommand(doc, red, "brick albedo.png"));
    auto again = Project::loadDocument(tlab::readBytes(tlab::write(*doc, {}, "test").bytes));
    QCOMPARE(again->assetName(red), QString("brick albedo.png"));
    // Named from the panel: kept even once nothing uses it.
    QVERIFY(again->isProjectAsset(red));
    stack.undo();
    QVERIFY(!doc->hasAssetEntry(red));
}

void TestDocument::exportNamesAreUniqueAcrossTextures()
{
    // Two textures, each with outputs called "albedo" and "normal", and a
    // pattern that doesn't mention the texture: nothing may be overwritten.
    ExportNamer namer;
    QStringList files;
    for (const QString texture : {"Wall", "Mortar"})
        for (const QString output : {"albedo", "normal", "Albedo"})
            files << namer.claim(
                ExportNamer::expand("${project}_${name}", "Bricks", texture, output));
    QCOMPARE(files.size(), 6);
    QSet<QString> lower;
    for (const auto& f : files)
        lower.insert(f.toLower());
    QCOMPARE(lower.size(), 6);
    QCOMPARE(files[0], QString("Bricks_albedo"));
    QCOMPARE(files[2], QString("Bricks_Albedo_2"));
    QCOMPARE(namer.renamed().size(), 4);

    // With ${texture}, no numbering is needed across textures.
    ExportNamer clean;
    for (const QString texture : {"Wall", "Mortar"})
        clean.claim(ExportNamer::expand("${texture}_${name}", "Bricks", texture, "albedo"));
    QVERIFY(clean.renamed().isEmpty());
}

void TestDocument::exportNamesExpandTokens()
{
    QCOMPARE(ExportNamer::expand("${project}_${texture}_${name}", "Bricks", "Wall", "albedo"),
             QString("Bricks_Wall_albedo"));
    // Names can't add folders or illegal characters; the pattern can.
    QCOMPARE(ExportNamer::expand("out/${texture}", "p", "a/b:c", "n"), QString("out/a_b_c"));
}

// --- presentation scenes ------------------------------------------------------

void TestDocument::newDocumentHasImplicitPreview()
{
    auto doc = TextureDocument::wrap(TextureProject::createEmpty());
    QCOMPARE(doc->scenes.size(), 1);
    QVERIFY(doc->activeScene);
    QVERIFY(doc->activeScene->implicit);
    QVERIFY(doc->activeScene->id.startsWith("scn_"));
    QVERIFY(doc->activeScene->lights.isEmpty()); // the 3D view's old look
    QVERIFY(doc->savedScenes().isEmpty());
}

void TestDocument::implicitPreviewIsNotSaved()
{
    auto doc = twoTextureDocument(addPng(Qt::red), addPng(Qt::blue));
    auto read = tlab::readBytes(tlab::write(*doc, {}, "test").bytes);
    QVERIFY(read.ok);
    QVERIFY(read.scenes.isEmpty());
    QVERIFY(!read.package.manifestExtra.contains("optionalFeatures"));
    auto again = Project::loadDocument(read);
    QCOMPARE(again->scenes.size(), 1);
    QVERIFY(again->activeScene->implicit);
}

void TestDocument::editedScenesRoundTrip()
{
    auto doc = twoTextureDocument(addPng(Qt::red), addPng(Qt::blue));
    QUndoStack stack;
    auto preview = doc->activeScene;
    PresentationScene edited = *preview;
    edited.view.background = ViewSettings::Background::Transparent;
    edited.view.exposure = 0.5f;
    edited.objects[0].mesh = "builtin:cube";
    edited.objects[0].texture = doc->textures[1]->textureId;
    stack.push(new SceneEditCommand(doc, preview, *preview, edited, "Edit"));
    QVERIFY(!preview->implicit);

    // A template with a light of its own (Default Studio has none).
    auto studio = ScenePtr::create(PresentationScene::productOnWhite());
    studio->id = doc->newSceneId();
    stack.push(new AddSceneCommand(doc, studio, 1));
    QCOMPARE(doc->activeScene, studio);

    auto read = tlab::readBytes(tlab::write(*doc, {}, "test").bytes);
    QVERIFY(read.ok);
    QCOMPARE(read.scenes.size(), 2);
    QCOMPARE(read.activeSceneId, studio->id);
    QCOMPARE(read.package.manifestExtra.value("optionalFeatures").toArray(),
             QJsonArray{"presentationScenes"});

    auto again = Project::loadDocument(read);
    QCOMPARE(again->scenes.size(), 2);
    QCOMPARE(again->activeScene->id, studio->id);
    const auto a = again->sceneById(preview->id);
    QVERIFY(a);
    QCOMPARE(a->view.background, ViewSettings::Background::Transparent);
    QCOMPARE(a->view.exposure, 0.5f);
    QCOMPARE(a->objects[0].mesh, QString("builtin:cube"));
    QCOMPARE(a->objects[0].texture, doc->textures[1]->textureId);
    QCOMPARE(a->toJson(), preview->toJson());
    QCOMPARE(again->activeScene->lights.size(), 1);
    QCOMPARE(again->activeScene->toJson(), studio->toJson());

    // Saving again changes nothing.
    QCOMPARE(tlab::write(*again, {}, "test").bytes.size() > 0, true);
    auto twice = tlab::readBytes(tlab::write(*again, {}, "test").bytes);
    QCOMPARE(twice.scenes.size(), 2);
    QCOMPARE(twice.scenes[0]->toJson(), read.scenes[0]->toJson());
}

void TestDocument::sceneKeepsUnknownKeys()
{
    QJsonObject json = PresentationScene::productOnWhite().toJson();
    json.insert("timeline", QJsonObject{{"frames", 120}});
    QJsonObject env = json.value("environment").toObject();
    env.insert("future", true);
    json.insert("environment", env);
    QJsonArray lights = json.value("lights").toArray();
    QJsonObject light = lights[0].toObject();
    light.insert("shadow", QJsonObject{{"enabled", true}});
    lights[0] = light;
    json.insert("lights", lights);
    QJsonArray objects = json.value("objects").toArray();
    objects.append(QJsonObject{{"id", "o2"}, {"mesh", "builtin:plane_xz"}, {"lod", 2}});
    json.insert("objects", objects);

    auto scene = PresentationScene::fromJson(json);
    scene.view.exposure = 1.0f; // an edit
    scene.view.vignette = 0.25f;
    scene.view.sharpen = 0.5f;
    const QJsonObject out = scene.toJson();
    const auto back = PresentationScene::fromJson(out);
    QCOMPARE(back.view.vignette, 0.25f);
    QCOMPARE(back.view.sharpen, 0.5f);
    QCOMPARE(out.value("timeline").toObject().value("frames").toInt(), 120);
    QVERIFY(out.value("environment").toObject().value("future").toBool());
    QVERIFY(out.value("lights").toArray()[0].toObject().contains("shadow"));
    // Both objects (the second keeping its unknown key), then the floor.
    QCOMPARE(scene.objects.size(), 2);
    QCOMPARE(out.value("objects").toArray().size(), 3);
    const QJsonObject second = out.value("objects").toArray()[1].toObject();
    QCOMPARE(second.value("id").toString(), QString("o2"));
    QCOMPARE(second.value("lod").toInt(), 2);
    QVERIFY(SceneFloor::isFloor(out.value("objects").toArray()[2].toObject()));
    QCOMPARE(out.value("post").toObject().value("exposure").toDouble(), 1.0);
}

void TestDocument::sceneEditsUndoAndMerge()
{
    auto doc = TextureDocument::wrap(TextureProject::createEmpty());
    QUndoStack stack;
    auto scene = doc->activeScene;
    const PresentationScene original = *scene;
    QSignalSpy changed(doc.data(), &TextureDocument::sceneChanged);

    // A slider drag: one undo step.
    PresentationScene step = original;
    for (float e : {0.1f, 0.2f, 0.3f}) {
        PresentationScene next = step;
        next.view.exposure = e;
        stack.push(new SceneEditCommand(doc, scene, step, next, "Exposure", "exposure"));
        step = next;
    }
    QCOMPARE(stack.count(), 1);
    QCOMPARE(scene->view.exposure, 0.3f);
    QVERIFY(!scene->implicit);

    PresentationScene other = *scene;
    other.view.backgroundBlur = 0.9f;
    stack.push(new SceneEditCommand(doc, scene, *scene, other, "Blur", "blur"));
    QCOMPARE(stack.count(), 2);

    stack.undo();
    stack.undo();
    QCOMPARE(*scene, original); // implicit again, so not saved
    QVERIFY(scene->implicit);
    QVERIFY(changed.count() >= 6);
}

void TestDocument::addAndRemoveScenes()
{
    auto doc = TextureDocument::wrap(TextureProject::createEmpty());
    QUndoStack stack;
    auto preview = doc->activeScene;
    auto studio = ScenePtr::create(PresentationScene::defaultStudio());
    studio->id = doc->newSceneId();
    studio->name = doc->uniqueSceneName("Preview");
    QCOMPARE(studio->name, QString("Preview 2"));
    stack.push(new AddSceneCommand(doc, studio, 1));
    QCOMPARE(doc->scenes.size(), 2);
    QCOMPARE(doc->activeScene, studio);

    stack.push(new RemoveSceneCommand(doc, studio));
    QCOMPARE(doc->scenes.size(), 1);
    QCOMPARE(doc->activeScene, preview);
    stack.undo();
    QCOMPARE(doc->scenes.size(), 2);
    QCOMPARE(doc->activeScene, studio);
    QCOMPARE(doc->scenes.indexOf(studio), 1);
    stack.undo();
    QCOMPARE(doc->scenes.size(), 1);
    QCOMPARE(doc->activeScene, preview);
}

void TestDocument::cameraAndLightAnglesRoundTrip()
{
    SceneCamera camera;
    camera.yaw = -35;
    camera.pitch = 20;
    camera.distance = 6;
    camera.target = {0.5f, 0, 0};
    SceneCamera other;
    other.target = camera.target;
    other.lookFrom(camera.position());
    QVERIFY(qAbs(other.yaw - camera.yaw) < 1e-3f);
    QVERIFY(qAbs(other.pitch - camera.pitch) < 1e-3f);
    QVERIFY(qAbs(other.distance - camera.distance) < 1e-4f);

    // The default camera sits on -Z: the default eye.
    QVERIFY((SceneCamera().position() - QVector3D(0, 0, -7)).length() < 1e-5f);

    SceneLight light;
    light.setAngles(-40, 30);
    QVERIFY(qAbs(light.azimuth() + 40) < 1e-3f);
    QVERIFY(qAbs(light.elevation() - 30) < 1e-3f);
    // Azimuth 0 comes from the camera's side: it travels towards +Z.
    light.setAngles(0, 0);
    QVERIFY((light.direction - QVector3D(0, 0, 1)).length() < 1e-5f);
}

void TestDocument::lightsShadowsAndFloorRoundTrip()
{
    // The spec's example scene (§C3), trimmed: a key with a shadow, a spot,
    // a point and a shadow-catcher floor.
    const QByteArray example = R"({
      "version": 1, "name": "Hero shot",
      "objects": [
        { "id": "o1", "name": "Rock", "mesh": "builtin:sphere",
          "material": { "texture": "tex_9f2c", "heightScale": 0.05 } },
        { "id": "o2", "name": "Floor", "mesh": "builtin:plane_xz",
          "transform": { "t": [0, -1, 0], "s": [10, 1, 10] },
          "material": { "shadowCatcher": true } }
      ],
      "lights": [
        { "id": "l1", "name": "Key", "type": "directional", "color": [1, 0.96, 0.9],
          "intensity": 3.0, "direction": [-0.4, -0.8, -0.45],
          "shadow": { "enabled": true, "resolution": 2048, "softness": 1.5, "bias": 0.0005 } },
        { "id": "l2", "name": "Rim", "type": "spot", "position": [2, 2, -3], "target": [0, 0, 0],
          "color": [0.7, 0.8, 1], "intensity": 40, "range": 12, "innerAngle": 20, "outerAngle": 35,
          "shadow": { "enabled": true, "resolution": 1024, "softness": 1.0 } },
        { "id": "l3", "name": "Fill", "type": "point", "position": [-3, 1, 2], "intensity": 15,
          "range": 8, "shadow": { "enabled": false } }
      ]
    })";
    const auto scene = PresentationScene::fromJson(QJsonDocument::fromJson(example).object());
    QCOMPARE(scene.lights.size(), 3);
    const SceneLight& key = scene.lights[0];
    QVERIFY(key.castsShadow());
    QCOMPARE(key.shadow.resolution, 2048);
    const SceneLight& rim = scene.lights[1];
    QCOMPARE(rim.type, SceneLight::Type::Spot);
    QCOMPARE(rim.innerAngle, 20.0f);
    QCOMPARE(rim.outerAngle, 35.0f);
    QCOMPARE(rim.shadow.resolution, 1024);
    QCOMPARE(rim.shadow.softness, 1.0f);
    QVERIFY((rim.aimDirection() - QVector3D(-2, -2, 3).normalized()).length() < 1e-5f);
    QCOMPARE(scene.lights[2].type, SceneLight::Type::Point);
    QVERIFY(!scene.lights[2].castsShadow());
    QCOMPARE(scene.shadowCasterCount(), 2);

    // The catcher is the floor, not one of the extra objects.
    QVERIFY(scene.hasFloor);
    QVERIFY(scene.moreCatchers.isEmpty());
    QCOMPARE(scene.objects.size(), 1);
    QCOMPARE(scene.floor.id, QString("o2"));
    QVERIFY(!scene.floor.snapToObject); // placed by hand in the file
    QCOMPARE(scene.floorHeight(), -1.0f);
    QCOMPARE(scene.floor.size, 10.0f);

    // Written back the same, and read again to the same scene.
    const QJsonObject out = scene.toJson();
    const QJsonArray objects = out.value("objects").toArray();
    QCOMPARE(objects.size(), 2);
    QVERIFY(objects[1].toObject().value("material").toObject().value("shadowCatcher").toBool());
    QCOMPARE(PresentationScene::fromJson(out).toJson(), out);

    // Snapped, the floor follows the mesh and its displacement.
    PresentationScene snapped = scene;
    snapped.floor.snapToObject = true;
    snapped.objects[0].heightScale = 0.2f;
    QVERIFY(qAbs(snapped.floorHeight() - (-2.0f - 0.2f)) < 0.01f);
    snapped.objects[0].mesh = "builtin:cube";
    QVERIFY(qAbs(snapped.floorHeight() - (-1.0f - 0.2f)) < 0.01f);
    snapped.objects[0].mesh = "builtin:plane_xz"; // displaced upwards
    QVERIFY(snapped.floorHeight() < 0.0f && snapped.floorHeight() > -0.05f);
    // Saved where it's drawn.
    const auto savedFloor = snapped.toJson().value("objects").toArray()[1].toObject();
    QVERIFY(qAbs(savedFloor.value("transform").toObject().value("t").toArray()[1].toDouble() -
                 snapped.floorHeight()) < 1e-5);
    QCOMPARE(PresentationScene::fromJson(snapped.toJson()), snapped);

    // Limits (§C3): resolution, light count.
    QJsonObject big = out;
    QJsonArray many;
    for (int i = 0; i < 12; ++i)
        many.append(QJsonObject{{"id", QString("l%1").arg(i)},
                                {"type", "spot"},
                                {"shadow", QJsonObject{{"enabled", true}, {"resolution", 8192}}}});
    big.insert("lights", many);
    const auto limited = PresentationScene::fromJson(big);
    QCOMPARE(limited.lights.size(), PresentationScene::MaxLights);
    QCOMPARE(limited.lights[0].shadow.resolution, 2048);

    // Default Studio: a snapped floor and no lights of its own; the studio
    // HDRI lights it at full strength, as in the Graph view's 3D preview.
    const auto studio = PresentationScene::defaultStudio();
    QVERIFY(studio.hasFloor && studio.floor.snapToObject);
    QVERIFY(studio.lights.isEmpty());
    QCOMPARE(studio.shadowCasterCount(), 0);
    QCOMPARE(studio.view.environmentIntensity, PresentationScene::preview().view.environmentIntensity);
    QVERIFY(studio.view.environmentLighting);
}

// Spec §C8: a scene's saved render goes in the file as <sceneId>.render.png,
// the web gallery's cover.
void TestDocument::sceneCoverIsSavedInTheFile()
{
    auto doc = twoTextureDocument(addPng(Qt::red), addPng(Qt::blue));
    QUndoStack stack;
    const auto preview = doc->activeScene;
    QVERIFY(preview->implicit);
    QVERIFY(doc->galleryCover().isEmpty());

    // Big renders shrink to fit; alpha stays.
    QImage render(3200, 1000, QImage::Format_RGBA64);
    render.fill(QColor(10, 200, 30, 128));
    const QByteArray png = PresentationScene::coverFromRender(render);
    const QImage cover = QImage::fromData(png, "PNG");
    QCOMPARE(cover.size(), QSize(1600, 500));
    QVERIFY(cover.hasAlphaChannel());
    QCOMPARE(cover.pixelColor(5, 5).alpha(), 128);

    // On the unedited Preview: it becomes a saved scene, or the cover would
    // be lost. Undo puts both back.
    QSignalSpy changed(doc.data(), &TextureDocument::sceneCoverChanged);
    stack.push(new SceneCoverCommand(doc, preview, png));
    QCOMPARE(changed.count(), 1);
    QVERIFY(!preview->implicit);
    QCOMPARE(doc->galleryCover(), png);
    stack.undo();
    QVERIFY(preview->implicit);
    QVERIFY(doc->sceneCovers.isEmpty());
    stack.redo();

    auto read = tlab::readBytes(tlab::write(*doc, {}, "test").bytes);
    QVERIFY(read.ok);
    QCOMPARE(read.sceneCovers.value(preview->id), png);
    QVERIFY(!read.scenes[0]->manifestEntry.contains("render"));
    auto again = Project::loadDocument(read);
    QCOMPARE(again->sceneCovers.value(preview->id), png);
    QCOMPARE(again->galleryCover(), png);

    // The active scene's cover wins; removing it falls back to another's.
    auto studio = ScenePtr::create(PresentationScene::defaultStudio());
    studio->id = again->newSceneId();
    QUndoStack stack2;
    stack2.push(new AddSceneCommand(again, studio, 1));
    QCOMPARE(again->galleryCover(), png);
    const QByteArray other = PresentationScene::coverFromRender(QImage(4, 4, QImage::Format_RGB32));
    stack2.push(new SceneCoverCommand(again, studio, other));
    QCOMPARE(again->galleryCover(), other);
    stack2.push(new SceneCoverCommand(again, studio, QByteArray()));
    QCOMPARE(again->galleryCover(), png);

    // A removed scene's cover isn't written; neither is one that isn't a PNG.
    again->setSceneCover(studio->id, "not a png");
    const auto reread = tlab::readBytes(tlab::write(*again, {}, "test").bytes);
    QCOMPARE(reread.sceneCovers.size(), 1);
    QVERIFY(!reread.sceneCovers.contains(studio->id));
    stack2.push(new RemoveSceneCommand(again, studio));
    QCOMPARE(tlab::readBytes(tlab::write(*again, {}, "test").bytes).sceneCovers.keys(),
             QList<QString>{preview->id});
}

// Spec §C7: the New Scene templates, each saved and read back unchanged.
void TestDocument::sceneTemplates()
{
    QFile hdr(TEXTURELAB_FIXTURES_DIR "/../../public/assets/env/sunny_rose_garden_1k.hdr");
    QVERIFY(hdr.open(QFile::ReadOnly));
    const QByteArray bytes = hdr.readAll();

    const auto product = PresentationScene::productOnWhite();
    const auto dramatic = PresentationScene::darkDramatic();
    const auto outdoor = PresentationScene::outdoorDaylight(bytes);
    for (const auto* scene : {&product, &dramatic, &outdoor}) {
        QCOMPARE(PresentationScene::fromJson(scene->toJson()), *scene);
        QVERIFY(scene->hasFloor && scene->floor.snapToObject);
        QCOMPARE(scene->shadowCasterCount(), 1);
    }

    // Product on White: one big soft overhead spot, a light gradient, a
    // transparent render.
    QCOMPARE(product.lights[0].type, SceneLight::Type::Spot);
    QVERIFY(product.lights[0].position.y() > 5.0f);
    QVERIFY(product.lights[0].shadow.softness >= 4.0f);
    QCOMPARE(product.view.background, ViewSettings::Background::Gradient);
    QVERIFY(product.view.gradientTop.lightness() > 240);
    QVERIFY(product.render.transparentBackground);

    // Dark Dramatic: lights only, a hard spot from behind (the camera is at
    // -Z), dark.
    QVERIFY(!dramatic.view.environmentLighting);
    QCOMPARE(dramatic.lights[0].type, SceneLight::Type::Spot);
    QVERIFY(dramatic.lights[0].position.z() > 0.0f);
    QVERIFY(dramatic.lights[0].shadow.softness <= 1.0f);
    QVERIFY(dramatic.view.gradientTop.lightness() < 50);

    // Outdoor Daylight: the sun comes from the HDRI's brightest spot as the
    // environment is turned (tst_viewer3d checks that against a render).
    QCOMPARE(outdoor.environment, QString(PresentationScene::OutdoorEnvironment));
    QCOMPARE(outdoor.environmentRotation,
             PresentationScene::findEnvironment(outdoor.environment)->rotation);
    const QVector3D spot = brightestPanoramaDirection(bytes);
    QVERIFY(spot.y() > 0.2f);
    const QVector3D expected = -rotatePanoramaDirection(spot, outdoor.environmentRotation);
    QVERIFY2((outdoor.lights[0].direction - expected).length() < 1e-4f,
             qPrintable(QString("az %1 el %2")
                            .arg(outdoor.lights[0].azimuth())
                            .arg(outdoor.lights[0].elevation())));
    // Without the panorama (no app resources here) it still has a sun.
    const auto fallback = PresentationScene::outdoorDaylight(QByteArray("not an hdr"));
    QCOMPARE(qRound(fallback.lights[0].elevation()), 45);
}

// Spec §C3 (C-3): several objects with transforms and channel bindings,
// camera bookmarks and the render settings survive a round trip.
void TestDocument::objectsCamerasAndRenderRoundTrip()
{
    PresentationScene scene = PresentationScene::defaultStudio();
    SceneObject rock;
    rock.id = scene.uniqueId("o");
    QCOMPARE(rock.id, QString("o2"));
    rock.name = "Rock";
    rock.mesh = "builtin:cube";
    rock.texture = "tex_rock";
    rock.position = {3, -1, 0.5f};
    rock.rotation = {0, 35, 0};
    rock.scale = {2, 1, 2};
    rock.tiling = {2, 3};
    rock.heightScale = 0.05f;
    rock.castShadows = false;
    rock.receiveShadows = false;
    rock.channels.insert("roughness", "height"); // height drives roughness
    rock.channels.insert("ao", "");              // no AO
    scene.objects.append(rock);

    SceneCamera side = scene.camera();
    side.id = scene.uniqueId("c");
    side.name = "Side";
    side.yaw = 80;
    side.locked = true;
    scene.cameras.append(side);
    scene.activeCamera = 1;

    scene.render.width = 3840;
    scene.render.height = 2160;
    scene.render.transparentBackground = true;
    scene.render.bitDepth = 16;
    scene.render.frameGuide = true;
    scene.supersampling = 4;

    const QJsonObject json = scene.toJson();
    const QJsonObject rockJson = json["objects"].toArray()[1].toObject();
    QCOMPARE(rockJson["transform"].toObject()["r"].toArray()[1].toDouble(), 35.0);
    const QJsonObject channels = rockJson["material"].toObject()["channels"].toObject();
    QCOMPARE(channels["albedo"].toString(), QString("albedo"));
    QCOMPARE(channels["roughness"].toString(), QString("height"));
    QVERIFY(channels["ao"].isNull());
    QCOMPARE(json["camera"].toObject()["active"].toString(), side.id);
    QCOMPARE(json["render"].toObject()["width"].toInt(), 3840);

    const PresentationScene back = PresentationScene::fromJson(json);
    QCOMPARE(back.objects.size(), 2);
    const SceneObject* r = back.object("o2");
    QVERIFY(r);
    QVERIFY(*r == rock);
    QCOMPARE(r->channelFor("roughness"), QString("height"));
    QCOMPARE(r->channelFor("ao"), QString());
    QCOMPARE(r->channelFor("normal"), QString("normal"));
    QCOMPARE(back.cameras.size(), 2);
    QCOMPARE(back.activeCamera, 1);
    QVERIFY(back.camera().locked);
    QCOMPARE(back.camera().name, QString("Side"));
    QVERIFY(back.render == scene.render);
    QCOMPARE(back.supersampling, 4);
    QCOMPARE(back.toJson(), json);

    // The transform: scaled, turned about Y, then moved.
    const QVector3D corner = r->matrix().map(QVector3D(1, 0, 0));
    const float a = qDegreesToRadians(35.0f);
    QVERIFY((corner - (QVector3D(3, -1, 0.5f) + QVector3D(2 * std::cos(a), 0, -2 * std::sin(a))))
                .length() < 1e-4f);
}

// A C-1/C-2 scene (one object, no transform or channels) reads as one
// object with the defaults.
void TestDocument::olderScenesReadAsOneObject()
{
    const QJsonObject json{
        {"version", 1},
        {"name", "Old"},
        {"objects",
         QJsonArray{QJsonObject{{"id", "o1"},
                                {"name", "Ball"},
                                {"mesh", "builtin:cylinder"},
                                {"material",
                                 QJsonObject{{"texture", "tex_1"}, {"heightScale", 0.3}}},
                                {"visible", false}}}},
        {"camera",
         QJsonObject{{"active", "c1"},
                     {"cameras", QJsonArray{QJsonObject{{"id", "c1"},
                                                        {"position", QJsonArray{0, 0, 9}},
                                                        {"target", QJsonArray{0, 0, 0}},
                                                        {"fov", 30}}}}}}};
    const PresentationScene s = PresentationScene::fromJson(json);
    QCOMPARE(s.objects.size(), 1);
    const SceneObject& o = s.objects.first();
    QCOMPARE(o.name, QString("Ball"));
    QCOMPARE(o.mesh, QString("builtin:cylinder"));
    QCOMPARE(o.texture, QString("tex_1"));
    QCOMPARE(o.heightScale, 0.3f);
    QVERIFY(!o.visible);
    QVERIFY(!o.hasTransform());
    QCOMPARE(o.tiling, QVector2D(1, 1));
    QVERIFY(o.castShadows && o.receiveShadows);
    QCOMPARE(s.cameras.size(), 1);
    QCOMPARE(s.camera().fov, 30.0f);
    QVERIFY(qAbs(s.camera().distance - 9.0f) < 1e-4f);
    QVERIFY(s.render == SceneRender());

    // A scene with no objects at all stays empty.
    QJsonObject none = json;
    none.insert("objects", QJsonArray());
    QVERIFY(PresentationScene::fromJson(none).objects.isEmpty());

    // More than the limit: the first 64.
    QJsonArray many;
    for (int i = 0; i < 70; ++i)
        many.append(QJsonObject{{"id", QString("o%1").arg(i)}});
    none.insert("objects", many);
    QCOMPARE(PresentationScene::fromJson(none).objects.size(), PresentationScene::MaxObjects);
}

void TestDocument::floorSnapsUnderTheLowestObject()
{
    PresentationScene s = PresentationScene::defaultStudio();
    const float alone = s.floorHeight();
    QVERIFY(qAbs(alone - (-2.0f - 0.1f - 0.005f)) < 1e-4f);

    // A cube moved down: the floor follows it.
    SceneObject cube;
    cube.id = "o2";
    cube.mesh = "builtin:cube";
    cube.position = {4, -3, 0};
    cube.heightScale = 0.0f;
    s.objects.append(cube);
    QVERIFY(qAbs(s.floorHeight() - (-4.0f - 0.005f)) < 1e-4f);

    // Turned 45 degrees about Z, its edge reaches lower.
    s.objects[1].rotation = {0, 0, 45};
    QVERIFY(qAbs(s.floorHeight() - (-3.0f - std::sqrt(2.0f) - 0.005f)) < 1e-3f);

    // Scaled up, lower still.
    s.objects[1].rotation = {};
    s.objects[1].scale = {1, 2, 1};
    QVERIFY(qAbs(s.floorHeight() - (-5.0f - 0.005f)) < 1e-4f);

    // Hidden objects don't count.
    s.objects[1].visible = false;
    QCOMPARE(s.floorHeight(), alone);
}

void TestDocument::sceneMeshRefsArePerObject()
{
    auto& store = AssetStore::instance();
    QFile f(QStringLiteral(TEXTURELAB_FIXTURES_DIR "/models/two-quads.glb"));
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QString modelId = store.addModelBytes(f.readAll());
    QVERIFY(!modelId.isEmpty());

    auto doc = TextureDocument::wrap(TextureProject::createEmpty());
    auto scene = doc->activeScene;
    PresentationScene data = *scene;
    data.implicit = false;
    SceneObject a;
    a.id = "o2";
    a.mesh = AssetStore::refForId(modelId);
    SceneObject b = a;
    b.id = "o3";
    data.objects << a << b;
    doc->setSceneData(scene, data);

    const auto sites = doc->findAssetRefs(modelId);
    QCOMPARE(sites.size(), 2);
    QCOMPARE(sites[0].key, QString("o2"));
    QCOMPARE(sites[1].key, QString("o3"));
    QCOMPARE(doc->refAt(sites[1]), a.mesh);

    // Deleting the model puts both back to the sphere; o1 is untouched.
    QUndoStack stack;
    stack.push(new RemoveAssetsCommand(doc, {modelId}, "Delete Model"));
    QCOMPARE(scene->object("o2")->mesh, SceneObject().mesh);
    QCOMPARE(scene->object("o3")->mesh, SceneObject().mesh);
    QCOMPARE(scene->objects.size(), 3);
    stack.undo();
    QCOMPARE(scene->object("o2")->mesh, a.mesh);
    QCOMPARE(scene->object("o3")->mesh, a.mesh);
}

// Orbiting moves the active camera without an undo step; edits of other
// things, and their undos, leave it where it was orbited to.
void TestDocument::orbitingIsKeptAcrossEdits()
{
    auto doc = TextureDocument::wrap(TextureProject::createEmpty());
    QUndoStack stack;
    auto scene = doc->activeScene;

    PresentationScene edited = *scene;
    edited.view.exposure = 1.0f;
    stack.push(new SceneEditCommand(doc, scene, *scene, edited, "Exposure"));

    scene->camera().yaw = 42.0f; // an orbit
    stack.undo();
    QCOMPARE(scene->view.exposure, 0.0f);
    QCOMPARE(scene->camera().yaw, 42.0f);
    stack.redo();
    QCOMPARE(scene->camera().yaw, 42.0f);

    // Adding a bookmark and looking through it is a step of its own.
    PresentationScene bookmarked = *scene;
    SceneCamera c2 = bookmarked.camera();
    c2.id = "c2";
    c2.yaw = -60.0f;
    bookmarked.cameras.append(c2);
    bookmarked.activeCamera = 1;
    stack.push(new SceneEditCommand(doc, scene, *scene, bookmarked, "Bookmark"));
    QCOMPARE(scene->camera().yaw, -60.0f);
    stack.undo();
    QCOMPARE(scene->cameras.size(), 1);
    QCOMPARE(scene->camera().yaw, 42.0f);
}

// --- graph textures used as nodes (spec §A6) ----------------------------

namespace {
TextureNodePtr addGraphNode(const TextureProjectPtr& t, const QString& type, const QString& id,
                            float y = 0)
{
    auto node = t->library->createNode(type);
    node->id = id;
    node->pos = QVector2D(0, y);
    t->addNode(node);
    return node;
}

TextureNodePtr useTexture(const TextureProjectPtr& host, const TextureProjectPtr& used,
                          const QString& id)
{
    auto* inst = new TextureInstanceNode();
    inst->refTextureId = used->textureId;
    inst->id = id;
    TextureNodePtr node(inst);
    host->addNode(node);
    return node;
}

TextureInstanceNode* instanceOf(const TextureNodePtr& node)
{
    return static_cast<TextureInstanceNode*>(node.data());
}

// "Tile": outputs "albedo" (a colour node driven by the exposed "tint")
// and "noise"; a graph input "mask"; a hidden variable "inner".
TextureProjectPtr makeTile(const TextureDocumentPtr& doc)
{
    auto t = TextureProject::createEmpty();
    t->name = "Tile";
    doc->insertTexture(int(doc->textures.size()), t);
    auto color = addGraphNode(t, "color", "c_color");
    auto albedo = addGraphNode(t, "output", "o_albedo", 0);
    albedo->setProp("name", "albedo");
    t->addConnection(color, albedo, "image");
    auto noise = addGraphNode(t, "gradientnoise", "c_noise");
    auto noiseOut = addGraphNode(t, "output", "o_noise", 100);
    noiseOut->setProp("name", "noise");
    t->addConnection(noise, noiseOut, "image");
    auto input = addGraphNode(t, "@graphinput", "i_mask", 200);
    input->setProp("name", "mask");
    t->addConnection(input, addGraphNode(t, "blend", "c_blend"), "source");
    auto tint = TextureVariable::createFromProp(color->props.value("color"), "tint", "Tint");
    tint->id = "v_tint";
    tint->links.append(VariableLink{"c_color", "color"});
    auto inner = TextureVariable::createFromProp(noise->props.values().first(), "inner", "Inner");
    inner->id = "v_inner";
    inner->exposed = false;
    t->variables << tint << inner;
    return t;
}
} // namespace

// The node's ports and props are the texture's interface: its graph inputs,
// output nodes (top to bottom) and exposed variables (spec §A6.1).
void TestDocument::graphInstanceTakesTheInterface()
{
    auto host = TextureProject::createEmpty();
    host->name = "Host";
    auto doc = TextureDocument::wrap(host);
    auto tile = makeTile(doc);
    auto node = useTexture(host, tile, "inst");
    auto* inst = instanceOf(node);
    QVERIFY(inst->isBound() && inst->refersToGraph());
    QCOMPARE(node->title, QString("Tile"));
    QCOMPARE(node->outputs, QStringList({"o_albedo", "o_noise"}));
    QCOMPARE(node->outputLabel("o_noise"), QString("noise"));
    QCOMPARE(node->inputs, QStringList({"i_mask"}));
    QCOMPARE(node->inputLabel("i_mask"), QString("mask"));
    QCOMPARE(node->props.keys(), QStringList({"v_tint"})); // not the hidden one
    QCOMPARE(node->props.value("v_tint")->displayName, QString("Tint"));
    QVERIFY(inst->overrides().isEmpty());
    QCOMPARE(tlab::graphFeatures(*host), QStringList({"textureInstances"}));

    // Renamed: the node follows.
    doc->renameTexture(tile, "Brick");
    QCOMPARE(node->title, QString("Brick"));
}

// A graph used as a node offers only the enum options its variable enables,
// under the variable's labels.
void TestDocument::instanceEnumOffersOnlyEnabledOptions()
{
    auto host = TextureProject::createEmpty();
    auto doc = TextureDocument::wrap(host);
    auto child = TextureProject::createEmpty();
    child->name = "Child";
    doc->insertTexture(1, child);
    auto blend = addGraphNode(child, "blend", "c_blend");
    addGraphNode(child, "output", "o_out");
    Prop* enumProp = nullptr;
    for (auto* p : blend->props)
        if (p->type == PropType::Enum && static_cast<EnumProp*>(p)->values.size() >= 3)
            enumProp = p;
    QVERIFY(enumProp);
    auto mode = TextureVariable::createFromProp(enumProp, "mode", "Mode");
    mode->id = "v_mode";
    mode->links.append(VariableLink{"c_blend", enumProp->name});
    mode->options = {EnumOption{2, "Two"}, EnumOption{0, "Zero"}};
    child->variables << mode;

    auto node = useTexture(host, child, "inst");
    doc->bindAllInstances();
    auto* e = static_cast<EnumProp*>(node->props.value("v_mode"));
    QVERIFY(e);
    QCOMPARE(e->offered, QList<int>({2, 0}));
    QCOMPARE(e->values[2], QString("Two"));

}

// The crash-report consent promises no file names or folder paths: every
// message and string field goes through scrubPaths.
void TestDocument::telemetryScrubsPaths()
{
    auto scrub = [](const char* s) { return QString::fromStdString(Telemetry::scrubPaths(s)); };
    QCOMPARE(scrub("Could not open /home/ann/Projects/secret.tlab for writing"),
             QString("Could not open <path> for writing"));
    QCOMPARE(scrub("Failed to load \"/home/ann/My Textures/a b.tlab\": denied"),
             QString("Failed to load \"<path>\": denied"));
    QCOMPARE(scrub("C:\\Users\\ann\\Desktop\\x.png missing"), QString("<path> missing"));
    QCOMPARE(scrub("url file:///Users/ann/x.hdr"), QString("url <path>"));
    QCOMPARE(scrub("saved to ~/Documents/x.tlab"), QString("saved to <path>"));
    QCOMPARE(scrub("unc \\\\server\\share\\x"), QString("unc <path>"));
    // Not paths: ratios, GLSL logs, sizes, a lone slash.
    QCOMPARE(scrub("changed resolution to 4096 (1/2 speed)"),
               QString("changed resolution to 4096 (1/2 speed)"));
    QCOMPARE(scrub("0:12(3): error: `input' undeclared"),
             QString("0:12(3): error: `input' undeclared"));
    QCOMPARE(scrub("a / b and and/or"), QString("a / b and and/or"));
}

// Create Texture from Selection on A and C of A -> B -> C would make B feed
// the new node and the node feed B: refused, as a cycle.
void TestDocument::extractRefusesASelectionThatLoopsOutside()
{
    auto t = TextureProject::createEmpty();
    auto doc = TextureDocument::wrap(t);
    auto a = addGraphNode(t, "color", "a");
    auto b = addGraphNode(t, "blend", "b");
    auto c = addGraphNode(t, "blend", "c");
    t->addConnection(a, b, "source");
    t->addConnection(b, c, "source");
    QVERIFY(ExtractTextureCommand::routesOutside(t, {"a", "c"}));
    QVERIFY(ExtractTextureCommand::extractable(t, {"a", "c"}).isEmpty());
    QVERIFY(!ExtractTextureCommand::routesOutside(t, {"a", "b", "c"}));
    QCOMPARE(ExtractTextureCommand::extractable(t, {"a", "b", "c"}).size(), 3);
    QCOMPARE(ExtractTextureCommand::extractable(t, {"a", "b"}).size(), 2);
}

// Overrides, the seed offset and connections to any output survive a save
// and load, whatever order the textures are in; host variables linked to
// the node's props keep their links.
void TestDocument::graphInstancesRoundTrip()
{
    auto host = TextureProject::createEmpty();
    host->name = "Host";
    auto doc = TextureDocument::wrap(host);
    auto tile = makeTile(doc); // after the host: loaded first anyway
    auto node = useTexture(host, tile, "inst");
    node->props.value("v_tint")->setValue(QColor(0, 0, 255));
    node->randomSeed = 4;
    auto out = addGraphNode(host, "output", "h_out");
    host->addConnection(node, "o_noise", out, "image");
    auto hostVar = TextureVariable::createFromProp(node->props.value("v_tint"), "color", "Color");
    hostVar->links.append(VariableLink{"inst", "v_tint"});
    host->variables << hostVar;

    auto written = tlab::write(*doc, {}, "test");
    QVERIFY2(written.ok, qPrintable(written.error));
    auto read = tlab::readBytes(written.bytes);
    QVERIFY2(read.ok, qPrintable(read.error));
    auto again = Project::loadDocument(read);
    auto host2 = again->textures[0];
    auto node2 = host2->nodes.value("inst");
    QVERIFY(node2 && instanceOf(node2)->isBound());
    QCOMPARE(node2->randomSeed, 4L);
    QCOMPARE(node2->props.value("v_tint")->getValue().value<QColor>(), QColor(0, 0, 255));
    QCOMPARE(instanceOf(node2)->overrides(), instanceOf(node)->overrides());
    bool connected = false;
    for (const auto& con : host2->connections)
        connected |= con->leftNode == node2 && con->leftNodeOutputName == "o_noise";
    QVERIFY(connected);
    QCOMPARE(host2->variables.size(), 1);
    QCOMPARE(host2->variables[0]->links.size(), 1);
    QCOMPARE(Project::saveTextureJson(host2), Project::saveTextureJson(host));
}

// A texture can't use itself, directly or through others (spec §A6.3).
void TestDocument::graphInstanceCyclesAreRefused()
{
    auto a = TextureProject::createEmpty();
    a->name = "A";
    auto doc = TextureDocument::wrap(a);
    auto b = makeTile(doc);
    b->name = "B";
    auto aUsesB = useTexture(a, b, "b1");
    QVERIFY(instanceOf(aUsesB)->isBound());
    QVERIFY(doc->usesTexture(a, b->textureId));

    QVERIFY(!doc->instanceProblem(a, a).isEmpty());
    QVERIFY(doc->instanceProblem(b, a).contains("cycle"));
    auto self = useTexture(a, a, "self");
    QVERIFY(!instanceOf(self)->isBound());
    auto back = useTexture(b, a, "a1");
    QVERIFY(!instanceOf(back)->isBound());
    QVERIFY(instanceOf(back)->driftWarnings().join(' ').contains("cycle"));

    // Kept for the save, and refused again on load.
    auto read = tlab::readBytes(tlab::write(*doc, {}, "test").bytes);
    QVERIFY(read.ok);
    auto again = Project::loadDocument(read);
    QVERIFY(!instanceOf(again->textureById(b->textureId)->nodes.value("a1"))->isBound());
    QVERIFY(!instanceOf(again->textureById(a->textureId)->nodes.value("self"))->isBound());
    // Refused, not gone: the node still knows it uses a graph, so it reads
    // "Missing Texture", not "Missing Shader".
    for (const auto& node : {again->textureById(b->textureId)->nodes.value("a1"),
                             again->textureById(a->textureId)->nodes.value("self")}) {
        QVERIFY(instanceOf(node)->refersToGraph());
        QCOMPARE(node->title, QString("Missing Texture"));
    }
}

// Nesting is capped at 16 levels (spec §A6.3).
void TestDocument::graphInstanceNestingIsCapped()
{
    auto doc = TextureDocument::create();
    QList<TextureProjectPtr> chain;
    for (int i = 0; i < 18; ++i) {
        auto t = TextureProject::createEmpty();
        t->name = QString("T%1").arg(i);
        doc->insertTexture(i, t);
        if (i > 0) {
            auto node = useTexture(t, chain.last(), "n");
            QCOMPARE(instanceOf(node)->isBound(), i <= TextureDocument::kMaxNestingDepth);
        }
        chain << t;
    }
    QCOMPARE(doc->nestingDepth(chain[16]), 16);
    QVERIFY(doc->instanceProblem(chain[17], chain[16]).contains("16"));
}

// Interface drift never edits the host: a removed output keeps its
// connection as a missing port, a hidden variable keeps its override, and
// putting things back heals both (spec §A6.1).
void TestDocument::graphInstanceDriftHeals()
{
    auto host = TextureProject::createEmpty();
    auto doc = TextureDocument::wrap(host);
    auto tile = makeTile(doc);
    auto node = useTexture(host, tile, "inst");
    node->props.value("v_tint")->setValue(QColor(0, 255, 0));
    auto out = addGraphNode(host, "output", "h_out");
    host->addConnection(node, "o_noise", out, "image");
    QSignalSpy rebound(doc.data(), &TextureDocument::instancesRebound);

    // An edit that leaves the interface alone rebinds nothing.
    tile->nodes.value("c_noise")->markDirty();
    doc->graphEdited(tile);
    QCOMPARE(rebound.size(), 0);

    auto noiseOut = tile->nodes.value("o_noise");
    tile->removeNode("o_noise");
    doc->graphEdited(tile);
    QCOMPARE(rebound.size(), 1);
    QCOMPARE(node->outputs, QStringList({"o_albedo"}));
    QCOMPARE(node->missingOutputs(), QStringList({"o_noise"}));
    QCOMPARE(host->connections.size(), 1);

    tile->getVariableById("v_tint")->exposed = false;
    doc->graphEdited(tile);
    QVERIFY(node->props.isEmpty());
    QVERIFY(instanceOf(node)->overrides().contains("v_tint")); // kept

    // Undone.
    tile->addNode(noiseOut);
    tile->addConnection(tile->nodes.value("c_noise"), noiseOut, "image");
    tile->getVariableById("v_tint")->exposed = true;
    doc->graphEdited(tile);
    QCOMPARE(node->outputs, QStringList({"o_albedo", "o_noise"}));
    QVERIFY(node->missingOutputs().isEmpty());
    QCOMPARE(node->props.value("v_tint")->getValue().value<QColor>(), QColor(0, 255, 0));

    // A changed default reaches a node that doesn't override it.
    auto second = useTexture(host, tile, "inst2");
    auto tint = tile->getVariableById("v_tint");
    tint->setValue(QColor(10, 20, 30));
    doc->graphEdited(tile);
    QCOMPARE(second->props.value("v_tint")->getValue().value<QColor>(), QColor(10, 20, 30));
    QCOMPARE(node->props.value("v_tint")->getValue().value<QColor>(), QColor(0, 255, 0));
}

// Copying a node that uses a texture carries that texture, and the ones it
// uses (spec §A9): pasted into a file without them, copies come along under
// new ids; pasted where they exist, the file's own are used.
void TestDocument::pastedInstancesBringTheirTextures()
{
    auto host = TextureProject::createEmpty();
    host->name = "Host";
    auto doc = TextureDocument::wrap(host);
    auto tile = makeTile(doc);
    auto nest = TextureProject::createEmpty();
    nest->name = "Nest";
    doc->insertTexture(int(doc->textures.size()), nest);
    auto inner = useTexture(nest, tile, "inner_inst");
    doc->bindInstance(nest, inner);
    auto nestOut = addGraphNode(nest, "output", "n_out");
    nest->addConnection(inner, "o_albedo", nestOut, "image");
    auto node = useTexture(host, nest, "inst");
    doc->bindInstance(host, node);
    QVERIFY(instanceOf(node)->isBound());

    Clipboard::copyItems(host, {"inst"}, {}, {});

    // Another file: both textures come along, renamed apart from its own.
    auto other = TextureProject::createEmpty();
    other->name = "Other";
    auto otherDoc = TextureDocument::wrap(other);
    auto clash = TextureProject::createEmpty();
    clash->name = "Tile";
    otherDoc->insertTexture(1, clash);
    QList<TextureNodePtr> nodes;
    QList<ConnectionPtr> connections;
    QList<CommentPtr> comments;
    QList<FramePtr> frames;
    QList<TextureProjectPtr> textures;
    QVERIFY(Clipboard::pasteItems(other, {}, nodes, connections, comments, frames, nullptr,
                                  &textures));
    QCOMPARE(nodes.size(), 1);
    QCOMPARE(textures.size(), 2);
    TextureProjectPtr nestCopy, tileCopy;
    for (const auto& t : textures)
        (t->name == "Nest" ? nestCopy : tileCopy) = t;
    QVERIFY(nestCopy && tileCopy);
    QCOMPARE(tileCopy->name, QString("Tile 2"));
    QVERIFY(nestCopy->textureId != nest->textureId);
    QVERIFY(tileCopy->textureId != tile->textureId);
    auto* pasted = instanceOf(nodes.first());
    QCOMPARE(pasted->refTextureId, nestCopy->textureId);
    QVERIFY(pasted->outputs.contains("n_out"));
    auto innerCopy = nestCopy->nodes.value("inner_inst");
    QVERIFY(innerCopy && innerCopy->isTextureInstance());
    QCOMPARE(instanceOf(innerCopy)->refTextureId, tileCopy->textureId);
    QVERIFY(instanceOf(innerCopy)->isBound());
    QCOMPARE(tileCopy->variables.size(), 2);

    // Added the way the paste command does, they bind for real.
    other->nodes[pasted->id] = nodes.first();
    for (const auto& t : textures)
        otherDoc->insertTexture(int(otherDoc->textures.size()), t);
    QVERIFY(pasted->isBound());
    QVERIFY(!pasted->hasDrift());
    QVERIFY(otherDoc->usesTexture(other, tileCopy->textureId));

    // The same file: nothing comes along.
    nodes.clear();
    textures.clear();
    QVERIFY(Clipboard::pasteItems(host, {}, nodes, connections, comments, frames, nullptr,
                                  &textures));
    QCOMPARE(nodes.size(), 1);
    QVERIFY(textures.isEmpty());
    QCOMPARE(instanceOf(nodes.first())->refTextureId, nest->textureId);
}

QTEST_MAIN(TestDocument)
#include "tst_document.moc"
