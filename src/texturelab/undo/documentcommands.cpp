#include "documentcommands.h"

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
