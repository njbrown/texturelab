#include "document.h"

#include "package/assetstore.h"
#include "package/tlab.h"
#include "project.h"
#include "props.h"

#include <algorithm>

TextureDocumentPtr TextureDocument::create()
{
    return TextureDocumentPtr(new TextureDocument());
}

TextureDocumentPtr TextureDocument::wrap(const TextureProjectPtr& texture)
{
    auto doc = create();
    doc->name = texture->name;
    doc->filePath = texture->filePath;
    doc->exportFilePattern = texture->exportFilePattern;
    doc->exportDestination = texture->exportDestination;
    doc->textures.append(texture);
    doc->ensureTextureIds();
    doc->entryTextureId = texture->textureId;
    return doc;
}

TextureProjectPtr TextureDocument::textureById(const QString& id) const
{
    for (const auto& t : textures)
        if (t->textureId == id)
            return t;
    return {};
}

TextureProjectPtr TextureDocument::entryTexture() const
{
    if (auto t = textureById(entryTextureId))
        return t;
    return textures.isEmpty() ? TextureProjectPtr() : textures.first();
}

void TextureDocument::ensureTextureIds()
{
    QSet<QString> taken;
    for (const auto& t : textures) {
        while (t->textureId.isEmpty() || taken.contains(t->textureId) ||
               !tlab::isValidTextureId(t->textureId))
            t->textureId = tlab::newTextureId();
        taken.insert(t->textureId);
    }
    if (!textureById(entryTextureId) && !textures.isEmpty())
        entryTextureId = textures.first()->textureId;
}

QString TextureDocument::uniqueTextureName(const QString& base,
                                           const TextureProjectPtr& except) const
{
    const QString trimmed = base.trimmed().isEmpty() ? QStringLiteral("Texture")
                                                     : base.trimmed();
    auto taken = [&](const QString& name) {
        return std::any_of(textures.begin(), textures.end(), [&](const auto& t) {
            return t != except && t->name.compare(name, Qt::CaseInsensitive) == 0;
        });
    };
    if (!taken(trimmed))
        return trimmed;
    // "Brick 2" -> "Brick 3", not "Brick 2 2".
    QString stem = trimmed;
    static const QRegularExpression numbered(QStringLiteral("^(.*\\S)\\s+(\\d+)$"));
    const auto m = numbered.match(trimmed);
    int n = 2;
    if (m.hasMatch()) {
        stem = m.captured(1);
        n = m.captured(2).toInt() + 1;
    }
    for (;; ++n) {
        const QString candidate = QStringLiteral("%1 %2").arg(stem).arg(n);
        if (!taken(candidate))
            return candidate;
    }
}

void TextureDocument::insertTexture(int index, const TextureProjectPtr& texture)
{
    textures.insert(std::clamp(index, 0, int(textures.size())), texture);
    ensureTextureIds();
    emit textureAdded(texture);
    emit texturesChanged();
}

void TextureDocument::removeTexture(const TextureProjectPtr& texture)
{
    if (!textures.removeOne(texture))
        return;
    if (entryTextureId == texture->textureId && !textures.isEmpty()) {
        entryTextureId = textures.first()->textureId;
        emit entryTextureChanged();
    }
    emit textureRemoved(texture);
    emit texturesChanged();
}

void TextureDocument::renameTexture(const TextureProjectPtr& texture, const QString& name)
{
    if (texture->name == name)
        return;
    texture->name = name;
    emit textureRenamed(texture);
    emit texturesChanged();
}

void TextureDocument::setEntryTexture(const QString& id)
{
    if (entryTextureId == id)
        return;
    entryTextureId = id;
    emit entryTextureChanged();
    emit texturesChanged();
}

// --- assets ---------------------------------------------------------------

QSet<QString> TextureDocument::usedAssetIds() const
{
    QSet<QString> ids;
    // The saved form covers everything, including nodes this build can't
    // load (their JSON is kept verbatim and may hold references too).
    for (const auto& t : textures)
        tlab::collectAssetRefs(Project::saveTextureJson(t), ids);
    return ids;
}

QStringList TextureDocument::assetIds() const
{
    QSet<QString> ids = usedAssetIds();
    for (auto it = package.assetEntries.begin(); it != package.assetEntries.end(); ++it)
        ids.insert(it.key());
    QStringList list(ids.begin(), ids.end());
    std::sort(list.begin(), list.end(), [this](const QString& a, const QString& b) {
        const int c = assetName(a).compare(assetName(b), Qt::CaseInsensitive);
        return c != 0 ? c < 0 : a < b;
    });
    return list;
}

QString TextureDocument::assetName(const QString& id) const
{
    const QString name = package.assetEntries.value(id).value("name").toString();
    if (!name.isEmpty())
        return name;
    // "sha256:abcdef…" -> "abcdef12.png"
    const auto info = AssetStore::instance().info(id);
    const QString ext = info.mime.isEmpty() ? QString()
                                            : QLatin1Char('.') +
                                                  AssetStore::extensionForMime(info.mime);
    return id.mid(7, 8) + ext;
}

bool TextureDocument::isProjectAsset(const QString& id) const
{
    return package.assetEntries.value(id).value("origin").toString() ==
           QLatin1String("project");
}

void TextureDocument::setAssetEntry(const QString& id, const QJsonObject& entry)
{
    package.assetEntries.insert(id, entry);
    emit assetsChanged();
}

void TextureDocument::removeAssetEntry(const QString& id)
{
    if (package.assetEntries.remove(id))
        emit assetsChanged();
}

QList<AssetRefSite> TextureDocument::findAssetRefs(const QString& assetId) const
{
    QList<AssetRefSite> sites;
    if (assetId.isEmpty())
        return sites;
    const QString ref = AssetStore::refForId(assetId);
    for (const auto& t : textures) {
        for (const auto& node : t->nodes) {
            if (!node)
                continue;
            for (auto it = node->props.begin(); it != node->props.end(); ++it)
                if (it.value()->type == PropType::Image &&
                    static_cast<ImageProp*>(it.value())->assetId == assetId)
                    sites.append({t, AssetRefSite::NodeProp, node->id, it.key()});
        }
        for (const auto& var : t->variables)
            if (var && var->prop && var->prop->type == PropType::Image &&
                static_cast<ImageProp*>(var->prop)->assetId == assetId)
                sites.append({t, AssetRefSite::Variable, var->id, QString()});
        for (const auto& preset : t->variablePresets)
            for (auto it = preset.values.begin(); it != preset.values.end(); ++it)
                if (it.value().toString() == ref)
                    sites.append({t, AssetRefSite::Preset, preset.id, it.key()});
        for (auto it = t->savedVariableValues.begin(); it != t->savedVariableValues.end(); ++it)
            if (it.value().toString() == ref)
                sites.append({t, AssetRefSite::SavedValue, it.key(), QString()});
    }
    return sites;
}

QString TextureDocument::refAt(const AssetRefSite& site) const
{
    const auto& t = site.texture;
    switch (site.kind) {
    case AssetRefSite::NodeProp: {
        auto node = t->nodes.value(site.owner);
        auto prop = node ? node->props.value(site.key) : nullptr;
        return prop && prop->type == PropType::Image ? static_cast<ImageProp*>(prop)->ref()
                                                     : QString();
    }
    case AssetRefSite::Variable: {
        auto var = t->getVariableById(site.owner);
        return var && var->prop && var->prop->type == PropType::Image
                   ? static_cast<ImageProp*>(var->prop)->ref()
                   : QString();
    }
    case AssetRefSite::Preset: {
        auto preset = t->presetById(site.owner);
        return preset ? preset->values.value(site.key).toString() : QString();
    }
    case AssetRefSite::SavedValue:
        return t->savedVariableValues.value(site.owner).toString();
    }
    return QString();
}

void TextureDocument::setRefs(const QList<AssetRefSite>& sites, const QStringList& refs)
{
    QList<TextureProjectPtr> touched;
    for (int i = 0; i < sites.size() && i < refs.size(); ++i) {
        const auto& site = sites[i];
        const auto& t = site.texture;
        const QString& ref = refs[i];
        switch (site.kind) {
        case AssetRefSite::NodeProp: {
            auto node = t->nodes.value(site.owner);
            auto prop = node ? node->props.value(site.key) : nullptr;
            if (!prop || prop->type != PropType::Image)
                continue;
            static_cast<ImageProp*>(prop)->setFromString(ref);
            t->markNodeAsDirty(node);
            break;
        }
        case AssetRefSite::Variable: {
            auto var = t->getVariableById(site.owner);
            if (!var || !var->prop || var->prop->type != PropType::Image)
                continue;
            static_cast<ImageProp*>(var->prop)->setFromString(ref);
            break;
        }
        case AssetRefSite::Preset: {
            auto preset = t->presetById(site.owner);
            if (!preset)
                continue;
            preset->values.insert(site.key, ref);
            break;
        }
        case AssetRefSite::SavedValue:
            t->savedVariableValues.insert(site.owner, ref);
            break;
        }
        if (!touched.contains(t))
            touched.append(t);
    }
    if (!touched.isEmpty())
        emit assetRefsChanged(touched);
}
