#pragma once

// A TextureLab document: everything one file holds (spec §A7.4). A .tlab
// package carries N textures, a set of image assets and file-level settings;
// a legacy .texture opens as a document with a single texture.
//
// The document only holds data and announces changes. Undo commands
// (undo/documentcommands.h) change it, and MainWindow and the Project panel
// follow its signals.

#include "models.h"
#include "package/packagestate.h"
#include "scene.h"
#include "shadertexture.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QSharedPointer>
#include <QString>
#include <QStringList>

class TextureDocument;
typedef QSharedPointer<TextureDocument> TextureDocumentPtr;

// One place an asset reference is stored, so changing what an asset is used
// for (Replace…, delete-and-clear) can be undone exactly.
struct AssetRefSite {
    enum Kind {
        NodeProp,   // node `owner`'s image prop `key`
        Variable,   // variable `owner`'s value
        Preset,     // preset `owner`'s value for variable `key`
        SavedValue, // the saved value of variable `owner`
        SceneMesh,  // scene `owner`'s object `key`'s mesh (texture is null)
        SceneEnvironment, // scene `owner`'s environment (texture is null)
    };
    TextureProjectPtr texture;
    Kind kind = NodeProp;
    QString owner;
    QString key;
};

class TextureDocument : public QObject {
    Q_OBJECT

public:
    // The file's name, without extension: ${project} in export names.
    QString name = QStringLiteral("untitled");
    // Where it was opened from or last saved to; "" when never saved.
    QString filePath;

    // In Project panel order.
    QList<TextureProjectPtr> textures;
    // The texture the file opens on, and whose 3D view is its thumbnail.
    QString entryTextureId;

    // What the document remembers about the package it came from: asset
    // names and origins, manifest keys it doesn't write itself, the source
    // file for raw copies.
    PackageState package;

    // File-level export settings (manifest "export").
    QString exportFilePattern = QStringLiteral("${project}_${name}");
    QString exportDestination;

    static TextureDocumentPtr create();
    // A document holding just `texture`, which becomes its entry texture.
    // The export settings and file path come from the texture.
    static TextureDocumentPtr wrap(const TextureProjectPtr& texture);

    TextureProjectPtr textureById(const QString& id) const;
    // The entry texture, or the first one when the entry id is stale.
    TextureProjectPtr entryTexture() const;

    // Gives every texture a unique package id ("tex_…"), keeping the ones
    // they have. Run before saving and after adding textures.
    void ensureTextureIds();

    // `base`, or `base 2`, `base 3`… so no two textures share a name
    // (`except` doesn't count, for renames).
    QString uniqueTextureName(const QString& base,
                              const TextureProjectPtr& except = {}) const;

    // Edits. Each emits the matching signal; undo commands call these.
    // `open`: the editor shows it (one added by the user); false for one
    // added along with another edit (a paste, Create Texture from
    // Selection), which stays on the texture being edited.
    void insertTexture(int index, const TextureProjectPtr& texture, bool open = true);
    void removeTexture(const TextureProjectPtr& texture);
    void renameTexture(const TextureProjectPtr& texture, const QString& name);
    void setEntryTexture(const QString& id);

    // How many textures are graphs (a document always keeps one).
    int graphTextureCount() const;
    // The textures that are graphs, in order.
    QList<TextureProjectPtr> graphTextures() const;

    // --- shader textures (spec Part B) ---------------------------------

    // Every @texture node, in any graph, that uses the texture `textureId`.
    QList<QPair<TextureProjectPtr, TextureNodePtr>>
    textureInstances(const QString& textureId) const;
    // Builds a @texture node's ports and props from the texture it refers
    // to, or marks it missing (no such texture, or using it would make a
    // cycle or nest too deep: spec §A6.3).
    void bindInstance(const TextureProjectPtr& texture, const TextureNodePtr& node);
    // Rebinds every node using `textureId` and marks them dirty.
    void syncShaderInstances(const QString& textureId);
    // Rebinds every @texture node of every graph (after a load).
    void bindAllInstances();

    // --- graph textures used as nodes (spec §A6) -----------------------

    // How deep instances may nest (spec §A6.3).
    static constexpr int kMaxNestingDepth = 16;
    // Ids of the textures `texture`'s @texture nodes refer to.
    QStringList referencedTextures(const TextureProjectPtr& texture) const;
    // `from` uses `textureId`, directly or through other textures.
    bool usesTexture(const TextureProjectPtr& from, const QString& textureId) const;
    // How many levels of graph textures `texture` nests: 0 for one that
    // uses none.
    int nestingDepth(const TextureProjectPtr& texture) const;
    // Why `host` can't use `used` as a node ("" when it can): it is the
    // host, it uses the host (a cycle), or the nesting gets too deep.
    QString instanceProblem(const TextureProjectPtr& host, const TextureProjectPtr& used) const;
    // A graph texture was edited: when its interface (inputs, outputs,
    // exposed variables, name) changed, the nodes using it are rebound and
    // instancesRebound() is emitted.
    void graphEdited(const TextureProjectPtr& texture);
    // Re-resolves `shader`'s includes; true when what it compiles changed.
    bool resolveIncludesOf(const TextureProjectPtr& shader);

    // Edits; each emits shaderChanged. Undo commands call these.
    void setShaderCode(const TextureProjectPtr& shader, const QString& code);
    void setShaderDefinition(const TextureProjectPtr& shader,
                             const ShaderDefinition& definition);

    // --- shader libraries (spec §B3.4) ---------------------------------

    // In Project panel order. Shaders include them by name.
    QList<ShaderLibrary> shaderLibraries;
    // The library named `name`, or null.
    const ShaderLibrary* shaderLibrary(const QString& name) const;
    // `base`, `base-2`, `base-3`… unused as a library name.
    QString uniqueLibraryName(const QString& base) const;

    // Edits; each emits shaderLibrariesChanged and re-resolves the shaders
    // that include what changed. Undo commands call these.
    void insertShaderLibrary(int index, const ShaderLibrary& library);
    void removeShaderLibrary(const QString& name);
    // Renames it, and every include of it (shaders' and libraries').
    void renameShaderLibrary(const QString& from, const QString& to);
    void setShaderLibraryCode(const QString& name, const QString& code);
    void setShaderLibraryIncludes(const QString& name, const QStringList& includes);

    // Resolves every shader texture's includes against the libraries. A
    // shader whose resolved code changed recompiles (its revision moves)
    // and announces it. Run after loading too.
    void resolveShaderIncludes();

    // --- assets ---------------------------------------------------------

    // Every asset any texture refers to: node image props, variables,
    // presets and saved variable values.
    QSet<QString> usedAssetIds() const;
    // What the Project panel lists: assets imported into the project or read
    // from the file, plus every asset in use.
    QStringList assetIds() const;

    // The asset's display name ("scan.png"), or a short hash when it has none.
    QString assetName(const QString& id) const;
    // origin "project": imported on purpose, kept until deleted (spec §A4).
    bool isProjectAsset(const QString& id) const;
    bool hasAssetEntry(const QString& id) const { return package.assetEntries.contains(id); }
    QJsonObject assetEntry(const QString& id) const { return package.assetEntries.value(id); }
    void setAssetEntry(const QString& id, const QJsonObject& entry);
    void removeAssetEntry(const QString& id);

    // Where `assetId` is used, in a stable order.
    QList<AssetRefSite> findAssetRefs(const QString& assetId) const;
    // The "asset:…" string (or "") stored at `site`.
    QString refAt(const AssetRefSite& site) const;
    // Stores `ref` at `site`. Nodes whose image changed are marked dirty.
    // Emits assetRefsChanged once per call.
    void setRefs(const QList<AssetRefSite>& sites, const QStringList& refs);

    // --- presentation scenes (spec §C3) --------------------------------

    // In Scene picker order. Never empty once ensureScene() has run: a
    // document without scenes gets an implicit Preview, saved only once
    // it's edited.
    QList<ScenePtr> scenes;
    // What the 3D view shows.
    ScenePtr activeScene;

    // Adds the implicit Preview when there are no scenes, makes ids unique
    // and points activeScene at one of them.
    void ensureScene();
    ScenePtr sceneById(const QString& id) const;
    QString uniqueSceneName(const QString& base, const ScenePtr& except = {}) const;
    // A new "scn_…" id no scene has.
    QString newSceneId() const;
    // The scenes a save writes: all but an unedited implicit Preview.
    QList<ScenePtr> savedScenes() const;

    // Edits; each emits its signal. Undo commands call these.
    void insertScene(int index, const ScenePtr& scene);
    void removeScene(const ScenePtr& scene);
    // Replaces what `scene` holds (its id stays).
    void setSceneData(const ScenePtr& scene, const PresentationScene& data);
    void setActiveScene(const ScenePtr& scene);

    // A scene's saved render (PNG bytes), keyed by scene id: the file's
    // gallery cover, written as <sceneId>.render.png. Kept out of the scene
    // data so scene edits (and their undo) don't carry images around.
    QHash<QString, QByteArray> sceneCovers;
    // Empty removes it. Emits sceneCoverChanged.
    void setSceneCover(const QString& sceneId, const QByteArray& png);
    // The cover the web gallery shows: the active scene's render, else the
    // first saved scene's that has one, else empty.
    QByteArray galleryCover() const;

private:
    // Each graph's interface as instances were last bound to it.
    QHash<QString, QJsonObject> boundInterfaces;

signals:
    // The nodes using `textureId` were rebuilt from its interface.
    void instancesRebound(const QString& textureId);
    // A shader texture's code or interface changed (`interfaceChanged`:
    // its nodes' ports and props were rebuilt, or it was renamed).
    void shaderChanged(const TextureProjectPtr& shader, bool interfaceChanged);
    // The library list, or a library's code or includes, changed.
    void shaderLibrariesChanged();
    // Sent before shaderLibrariesChanged, so an open library follows.
    void shaderLibraryRenamed(const QString& from, const QString& to);
    void scenesChanged();
    void sceneChanged(const ScenePtr& scene);
    void activeSceneChanged();
    void sceneCoverChanged(const QString& sceneId);
    void texturesChanged();
    void textureAdded(const TextureProjectPtr& texture, bool open);
    void textureRemoved(const TextureProjectPtr& texture);
    void textureRenamed(const TextureProjectPtr& texture);
    void entryTextureChanged();
    void assetsChanged();
    // Image props, variables or presets in these textures now point at
    // different assets.
    void assetRefsChanged(const QList<TextureProjectPtr>& textures);
};
