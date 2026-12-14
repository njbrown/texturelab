#include "tlab.h"
#include "../graphinputnode.h"
#include "../textureinstancenode.h"

#include "libraries/libversion.h"
#include "libraries/libraryversionmigrator.h"
#include "meshdata.h"
#include "package/assetstore.h"
#include "package/zipguard.h"
#include "project.h"
#include "shadertexture.h"

#include <QFile>
#include <QHash>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

#include <miniz.h>

#include <memory>
#include <optional>

namespace tlab {

const char* const kScenesFeature = "presentationScenes";

QStringList knownFeatures()
{
    return {QLatin1String(kCustomShadersFeature),
            QLatin1String(kTextureInstancesFeature),
            QLatin1String(kMultiOutputFeature),
            QLatin1String(kGraphInputsFeature),
            QLatin1String(kShaderLibrariesFeature),
            QLatin1String(kAssetModelsFeature),
            QLatin1String(kHdrAssetsFeature)};
}

QStringList graphFeatures(const QList<TextureNodePtr>& nodes,
                          const QList<ConnectionPtr>& connections,
                          const QList<ChannelRef>& channels)
{
    bool shaders = false, instances = false, multiOutput = false, graphInputs = false;
    for (const auto& node : nodes) {
        if (!node)
            continue;
        if (node->isTextureInstance()) {
            // A graph texture used as a node needs only textureInstances; a
            // shader (or a texture this build can't find) customShaders too.
            instances = true;
            shaders |= !static_cast<const TextureInstanceNode*>(node.data())->refersToGraph();
        }
        graphInputs |= node->typeName == QLatin1String(GraphInputNode::kTypeName);
    }
    // Ports as a file names them: a node's only output is "output".
    QHash<QString, TextureNodePtr> byId;
    for (const auto& node : nodes)
        if (node)
            byId.insert(node->id, node);
    for (const auto& con : connections) {
        if (!con || !con->leftNode)
            continue;
        const QString port = con->leftNode->fileOutputName(con->leftNodeOutputName);
        multiOutput |= !port.isEmpty() && port != QLatin1String("output");
    }
    for (const auto& ref : channels) {
        const auto node = byId.value(ref.node);
        const QString port = node ? node->fileOutputName(ref.port) : ref.port;
        multiOutput |= port != QLatin1String("output");
    }
    QStringList features;
    if (shaders)
        features << QLatin1String(kCustomShadersFeature);
    if (instances)
        features << QLatin1String(kTextureInstancesFeature);
    if (multiOutput)
        features << QLatin1String(kMultiOutputFeature);
    if (graphInputs)
        features << QLatin1String(kGraphInputsFeature);
    return features;
}

QStringList graphFeatures(const TextureProject& texture)
{
    QStringList features = graphFeatures(texture.nodes.values(), texture.connections.values(),
                                         texture.textureChannels.values());
    // A shader with several outputs: an older app reads its shader.json as
    // invalid and would render nothing.
    if (texture.isShader() && texture.shader &&
        texture.shader->definition.outputs.size() > 1 &&
        !features.contains(QLatin1String(kMultiOutputFeature))) {
        features << QLatin1String(kMultiOutputFeature);
        QStringList ordered;
        for (const auto& f : knownFeatures())
            if (features.contains(f))
                ordered << f;
        features = ordered;
    }
    return features;
}

FileKind sniff(const QByteArray& head)
{
    if (head.startsWith("PK\x03\x04"))
        return FileKind::Package;
    int i = head.startsWith("\xEF\xBB\xBF") ? 3 : 0;
    while (i < head.size() && QChar::isSpace(uchar(head[i])))
        ++i;
    return i < head.size() && head[i] == '{' ? FileKind::LegacyJson
                                             : FileKind::Unknown;
}

bool isValidTextureId(const QString& id)
{
    static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9_-]{1,64}$"));
    return valid.match(id).hasMatch();
}

QString newTextureId()
{
    return QStringLiteral("tex_") +
           QUuid::createUuid().toString(QUuid::Id128).left(8).toLower();
}

void collectAssetRefs(const QJsonValue& value, QSet<QString>& ids)
{
    if (value.isString()) {
        const QString id = AssetStore::idFromRef(value.toString());
        if (!id.isEmpty())
            ids.insert(id);
    }
    else if (value.isArray()) {
        for (const auto& item : value.toArray())
            collectAssetRefs(item, ids);
    }
    else if (value.isObject()) {
        const auto obj = value.toObject();
        for (auto it = obj.begin(); it != obj.end(); ++it)
            collectAssetRefs(it.value(), ids);
    }
}

QJsonValue inlineAssets(const QJsonValue& value)
{
    if (value.isString()) {
        const QString id = AssetStore::idFromRef(value.toString());
        if (id.isEmpty())
            return value;
        return AssetStore::instance().dataUri(id); // "" when missing
    }
    if (value.isArray()) {
        QJsonArray out;
        for (const auto& item : value.toArray())
            out.append(inlineAssets(item));
        return out;
    }
    if (value.isObject()) {
        QJsonObject out;
        const auto obj = value.toObject();
        for (auto it = obj.begin(); it != obj.end(); ++it)
            out.insert(it.key(), inlineAssets(it.value()));
        return out;
    }
    return value;
}

// --- reading -----------------------------------------------------------------

namespace {

ReadResult fail(const QString& error)
{
    ReadResult r;
    r.error = error;
    return r;
}

const QString kDamaged =
    QStringLiteral("This file is damaged or isn't a TextureLab file, so it "
                   "can't be opened.");

QString damaged(const QString& detail)
{
    return kDamaged + QStringLiteral("\n\n(") + detail + QStringLiteral(")");
}

QString newer(const QString& detail)
{
    return QStringLiteral("This file needs a newer version of TextureLab (%1).\n\n"
                          "Update TextureLab to open it.")
        .arg(detail);
}

bool isFlatName(const QString& name)
{
    return zipguard::isSafeEntryName(name.toStdString());
}

QByteArray toBytes(const std::vector<uint8_t>& data)
{
    return QByteArray(reinterpret_cast<const char*>(data.data()), qsizetype(data.size()));
}

ReadResult readLegacy(const QByteArray& bytes)
{
    QJsonParseError parseError;
    auto doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return fail(damaged(parseError.errorString()));
    ReadResult r;
    r.ok = true;
    r.graph = doc.object();
    r.textures.append({QString(), QString(), r.graph, QJsonObject()});
    return r;
}

ReadResult readPackage(const QByteArray& bytes)
{
    std::vector<zipguard::Entry> entries;
    const auto verdict = zipguard::readAll(
        reinterpret_cast<const uint8_t*>(bytes.constData()), size_t(bytes.size()),
        entries);
    if (verdict != zipguard::Verdict::Ok)
        return fail(damaged(QString::fromLatin1(zipguard::toString(verdict))));

    // mimetype first and STORED, so `file` and the like can identify it
    // without inflating anything.
    if (entries.empty() || entries[0].name != "mimetype" || !entries[0].stored ||
        toBytes(entries[0].data) != QByteArray(kMimeType))
        return fail(damaged(QStringLiteral("not a TextureLab project package")));

    QHash<QString, const zipguard::Entry*> byName;
    for (const auto& e : entries)
        byName.insert(QString::fromStdString(e.name), &e);

    auto entryBytes = [&](const QString& name) -> std::optional<QByteArray> {
        if (!isFlatName(name) || !byName.contains(name))
            return std::nullopt;
        return toBytes(byName.value(name)->data);
    };

    // manifest.json
    const auto manifestBytes = entryBytes(QStringLiteral("manifest.json"));
    if (!manifestBytes)
        return fail(damaged(QStringLiteral("no manifest")));
    QJsonParseError parseError;
    const auto manifestDoc = QJsonDocument::fromJson(*manifestBytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !manifestDoc.isObject())
        return fail(damaged(QStringLiteral("unreadable manifest")));
    QJsonObject manifest = manifestDoc.object();

    if (manifest.value("format").toString() != QLatin1String(kFormatName))
        return fail(damaged(QStringLiteral("unknown format")));
    const int formatVersion = manifest.value("formatVersion").toInt(0);
    if (formatVersion < 1)
        return fail(damaged(QStringLiteral("no format version")));
    if (formatVersion > kFormatVersion)
        return fail(newer(QStringLiteral("format version %1").arg(formatVersion)));

    // The feature gate (spec §A4.1): never partially load a file that uses
    // something this version doesn't know.
    QStringList unknownFeatures;
    const QStringList known = knownFeatures();
    for (const auto& f : manifest.value("requiredFeatures").toArray()) {
        const QString name = f.toString();
        if (!known.contains(name))
            unknownFeatures << (name.isEmpty() ? QStringLiteral("?") : name);
    }
    if (!unknownFeatures.isEmpty())
        return fail(newer(QStringLiteral("features: ") + unknownFeatures.join(", ")));

    const QString maxLib = manifest.value("maxLibraryVersion").toString();
    if (!maxLib.isEmpty() && !isKnownLibVersionString(maxLib))
        return fail(newer(QStringLiteral("node library %1").arg(maxLib)));

    ReadResult r;
    PackageState& pkg = r.package;
    pkg.fromPackage = true;

    // Textures, each parsed into the loader's JSON shape.
    const QJsonArray textures = manifest.value("textures").toArray();
    if (textures.isEmpty())
        return fail(damaged(QStringLiteral("no textures")));
    QSet<QString> textureIds;
    for (const auto& item : textures) {
        QJsonObject entry = item.toObject();
        const QString id = entry.value("id").toString();
        const QString path = entry.value("path").toString();
        if (!isValidTextureId(id) || textureIds.contains(id))
            return fail(damaged(QStringLiteral("bad texture id")));
        textureIds.insert(id);

        if (entry.value("kind").toString() == QLatin1String("shader")) {
            // Shader texture: shader.json (the interface) and the code, both
            // required (§B3.2).
            const QString codePath = entry.value("code").toString();
            const auto defBytes = entryBytes(path);
            const auto codeBytes = entryBytes(codePath);
            if (!defBytes || !codeBytes)
                return fail(damaged(QStringLiteral("missing shader %1").arg(path)));
            const auto defDoc = QJsonDocument::fromJson(*defBytes, &parseError);
            if (parseError.error != QJsonParseError::NoError || !defDoc.isObject())
                return fail(damaged(QStringLiteral("unreadable shader %1").arg(path)));
            ReadResult::Texture t;
            t.id = id;
            t.name = entry.value("name").toString();
            t.isShader = true;
            t.shaderDefinition = defDoc.object();
            t.shaderCode = QString::fromUtf8(*codeBytes);
            entry.remove("id");
            entry.remove("name");
            entry.remove("path");
            entry.remove("kind");
            entry.remove("code");
            t.entry = entry;
            r.textures.append(t);
            continue;
        }
        const QString kind = entry.value("kind").toString();
        if (!kind.isEmpty() && kind != QLatin1String("graph"))
            return fail(newer(QStringLiteral("%1 textures").arg(kind)));

        const auto graphBytes = entryBytes(path);
        if (!graphBytes)
            return fail(damaged(QStringLiteral("missing texture %1").arg(path)));
        const auto graphDoc = QJsonDocument::fromJson(*graphBytes, &parseError);
        if (parseError.error != QJsonParseError::NoError || !graphDoc.isObject())
            return fail(damaged(QStringLiteral("unreadable texture %1").arg(path)));

        ReadResult::Texture t;
        t.id = id;
        t.graph = graphDoc.object();
        t.name = entry.value("name").toString(t.graph.value("name").toString());

        // The graph's own id/name are the manifest's; keep them out of the
        // loader's unknown keys.
        t.graph.remove("id");
        t.graph.remove("name");

        // Every node has the one output "output" until multi-output (§A7.2,
        // behind a required feature), so the default says nothing. Dropping
        // it keeps connections the loader holds verbatim (to unknown nodes)
        // the same as the rest.
        if (t.graph.contains("connections")) {
            QJsonArray connections;
            for (const auto& c : t.graph.value("connections").toArray()) {
                QJsonObject con = c.toObject();
                if (con.value("leftNodeOutput").toString() == QLatin1String("output"))
                    con.remove("leftNodeOutput");
                connections.append(con);
            }
            t.graph.insert("connections", connections);
        }

        // Export settings live in the manifest (spec §A4); the loader reads
        // them from the graph JSON.
        if (manifest.value("export").isObject())
            t.graph.insert("export", manifest.value("export"));

        entry.remove("id");
        entry.remove("name");
        entry.remove("path");
        entry.remove("kind");
        t.entry = entry;
        r.textures.append(t);
    }
    r.entryTextureId = manifest.value("entryTexture").toString();
    r.entryIndex = -1;
    for (int i = 0; i < r.textures.size(); ++i)
        if (r.textures[i].id == r.entryTextureId)
            r.entryIndex = i;
    if (r.entryIndex < 0) {
        if (manifest.contains("entryTexture"))
            return fail(damaged(QStringLiteral("the entry texture is missing")));
        r.entryIndex = 0;
        r.entryTextureId = r.textures[0].id;
    }
    if (r.textures[r.entryIndex].isShader) {
        // The entry is what opens; it has to be a graph.
        r.entryIndex = -1;
        for (int i = 0; i < r.textures.size() && r.entryIndex < 0; ++i)
            if (!r.textures[i].isShader)
                r.entryIndex = i;
        if (r.entryIndex < 0)
            return fail(damaged(QStringLiteral("no graph textures")));
        r.entryTextureId = r.textures[r.entryIndex].id;
    }
    r.graph = r.textures[r.entryIndex].graph;
    r.name = r.textures[r.entryIndex].name;

    // Assets: verified, then into the store.
    for (const auto& item : manifest.value("assets").toArray()) {
        const QJsonObject entry = item.toObject();
        const QString id = entry.value("id").toString();
        const QString path = entry.value("path").toString();
        const QString kind = entry.value("kind").toString();
        if (kind != QLatin1String("image") && kind != QLatin1String("model") &&
            kind != QLatin1String("environment"))
            return fail(newer(QStringLiteral("%1 assets").arg(kind)));
        const auto data = entryBytes(path);
        if (!data)
            return fail(damaged(QStringLiteral("missing asset %1").arg(path)));
        if (AssetStore::idForBytes(*data) != id)
            return fail(damaged(QStringLiteral("asset %1 doesn't match its hash").arg(path)));
        const QString mime = entry.value("mime").toString();
        QString error;
        QString added;
        if (kind == QLatin1String("model")) {
            if (mime != QLatin1String("model/gltf-binary") || !meshdata::looksLikeGlb(*data))
                return fail(damaged(QStringLiteral("asset %1 isn't a %2").arg(path, mime)));
            added = AssetStore::instance().addModelBytes(*data, &error);
        }
        else if (kind == QLatin1String("environment")) {
            if (mime != QLatin1String("image/vnd.radiance") ||
                !AssetStore::radianceSize(*data).isValid())
                return fail(damaged(QStringLiteral("asset %1 isn't a %2").arg(path, mime)));
            added = AssetStore::instance().addEnvironmentBytes(*data, &error);
        }
        else {
            if (AssetStore::sniffImageMime(*data) != mime)
                return fail(damaged(QStringLiteral("asset %1 isn't a %2").arg(path, mime)));
            added = AssetStore::instance().addImageBytes(*data, &error);
        }
        if (added != id)
            return fail(damaged(QStringLiteral("asset %1: %2").arg(path, error)));
        pkg.assetEntries.insert(id, entry);
        pkg.sourceAssetNames.insert(id, path);
    }

    // Shared shader libraries (§B3.4). Shaders compile against them, so a
    // missing or misnamed one fails the file like a missing shader would.
    QSet<QString> libraryNames;
    for (const auto& item : manifest.value("shaderLibraries").toArray()) {
        const QJsonObject entry = item.toObject();
        ShaderLibrary lib;
        lib.name = entry.value("name").toString();
        const QString path = entry.value("path").toString();
        if (!isValidLibraryName(lib.name) || libraryNames.contains(lib.name) ||
            path != lib.name + QStringLiteral(".lib.glsl"))
            return fail(damaged(QStringLiteral("bad shader library %1").arg(lib.name)));
        const auto bytes = entryBytes(path);
        if (!bytes)
            return fail(damaged(QStringLiteral("missing shader library %1").arg(path)));
        lib.code = QString::fromUtf8(*bytes);
        for (const auto& inc : entry.value("includes").toArray())
            if (inc.isString())
                lib.includes.append(inc.toString());
        libraryNames.insert(lib.name);
        r.shaderLibraries.append(lib);
    }

    // Presentation scenes (spec §C3). Optional: one that can't be read is
    // left out rather than failing the file, since scenes never change what
    // the textures render.
    QSet<QString> sceneIds;
    for (const auto& item : manifest.value("scenes").toArray()) {
        QJsonObject entry = item.toObject();
        const QString id = entry.value("id").toString();
        if (!isValidTextureId(id) || sceneIds.contains(id))
            continue;
        const auto bytes = entryBytes(entry.value("path").toString());
        if (!bytes)
            continue;
        const auto sceneDoc = QJsonDocument::fromJson(*bytes, &parseError);
        if (parseError.error != QJsonParseError::NoError || !sceneDoc.isObject())
            continue;
        auto scene = ScenePtr::create(PresentationScene::fromJson(sceneDoc.object()));
        scene->id = id;
        scene->name = entry.value("name").toString(scene->name);
        // Its saved render, the gallery cover: only under its own flat
        // name, and only a PNG. A bad one is dropped, not the scene.
        const QString render = entry.value("render").toString();
        if (render == id + QStringLiteral(".render.png"))
            if (const auto png = entryBytes(render);
                png && AssetStore::sniffImageMime(*png) == QLatin1String("image/png"))
                r.sceneCovers.insert(id, *png);
        entry.remove("id");
        entry.remove("name");
        entry.remove("path");
        entry.remove("render");
        scene->manifestEntry = entry;
        sceneIds.insert(id);
        r.scenes.append(scene);
    }
    r.activeSceneId = manifest.value("activeScene").toString();

    if (const auto thumb = entryBytes(QStringLiteral("thumbnail.png"));
        thumb && AssetStore::sniffImageMime(*thumb) == QLatin1String("image/png"))
        pkg.thumbnail = *thumb;

    static const QSet<QString> written = {
        "format", "formatVersion", "appVersion", "maxLibraryVersion",
        "requiredFeatures", "entryTexture", "textures", "assets", "export",
        "scenes", "activeScene", "shaderLibraries"};
    for (auto it = manifest.begin(); it != manifest.end(); ++it)
        if (!written.contains(it.key()))
            pkg.manifestExtra.insert(it.key(), it.value());

    r.ok = true;
    return r;
}

} // namespace

ReadResult readBytes(const QByteArray& bytes)
{
    switch (sniff(bytes.left(64))) {
    case FileKind::Package:
        return readPackage(bytes);
    case FileKind::LegacyJson:
        return readLegacy(bytes);
    case FileKind::Unknown:
        break;
    }
    return fail(kDamaged);
}

ReadResult readFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("The file can't be read: %1").arg(file.errorString()));
    ReadResult r = readBytes(file.readAll());
    if (r.ok && r.package.fromPackage) {
        const QFileInfo info(path);
        r.package.sourcePath = info.absoluteFilePath();
        r.package.sourceSize = info.size();
        r.package.sourceModified = info.lastModified();
    }
    return r;
}

// --- writing -----------------------------------------------------------------

namespace {

// The source package, mapped, while it's still the file the assets came from.
struct RawSource {
    QFile file;
    uchar* map = nullptr;
    mz_zip_archive zip = {};
    bool open = false;

    explicit RawSource(const PackageState& pkg)
    {
        if (pkg.sourcePath.isEmpty() || pkg.sourceAssetNames.isEmpty())
            return;
        const QFileInfo info(pkg.sourcePath);
        if (!info.exists() || info.size() != pkg.sourceSize ||
            info.lastModified() != pkg.sourceModified)
            return; // moved, replaced or edited since: use the store's bytes
        file.setFileName(pkg.sourcePath);
        if (!file.open(QIODevice::ReadOnly))
            return;
        map = file.map(0, file.size());
        if (!map)
            return;
        open = mz_zip_reader_init_mem(&zip, map, size_t(file.size()), 0);
    }
    ~RawSource()
    {
        if (open)
            mz_zip_reader_end(&zip);
        if (map)
            file.unmap(map);
    }
};

LibVersion maxVersion(LibVersion a, LibVersion b)
{
    return int(a) >= int(b) ? a : b;
}

// One texture's graph entry (§A5): today's .texture schema minus the
// file-level keys.
QByteArray graphJson(const TextureProjectPtr& texture, QJsonValue* exportSettings)
{
    QJsonObject graph = Project::saveTextureJson(texture);
    const QJsonValue settings = graph.take("export");
    if (exportSettings)
        *exportSettings = settings;
    graph.insert("id", texture->textureId);
    graph.insert("name", texture->name);
    graph.insert("interface", Project::textureInterface(*texture));

    // Connections name the output they leave from; every node has one,
    // "output", until multi-output (§A7.2).
    QJsonArray connections;
    for (const auto& item : graph.value("connections").toArray()) {
        QJsonObject con = item.toObject();
        if (!con.contains("leftNodeOutput"))
            con.insert("leftNodeOutput", QStringLiteral("output"));
        connections.append(con);
    }
    graph.insert("connections", connections);

    // Channels as {node, port}.
    QJsonObject editor = graph.value("editor").toObject();
    QJsonObject channels;
    const QJsonObject legacyChannels = editor.value("textureChannels").toObject();
    for (auto it = legacyChannels.begin(); it != legacyChannels.end(); ++it) {
        if (it.value().isString())
            channels.insert(it.key(), QJsonObject{{"node", it.value().toString()},
                                                  {"port", QStringLiteral("output")}});
        else
            channels.insert(it.key(), it.value());
    }
    editor.insert("textureChannels", channels);
    graph.insert("editor", editor);
    return QJsonDocument(graph).toJson(QJsonDocument::Indented);
}

} // namespace

WriteResult write(TextureDocument& document, const QByteArray& thumbnailPng,
                  const QString& appVersion)
{
    WriteResult result;
    PackageState& pkg = document.package;
    if (document.textures.isEmpty()) {
        result.error = QStringLiteral("the document has no textures");
        return result;
    }
    document.ensureTextureIds();

    // Graphs, and which assets go in: everything any texture refers to, plus
    // the ones the user imported into the project (origin "project").
    QSet<QString> used;
    LibVersion maxLib = libVersionFromString(document.textures.first()->libraryVersion);
    QList<QPair<QString, QByteArray>> graphs; // entry name -> bytes
    QJsonArray textures;
    QSet<QString> features;
    for (const auto& texture : document.textures) {
        if (texture->isShader() && texture->shader) {
            features.insert(QLatin1String(kCustomShadersFeature));
            features.insert(QLatin1String(kTextureInstancesFeature));
            const ShaderTextureData& data = *texture->shader;
            const QJsonObject def = data.invalidDefinitionJson.isEmpty()
                                        ? data.definition.toJson()
                                        : data.invalidDefinitionJson;
            collectAssetRefs(def, used);
            const QString defName = texture->textureId + QStringLiteral(".shader.json");
            const QString codeName = texture->textureId + QStringLiteral(".shader.glsl");
            graphs.append({defName, QJsonDocument(def).toJson(QJsonDocument::Indented)});
            graphs.append({codeName, data.code.toUtf8()});
            for (const auto& f : graphFeatures(*texture))
                features.insert(f);

            QJsonObject entry = texture->packageEntry;
            entry.insert("id", texture->textureId);
            entry.insert("name", texture->name);
            entry.insert("kind", QStringLiteral("shader"));
            entry.insert("path", defName);
            entry.insert("code", codeName);
            textures.append(entry);
            continue;
        }
        for (const auto& f : graphFeatures(*texture))
            features.insert(f);

        // Export settings are the document's; the texture's copy is ignored.
        texture->exportFilePattern = document.exportFilePattern;
        texture->exportDestination = document.exportDestination;
        const QByteArray bytes = graphJson(texture, nullptr);
        collectAssetRefs(QJsonDocument::fromJson(bytes).object(), used);
        maxLib = maxVersion(maxLib, libVersionFromString(texture->libraryVersion));
        const QString name = texture->textureId + QStringLiteral(".graph.json");
        graphs.append({name, bytes});

        QJsonObject entry = texture->packageEntry;
        entry.insert("id", texture->textureId);
        entry.insert("name", texture->name);
        entry.insert("path", name);
        textures.append(entry);
    }
    for (auto it = pkg.assetEntries.begin(); it != pkg.assetEntries.end(); ++it)
        if (it.value().value("origin").toString() == QLatin1String("project"))
            used.insert(it.key());
    // Scenes refer to models and environments.
    for (const auto& scene : document.savedScenes())
        collectAssetRefs(scene->toJson(), used);

    // Shared shader libraries (§B3.4): `<name>.lib.glsl`, listed in the
    // manifest with what each includes.
    QJsonArray libraryEntries;
    for (const auto& lib : document.shaderLibraries) {
        const QString name = lib.name + QStringLiteral(".lib.glsl");
        graphs.append({name, lib.code.toUtf8()});
        libraryEntries.append(QJsonObject{{"name", lib.name},
                                          {"path", name},
                                          {"includes", QJsonArray::fromStringList(lib.includes)}});
    }
    if (!libraryEntries.isEmpty())
        features.insert(QLatin1String(kShaderLibrariesFeature));

    QStringList assetIds(used.begin(), used.end());
    assetIds.sort(); // stable manifest order

    // Manifest.
    QJsonObject manifest = pkg.manifestExtra;
    manifest.insert("format", QLatin1String(kFormatName));
    manifest.insert("formatVersion", kFormatVersion);
    manifest.insert("appVersion", appVersion);
    manifest.insert("maxLibraryVersion", libVersionToString(maxLib));
    // Older readers must refuse a file using what they don't know (§A4.1):
    // they'd drop shader and graph input nodes, or connect every output's
    // connections to the first.
    QJsonArray required;
    for (const auto& f : knownFeatures())
        if (features.contains(f))
            required.append(f);
    manifest.insert("requiredFeatures", required);
    manifest.insert("entryTexture", document.entryTexture()->textureId);
    manifest.insert("textures", textures);
    if (libraryEntries.isEmpty())
        manifest.remove("shaderLibraries");
    else
        manifest.insert("shaderLibraries", libraryEntries);
    QJsonObject exportSettings{{"filePattern", document.exportFilePattern},
                               {"destination", document.exportDestination}};

    AssetStore& store = AssetStore::instance();
    QJsonArray assets;
    for (const auto& id : assetIds) {
        if (!store.contains(id)) {
            result.missingAssets << id;
            continue;
        }
        const auto info = store.info(id);
        const QString name = id.mid(7) + QLatin1Char('.') +
                             AssetStore::extensionForMime(info.mime);
        QJsonObject a = pkg.assetEntries.value(id);
        a.insert("id", id);
        a.insert("path", name);
        a.insert("mime", info.mime);
        a.insert("kind", info.kind);
        a.insert("size", double(info.size));
        if (info.kind == QLatin1String("model")) {
            a.remove("width");
            a.remove("height");
            a.remove("bitDepth");
            a.insert("vertices", info.vertexCount);
            a.insert("triangles", info.triangleCount);
            features.insert(QLatin1String(kAssetModelsFeature));
        }
        else {
            a.insert("width", info.width);
            a.insert("height", info.height);
            a.insert("bitDepth", info.bitDepth);
        }
        if (info.kind == QLatin1String("environment"))
            features.insert(QLatin1String(kHdrAssetsFeature));
        if (!a.contains("origin"))
            a.insert("origin", QStringLiteral("auto"));
        assets.append(a);
        result.assetNames.insert(id, name);
    }
    manifest.insert("assets", assets);
    // Asset kinds add features too.
    required = QJsonArray();
    for (const auto& f : knownFeatures())
        if (features.contains(f))
            required.append(f);
    manifest.insert("requiredFeatures", required);
    manifest.insert("export", exportSettings);

    // Presentation scenes: an optional feature (§A4.1), so a reader that
    // doesn't know them still opens the file.
    QList<QPair<QString, QByteArray>> sceneFiles;
    QJsonArray sceneEntries;
    for (const auto& scene : document.savedScenes()) {
        const QString name = scene->id + QStringLiteral(".scene.json");
        QJsonObject json = scene->toJson();
        json.remove("name"); // the manifest's
        sceneFiles.append({name, QJsonDocument(json).toJson(QJsonDocument::Indented)});
        QJsonObject entry = scene->manifestEntry;
        entry.insert("id", scene->id);
        entry.insert("name", scene->name);
        entry.insert("path", name);
        entry.remove("render");
        if (const QByteArray cover = document.sceneCovers.value(scene->id); !cover.isEmpty()) {
            const QString renderName = scene->id + QStringLiteral(".render.png");
            entry.insert("render", renderName);
            sceneFiles.append({renderName, cover});
        }
        sceneEntries.append(entry);
    }
    QJsonArray optional;
    for (const auto& f : manifest.value("optionalFeatures").toArray())
        if (f.toString() != QLatin1String(kScenesFeature))
            optional.append(f);
    if (!sceneEntries.isEmpty()) {
        optional.append(QLatin1String(kScenesFeature));
        manifest.insert("scenes", sceneEntries);
        if (document.activeScene && !document.activeScene->implicit)
            manifest.insert("activeScene", document.activeScene->id);
    }
    if (optional.isEmpty())
        manifest.remove("optionalFeatures");
    else
        manifest.insert("optionalFeatures", optional);

    const QByteArray manifestBytes = QJsonDocument(manifest).toJson(QJsonDocument::Indented);

    // The zip.
    mz_zip_archive zip = {};
    if (!mz_zip_writer_init_heap(&zip, 0, size_t(1) << 20)) {
        result.error = QStringLiteral("out of memory");
        return result;
    }
    bool ok = true;
    auto add = [&](const QString& name, const QByteArray& data, bool compress) {
        ok = ok && mz_zip_writer_add_mem(&zip, name.toLatin1().constData(),
                                         data.constData(), size_t(data.size()),
                                         compress ? MZ_DEFAULT_LEVEL : MZ_NO_COMPRESSION);
    };
    add(QStringLiteral("mimetype"), QByteArray(kMimeType), false);
    add(QStringLiteral("manifest.json"), manifestBytes, true);
    for (const auto& [name, bytes] : graphs)
        add(name, bytes, true);
    for (const auto& [name, bytes] : sceneFiles)
        add(name, bytes, !name.endsWith(QLatin1String(".png"))); // PNGs are compressed
    result.thumbnail = thumbnailPng.isEmpty() ? pkg.thumbnail : thumbnailPng;
    if (!result.thumbnail.isEmpty())
        add(QStringLiteral("thumbnail.png"), result.thumbnail, false);

    RawSource source(pkg);
    for (auto it = result.assetNames.begin(); ok && it != result.assetNames.end(); ++it) {
        // Unchanged since it was read: copy the entry as it is.
        if (source.open && pkg.sourceAssetNames.value(it.key()) == it.value()) {
            const int index = mz_zip_reader_locate_file(
                &source.zip, it.value().toLatin1().constData(), nullptr, 0);
            if (index >= 0 &&
                mz_zip_writer_add_from_zip_reader(&zip, &source.zip, mz_uint(index)))
                continue;
        }
        // Images are already compressed.
        add(it.value(), store.bytes(it.key()), false);
    }

    void* buffer = nullptr;
    size_t size = 0;
    ok = ok && mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size);
    if (ok)
        result.bytes = QByteArray(static_cast<const char*>(buffer), qsizetype(size));
    else
        result.error = QString::fromLatin1(
            mz_zip_get_error_string(mz_zip_get_last_error(&zip)));
    if (buffer)
        mz_free(buffer);
    mz_zip_writer_end(&zip);
    result.ok = ok;
    return result;
}

void markSaved(PackageState& package, const QString& path, const WriteResult& result)
{
    const QFileInfo info(path);
    package.fromPackage = true;
    package.sourcePath = info.absoluteFilePath();
    package.sourceSize = info.size();
    package.sourceModified = info.lastModified();
    package.sourceAssetNames = result.assetNames;
    package.thumbnail = result.thumbnail;
    // What the file now records about each asset.
    QMap<QString, QJsonObject> kept;
    for (auto it = result.assetNames.begin(); it != result.assetNames.end(); ++it) {
        QJsonObject a = package.assetEntries.value(it.key());
        if (!a.contains("origin"))
            a.insert("origin", QStringLiteral("auto"));
        kept.insert(it.key(), a);
    }
    package.assetEntries = kept;
}

QList<int> outdatedTextures(const ReadResult& read)
{
    QList<int> outdated;
    for (int i = 0; i < read.textures.size(); ++i)
        if (!read.textures[i].isShader &&
            LibraryVersionMigrator(read.textures[i].graph).needsMigration())
            outdated << i;
    return outdated;
}

} // namespace tlab
