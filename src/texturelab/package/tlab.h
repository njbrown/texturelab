#pragma once

// The .tlab project package (spec Part A): a flat zip holding a manifest,
// texture graphs and content-addressed assets.
//
// Reading hands back each texture's graph JSON, in the shape
// Project::loadTextureFromJson takes, plus the PackageState that lets the
// save write back everything this version doesn't edit. The caller decides
// about library upgrades in between, exactly as for a legacy .texture, then
// builds the document with Project::loadDocument.

#include "document.h"
#include "models.h"
#include "package/packagestate.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace tlab {

inline const char kMimeType[] = "application/vnd.texturelab.project+zip";
inline const char kFormatName[] = "texturelab.project";
constexpr int kFormatVersion = 1;

// Format features this version can read (spec §A4.1): shader textures and
// the @texture node that uses them, connections from an output other than
// "output", and @graphinput nodes.
QStringList knownFeatures();
inline const char kCustomShadersFeature[] = "customShaders";
inline const char kTextureInstancesFeature[] = "textureInstances";
inline const char kMultiOutputFeature[] = "multiOutput";
inline const char kGraphInputsFeature[] = "graphInputs";
// Shared shader libraries (§B3.4): an older app would drop them on save.
inline const char kShaderLibrariesFeature[] = "shaderLibraries";
// Embedded models and HDR environments (§A4.1): an older reader would refuse
// the asset kinds, or drop them on save.
inline const char kAssetModelsFeature[] = "assetModels";
inline const char kHdrAssetsFeature[] = "hdrAssets";

// The features a graph texture uses, in knownFeatures() order. A file (or
// a clipboard copy) lists every feature of what it holds.
QStringList graphFeatures(const TextureProject& texture);
// The same for a set of nodes and the connections between them.
QStringList graphFeatures(const QList<TextureNodePtr>& nodes,
                          const QList<ConnectionPtr>& connections,
                          const QList<ChannelRef>& channels = {});

enum class FileKind { Unknown, Package, LegacyJson };

// PK\x03\x04 is a package; "{" after an optional BOM and whitespace is a
// legacy .texture (spec §A3 "Format detection").
FileKind sniff(const QByteArray& head);

// [A-Za-z0-9_-]+: a texture id can be used in an entry name (§A3).
bool isValidTextureId(const QString& id);

struct ReadResult {
    bool ok = false;
    // For the user: why the file can't be opened.
    QString error;

    struct Texture {
        QString id;   // "" for a legacy file
        QString name; // "" for a legacy file
        // As JSON for Project::loadTextureFromJson, carrying the manifest's
        // export settings like a legacy file does.
        QJsonObject graph;
        // Manifest entry keys other than id/name/path (and kind/code for a
        // shader).
        QJsonObject entry;
        // A shader texture (manifest kind "shader", spec §B3.2): its
        // shader.json and code. `graph` is empty then.
        bool isShader = false;
        QJsonObject shaderDefinition;
        QString shaderCode;
    };
    // In manifest order. A legacy file gives one.
    QList<Texture> textures;
    QString entryTextureId;
    int entryIndex = 0;

    // Presentation scenes (an optional feature: a file may have none), in
    // manifest order, and the one the 3D view showed.
    QList<ScenePtr> scenes;
    QString activeSceneId;
    // Their saved renders (<sceneId>.render.png), by scene id.
    QHash<QString, QByteArray> sceneCovers;

    // Shared shader libraries (§B3.4), in manifest order.
    QList<ShaderLibrary> shaderLibraries;

    // The entry texture, for callers that only need one (the render tool).
    QJsonObject graph;
    QString name;

    PackageState package;
};

// Opens a .tlab or a legacy .texture, telling them apart by content.
ReadResult readFile(const QString& path);

// The graph textures of `read` on an older node library, as indices into
// read.textures. Shader textures have no node library and never count.
QList<int> outdatedTextures(const ReadResult& read);
ReadResult readBytes(const QByteArray& bytes);

struct WriteResult {
    bool ok = false;
    QString error;
    QByteArray bytes;
    // References the store has no bytes for (a hand-edited file, say). They
    // stay in the graph but no asset is written for them.
    QStringList missingAssets;
    // Asset id -> entry name, for markSaved().
    QMap<QString, QString> assetNames;
    // The thumbnail.png written ("" for none).
    QByteArray thumbnail;
};

// Serializes the document as a package. `thumbnailPng` becomes
// thumbnail.png; when empty, the one the package had is kept. Unused "auto" assets are left out (spec
// §A4); assets that haven't changed since the package was read are copied
// raw from it. Textures without an id get one.
WriteResult write(TextureDocument& document, const QByteArray& thumbnailPng,
                  const QString& appVersion);

// After `result.bytes` is safely on disk at `path`: the next save copies
// assets from there.
void markSaved(PackageState& package, const QString& path, const WriteResult& result);

// "tex_" + 8 random lowercase hex digits.
QString newTextureId();

// Every "asset:sha256:…" string anywhere in `value`.
void collectAssetRefs(const QJsonValue& value, QSet<QString>& ids);

// `json` with every asset reference replaced by a data: URI, for a legacy
// .texture. References the store can't resolve become "".
QJsonValue inlineAssets(const QJsonValue& json);

} // namespace tlab
