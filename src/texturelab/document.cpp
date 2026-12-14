#include "document.h"
#include "textureinstancenode.h"
#include "shadertexture.h"

#include "package/assetstore.h"
#include "package/tlab.h"
#include "project.h"
#include "props.h"

#include <algorithm>

TextureDocumentPtr TextureDocument::create()
{
    TextureDocumentPtr doc(new TextureDocument());
    doc->ensureScene();
    return doc;
}

TextureDocumentPtr TextureDocument::wrap(const TextureProjectPtr& texture)
{
    auto doc = create();
    doc->name = texture->name;
    doc->filePath = texture->filePath;
    doc->exportFilePattern = texture->exportFilePattern;
    doc->exportDestination = texture->exportDestination;
    texture->document = doc.data();
    doc->textures.append(texture);
    doc->ensureTextureIds();
    doc->entryTextureId = texture->textureId;
    doc->ensureScene();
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
    // What opens is a graph; shader textures are edited from one.
    if (auto t = textureById(entryTextureId); t && !t->isShader())
        return t;
    for (const auto& t : textures)
        if (!t->isShader())
            return t;
    return textures.isEmpty() ? TextureProjectPtr() : textures.first();
}

int TextureDocument::graphTextureCount() const
{
    int n = 0;
    for (const auto& t : textures)
        n += t->isShader() ? 0 : 1;
    return n;
}

QList<TextureProjectPtr> TextureDocument::graphTextures() const
{
    QList<TextureProjectPtr> graphs;
    for (const auto& t : textures)
        if (!t->isShader())
            graphs.append(t);
    return graphs;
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

void TextureDocument::insertTexture(int index, const TextureProjectPtr& texture, bool open)
{
    textures.insert(std::clamp(index, 0, int(textures.size())), texture);
    texture->document = this;
    ensureTextureIds();
    // Undoing a texture's delete: its nodes find it again.
    if (texture->isShader() && resolveIncludesOf(texture))
        texture->shader->revision++;
    syncShaderInstances(texture->textureId);
    emit textureAdded(texture, open);
    emit texturesChanged();
}

void TextureDocument::removeTexture(const TextureProjectPtr& texture)
{
    if (!textures.removeOne(texture))
        return;
    if (entryTextureId == texture->textureId && !textures.isEmpty()) {
        entryTextureId = entryTexture()->textureId;
        emit entryTextureChanged();
    }
    syncShaderInstances(texture->textureId);
    emit textureRemoved(texture);
    emit texturesChanged();
}

void TextureDocument::renameTexture(const TextureProjectPtr& texture, const QString& name)
{
    if (texture->name == name)
        return;
    texture->name = name;
    // The nodes using a texture are titled with its name.
    syncShaderInstances(texture->textureId);
    if (texture->isShader())
        emit shaderChanged(texture, true);
    else
        emit instancesRebound(texture->textureId);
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

// --- shader textures --------------------------------------------------------

namespace {
// What the nodes using a graph are built from: its interface, name, and its
// exposed variables' defaults, bounds and options.
QJsonObject instanceSignature(const TextureProject& texture)
{
    QJsonObject sig = Project::textureInterface(texture);
    sig.insert("name", texture.name);
    QJsonObject vars;
    for (const auto& var : texture.variables)
        if (var && var->exposed && var->prop) {
            QJsonObject v = var->prop->toJson();
            QJsonArray options;
            for (const auto& o : var->options)
                options.append(QString::number(o.index) + ':' + o.label);
            v.insert("options", options);
            vars.insert(var->id, v);
        }
    sig.insert("variables", vars);
    return sig;
}
} // namespace

QList<QPair<TextureProjectPtr, TextureNodePtr>>
TextureDocument::textureInstances(const QString& shaderId) const
{
    QList<QPair<TextureProjectPtr, TextureNodePtr>> found;
    for (const auto& t : textures) {
        if (t->isShader())
            continue;
        for (const auto& node : std::as_const(t->nodes))
            if (node && node->isTextureInstance() &&
                static_cast<TextureInstanceNode*>(node.data())->refTextureId == shaderId)
                found.append({t, node});
    }
    return found;
}

void TextureDocument::bindInstance(const TextureProjectPtr& texture,
                                   const TextureNodePtr& node)
{
    if (!node || !node->isTextureInstance())
        return;
    auto* instance = static_cast<TextureInstanceNode*>(node.data());
    QSet<QString> connected;
    for (const auto& con : std::as_const(texture->connections))
        if (con->rightNode == node)
            connected.insert(con->rightNodeInputName);
    auto used = textureById(instance->refTextureId);
    const QString problem = used ? instanceProblem(texture, used) : QString();
    instance->bind(used, connected, problem);
    texture->syncOutputUses(node);
    if (used && !used->isShader())
        boundInterfaces.insert(used->textureId, instanceSignature(*used));
}

void TextureDocument::syncShaderInstances(const QString& textureId)
{
    for (const auto& [texture, node] : textureInstances(textureId)) {
        bindInstance(texture, node);
        texture->markNodeAsDirty(node);
    }
}

void TextureDocument::bindAllInstances()
{
    for (const auto& t : std::as_const(textures)) {
        if (t->isShader())
            continue;
        for (const auto& node : std::as_const(t->nodes))
            if (node && node->isTextureInstance())
                bindInstance(t, node);
    }
}


QStringList TextureDocument::referencedTextures(const TextureProjectPtr& texture) const
{
    QStringList ids;
    if (!texture || texture->isShader())
        return ids;
    for (const auto& node : std::as_const(texture->nodes))
        if (node && node->isTextureInstance()) {
            const QString id = static_cast<TextureInstanceNode*>(node.data())->refTextureId;
            if (!ids.contains(id))
                ids.append(id);
        }
    return ids;
}

bool TextureDocument::usesTexture(const TextureProjectPtr& from, const QString& textureId) const
{
    QSet<QString> seen;
    QList<TextureProjectPtr> todo{from};
    while (!todo.isEmpty()) {
        const auto t = todo.takeLast();
        for (const auto& id : referencedTextures(t)) {
            if (id == textureId)
                return true;
            if (seen.contains(id))
                continue;
            seen.insert(id);
            if (auto next = textureById(id))
                todo.append(next);
        }
    }
    return false;
}

int TextureDocument::nestingDepth(const TextureProjectPtr& texture) const
{
    // Memoised per call; a cycle (which binding refuses, but a file can
    // hold) counts as too deep.
    QHash<QString, int> depth;
    std::function<int(const TextureProjectPtr&, int)> visit =
        [&](const TextureProjectPtr& t, int level) -> int {
        if (!t || t->isShader())
            return 0;
        if (level > kMaxNestingDepth)
            return kMaxNestingDepth + 1;
        auto it = depth.constFind(t->textureId);
        if (it != depth.constEnd())
            return *it;
        int d = 0;
        for (const auto& id : referencedTextures(t)) {
            auto child = textureById(id);
            if (child && !child->isShader())
                d = qMax(d, 1 + visit(child, level + 1));
        }
        depth.insert(t->textureId, d);
        return d;
    };
    return visit(texture, 0);
}

QString TextureDocument::instanceProblem(const TextureProjectPtr& host,
                                         const TextureProjectPtr& used) const
{
    if (!host || !used || used->isShader())
        return QString();
    if (used == host)
        return QStringLiteral("A texture can't be used inside itself.");
    if (usesTexture(used, host->textureId))
        return QStringLiteral("\"%1\" uses \"%2\": using it here would make a cycle.")
            .arg(used->name, host->name);
    if (1 + nestingDepth(used) > kMaxNestingDepth)
        return QStringLiteral("Textures can only be nested %1 levels deep.")
            .arg(kMaxNestingDepth);
    return QString();
}

void TextureDocument::graphEdited(const TextureProjectPtr& texture)
{
    if (!texture || texture->isShader() || !textures.contains(texture))
        return;
    auto it = boundInterfaces.constFind(texture->textureId);
    if (it == boundInterfaces.constEnd())
        return; // nothing uses it
    const QJsonObject now = instanceSignature(*texture);
    if (*it == now)
        return;
    syncShaderInstances(texture->textureId);
    boundInterfaces.insert(texture->textureId, now);
    emit instancesRebound(texture->textureId);
}

void TextureDocument::setShaderCode(const TextureProjectPtr& shader, const QString& code)
{
    if (!shader || !shader->shader || shader->shader->code == code)
        return;
    shader->shader->code = code;
    shader->shader->revision++;
    for (const auto& [texture, node] : textureInstances(shader->textureId))
        texture->markNodeAsDirty(node);
    emit shaderChanged(shader, false);
}

void TextureDocument::setShaderDefinition(const TextureProjectPtr& shader,
                                          const ShaderDefinition& definition)
{
    if (!shader || !shader->shader)
        return;
    auto& data = *shader->shader;
    if (data.definition == definition && data.invalidDefinitionJson.isEmpty())
        return;
    data.definition = definition;
    data.invalidDefinitionJson = QJsonObject();
    data.loadProblems.clear();
    data.revision++;
    resolveIncludesOf(shader);
    syncShaderInstances(shader->textureId);
    emit shaderChanged(shader, true);
}

// --- shader libraries -------------------------------------------------------

const ShaderLibrary* TextureDocument::shaderLibrary(const QString& name) const
{
    for (const auto& lib : shaderLibraries)
        if (lib.name == name)
            return &lib;
    return nullptr;
}

QString TextureDocument::uniqueLibraryName(const QString& base) const
{
    if (!shaderLibrary(base))
        return base;
    for (int i = 2;; ++i) {
        const QString name = base + QStringLiteral("-") + QString::number(i);
        if (!shaderLibrary(name))
            return name;
    }
}

void TextureDocument::insertShaderLibrary(int index, const ShaderLibrary& library)
{
    shaderLibraries.insert(qBound(0, index, int(shaderLibraries.size())), library);
    resolveShaderIncludes();
    emit shaderLibrariesChanged();
}

void TextureDocument::removeShaderLibrary(const QString& name)
{
    shaderLibraries.removeIf([&](const ShaderLibrary& l) { return l.name == name; });
    resolveShaderIncludes();
    emit shaderLibrariesChanged();
}

void TextureDocument::renameShaderLibrary(const QString& from, const QString& to)
{
    if (from == to)
        return;
    for (auto& lib : shaderLibraries) {
        if (lib.name == from)
            lib.name = to;
        lib.includes.replaceInStrings(QRegularExpression(
                                          QStringLiteral("^%1$").arg(QRegularExpression::escape(from))),
                                      to);
    }
    // Shaders' includes: their interface changes, as an edit would.
    for (const auto& t : std::as_const(textures)) {
        if (!t->isShader() || !t->shader || !t->shader->definition.includes.contains(from))
            continue;
        auto def = t->shader->definition;
        def.includes.replaceInStrings(QRegularExpression(
                                          QStringLiteral("^%1$").arg(QRegularExpression::escape(from))),
                                      to);
        t->shader->definition = def;
        t->shader->revision++;
        emit shaderChanged(t, true);
    }
    resolveShaderIncludes();
    emit shaderLibraryRenamed(from, to);
    emit shaderLibrariesChanged();
}

void TextureDocument::setShaderLibraryCode(const QString& name, const QString& code)
{
    for (auto& lib : shaderLibraries)
        if (lib.name == name && lib.code != code) {
            lib.code = code;
            resolveShaderIncludes();
            emit shaderLibrariesChanged();
            return;
        }
}

void TextureDocument::setShaderLibraryIncludes(const QString& name, const QStringList& includes)
{
    for (auto& lib : shaderLibraries)
        if (lib.name == name && lib.includes != includes) {
            lib.includes = includes;
            resolveShaderIncludes();
            emit shaderLibrariesChanged();
            return;
        }
}

bool TextureDocument::resolveIncludesOf(const TextureProjectPtr& shader)
{
    if (!shader || !shader->isShader() || !shader->shader)
        return false;
    auto& data = *shader->shader;
    QList<ShaderProblem> problems;
    const auto includes =
        shadersource::resolveIncludes(data.definition.includes, shaderLibraries, &problems);
    if (includes == data.includes && problems == data.includeProblems)
        return false;
    data.includes = includes;
    data.includeProblems = problems;
    return true;
}

void TextureDocument::resolveShaderIncludes()
{
    for (const auto& t : std::as_const(textures)) {
        if (!resolveIncludesOf(t))
            continue;
        t->shader->revision++;
        for (const auto& [texture, node] : textureInstances(t->textureId))
            texture->markNodeAsDirty(node);
        emit shaderChanged(t, false);
    }
}

// --- assets ---------------------------------------------------------------

QSet<QString> TextureDocument::usedAssetIds() const
{
    QSet<QString> ids;
    // The saved form covers everything, including nodes this build can't
    // load (their JSON is kept verbatim and may hold references too).
    for (const auto& t : textures) {
        if (t->isShader() && t->shader) {
            // Image parameter defaults and preview images.
            const auto& data = *t->shader;
            tlab::collectAssetRefs(data.invalidDefinitionJson.isEmpty()
                                       ? data.definition.toJson()
                                       : data.invalidDefinitionJson,
                                   ids);
            continue;
        }
        tlab::collectAssetRefs(Project::saveTextureJson(t), ids);
    }
    // Scenes: their models and environments.
    for (const auto& scene : savedScenes())
        tlab::collectAssetRefs(scene->toJson(), ids);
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
    for (const auto& scene : scenes) {
        for (const auto& object : scene->objects)
            if (object.mesh == ref)
                sites.append({nullptr, AssetRefSite::SceneMesh, scene->id, object.id});
        if (scene->environment == ref)
            sites.append({nullptr, AssetRefSite::SceneEnvironment, scene->id, QString()});
    }
    return sites;
}

QString TextureDocument::refAt(const AssetRefSite& site) const
{
    const auto& t = site.texture;
    switch (site.kind) {
    case AssetRefSite::SceneMesh:
    case AssetRefSite::SceneEnvironment: {
        auto scene = sceneById(site.owner);
        if (!scene)
            return QString();
        if (site.kind == AssetRefSite::SceneEnvironment)
            return scene->environment;
        const SceneObject* object = scene->object(site.key);
        return object ? object->mesh : QString();
    }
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
        if (site.kind == AssetRefSite::SceneMesh || site.kind == AssetRefSite::SceneEnvironment) {
            // Cleared: back to the scene's built-in default.
            if (auto scene = sceneById(site.owner)) {
                PresentationScene data = *scene;
                const PresentationScene defaults;
                if (site.kind == AssetRefSite::SceneMesh) {
                    if (SceneObject* object = data.object(site.key))
                        object->mesh = ref.isEmpty() ? SceneObject().mesh : ref;
                }
                else
                    data.environment = ref.isEmpty() ? defaults.environment : ref;
                setSceneData(scene, data);
            }
            continue;
        }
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
        default:
            continue;
        }
        if (!touched.contains(t))
            touched.append(t);
    }
    if (!touched.isEmpty())
        emit assetRefsChanged(touched);
}

// --- presentation scenes ----------------------------------------------------

QString TextureDocument::newSceneId() const
{
    for (;;) {
        // Same alphabet and length rules as texture ids.
        const QString id = QStringLiteral("scn_") + tlab::newTextureId().mid(4);
        if (!sceneById(id))
            return id;
    }
}

void TextureDocument::ensureScene()
{
    if (scenes.isEmpty())
        scenes.append(ScenePtr::create(PresentationScene::preview()));
    QSet<QString> taken;
    for (const auto& scene : scenes) {
        if (scene->id.isEmpty() || taken.contains(scene->id) ||
            !tlab::isValidTextureId(scene->id))
            scene->id = newSceneId();
        taken.insert(scene->id);
    }
    if (!activeScene || !scenes.contains(activeScene))
        activeScene = scenes.first();
}

ScenePtr TextureDocument::sceneById(const QString& id) const
{
    for (const auto& scene : scenes)
        if (scene->id == id)
            return scene;
    return {};
}

QString TextureDocument::uniqueSceneName(const QString& base, const ScenePtr& except) const
{
    const QString trimmed = base.trimmed().isEmpty() ? QStringLiteral("Scene") : base.trimmed();
    auto taken = [&](const QString& name) {
        return std::any_of(scenes.begin(), scenes.end(), [&](const auto& s) {
            return s != except && s->name.compare(name, Qt::CaseInsensitive) == 0;
        });
    };
    if (!taken(trimmed))
        return trimmed;
    for (int n = 2;; ++n) {
        const QString candidate = QStringLiteral("%1 %2").arg(trimmed).arg(n);
        if (!taken(candidate))
            return candidate;
    }
}

QList<ScenePtr> TextureDocument::savedScenes() const
{
    QList<ScenePtr> list;
    for (const auto& scene : scenes)
        if (!scene->implicit)
            list.append(scene);
    return list;
}

void TextureDocument::insertScene(int index, const ScenePtr& scene)
{
    scenes.insert(qBound(0, index, int(scenes.size())), scene);
    emit scenesChanged();
}

void TextureDocument::removeScene(const ScenePtr& scene)
{
    if (!scenes.removeOne(scene))
        return;
    const bool wasActive = activeScene == scene;
    ensureScene();
    emit scenesChanged();
    if (wasActive)
        emit activeSceneChanged();
}

void TextureDocument::setSceneData(const ScenePtr& scene, const PresentationScene& data)
{
    const QString id = scene->id;
    *scene = data;
    scene->id = id;
    emit sceneChanged(scene);
}

void TextureDocument::setSceneCover(const QString& sceneId, const QByteArray& png)
{
    if (sceneCovers.value(sceneId) == png)
        return;
    if (png.isEmpty())
        sceneCovers.remove(sceneId);
    else
        sceneCovers.insert(sceneId, png);
    emit sceneCoverChanged(sceneId);
}

QByteArray TextureDocument::galleryCover() const
{
    const auto saved = savedScenes();
    if (activeScene && saved.contains(activeScene) && sceneCovers.contains(activeScene->id))
        return sceneCovers.value(activeScene->id);
    for (const auto& scene : saved)
        if (sceneCovers.contains(scene->id))
            return sceneCovers.value(scene->id);
    return QByteArray();
}

void TextureDocument::setActiveScene(const ScenePtr& scene)
{
    if (!scene || scene == activeScene || !scenes.contains(scene))
        return;
    activeScene = scene;
    emit activeSceneChanged();
}
