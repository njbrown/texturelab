// The .tlab package (spec Part A, milestone M1): legacy import, the reader's
// refusals, asset handling, and keeping what this version doesn't edit.

#include "clipboard.h"
#include "document.h"
#include "meshdata.h"
#include "undo/documentcommands.h"
#include "graphinputnode.h"
#include "libraries/library.h"
#include "variables.h"
#include "models.h"
#include "package/assetstore.h"
#include "package/tlab.h"
#include "project.h"
#include "props.h"

#include <QBuffer>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <miniz.h>

namespace {

const QByteArray kMime = "application/vnd.texturelab.project+zip";

struct ZipEntry {
    QByteArray name;
    QByteArray data;
    bool store = false;
};

QByteArray makeZip(const QList<ZipEntry>& entries)
{
    mz_zip_archive zip = {};
    mz_zip_writer_init_heap(&zip, 0, 0);
    for (const auto& e : entries)
        mz_zip_writer_add_mem(&zip, e.name.constData(), e.data.constData(),
                              size_t(e.data.size()),
                              e.store ? MZ_NO_COMPRESSION : MZ_DEFAULT_LEVEL);
    void* buf = nullptr;
    size_t size = 0;
    mz_zip_writer_finalize_heap_archive(&zip, &buf, &size);
    QByteArray bytes(static_cast<const char*>(buf), qsizetype(size));
    mz_zip_writer_end(&zip);
    mz_free(buf);
    return bytes;
}

// name -> (bytes, stored?)
QMap<QString, QPair<QByteArray, bool>> unzip(const QByteArray& zipBytes)
{
    QMap<QString, QPair<QByteArray, bool>> out;
    mz_zip_archive zip = {};
    if (!mz_zip_reader_init_mem(&zip, zipBytes.constData(), size_t(zipBytes.size()), 0))
        return out;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); ++i) {
        mz_zip_archive_file_stat st;
        mz_zip_reader_file_stat(&zip, i, &st);
        size_t size = 0;
        void* p = mz_zip_reader_extract_to_heap(&zip, i, &size, 0);
        out.insert(QString::fromLatin1(st.m_filename),
                   {QByteArray(static_cast<const char*>(p), qsizetype(size)),
                    st.m_method == 0});
        mz_free(p);
    }
    mz_zip_reader_end(&zip);
    return out;
}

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

QString sha(const QByteArray& b)
{
    return AssetStore::idForBytes(b);
}

QByteArray json(const QJsonObject& o)
{
    return QJsonDocument(o).toJson();
}

// A minimal, valid package: one texture with one image node using `image`.
struct Package {
    QJsonObject manifest;
    QJsonObject graph;
    QByteArray image = png(4, 4, Qt::red);
    QList<ZipEntry> extra;
    bool mimetypeFirst = true;
    bool mimetypeStored = true;
    QByteArray mimetype = kMime;

    Package()
    {
        const QString id = sha(image);
        graph = QJsonObject{
            {"id", "tex_a"},
            {"name", "A"},
            {"libraryVersion", "v3"},
            {"nodes", QJsonArray{QJsonObject{{"typeName", "image"},
                                             {"id", "n1"},
                                             {"properties", QJsonObject{{"image", "asset:" + id}}}}}},
            {"connections", QJsonArray()},
            {"scene", QJsonObject{{"nodes", QJsonObject{}}}}};
        manifest = QJsonObject{
            {"format", "texturelab.project"},
            {"formatVersion", 1},
            {"entryTexture", "tex_a"},
            {"requiredFeatures", QJsonArray()},
            {"textures", QJsonArray{QJsonObject{{"id", "tex_a"}, {"name", "A"},
                                                {"path", "tex_a.graph.json"}}}},
            {"assets", QJsonArray{QJsonObject{{"id", id},
                                              {"path", id.mid(7) + ".png"},
                                              {"mime", "image/png"},
                                              {"kind", "image"}}}}};
    }

    QByteArray bytes() const
    {
        QList<ZipEntry> entries;
        ZipEntry mt{"mimetype", mimetype, mimetypeStored};
        if (mimetypeFirst)
            entries << mt;
        entries << ZipEntry{"manifest.json", json(manifest)}
                << ZipEntry{"tex_a.graph.json", json(graph)}
                << ZipEntry{sha(image).mid(7).toLatin1() + ".png", image, true};
        entries << extra;
        if (!mimetypeFirst)
            entries << mt;
        return makeZip(entries);
    }
};

// The document each texture under test belongs to, so writing it again keeps
// the package state (raw copies, asset names) the way the app does.
QHash<TextureProject*, TextureDocumentPtr> documents;

TextureDocumentPtr documentOf(const TextureProjectPtr& t)
{
    auto doc = documents.value(t.data());
    if (!doc) {
        doc = TextureDocument::wrap(t);
        documents.insert(t.data(), doc);
    }
    return doc;
}

// The entry texture of what was read.
TextureProjectPtr load(const tlab::ReadResult& r)
{
    auto doc = Project::loadDocument(r);
    for (const auto& t : doc->textures)
        documents.insert(t.data(), doc);
    return doc->entryTexture();
}

TextureProjectPtr loadFile(const QString& path)
{
    auto doc = Project::loadDocumentFile(path);
    if (!doc)
        return {};
    for (const auto& t : doc->textures)
        documents.insert(t.data(), doc);
    return doc->entryTexture();
}

tlab::WriteResult write(const TextureProjectPtr& t, const QByteArray& thumbnail = {},
                        const QString& appVersion = "test")
{
    return tlab::write(*documentOf(t), thumbnail, appVersion);
}

// Comparable form of a texture: saveTextureJson minus what legitimately
// differs between a legacy file and its package (nothing, so far).
QJsonObject canonical(const TextureProjectPtr& t)
{
    return Project::saveTextureJson(t);
}

QStringList corpus()
{
    QStringList files;
    for (const QString root : {QStringLiteral(TEXTURELAB_FIXTURES_DIR),
                               QStringLiteral(TEXTURELAB_ASSETS_DIR "/examples"),
                               QStringLiteral(TEXTURELAB_ASSETS_DIR "/nodes")}) {
        QDirIterator it(root, {"*.texture", "*.tlab"}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext())
            files << it.next();
    }
    files.sort();
    return files;
}

} // namespace

class TestPackage : public QObject {
    Q_OBJECT

private slots:
    void sniffsFileKind();

    void legacyRoundTrip_data();
    void legacyRoundTrip();
    void writeIsAFixedPoint();

    void readsMinimalPackage();
    void refuses_data();
    void refuses();

    void electronImageObjectBecomesAsset();
    void dropsUnusedAutoAssetsKeepsProjectAssets();
    void keepsWhatItDoesNotEdit();
    void copiesUnchangedAssetsRaw();
    void legacyExportInlinesImages();
    void clipboardCarriesAssetBytes();
    void outputsGraphInputsAndInterfaceRoundTrip();
    void modelsAndEnvironmentsRoundTrip();
};

void TestPackage::sniffsFileKind()
{
    QCOMPARE(tlab::sniff("PK\x03\x04rest"), tlab::FileKind::Package);
    QCOMPARE(tlab::sniff("{\"nodes\":[]}"), tlab::FileKind::LegacyJson);
    QCOMPARE(tlab::sniff("\xEF\xBB\xBF \n\t{"), tlab::FileKind::LegacyJson);
    QCOMPARE(tlab::sniff("<html>"), tlab::FileKind::Unknown);
    QCOMPARE(tlab::sniff(""), tlab::FileKind::Unknown);
}

void TestPackage::legacyRoundTrip_data()
{
    QTest::addColumn<QString>("path");
    for (const auto& f : corpus())
        QTest::newRow(qPrintable(QFileInfo(f).fileName())) << f;
}

// Legacy .texture -> package -> back: the same texture (spec M1: "legacy
// import gives identical pixels" starts from an identical document; the
// pixel check is scripts/render-corpus.sh over converted packages).
void TestPackage::legacyRoundTrip()
{
    QFETCH(QString, path);
    auto legacy = loadFile(path);
    QVERIFY(legacy);
    QCOMPARE(documentOf(legacy)->package.fromPackage, path.endsWith(".tlab"));
    const QJsonObject before = canonical(legacy);

    auto written = write(legacy);
    QVERIFY2(written.ok, qPrintable(written.error));
    QVERIFY(written.missingAssets.isEmpty());

    auto read = tlab::readBytes(written.bytes);
    QVERIFY2(read.ok, qPrintable(read.error));
    QVERIFY(read.package.fromPackage);
    QCOMPARE(read.entryTextureId, legacy->textureId);
    auto reloaded = load(read);
    QCOMPARE(canonical(reloaded), before);
}

void TestPackage::writeIsAFixedPoint()
{
    for (const auto& path : corpus()) {
        auto t = loadFile(path);
        auto first = tlab::write(*documentOf(t), QByteArray(), "test");
        auto again = write(load(tlab::readBytes(first.bytes)));
        const auto a = unzip(first.bytes), b = unzip(again.bytes);
        QCOMPARE(a.keys(), b.keys());
        for (const auto& name : a.keys())
            QVERIFY2(a[name] == b[name], qPrintable(path + ": " + name));
        // mimetype first and stored; images stored, JSON compressed.
        QVERIFY(first.bytes.mid(30, 8) == "mimetype");
        QVERIFY(a["mimetype"].second);
        QVERIFY(!a["manifest.json"].second);
    }
}

void TestPackage::readsMinimalPackage()
{
    Package p;
    auto r = tlab::readBytes(p.bytes());
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.name, QString("A"));
    QCOMPARE(r.entryTextureId, QString("tex_a"));
    QVERIFY(!r.graph.contains("id"));
    auto t = load(r);
    auto image = static_cast<ImageProp*>(t->nodes["n1"]->props["image"]);
    QCOMPARE(image->assetId, sha(p.image));
    QCOMPARE(image->value.size(), QSize(4, 4));
    QCOMPARE(QColor(image->value.pixel(0, 0)), QColor(Qt::red));
}

void TestPackage::refuses_data()
{
    QTest::addColumn<QByteArray>("bytes");
    QTest::addColumn<QString>("expect"); // a fragment of the error

    auto with = [](auto edit) {
        Package p;
        edit(p);
        return p.bytes();
    };
    auto asset = [](Package& p) -> QJsonObject {
        return p.manifest["assets"].toArray()[0].toObject();
    };
    auto setAsset = [](Package& p, const QJsonObject& a) {
        p.manifest["assets"] = QJsonArray{a};
    };

    QTest::newRow("unknown required feature (known ones are fine)")
        << with([](Package& p) { p.manifest["requiredFeatures"] = QJsonArray{"textureInstances", "teleport"}; })
        << "features: teleport";
    QTest::newRow("newer format version")
        << with([](Package& p) { p.manifest["formatVersion"] = 2; }) << "format version 2";
    QTest::newRow("newer library")
        << with([](Package& p) { p.manifest["maxLibraryVersion"] = "v9"; }) << "node library v9";
    QTest::newRow("wrong format")
        << with([](Package& p) { p.manifest["format"] = "something.else"; }) << "unknown format";
    QTest::newRow("no format version")
        << with([](Package& p) { p.manifest.remove("formatVersion"); }) << "no format version";
    QTest::newRow("wrong mimetype")
        << with([](Package& p) { p.mimetype = "application/zip"; }) << "not a TextureLab project";
    QTest::newRow("mimetype not first")
        << with([](Package& p) { p.mimetypeFirst = false; }) << "not a TextureLab project";
    QTest::newRow("mimetype compressed")
        << with([](Package& p) { p.mimetypeStored = false; }) << "not a TextureLab project";
    QTest::newRow("no manifest") << makeZip({{"mimetype", kMime, true}}) << "no manifest";
    QTest::newRow("bad manifest")
        << makeZip({{"mimetype", kMime, true}, {"manifest.json", "{nope"}}) << "unreadable manifest";
    QTest::newRow("missing graph")
        << with([](Package& p) {
               p.manifest["textures"] = QJsonArray{QJsonObject{{"id", "tex_a"}, {"path", "tex_b.graph.json"}}};
           })
        << "missing texture";
    QTest::newRow("graph path not flat")
        << with([](Package& p) {
               p.manifest["textures"] = QJsonArray{QJsonObject{{"id", "tex_a"}, {"path", "../tex_a.graph.json"}}};
           })
        << "missing texture";
    QTest::newRow("hash mismatch")
        << with([&](Package& p) {
               auto a = asset(p);
               // Same name, different bytes.
               p.image = png(4, 4, Qt::green);
               a["path"] = sha(p.image).mid(7) + ".png";
               setAsset(p, a);
           })
        << "doesn't match its hash";
    QTest::newRow("mime mismatch")
        << with([&](Package& p) {
               auto a = asset(p);
               a["mime"] = "image/jpeg";
               setAsset(p, a);
           })
        << "isn't a image/jpeg";
    QTest::newRow("unknown asset kind")
        << with([&](Package& p) {
               auto a = asset(p);
               a["kind"] = "volume";
               setAsset(p, a);
           })
        << "volume assets";
    QTest::newRow("image labelled a model")
        << with([&](Package& p) {
               auto a = asset(p);
               a["kind"] = "model";
               a["mime"] = "model/gltf-binary";
               setAsset(p, a);
           })
        << "isn't a model/gltf-binary";
    QTest::newRow("missing asset")
        << with([&](Package& p) {
               auto a = asset(p);
               a["path"] = "nothere.png";
               setAsset(p, a);
           })
        << "missing asset";
    QTest::newRow("folder entry")
        << makeZip({{"mimetype", kMime, true}, {"textures/a.graph.json", "{}"}}) << "bad entry name";
    QTest::newRow("too big image")
        << with([&](Package& p) {
               // A PNG header claiming 20000x20000.
               QByteArray b = png(1, 1, Qt::red);
               b[16] = 0; b[17] = 0; b[18] = char(0x4E); b[19] = char(0x20);
               b[20] = 0; b[21] = 0; b[22] = char(0x4E); b[23] = char(0x20);
               // IHDR's CRC covers its type and data (bytes 12..28).
               const mz_ulong crc = mz_crc32(MZ_CRC32_INIT,
                   reinterpret_cast<const unsigned char*>(b.constData()) + 12, 17);
               for (int i = 0; i < 4; ++i)
                   b[29 + i] = char((crc >> (24 - 8 * i)) & 0xff);
               p.image = b;
               auto a = asset(p);
               a["id"] = sha(b);
               a["path"] = sha(b).mid(7) + ".png";
               setAsset(p, a);
           })
        << "larger than";
    QTest::newRow("not a zip") << QByteArray("PK\x03\x04garbage") << "damaged";
    QTest::newRow("not anything") << QByteArray("hello") << "damaged";
}

void TestPackage::refuses()
{
    QFETCH(QByteArray, bytes);
    QFETCH(QString, expect);
    auto r = tlab::readBytes(bytes);
    QVERIFY(!r.ok);
    QVERIFY2(r.error.contains(expect), qPrintable(r.error));
}

void TestPackage::electronImageObjectBecomesAsset()
{
    const QByteArray image = png(2, 2, Qt::blue);
    const QJsonObject electronImage{
        {"type", "inline"},
        {"src", "data:image/png;base64," + QString::fromLatin1(image.toBase64())}};
    const QJsonObject node{{"typeName", "image"},
                           {"id", "n1"},
                           {"properties", QJsonObject{{"image", electronImage}}}};
    const QJsonObject legacy{{"libraryVersion", "v2"}, {"nodes", QJsonArray{node}}};
    auto t = Project::loadTextureFromJson(legacy);
    auto prop = static_cast<ImageProp*>(t->nodes["n1"]->props["image"]);
    QCOMPARE(prop->assetId, sha(image)); // the bytes, as they were
    QCOMPARE(prop->value.size(), QSize(2, 2));
    QCOMPARE(AssetStore::instance().bytes(prop->assetId), image);
}

void TestPackage::dropsUnusedAutoAssetsKeepsProjectAssets()
{
    Package p;
    const QByteArray spare = png(3, 3, Qt::yellow);   // imported, unused: kept
    const QByteArray orphan = png(5, 5, Qt::magenta); // auto, unused: dropped
    auto assets = p.manifest["assets"].toArray();
    assets.append(QJsonObject{{"id", sha(spare)}, {"path", sha(spare).mid(7) + ".png"},
                              {"mime", "image/png"}, {"kind", "image"},
                              {"origin", "project"}, {"name", "spare.png"}});
    assets.append(QJsonObject{{"id", sha(orphan)}, {"path", sha(orphan).mid(7) + ".png"},
                              {"mime", "image/png"}, {"kind", "image"}, {"origin", "auto"}});
    p.manifest["assets"] = assets;
    p.extra << ZipEntry{sha(spare).mid(7).toLatin1() + ".png", spare, true}
            << ZipEntry{sha(orphan).mid(7).toLatin1() + ".png", orphan, true};

    auto r = tlab::readBytes(p.bytes());
    QVERIFY2(r.ok, qPrintable(r.error));
    auto t = load(r);

    auto names = unzip(write(t).bytes).keys();
    QVERIFY(names.contains(sha(p.image).mid(7) + ".png")); // used
    QVERIFY(names.contains(sha(spare).mid(7) + ".png"));   // project
    QVERIFY(!names.contains(sha(orphan).mid(7) + ".png")); // gone

    // Clearing the image: the asset was "auto", so it goes on the next save.
    static_cast<ImageProp*>(t->nodes["n1"]->props["image"])->setAsset(QString());
    names = unzip(write(t).bytes).keys();
    QVERIFY(!names.contains(sha(p.image).mid(7) + ".png"));
    QVERIFY(names.contains(sha(spare).mid(7) + ".png"));
}

void TestPackage::keepsWhatItDoesNotEdit()
{
    Package p;
    p.manifest["futureKey"] = QJsonObject{{"x", 1}};
    auto textures = p.manifest["textures"].toArray();
    auto entry = textures[0].toObject();
    entry["color"] = "#ff0000";
    textures[0] = entry;
    // A second texture, using its own image.
    const QByteArray other = png(6, 6, Qt::cyan);
    QJsonObject otherGraph{
        {"id", "tex_b"}, {"libraryVersion", "v2"},
        {"nodes", QJsonArray{QJsonObject{{"typeName", "image"}, {"id", "m1"},
                                         {"properties", QJsonObject{{"image", "asset:" + sha(other)}}}}}}};
    textures.append(QJsonObject{{"id", "tex_b"}, {"name", "B"}, {"path", "tex_b.graph.json"}});
    p.manifest["textures"] = textures;
    auto assets = p.manifest["assets"].toArray();
    auto first = assets[0].toObject();
    first["name"] = "scan.png";
    first["license"] = "CC0";
    assets[0] = first;
    assets.append(QJsonObject{{"id", sha(other)}, {"path", sha(other).mid(7) + ".png"},
                              {"mime", "image/png"}, {"kind", "image"}});
    p.manifest["assets"] = assets;
    p.extra << ZipEntry{"tex_b.graph.json", json(otherGraph)}
            << ZipEntry{sha(other).mid(7).toLatin1() + ".png", other, true};

    auto r = tlab::readBytes(p.bytes());
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.textures.size(), 2);
    auto t = load(r);
    auto out = unzip(write(t).bytes);

    const auto manifest = QJsonDocument::fromJson(out["manifest.json"].first).object();
    QCOMPARE(manifest["futureKey"].toObject()["x"].toInt(), 1);
    QCOMPARE(manifest["entryTexture"].toString(), QString("tex_a"));
    QCOMPARE(manifest["maxLibraryVersion"].toString(), QString("v3"));
    const auto outTextures = manifest["textures"].toArray();
    QCOMPARE(outTextures.size(), 2);
    QCOMPARE(outTextures[0].toObject()["color"].toString(), QString("#ff0000"));
    QCOMPARE(outTextures[1].toObject()["name"].toString(), QString("B"));
    // The other texture is a texture of the document now: written back with
    // its own library version and image.
    const auto b = QJsonDocument::fromJson(out["tex_b.graph.json"].first).object();
    QCOMPARE(b["id"].toString(), QString("tex_b"));
    QCOMPARE(b["name"].toString(), QString("B"));
    QCOMPARE(b["libraryVersion"].toString(), QString("v2"));
    QCOMPARE(b["nodes"].toArray()[0].toObject()["properties"].toObject()["image"].toString(),
             "asset:" + sha(other));
    QVERIFY(out.contains(sha(other).mid(7) + ".png"));
    // Asset metadata this version doesn't write itself.
    bool found = false;
    for (const auto& a : manifest["assets"].toArray()) {
        if (a.toObject()["id"].toString() == sha(p.image)) {
            QCOMPARE(a.toObject()["name"].toString(), QString("scan.png"));
            QCOMPARE(a.toObject()["license"].toString(), QString("CC0"));
            found = true;
        }
    }
    QVERIFY(found);
}

void TestPackage::copiesUnchangedAssetsRaw()
{
    // A package written by someone else, with the image DEFLATEd. Our writer
    // stores images, so a deflated entry in the output means it was copied.
    Package p;
    QList<ZipEntry> entries{{"mimetype", kMime, true},
                            {"manifest.json", json(p.manifest)},
                            {"tex_a.graph.json", json(p.graph)},
                            {sha(p.image).mid(7).toLatin1() + ".png", p.image, false}};
    QTemporaryDir dir;
    const QString path = dir.filePath("raw.tlab");
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(makeZip(entries));
    }
    auto r = tlab::readFile(path);
    QVERIFY2(r.ok, qPrintable(r.error));
    auto t = load(r);
    const QString assetName = sha(p.image).mid(7) + ".png";

    auto out = unzip(write(t).bytes);
    QVERIFY(!out[assetName].second); // copied raw, still deflated
    QCOMPARE(out[assetName].first, p.image);

    // The file changed on disk since: write from the store instead.
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::Append));
        f.write("x");
    }
    out = unzip(write(t).bytes);
    QVERIFY(out[assetName].second); // written fresh, stored
    QCOMPARE(out[assetName].first, p.image);
}

void TestPackage::legacyExportInlinesImages()
{
    Package p;
    auto t = load(tlab::readBytes(p.bytes()));
    const auto legacy = QJsonDocument::fromJson(Project::saveTexture(t)).object();
    const QString value =
        legacy["nodes"].toArray()[0].toObject()["properties"].toObject()["image"].toString();
    QVERIFY(value.startsWith("data:image/png;base64,"));
    QCOMPARE(QByteArray::fromBase64(value.mid(22).toLatin1()), p.image);
    QVERIFY(!legacy.contains("id"));
    // And it loads back to the same image.
    auto again = Project::loadTextureFromJson(legacy);
    QCOMPARE(static_cast<ImageProp*>(again->nodes["n1"]->props["image"])->assetId,
             sha(p.image));
}

void TestPackage::clipboardCarriesAssetBytes()
{
    Package p;
    auto t = load(tlab::readBytes(p.bytes()));
    Clipboard::copyItems(t, {"n1"}, {}, {});

    // As if pasted into another instance of the app.
    AssetStore::instance().clear();
    auto target = TextureProject::createEmpty();
    QList<TextureNodePtr> nodes;
    QList<ConnectionPtr> connections;
    QList<CommentPtr> comments;
    QList<FramePtr> frames;
    QVERIFY(Clipboard::pasteItems(target, {}, nodes, connections, comments, frames));
    QCOMPARE(nodes.size(), 1);
    auto image = static_cast<ImageProp*>(nodes[0]->props["image"]);
    QCOMPARE(image->assetId, sha(p.image));
    QCOMPARE(image->value.size(), QSize(4, 4));

    // A clipboard needing a feature this version doesn't know: refused.
    auto text = QGuiApplication::clipboard()->text();
    text.replace("\"requiredFeatures\":[]", "\"requiredFeatures\":[\"teleport\"]");
    QGuiApplication::clipboard()->setText(text);
    QVERIFY(!Clipboard::pasteItems(target, {}, nodes, connections, comments, frames));
}

// Spec A-3b: connections from a named output, channels as {node, port},
// @graphinput nodes, exposed variables and the interface cache, through a
// save and an open; and the features that makes the file require.
void TestPackage::outputsGraphInputsAndInterfaceRoundTrip()
{
    auto t = TextureProject::createEmpty();
    auto input = t->library->createNode(GraphInputNode::kTypeName);
    input->id = "in";
    input->pos = QVector2D(0, 0);
    input->props["name"]->setValue("mask");
    input->props["kind"]->setValue(int(GraphInputNode::Kind::Grayscale));
    auto split = t->library->createNode("blend");
    split->id = "split";
    split->outputs = {"output", "alt"};
    auto out = t->library->createNode("output");
    out->id = "out";
    out->props["name"]->setValue("height");
    for (const auto& n : QList<TextureNodePtr>{input, split, out})
        t->addNode(n);
    t->addConnection(input, split, split->inputs.value(0));
    t->addConnection(split, "alt", out, "image");
    t->textureChannels[TextureChannel::Height] = ChannelRef("out");
    t->textureChannels[TextureChannel::Normal] = ChannelRef("split", "alt");
    auto shown = TextureVariable::createFromProp(split->props["opacity"], "opacity", "Opacity");
    auto hidden = TextureVariable::createFromProp(split->props["opacity"], "inner", "Inner");
    QVERIFY(shown && hidden);
    hidden->exposed = false;
    t->variables << shown << hidden;

    QCOMPARE(tlab::graphFeatures(*t), QStringList({"multiOutput", "graphInputs"}));

    const auto written = write(t);
    QVERIFY2(written.ok, qPrintable(written.error));
    const auto files = unzip(written.bytes);
    const QJsonObject manifest = QJsonDocument::fromJson(files["manifest.json"].first).object();
    QCOMPARE(manifest["requiredFeatures"].toArray(), QJsonArray({"multiOutput", "graphInputs"}));
    const QString graphName = manifest["textures"].toArray()[0].toObject()["path"].toString();
    const QJsonObject graph = QJsonDocument::fromJson(files[graphName].first).object();

    // The interface: the graph input, the output (grayscale: it's the
    // height), the exposed variable only.
    const QJsonObject iface = graph["interface"].toObject();
    QCOMPARE(iface["inputs"].toArray(),
             QJsonArray({QJsonObject{{"id", "in"}, {"name", "mask"}, {"kind", "grayscale"}}}));
    QCOMPARE(iface["outputs"].toArray(),
             QJsonArray({QJsonObject{{"id", "out"}, {"name", "height"}, {"kind", "grayscale"}}}));
    const QJsonArray params = iface["parameters"].toArray();
    QCOMPARE(params.size(), 1);
    QCOMPARE(params[0].toObject()["id"].toString(), shown->id);
    QCOMPARE(params[0].toObject()["type"].toString(), QString("float"));

    // The node's kind by name, the connection's output, the channel's port.
    bool sawInput = false;
    for (const auto& n : graph["nodes"].toArray()) {
        const auto node = n.toObject();
        if (node["id"] == "in") {
            sawInput = true;
            QCOMPARE(node["typeName"].toString(), QString("@graphinput"));
            QCOMPARE(node["properties"].toObject()["kind"].toString(), QString("grayscale"));
        }
    }
    QVERIFY(sawInput);
    QStringList outputs;
    for (const auto& c : graph["connections"].toArray())
        outputs << c.toObject()["leftNodeOutput"].toString();
    outputs.sort();
    QCOMPARE(outputs, QStringList({"alt", "output"}));
    QCOMPARE(graph["editor"].toObject()["textureChannels"].toObject()["normal"].toObject(),
             (QJsonObject{{"node", "split"}, {"port", "alt"}}));

    // And back.
    auto again = load(tlab::readBytes(written.bytes));
    QVERIFY(again);
    QCOMPARE(again->textureChannels[TextureChannel::Normal], ChannelRef("split", "alt"));
    QCOMPARE(again->textureChannels[TextureChannel::Height], ChannelRef("out"));
    bool sawAlt = false;
    for (const auto& con : again->connections)
        sawAlt |= con->leftNode->id == "split" && con->leftNodeOutputName == "alt" &&
                  con->rightNode->id == "out";
    QVERIFY(sawAlt);
    auto* loadedInput = dynamic_cast<GraphInputNode*>(again->nodes["in"].data());
    QVERIFY(loadedInput);
    QCOMPARE(loadedInput->kind(), GraphInputNode::Kind::Grayscale);
    QCOMPARE(loadedInput->portName(), QString("mask"));
    QVERIFY(loadedInput->unknownProps.isEmpty());
    QCOMPARE(again->variables.size(), 2);
    QVERIFY(again->variables[0]->exposed);
    QVERIFY(!again->variables[1]->exposed);
    // A stale interface in the file loses to the graph.
    QVERIFY(!again->preserved.keys.contains("interface"));

    // A legacy .texture keeps the plain forms where nothing else is needed.
    const QJsonObject legacy = Project::saveTextureJson(t);
    for (const auto& c : legacy["connections"].toArray()) {
        const auto con = c.toObject();
        QCOMPARE(con.contains("leftNodeOutput"), con["leftNodeId"] == "split");
    }
    QCOMPARE(legacy["editor"].toObject()["textureChannels"].toObject()["height"].toString(),
             QString("out"));

    // A copy carries the features too, and pastes back the same.
    Clipboard::copyItems(t, {"in", "split", "out"}, {}, {});
    QVERIFY(QGuiApplication::clipboard()->text().contains("\"graphInputs\""));
    auto target = TextureProject::createEmpty();
    QList<TextureNodePtr> nodes;
    QList<ConnectionPtr> connections;
    QList<CommentPtr> comments;
    QList<FramePtr> frames;
    QVERIFY(Clipboard::pasteItems(target, {}, nodes, connections, comments, frames));
    QCOMPARE(nodes.size(), 3);
    QStringList pastedOutputs;
    for (const auto& con : connections)
        pastedOutputs << con->leftNodeOutputName;
    pastedOutputs.sort();
    QCOMPARE(pastedOutputs, QStringList({"alt", "output"}));
}

// Embedded models and HDR environments (spec §A10 phase 5): flat
// content-addressed entries, the features they need, scene references that
// keep them, and the checks a reader makes before trusting the bytes.
void TestPackage::modelsAndEnvironmentsRoundTrip()
{
    QFile glbFile(QStringLiteral(TEXTURELAB_FIXTURES_DIR "/models/two-quads.glb"));
    QVERIFY(glbFile.open(QIODevice::ReadOnly));
    const QByteArray glb = glbFile.readAll();
    // A 2 x 1 Radiance image, flat (not run-length) RGBE.
    const QByteArray hdr = QByteArray("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n") +
                           QByteArray("\x80\x80\x80\x81\x40\x40\x40\x81", 8);

    AssetStore& store = AssetStore::instance();
    QString error;
    const QString modelId = store.addModelBytes(glb, &error);
    QVERIFY2(!modelId.isEmpty(), qPrintable(error));
    QCOMPARE(store.info(modelId).kind, QStringLiteral("model"));
    QCOMPARE(store.info(modelId).triangleCount, 4);
    QVERIFY(store.model(modelId));
    QVERIFY(qAbs(store.model(modelId)->radius() - 2.0f) < 1e-4f); // fitted
    const QString envId = store.addEnvironmentBytes(hdr, &error);
    QVERIFY2(!envId.isEmpty(), qPrintable(error));
    QCOMPARE(store.info(envId).width, 2);
    QVERIFY(store.addModelBytes("glTF but not really", &error).isEmpty());
    QVERIFY(store.addEnvironmentBytes("#?RADIANCE\nno size", &error).isEmpty());

    auto doc = TextureDocument::wrap(TextureProject::createEmpty());
    doc->ensureScene();
    auto scene = doc->activeScene;
    PresentationScene data = *scene;
    data.implicit = false;
    data.objects[0].mesh = AssetStore::refForId(modelId);
    data.environment = AssetStore::refForId(envId);
    doc->setSceneData(scene, data);
    QVERIFY(doc->usedAssetIds().contains(modelId));
    QCOMPARE(doc->findAssetRefs(modelId).size(), 1);
    QCOMPARE(doc->findAssetRefs(modelId).first().kind, AssetRefSite::SceneMesh);
    // The floor snaps under the fitted model.
    QVERIFY(qAbs(scene->floorHeight() - (store.model(modelId)->boundsMin.y() - 0.005f)) < 1e-3f ||
            scene->floorHeight() < store.model(modelId)->boundsMin.y());

    auto written = tlab::write(*doc, QByteArray(), QStringLiteral("test"));
    QVERIFY2(written.ok, qPrintable(written.error));
    const auto files = unzip(written.bytes);
    const QString glbName = modelId.mid(7) + ".glb";
    const QString hdrName = envId.mid(7) + ".hdr";
    QVERIFY(files.contains(glbName) && files.contains(hdrName));
    QCOMPARE(files[glbName].first, glb); // byte for byte
    const auto manifest = QJsonDocument::fromJson(files["manifest.json"].first).object();
    const auto required = manifest["requiredFeatures"].toArray();
    QVERIFY(required.contains(QJsonValue("assetModels")));
    QVERIFY(required.contains(QJsonValue("hdrAssets")));
    for (const auto& a : manifest["assets"].toArray()) {
        const auto o = a.toObject();
        if (o["id"].toString() == modelId) {
            QCOMPARE(o["mime"].toString(), QStringLiteral("model/gltf-binary"));
            QCOMPARE(o["kind"].toString(), QStringLiteral("model"));
            QCOMPARE(o["triangles"].toInt(), 4);
            QVERIFY(!o.contains("width"));
        }
    }

    // Read back: the scene still uses both.
    auto r = tlab::readBytes(written.bytes);
    QVERIFY2(r.ok, qPrintable(r.error));
    auto loaded = Project::loadDocument(r);
    QCOMPARE(loaded->activeScene->objects[0].mesh, AssetStore::refForId(modelId));
    QCOMPARE(loaded->activeScene->environment, AssetStore::refForId(envId));

    // Deleting the model clears the scene back to the sphere; undo restores.
    QUndoStack stack;
    stack.push(new RemoveAssetsCommand(doc, {modelId}, "Delete Model"));
    QCOMPARE(scene->objects[0].mesh, SceneObject().mesh);
    stack.undo();
    QCOMPARE(scene->objects[0].mesh, AssetStore::refForId(modelId));

    // Unused and "auto": dropped on save, and the features with it.
    data = *scene;
    data.objects[0].mesh = SceneObject().mesh;
    data.environment = PresentationScene().environment;
    doc->setSceneData(scene, data);
    written = tlab::write(*doc, QByteArray(), QStringLiteral("test"));
    QVERIFY(!unzip(written.bytes).contains(glbName));
    const auto m2 = QJsonDocument::fromJson(unzip(written.bytes)["manifest.json"].first).object();
    QVERIFY(!m2["requiredFeatures"].toArray().contains(QJsonValue("assetModels")));

    // A reader checks the bytes against the declared kind.
    Package p;
    auto assets = p.manifest["assets"].toArray();
    assets.append(QJsonObject{{"id", sha(glb)}, {"path", sha(glb).mid(7) + ".glb"},
                              {"mime", "image/vnd.radiance"}, {"kind", "environment"},
                              {"origin", "project"}});
    p.manifest["assets"] = assets;
    p.extra << ZipEntry{sha(glb).mid(7).toLatin1() + ".glb", glb, false};
    QVERIFY(!tlab::readBytes(p.bytes()).ok);
}

QTEST_MAIN(TestPackage)
#include "tst_package.moc"
