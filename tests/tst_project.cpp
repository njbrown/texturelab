// Load/save round trips over the fixture corpus, and what a file from a newer
// TextureLab keeps when this version opens and saves it (M0 item 1 in
// notes/TEXTURELAB_NEXT_SPEC.md).
//
// Corpus: tests/fixtures/** plus the shipped examples and node demos
// (public/assets). Legacy files span library v1/v2/v3, files with no
// libraryVersion at all, and the Electron app's format (appVersion, its
// variables), so every reader path the app has today is covered.

#include "models.h"
#include "project.h"
#include "variables.h"

#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QtTest>

#include <cmath>

namespace {

QJsonObject readJson(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

QJsonObject parse(const QByteArray& bytes)
{
    return QJsonDocument::fromJson(bytes).object();
}

QMap<QString, QJsonObject> nodesById(const QJsonObject& json)
{
    QMap<QString, QJsonObject> map;
    for (const auto& item : json["nodes"].toArray()) {
        auto obj = item.toObject();
        map[obj["id"].toString()] = obj;
    }
    return map;
}

QSet<QString> connectionKeys(const QJsonObject& json,
                             const QSet<QString>& nodeIds)
{
    QSet<QString> keys;
    for (const auto& item : json["connections"].toArray()) {
        auto c = item.toObject();
        auto l = c["leftNodeId"].toString(), r = c["rightNodeId"].toString();
        if (nodeIds.contains(l) && nodeIds.contains(r))
            keys.insert(l + ">" + r + ":" + c["rightNodeInput"].toString());
    }
    return keys;
}

QStringList corpus()
{
    QStringList files;
    for (const QString root : {QStringLiteral(TEXTURELAB_FIXTURES_DIR),
                               QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/examples",
                               QStringLiteral(TEXTURELAB_ASSETS_DIR) + "/nodes"}) {
        QDirIterator it(root, {"*.texture"}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext())
            files << it.next();
    }
    files.sort();
    return files;
}

} // namespace

class TestProject : public QObject {
    Q_OBJECT

private slots:
    void roundTrip_data();
    void roundTrip();
    void keepsUnknownNodes();
    void dropsKeptConnectionWhenOtherEndIsDeleted();
    void unknownNodeWithoutIdIsNotKept();
};

void TestProject::roundTrip_data()
{
    QTest::addColumn<QString>("path");
    const auto files = corpus();
    QVERIFY2(files.size() >= 40, "fixture corpus went missing");
    for (const auto& f : files)
        QTest::newRow(qPrintable(QFileInfo(f).dir().dirName() + "/" +
                                 QFileInfo(f).fileName()))
            << f;
}

// load -> save -> load -> save. The first save is the app's own rewrite of the
// file (formatting, defaults filled in); from then on it must be a fixed
// point, byte for byte. And the first save must not lose anything the source
// had: every node, every property, every connection, channel and key.
void TestProject::roundTrip()
{
    QFETCH(QString, path);
    const QJsonObject source = readJson(path);
    QVERIFY2(!source.isEmpty(), "fixture didn't parse");

    QStringList skipped;
    auto first = Project::loadTextureFromJson(source, &skipped);
    QVERIFY(first);
    const QByteArray saved1 = Project::saveTexture(first);

    auto second = Project::loadTextureFromJson(parse(saved1));
    QVERIFY(second);
    const QByteArray saved2 = Project::saveTexture(second);
    QCOMPARE(saved2, saved1);

    const QJsonObject out = parse(saved1);

    // Top-level keys: everything the source had is still there.
    for (const auto& key : source.keys())
        QVERIFY2(out.contains(key), qPrintable("lost top-level key " + key));
    for (const auto& key : source["scene"].toObject().keys())
        QVERIFY2(out["scene"].toObject().contains(key),
                 qPrintable("lost scene key " + key));

    // Nodes and their properties.
    const auto srcNodes = nodesById(source);
    const auto outNodes = nodesById(out);
    for (auto it = srcNodes.begin(); it != srcNodes.end(); ++it) {
        if (it.key().isEmpty())
            continue;
        QVERIFY2(outNodes.contains(it.key()),
                 qPrintable("lost node " + it.key()));
        const auto& outNode = outNodes[it.key()];
        QCOMPARE(outNode["typeName"].toString(), it.value()["typeName"].toString());
        const auto srcProps = it.value()["properties"].toObject();
        const auto outProps = outNode["properties"].toObject();
        for (const auto& key : srcProps.keys())
            QVERIFY2(outProps.contains(key),
                     qPrintable("lost property " + key + " on " + it.key()));
    }

    // Connections between nodes that exist. (A connection that would close a
    // cycle is dropped on purpose; no fixture has one.)
    QSet<QString> ids(srcNodes.keyBegin(), srcNodes.keyEnd());
    QCOMPARE(connectionKeys(out, ids), connectionKeys(source, ids));

    // Channel assignments.
    QCOMPARE(out["editor"].toObject()["textureChannels"].toObject(),
             source["editor"].toObject()["textureChannels"].toObject());

    // Variables: same count (names may be sanitized, which is a rewrite).
    QCOMPARE(out["variables"].toArray().size(),
             source["variables"].toArray().size());

    // Comments and frames.
    QCOMPARE(out["scene"].toObject()["comments"].toArray().size(),
             source["scene"].toObject()["comments"].toArray().size());
    QCOMPARE(out["scene"].toObject()["frames"].toArray().size(),
             source["scene"].toObject()["frames"].toArray().size());
}

void TestProject::keepsUnknownNodes()
{
    const auto source = readJson(QStringLiteral(TEXTURELAB_FIXTURES_DIR) +
                                 "/forward/unknown-node.texture");
    QStringList skipped;
    auto project = Project::loadTextureFromJson(source, &skipped);
    QVERIFY(project);
    QCOMPARE(skipped, QStringList{"futureFancyNode"});
    QCOMPARE(project->nodes.size(), 2); // gen, out
    QVERIFY(!project->preserved.isEmpty());

    const auto out = parse(Project::saveTexture(project));
    const auto outNodes = nodesById(out);

    // The node itself, untouched.
    QCOMPARE(outNodes.value("future"), nodesById(source).value("future"));
    // Its position, connections, channel and the variable link into it.
    QCOMPARE(out["scene"].toObject()["nodes"].toObject()["future"],
             source["scene"].toObject()["nodes"].toObject()["future"]);
    const QSet<QString> ids{"gen", "future", "out"};
    QCOMPARE(connectionKeys(out, ids), connectionKeys(source, ids));
    QCOMPARE(out["editor"].toObject()["textureChannels"].toObject()["albedo"]
                 .toString(),
             QString("future"));
    const auto links =
        out["variables"].toArray()[0].toObject()["linkedProperties"].toArray();
    QCOMPARE(links.size(), 1);
    QCOMPARE(links[0].toObject()["nodeId"].toString(), QString("future"));
    // Unknown keys, and an unknown property on a known node.
    QCOMPARE(out["futureTopLevel"], source["futureTopLevel"]);
    QCOMPARE(out["scene"].toObject()["futureSceneKey"].toString(), QString("kept"));
    QCOMPARE(outNodes["gen"]["properties"].toObject()["futureProp"],
             QJsonValue(QJsonArray{1, 2, 3}));
}

void TestProject::dropsKeptConnectionWhenOtherEndIsDeleted()
{
    const auto source = readJson(QStringLiteral(TEXTURELAB_FIXTURES_DIR) +
                                 "/forward/unknown-node.texture");
    auto project = Project::loadTextureFromJson(source);
    project->removeNode("gen");

    const auto out = parse(Project::saveTexture(project));
    const QSet<QString> ids{"gen", "future", "out"};
    // gen -> future went with gen; future -> out stays.
    QCOMPARE(connectionKeys(out, ids),
             QSet<QString>{"future>out:image"});
    QVERIFY(nodesById(out).contains("future"));
}

void TestProject::unknownNodeWithoutIdIsNotKept()
{
    QJsonObject source{
        {"libraryVersion", "v3"},
        {"nodes", QJsonArray{QJsonObject{{"typeName", "nope"}}}},
    };
    QStringList skipped;
    auto project = Project::loadTextureFromJson(source, &skipped);
    QCOMPARE(skipped, QStringList{"nope"});
    QVERIFY(project->preserved.nodes.isEmpty());
}

QTEST_MAIN(TestProject)
#include "tst_project.moc"
