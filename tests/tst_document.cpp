// Multi-texture documents (spec Part A phase 2, milestone M2): the document
// model, its undoable commands, the Project panel's asset operations, saving
// N textures, and export names.

#include "document.h"
#include "exportnames.h"
#include "libraries/library.h"
#include "models.h"
#include "package/assetstore.h"
#include "package/tlab.h"
#include "project.h"
#include "props.h"
#include "undo/documentcommands.h"

#include <QBuffer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUndoStack>
#include <QtTest>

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
    void lightsShadowsAndFloorRoundTrip();
};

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
    edited.mesh = "builtin:cube";
    edited.texture = doc->textures[1]->textureId;
    stack.push(new SceneEditCommand(doc, preview, *preview, edited, "Edit"));
    QVERIFY(!preview->implicit);

    auto studio = ScenePtr::create(PresentationScene::defaultStudio());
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
    QCOMPARE(a->mesh, QString("builtin:cube"));
    QCOMPARE(a->texture, doc->textures[1]->textureId);
    QCOMPARE(a->toJson(), preview->toJson());
    QCOMPARE(again->activeScene->lights.size(), 3);
    QCOMPARE(again->activeScene->toJson(), studio->toJson());

    // Saving again changes nothing.
    QCOMPARE(tlab::write(*again, {}, "test").bytes.size() > 0, true);
    auto twice = tlab::readBytes(tlab::write(*again, {}, "test").bytes);
    QCOMPARE(twice.scenes.size(), 2);
    QCOMPARE(twice.scenes[0]->toJson(), read.scenes[0]->toJson());
}

void TestDocument::sceneKeepsUnknownKeys()
{
    QJsonObject json = PresentationScene::defaultStudio().toJson();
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
    objects.append(QJsonObject{{"id", "o2"}, {"mesh", "builtin:plane_xz"}});
    json.insert("objects", objects);

    auto scene = PresentationScene::fromJson(json);
    scene.view.exposure = 1.0f; // an edit
    const QJsonObject out = scene.toJson();
    QCOMPARE(out.value("timeline").toObject().value("frames").toInt(), 120);
    QVERIFY(out.value("environment").toObject().value("future").toBool());
    QVERIFY(out.value("lights").toArray()[0].toObject().contains("shadow"));
    // The object, Default Studio's floor and the unknown one.
    QCOMPARE(out.value("objects").toArray().size(), 3);
    QCOMPARE(out.value("objects").toArray()[2].toObject().value("id").toString(), QString("o2"));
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
    QVERIFY(scene.moreObjects.isEmpty());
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
    snapped.heightScale = 0.2f;
    QVERIFY(qAbs(snapped.floorHeight() - (-2.0f - 0.2f)) < 0.01f);
    snapped.mesh = "builtin:cube";
    QVERIFY(qAbs(snapped.floorHeight() - (-1.0f - 0.2f)) < 0.01f);
    snapped.mesh = "builtin:plane_xz"; // displaced upwards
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

    // Default Studio: a soft key shadow on a snapped floor (§C7).
    const auto studio = PresentationScene::defaultStudio();
    QVERIFY(studio.hasFloor && studio.floor.snapToObject);
    QCOMPARE(studio.shadowCasterCount(), 1);
    QVERIFY(studio.lights[0].castsShadow());
}

QTEST_MAIN(TestDocument)
#include "tst_document.moc"
