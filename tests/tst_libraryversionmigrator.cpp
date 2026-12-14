#include "libraries/library.h"
#include "libraries/libraryversionmigrator.h"
#include "libraries/libversion.h"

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
             (QList<LibVersion>{LibVersion::V2, LibVersion::V3}));

    const auto out = migrator.migrate();
    QCOMPARE(out["libraryVersion"].toString(), QStringLiteral("v3"));
    QCOMPARE(typeOf(out, "n-fill"), QStringLiteral("floodfillv2"));
    QCOMPARE(typeOf(out, "n-color"), QStringLiteral("floodfillv2tocolor"));
    QCOMPARE(typeOf(out, "n-bevel"), QStringLiteral("bevelv2"));
    QCOMPARE(typeOf(out, "n-perlin"), QStringLiteral("perlinnoise3d"));
    // Same name, new class: the name stays, the v3 library picks the class.
    QCOMPARE(typeOf(out, "n-blend"), QStringLiteral("blend"));
    QCOMPARE(typeOf(out, "n-cell"), QStringLiteral("cell"));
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

    // Only migrated bevels get those values; nodes in other entries don't.
    QVERIFY(!nodeById(out, "n-blend")["properties"].toObject().contains("invert"));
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

    // "blend" is a valid name in every version, so it proves nothing.
    QJsonObject ambiguous{
        {"nodes", QJsonArray{QJsonObject{{"id", "b"}, {"typeName", "blend"}}}}};
    QVERIFY(!LibraryVersionMigrator(ambiguous).needsMigration());
}

void TestLibraryVersionMigrator::currentFilesAreNotMigrated()
{
    QJsonObject current{
        {"libraryVersion", "v3"},
        {"nodes", QJsonArray{QJsonObject{{"id", "a"}, {"typeName", "floodfill"}}}}};
    LibraryVersionMigrator migrator(current);
    QVERIFY(!migrator.needsMigration());
    QVERIFY(migrator.versionsCrossed().isEmpty());
    QVERIFY(migrator.nodesThatLookDifferent().isEmpty());
    // A v3 file is taken at its word: no renames even for old-looking names.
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
