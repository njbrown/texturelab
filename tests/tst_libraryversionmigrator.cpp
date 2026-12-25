#include "libraries/library.h"
#include "libraries/libraryversionmigrator.h"
#include "libraries/libversion.h"
#include "models.h"
#include "props.h"

#include <QFile>
#include <QJsonDocument>
#include <QtTest>

// Old files open through LibraryVersionMigrator before any node is built, so
// what it does to the JSON is what an old graph becomes. These pin that
// transform down: which type names move, which settings are forced to keep
// the old look, and what is left alone.
class TestLibraryVersionMigrator : public QObject {
    Q_OBJECT

private slots:
    void v1FileStepsThroughV2ToV3();
    void v3FileUpgradesToV4Unchanged();
    void v4AddsTextureNodesAndKeepsEveryV3Node();
    void v4HasItsOwnTileSamplerAndMapRange();
    void tileSamplerLooksDifferentOnlyWhereItMoves();
    void newerVersionsAreNotKnown();
    void migrationLeavesEverythingElseAlone();
    void migrationIsIdempotentAndDoesNotTouchItsInput();
    void bevelKeepsItsOldPolarityAndPixelDistance();
    void unversionedFilesAreJudgedByTheirNodes();
    void currentFilesAreNotMigrated();
    void looksDifferentNamesTheChangedNodesOnce();
    void looksDifferentIsEmptyBelowV3();
    void everyMigrationTargetExistsInTheNextLibrary();
};

namespace {

QJsonObject loadFixture(const QString& name)
{
    QFile file(QStringLiteral(TEXTURELAB_FIXTURES_DIR "/migration/") + name);
    if (!file.open(QIODevice::ReadOnly))
        qFatal("missing fixture %s", qPrintable(file.fileName()));
    return QJsonDocument::fromJson(file.readAll()).object();
}

QJsonObject nodeById(const QJsonObject& json, const QString& id)
{
    for (const auto& item : json["nodes"].toArray()) {
        const auto node = item.toObject();
        if (node["id"].toString() == id)
            return node;
    }
    return {};
}

QString typeOf(const QJsonObject& json, const QString& id)
{
    return nodeById(json, id)["typeName"].toString();
}

} // namespace

void TestLibraryVersionMigrator::v1FileStepsThroughV2ToV3()
{
    LibraryVersionMigrator migrator(loadFixture("v1-renamed-nodes.texture"));
    QCOMPARE(migrator.sourceVersion(), LibVersion::V1);
    QVERIFY(migrator.needsMigration());
    QCOMPARE(migrator.versionsCrossed(),
             (QList<LibVersion>{LibVersion::V2, LibVersion::V3, LibVersion::V4}));

    const auto out = migrator.migrate();
    QCOMPARE(out["libraryVersion"].toString(), QStringLiteral("v4"));
    QCOMPARE(typeOf(out, "n-fill"), QStringLiteral("floodfillv2"));
    QCOMPARE(typeOf(out, "n-color"), QStringLiteral("floodfillv2tocolor"));
    QCOMPARE(typeOf(out, "n-bevel"), QStringLiteral("bevelv2"));
    QCOMPARE(typeOf(out, "n-perlin"), QStringLiteral("perlinnoise3d"));
    // Same name, new class: the name stays, the v3 library picks the class.
    QCOMPARE(typeOf(out, "n-blend"), QStringLiteral("blend"));
    QCOMPARE(typeOf(out, "n-cell"), QStringLiteral("cell"));
}

void TestLibraryVersionMigrator::v3FileUpgradesToV4Unchanged()
{
    // v3 -> v4 renames nothing: every node and setting comes through as it
    // was, including the two names v4 backs with a new class. The only
    // addition is the Tile Sampler's smoothing, switched off so an upgraded
    // sampler keeps reading its stamp the way the v2 node did.
    QJsonObject v3{
        {"libraryVersion", "v3"},
        {"nodes", QJsonArray{QJsonObject{{"id", "a"}, {"typeName", "floodfillv2"},
                                         {"properties", QJsonObject{{"threshold", 0.3}}}},
                             QJsonObject{{"id", "b"}, {"typeName", "cell"}},
                             QJsonObject{{"id", "c"}, {"typeName", "tilesampler"},
                                         {"properties", QJsonObject{{"rows", 6}, {"columns", 6}, {"posRand", 0.2}}}},
                             QJsonObject{{"id", "d"}, {"typeName", "maprange"},
                                         {"properties", QJsonObject{{"in_min", 0.25}}}}}}};
    LibraryVersionMigrator migrator(v3);
    QVERIFY(migrator.needsMigration());
    QCOMPARE(migrator.versionsCrossed(), QList<LibVersion>{LibVersion::V4});
    QVERIFY(migrator.nodesThatLookDifferent().isEmpty());
    const auto out = migrator.migrate();
    QCOMPARE(out["libraryVersion"].toString(), QStringLiteral("v4"));
    QCOMPARE(nodeById(out, "a"), nodeById(v3, "a"));
    QCOMPARE(nodeById(out, "b"), nodeById(v3, "b"));
    QCOMPARE(nodeById(out, "d"), nodeById(v3, "d"));
    QJsonObject sampler = nodeById(v3, "c");
    QJsonObject samplerProps = sampler["properties"].toObject();
    samplerProps["smooth"] = false;
    sampler["properties"] = samplerProps;
    QCOMPARE(nodeById(out, "c"), sampler);
    QCOMPARE(out["nodes"].toArray().size(), 4);

    // A sampler added in v4 smooths.
    QVERIFY(libraryForVersion(LibVersion::V4)->createNode("tilesampler")->hasProp("smooth"));
    QVERIFY(!libraryForVersion(LibVersion::V3)->createNode("tilesampler")->hasProp("smooth"));
}

void TestLibraryVersionMigrator::v4AddsTextureNodesAndKeepsEveryV3Node()
{
    Library* v3 = libraryForVersion(LibVersion::V3);
    Library* v4 = libraryForVersion(LibVersion::V4);
    QVERIFY(!v3->textureNodes);
    QVERIFY(v4->textureNodes);
    for (const auto& name : v3->items.keys())
        QVERIFY2(v4->hasNode(name), qPrintable(name));

    QVERIFY(!libVersionHasTextureNodes("v3"));
    QVERIFY(libVersionHasTextureNodes("v4"));
    QVERIFY(!libVersionHasTextureNodes("v9")); // unknown: never assumed
}

void TestLibraryVersionMigrator::v4HasItsOwnTileSamplerAndMapRange()
{
    Library* v3 = libraryForVersion(LibVersion::V3);
    Library* v4 = libraryForVersion(LibVersion::V4);

    // Map Range can clamp in v4. Off unless asked for, so an upgraded graph
    // renders as it did.
    QVERIFY(!v3->createNode("maprange")->hasProp("clamp"));
    auto range = v4->createNode("maprange");
    QVERIFY(range->hasProp("clamp"));
    QCOMPARE(range->getProp("clamp")->getValue().toBool(), false);

    // The Tile Sampler takes a colour map and a denser grid in v4, and has
    // every property and input of the v2 node, under the same names.
    auto oldSampler = v3->createNode("tilesampler");
    auto sampler = v4->createNode("tilesampler");
    QVERIFY(!oldSampler->inputs.contains("color"));
    QVERIFY(sampler->inputs.contains("color"));
    for (const auto& input : oldSampler->inputs)
        QVERIFY2(sampler->inputs.contains(input), qPrintable(input));
    for (auto* prop : oldSampler->props) {
        QVERIFY2(sampler->hasProp(prop->name), qPrintable(prop->name));
        QCOMPARE(sampler->getProp(prop->name)->getValue(), prop->getValue());
    }
    QCOMPARE(int(static_cast<IntProp*>(oldSampler->getProp("rows"))->maxValue), 30);
    QCOMPARE(int(static_cast<IntProp*>(sampler->getProp("rows"))->maxValue), 128);

    QVERIFY(!v3->hasNode("strands"));
    QVERIFY(v4->hasNode("strands"));
}

void TestLibraryVersionMigrator::tileSamplerLooksDifferentOnlyWhereItMoves()
{
    auto sampler = [](const QString& id, QJsonObject props) {
        return QJsonObject{{"id", id}, {"typeName", "tilesampler"}, {"properties", props}};
    };
    auto file = [](QJsonArray nodes, QJsonArray connections = {}) {
        return QJsonObject{{"libraryVersion", "v3"}, {"nodes", nodes}, {"connections", connections}};
    };
    auto names = [](const QJsonObject& json) {
        return LibraryVersionMigrator(json).nodesThatLookDifferent();
    };

    // Square and tall grids keep their look, random or not; so does a wide
    // grid with nothing random in it. Numbers may be saved as strings.
    QVERIFY(names(file({sampler("a", {{"rows", 8}, {"columns", 8}, {"rotRand", 0.5}}),
                        sampler("b", {{"rows", "9"}, {"columns", "4"}, {"posRand", "0.3"}}),
                        sampler("c", {{"rows", 4}, {"columns", 12}}),
                        sampler("d", {{"scaleRand", 0.2}})})) // defaults: 8 x 8
                .isEmpty());

    // A wide grid with something random: its instances get new values.
    QCOMPARE(names(file({sampler("a", {{"rows", "9"}, {"columns", "25"}, {"rotRand", "0.08"}}),
                         sampler("b", {{"rows", 2}, {"columns", 3}, {"intensityRand", 0.4}})})),
             QStringList{"Tile Sampler (more columns than rows)"});

    // An Intensity map is read somewhere else. Other inputs are not.
    auto wire = [](const QString& to, const QString& input) {
        return QJsonObject{{"leftNodeId", "src"}, {"rightNodeId", to}, {"rightNodeInput", input}};
    };
    QVERIFY(names(file({sampler("a", {})}, {wire("a", "image"), wire("a", "mask")})).isEmpty());
    QCOMPARE(names(file({sampler("a", {})}, {wire("a", "image"), wire("a", "intensity")})),
             QStringList{"Tile Sampler (Intensity map)"});
    // The wire has to end at a Tile Sampler.
    QVERIFY(names(file({sampler("a", {}), QJsonObject{{"id", "b"}, {"typeName", "blend"}}},
                       {wire("b", "intensity")}))
                .isEmpty());

    // Already v4: nothing to say.
    auto current = file({sampler("a", {{"rows", 2}, {"columns", 9}, {"rotRand", 1}})},
                        {wire("a", "intensity")});
    current["libraryVersion"] = "v4";
    QVERIFY(names(current).isEmpty());
}

void TestLibraryVersionMigrator::newerVersionsAreNotKnown()
{
    // Files from a newer TextureLab are refused on open rather than read as
    // the current version (which would drop their unknown nodes).
    QVERIFY(isKnownLibVersionString("v4"));
    QVERIFY(isKnownLibVersionString(" V4 "));
    QVERIFY(!isKnownLibVersionString("v5"));
    QVERIFY(!isKnownLibVersionString("v10"));
    QCOMPARE(libVersionToString(currentLibVersion()), QStringLiteral("v4"));
}

void TestLibraryVersionMigrator::migrationLeavesEverythingElseAlone()
{
    const auto in = loadFixture("v1-renamed-nodes.texture");
    const auto out = LibraryVersionMigrator(in).migrate();

    QCOMPARE(out["connections"], in["connections"]);
    QCOMPARE(out["nodes"].toArray().size(), in["nodes"].toArray().size());

    // Ids, positions and existing settings ride through untouched.
    const auto perlinIn = nodeById(in, "n-perlin");
    const auto perlinOut = nodeById(out, "n-perlin");
    QCOMPARE(perlinOut["x"], perlinIn["x"]);
    QCOMPARE(perlinOut["y"], perlinIn["y"]);
    QCOMPARE(perlinOut["properties"], perlinIn["properties"]);
    QCOMPARE(nodeById(out, "n-blend")["properties"],
             nodeById(in, "n-blend")["properties"]);

    // A type the table doesn't know about is kept as is, so the loader can
    // report it rather than the migrator silently dropping it.
    const auto v2 = LibraryVersionMigrator(loadFixture("v2-bevel.texture")).migrate();
    const auto mystery = nodeById(v2, "n-mystery");
    QCOMPARE(mystery["typeName"].toString(), QStringLiteral("notarealnode"));
    QCOMPARE(mystery["properties"].toObject()["keep"].toString(), QStringLiteral("me"));
}

void TestLibraryVersionMigrator::migrationIsIdempotentAndDoesNotTouchItsInput()
{
    const auto in = loadFixture("v1-renamed-nodes.texture");
    const auto copy = in;
    LibraryVersionMigrator migrator(in);

    const auto first = migrator.migrate();
    QCOMPARE(migrator.migrate(), first);
    QCOMPARE(in, copy);

    // Feeding the result back in finds nothing left to do.
    LibraryVersionMigrator again(first);
    QVERIFY(!again.needsMigration());
    QCOMPARE(again.migrate(), first);
}

void TestLibraryVersionMigrator::bevelKeepsItsOldPolarityAndPixelDistance()
{
    const auto out = LibraryVersionMigrator(loadFixture("v2-bevel.texture")).migrate();
    const auto props = nodeById(out, "n-bevel")["properties"].toObject();
    QCOMPARE(props["invert"].toBool(), true);
    QCOMPARE(props["scaleInvariant"].toBool(), false);
    QCOMPARE(props["distance"].toDouble(), 0.1);
    // ...and, crossing into v4, it keeps measuring inside the image only.
    QCOMPARE(props["tiling"].toBool(true), false);

    // Only migrated bevels get those values; nodes in other entries don't.
    QVERIFY(!nodeById(out, "n-blend")["properties"].toObject().contains("invert"));

    // A v3 Bevel V2 is the same: it keeps its look, and only a node added in
    // v4 measures round the tile.
    QJsonObject v3{{"libraryVersion", "v3"},
                   {"nodes", QJsonArray{QJsonObject{{"id", "b"}, {"typeName", "bevelv2"},
                                                    {"properties", QJsonObject{{"distance", 20}}}}}}};
    LibraryVersionMigrator upgrade(v3);
    QVERIFY(upgrade.nodesThatLookDifferent().isEmpty());
    const auto upgraded = nodeById(upgrade.migrate(), "b")["properties"].toObject();
    QCOMPARE(upgraded["tiling"].toBool(true), false);
    QCOMPARE(upgraded["distance"].toInt(), 20);
    QVERIFY(libraryForVersion(LibVersion::V4)->createNode("bevelv2")->hasProp("tiling"));
    QVERIFY(!libraryForVersion(LibVersion::V3)->createNode("bevelv2")->hasProp("tiling"));

    // Distance Transform and Stripes cross into v4 the same way: the new
    // behaviour is for new nodes, an upgraded one is told to keep its own.
    // Directional Scratches only gained an option, so nothing is set.
    QJsonObject more{{"libraryVersion", "v3"},
                     {"nodes", QJsonArray{
                         QJsonObject{{"id", "d"}, {"typeName", "distancetransform"},
                                     {"properties", QJsonObject{{"spread", 0.25}}}},
                         QJsonObject{{"id", "s"}, {"typeName", "stripes"},
                                     {"properties", QJsonObject{{"stripes", 12}}}},
                         QJsonObject{{"id", "x"}, {"typeName", "directionalscratches"},
                                     {"properties", QJsonObject{{"angle", 2}}}}}}};
    LibraryVersionMigrator crossing(more);
    QVERIFY(crossing.nodesThatLookDifferent().isEmpty());
    const auto crossed = crossing.migrate();
    const auto field = nodeById(crossed, "d")["properties"].toObject();
    QCOMPARE(field["tiling"].toBool(true), false);
    QCOMPARE(field["spread"].toDouble(), 0.25);
    const auto stripes = nodeById(crossed, "s")["properties"].toObject();
    QCOMPARE(stripes["smooth"].toBool(true), false);
    QCOMPARE(stripes["stripes"].toInt(), 12);
    QCOMPARE(nodeById(crossed, "x"), nodeById(more, "x"));
    for (const char* type : {"distancetransform", "stripes", "directionalscratches"}) {
        const char* added = QByteArray(type) == "distancetransform" ? "tiling"
            : QByteArray(type) == "stripes" ? "smooth" : "directions";
        QVERIFY2(libraryForVersion(LibVersion::V4)->createNode(type)->hasProp(added), type);
        QVERIFY2(!libraryForVersion(LibVersion::V3)->createNode(type)->hasProp(added), type);
    }
}

void TestLibraryVersionMigrator::unversionedFilesAreJudgedByTheirNodes()
{
    // No libraryVersion and a node type that only existed before v3: that's
    // an old file, and it gets migrated.
    QJsonObject legacy{
        {"nodes", QJsonArray{QJsonObject{{"id", "a"}, {"typeName", "floodfill"}}}}};
    LibraryVersionMigrator old(legacy);
    QCOMPARE(old.sourceVersion(), LibVersion::V2);
    QCOMPARE(typeOf(old.migrate(), "a"), QStringLiteral("floodfillv2"));

    // "blend" is a valid name in every version, so it proves nothing: the
    // file is v3 at the latest (every writer since records its version).
    QJsonObject ambiguous{
        {"nodes", QJsonArray{QJsonObject{{"id", "b"}, {"typeName", "blend"}}}}};
    LibraryVersionMigrator plain(ambiguous);
    QCOMPARE(plain.sourceVersion(), LibVersion::V3);
    QCOMPARE(plain.versionsCrossed(), QList<LibVersion>{LibVersion::V4});
    QCOMPARE(typeOf(plain.migrate(), "b"), QStringLiteral("blend"));
}

void TestLibraryVersionMigrator::currentFilesAreNotMigrated()
{
    QJsonObject current{
        {"libraryVersion", "v4"},
        {"nodes", QJsonArray{QJsonObject{{"id", "a"}, {"typeName", "floodfill"}}}}};
    LibraryVersionMigrator migrator(current);
    QVERIFY(!migrator.needsMigration());
    QVERIFY(migrator.versionsCrossed().isEmpty());
    QVERIFY(migrator.nodesThatLookDifferent().isEmpty());
    // A v4 file is taken at its word: no renames even for old-looking names.
    QCOMPARE(typeOf(migrator.migrate(), "a"), QStringLiteral("floodfill"));
}

void TestLibraryVersionMigrator::looksDifferentNamesTheChangedNodesOnce()
{
    const auto names =
        LibraryVersionMigrator(loadFixture("v1-renamed-nodes.texture")).nodesThatLookDifferent();
    // Two Cell nodes, one entry; Overlay blend and Center-sampled fill count.
    QCOMPARE(names.count("Cell"), 1);
    QVERIFY(names.contains("Blend (Overlay)"));
    QVERIFY(names.contains("Flood Fill to Color (Center)"));
    QCOMPARE(names.size(), 3);

    // A Normal blend migrates exactly, so it isn't listed.
    const auto v2 =
        LibraryVersionMigrator(loadFixture("v2-bevel.texture")).nodesThatLookDifferent();
    QCOMPARE(v2, QStringList{"Line Cell"});
}

void TestLibraryVersionMigrator::looksDifferentIsEmptyBelowV3()
{
    LibraryVersionMigrator migrator(loadFixture("v1-renamed-nodes.texture"));
    migrator.setTargetVersion(LibVersion::V2);
    QCOMPARE(migrator.versionsCrossed(), QList<LibVersion>{LibVersion::V2});
    QVERIFY(migrator.nodesThatLookDifferent().isEmpty());

    // v1 -> v2 renames nothing.
    const auto out = migrator.migrate();
    QCOMPARE(out["libraryVersion"].toString(), QStringLiteral("v2"));
    QCOMPARE(typeOf(out, "n-fill"), QStringLiteral("floodfill"));
    QCOMPARE(typeOf(out, "n-bevel"), QStringLiteral("bevel"));
}

void TestLibraryVersionMigrator::everyMigrationTargetExistsInTheNextLibrary()
{
    for (LibVersion v = LibVersion::V1; hasNextLibVersion(v); v = nextLibVersion(v)) {
        Library* from = libraryForVersion(v);
        Library* to = libraryForVersion(nextLibVersion(v));
        for (const auto& entry : migrationStepTable(v)) {
            QVERIFY2(from->hasNode(entry.oldTypeName), qPrintable(entry.oldTypeName));
            QVERIFY2(to->hasNode(entry.newTypeName), qPrintable(entry.newTypeName));
        }
    }
}

QTEST_MAIN(TestLibraryVersionMigrator)
#include "tst_libraryversionmigrator.moc"
