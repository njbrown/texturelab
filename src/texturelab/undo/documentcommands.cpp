#include "documentcommands.h"
#include "undocommandids.h"

#include "package/assetstore.h"

// --- textures ---------------------------------------------------------------

AddTextureCommand::AddTextureCommand(TextureDocumentPtr doc, TextureProjectPtr texture,
                                     int index, const QString& text)
    : doc(std::move(doc)), texture(std::move(texture)), index(index)
{
    setText(text);
}

void AddTextureCommand::redo() { doc->insertTexture(index, texture); }
void AddTextureCommand::undo() { doc->removeTexture(texture); }

RemoveTextureCommand::RemoveTextureCommand(TextureDocumentPtr doc,
                                           TextureProjectPtr texture)
    : doc(std::move(doc)), texture(std::move(texture))
{
    setText(QStringLiteral("Delete Texture"));
}

void RemoveTextureCommand::redo()
{
    index = int(doc->textures.indexOf(texture));
    wasEntry = doc->entryTexture() == texture;
    doc->removeTexture(texture);
}

void RemoveTextureCommand::undo()
{
    doc->insertTexture(index, texture);
    if (wasEntry)
        doc->setEntryTexture(texture->textureId);
}

RenameTextureCommand::RenameTextureCommand(TextureDocumentPtr doc,
                                           TextureProjectPtr texture,
                                           const QString& name)
    : doc(std::move(doc)), texture(std::move(texture)), newName(name)
{
    oldName = this->texture->name;
    setText(QStringLiteral("Rename Texture"));
}

void RenameTextureCommand::redo() { doc->renameTexture(texture, newName); }
void RenameTextureCommand::undo() { doc->renameTexture(texture, oldName); }

SetEntryTextureCommand::SetEntryTextureCommand(TextureDocumentPtr doc,
                                               const QString& textureId)
    : doc(std::move(doc)), newId(textureId)
{
    oldId = this->doc->entryTextureId;
    setText(QStringLiteral("Set Entry Texture"));
}

void SetEntryTextureCommand::redo() { doc->setEntryTexture(newId); }
void SetEntryTextureCommand::undo() { doc->setEntryTexture(oldId); }

// --- assets -----------------------------------------------------------------

void AssetEntriesCommand::remember(const QString& id)
{
    for (const auto& b : before)
        if (b.first == id)
            return;
    before.append({id, doc->hasAssetEntry(id) ? std::optional(doc->assetEntry(id))
                                              : std::nullopt});
}

void AssetEntriesCommand::restoreEntries()
{
    for (const auto& [id, entry] : before) {
        if (entry)
            doc->setAssetEntry(id, *entry);
        else
            doc->removeAssetEntry(id);
    }
}

ImportAssetsCommand::ImportAssetsCommand(TextureDocumentPtr doc,
                                         const QList<QPair<QString, QString>>& assets)
    : AssetEntriesCommand(std::move(doc)), assets(assets)
{
    setText(assets.size() == 1 ? QStringLiteral("Import Image")
                               : QStringLiteral("Import Images"));
    for (const auto& a : assets)
        remember(a.first);
}

void ImportAssetsCommand::redo()
{
    for (const auto& [id, name] : assets) {
        QJsonObject entry = doc->assetEntry(id);
        entry.insert("origin", QStringLiteral("project"));
        if (!name.isEmpty())
            entry.insert("name", name);
        doc->setAssetEntry(id, entry);
    }
}

void ImportAssetsCommand::undo() { restoreEntries(); }

RenameAssetCommand::RenameAssetCommand(TextureDocumentPtr doc, const QString& id,
                                       const QString& name)
    : AssetEntriesCommand(std::move(doc)), id(id), name(name)
{
    setText(QStringLiteral("Rename Image"));
    remember(id);
}

void RenameAssetCommand::redo()
{
    QJsonObject entry = doc->assetEntry(id);
    entry.insert("name", name);
    // Naming an asset is using it from the panel: it's kept (spec §A4).
    entry.insert("origin", QStringLiteral("project"));
    doc->setAssetEntry(id, entry);
}

void RenameAssetCommand::undo() { restoreEntries(); }

ReplaceAssetCommand::ReplaceAssetCommand(TextureDocumentPtr doc, const QString& oldId,
                                         const QString& newId, const QString& newName)
    : AssetEntriesCommand(std::move(doc)), oldId(oldId), newId(newId), newName(newName)
{
    setText(QStringLiteral("Replace Image"));
    sites = this->doc->findAssetRefs(oldId);
    for (const auto& site : sites)
        oldRefs << this->doc->refAt(site);
    remember(oldId);
    remember(newId);
}

void ReplaceAssetCommand::redo()
{
    QStringList refs;
    for (int i = 0; i < sites.size(); ++i)
        refs << AssetStore::refForId(newId);
    doc->setRefs(sites, refs);

    // The new asset takes the old one's place in the panel.
    QJsonObject entry = doc->assetEntry(oldId);
    if (!newName.isEmpty())
        entry.insert("name", newName);
    if (!entry.contains("origin"))
        entry.insert("origin", QStringLiteral("auto"));
    if (oldId != newId)
        doc->removeAssetEntry(oldId);
    doc->setAssetEntry(newId, entry);
}

void ReplaceAssetCommand::undo()
{
    doc->setRefs(sites, oldRefs);
    restoreEntries();
}

RemoveAssetsCommand::RemoveAssetsCommand(TextureDocumentPtr doc, const QStringList& ids,
                                         const QString& text)
    : AssetEntriesCommand(std::move(doc)), ids(ids)
{
    setText(text);
    for (const auto& id : ids) {
        remember(id);
        for (const auto& site : this->doc->findAssetRefs(id)) {
            sites << site;
            oldRefs << this->doc->refAt(site);
        }
    }
}

void RemoveAssetsCommand::redo()
{
    doc->setRefs(sites, QStringList(QList<QString>(sites.size(), QString())));
    for (const auto& id : ids)
        doc->removeAssetEntry(id);
    // Not in the file any more, but still shown while something refers to
    // it; nothing does now. Let the panel drop it.
    emit doc->assetsChanged();
}

void RemoveAssetsCommand::undo()
{
    doc->setRefs(sites, oldRefs);
    restoreEntries();
    emit doc->assetsChanged();
}

// --- presentation scenes ----------------------------------------------------

SceneEditCommand::SceneEditCommand(TextureDocumentPtr doc, ScenePtr scene,
                                   PresentationScene before, PresentationScene after,
                                   const QString& text, const QString& mergeKey)
    : doc(std::move(doc)), scene(std::move(scene)), before(std::move(before)),
      after(std::move(after)), mergeKey(mergeKey)
{
    this->after.implicit = false;
    setText(text);
}

// Orbiting isn't an edit: unless this one changed the camera, keep the
// camera where the user has since moved it.
static PresentationScene keepCamera(PresentationScene data, const PresentationScene& before,
                                    const PresentationScene& after,
                                    const PresentationScene& current)
{
    if (before.cameras == after.cameras && before.activeCamera == after.activeCamera) {
        data.cameras = current.cameras;
        data.activeCamera = current.activeCamera;
    }
    return data;
}

void SceneEditCommand::redo() { doc->setSceneData(scene, keepCamera(after, before, after, *scene)); }

void SceneEditCommand::undo()
{
    doc->setSceneData(scene, keepCamera(before, before, after, *scene));
}

bool SceneEditCommand::mergeWith(const QUndoCommand* other)
{
    auto* o = dynamic_cast<const SceneEditCommand*>(other);
    if (!o || o->scene != scene || o->mergeKey != mergeKey || mergeKey.isEmpty())
        return false;
    after = o->after;
    // Dragged back to where it started (or a cancelled colour pick).
    if (after == before)
        setObsolete(true);
    return true;
}

SceneCoverCommand::SceneCoverCommand(TextureDocumentPtr doc, ScenePtr scene, QByteArray png)
    : doc(std::move(doc)), scene(std::move(scene)), after(std::move(png))
{
    before = this->doc->sceneCovers.value(this->scene->id);
    wasImplicit = this->scene->implicit;
    setText(after.isEmpty() ? QStringLiteral("Remove Cover") : QStringLiteral("Set Cover"));
}

void SceneCoverCommand::redo()
{
    if (wasImplicit) {
        PresentationScene data = *scene;
        data.implicit = false;
        doc->setSceneData(scene, data);
    }
    doc->setSceneCover(scene->id, after);
}

void SceneCoverCommand::undo()
{
    doc->setSceneCover(scene->id, before);
    if (wasImplicit) {
        PresentationScene data = *scene;
        data.implicit = true;
        doc->setSceneData(scene, data);
    }
}

AddSceneCommand::AddSceneCommand(TextureDocumentPtr doc, ScenePtr scene, int index,
                                 const QString& text)
    : doc(std::move(doc)), scene(std::move(scene)), index(index)
{
    setText(text);
}

void AddSceneCommand::redo()
{
    previousActive = doc->activeScene;
    doc->insertScene(index, scene);
    doc->setActiveScene(scene);
}

void AddSceneCommand::undo()
{
    doc->setActiveScene(previousActive);
    doc->removeScene(scene);
}

RemoveSceneCommand::RemoveSceneCommand(TextureDocumentPtr doc, ScenePtr scene)
    : doc(std::move(doc)), scene(std::move(scene))
{
    setText(QStringLiteral("Delete Scene"));
}

void RemoveSceneCommand::redo()
{
    index = doc->scenes.indexOf(scene);
    wasActive = doc->activeScene == scene;
    const bool last = doc->scenes.size() == 1;
    doc->removeScene(scene);
    placeholder = last ? doc->scenes.value(0) : ScenePtr();
}

void RemoveSceneCommand::undo()
{
    if (placeholder)
        doc->scenes.removeOne(placeholder);
    doc->insertScene(index, scene);
    if (wasActive || !doc->scenes.contains(doc->activeScene)) {
        doc->activeScene.clear();
        doc->setActiveScene(scene);
    }
}

// --- shader textures ----------------------------------------------------------

ShaderCodeCommand::ShaderCodeCommand(TextureDocumentPtr doc, TextureProjectPtr shader,
                                     const QString& before, const QString& after)
    : QUndoCommand(QStringLiteral("Edit Shader Code")), doc(doc), shader(shader),
      before(before), after(after), editedAt(UndoMerge::now())
{
}

void ShaderCodeCommand::redo() { doc->setShaderCode(shader, after); }
void ShaderCodeCommand::undo() { doc->setShaderCode(shader, before); }

bool ShaderCodeCommand::mergeWith(const QUndoCommand* other)
{
    auto* o = static_cast<const ShaderCodeCommand*>(other);
    if (o->shader != shader || !UndoMerge::withinWindow(editedAt, o->editedAt))
        return false;
    after = o->after;
    editedAt = o->editedAt;
    if (after == before)
        setObsolete(true);
    return true;
}

ShaderDefinitionCommand::ShaderDefinitionCommand(TextureDocumentPtr doc,
                                                 TextureProjectPtr shader,
                                                 const ShaderDefinition& before,
                                                 const ShaderDefinition& after,
                                                 const QString& text,
                                                 const QString& mergeKey)
    : QUndoCommand(text), doc(doc), shader(shader), before(before), after(after),
      mergeKey(mergeKey), editedAt(UndoMerge::now())
{
}

void ShaderDefinitionCommand::redo() { doc->setShaderDefinition(shader, after); }
void ShaderDefinitionCommand::undo() { doc->setShaderDefinition(shader, before); }

bool ShaderDefinitionCommand::mergeWith(const QUndoCommand* other)
{
    auto* o = static_cast<const ShaderDefinitionCommand*>(other);
    if (o->shader != shader || o->mergeKey != mergeKey ||
        !UndoMerge::withinWindow(editedAt, o->editedAt))
        return false;
    after = o->after;
    editedAt = o->editedAt;
    if (after == before)
        setObsolete(true);
    return true;
}

// --- shader libraries -------------------------------------------------------

AddShaderLibraryCommand::AddShaderLibraryCommand(TextureDocumentPtr doc, int index,
                                                 const ShaderLibrary& library)
    : QUndoCommand(QStringLiteral("New Shader Library")), doc(doc), index(index),
      library(library)
{
}

void AddShaderLibraryCommand::redo() { doc->insertShaderLibrary(index, library); }
void AddShaderLibraryCommand::undo() { doc->removeShaderLibrary(library.name); }

RemoveShaderLibraryCommand::RemoveShaderLibraryCommand(TextureDocumentPtr doc,
                                                       const QString& name)
    : QUndoCommand(QStringLiteral("Delete Shader Library")), doc(doc)
{
    for (int i = 0; i < doc->shaderLibraries.size(); ++i)
        if (doc->shaderLibraries[i].name == name) {
            index = i;
            library = doc->shaderLibraries[i];
        }
}

void RemoveShaderLibraryCommand::redo() { doc->removeShaderLibrary(library.name); }
void RemoveShaderLibraryCommand::undo() { doc->insertShaderLibrary(index, library); }

RenameShaderLibraryCommand::RenameShaderLibraryCommand(TextureDocumentPtr doc,
                                                       const QString& from, const QString& to)
    : QUndoCommand(QStringLiteral("Rename Shader Library")), doc(doc), from(from), to(to)
{
}

void RenameShaderLibraryCommand::redo() { doc->renameShaderLibrary(from, to); }
void RenameShaderLibraryCommand::undo() { doc->renameShaderLibrary(to, from); }

ShaderLibraryCodeCommand::ShaderLibraryCodeCommand(TextureDocumentPtr doc, const QString& name,
                                                   const QString& before, const QString& after)
    : QUndoCommand(QStringLiteral("Edit Shader Library")), doc(doc), name(name),
      before(before), after(after), editedAt(UndoMerge::now())
{
}

void ShaderLibraryCodeCommand::redo() { doc->setShaderLibraryCode(name, after); }
void ShaderLibraryCodeCommand::undo() { doc->setShaderLibraryCode(name, before); }

bool ShaderLibraryCodeCommand::mergeWith(const QUndoCommand* other)
{
    auto* o = static_cast<const ShaderLibraryCodeCommand*>(other);
    if (o->name != name || !UndoMerge::withinWindow(editedAt, o->editedAt))
        return false;
    after = o->after;
    editedAt = o->editedAt;
    if (after == before)
        setObsolete(true);
    return true;
}

ShaderLibraryIncludesCommand::ShaderLibraryIncludesCommand(TextureDocumentPtr doc,
                                                           const QString& name,
                                                           const QStringList& before,
                                                           const QStringList& after)
    : QUndoCommand(QStringLiteral("Change Library Includes")), doc(doc), name(name),
      before(before), after(after)
{
}

void ShaderLibraryIncludesCommand::redo() { doc->setShaderLibraryIncludes(name, after); }
void ShaderLibraryIncludesCommand::undo() { doc->setShaderLibraryIncludes(name, before); }
