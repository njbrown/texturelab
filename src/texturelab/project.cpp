#include "graphinputnode.h"
#include <QCryptographicHash>
#include "project.h"
#include "libraries/library.h"
#include "libraries/libraryversionmigrator.h"
#include "jsonutils.h"
#include "libraries/libversion.h"
#include "props.h"
#include "package/tlab.h"
#include "textureinstancenode.h"
#include "shadertexture.h"
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <algorithm>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QUuid>

// True if `node` is `target` or upstream of it in `texture`'s graph, i.e. a
// connection from target's output into node would close a cycle.
static bool feedsInto(const TextureProjectPtr& texture, const QString& node,
                      const QString& target)
{
    QSet<QString> visited;
    QStringList pending{target};
    while (!pending.isEmpty()) {
        QString current = pending.takeLast();
        if (current == node)
            return true;
        if (visited.contains(current))
            continue;
        visited.insert(current);
        for (const auto& con : texture->connections)
            if (con && con->leftNode && con->rightNode &&
                con->rightNode->id == current)
                pending.append(con->leftNode->id);
    }
    return false;
}

TextureProjectPtr Project::loadTexture(QString path)
{
    auto read = tlab::readFile(path);
    if (!read.ok)
        return TextureProjectPtr(nullptr);
    auto doc = loadDocument(read);
    auto texture = doc->entryTexture();
    texture->filePath = path;
    return texture;
}

TextureDocumentPtr Project::loadDocument(const tlab::ReadResult& read,
                                         QStringList* skippedTypes)
{
    auto doc = TextureDocument::create();
    doc->package = read.package;
    doc->shaderLibraries = read.shaderLibraries;

    // Shader textures first: graphs build their @texture nodes from them.
    QMap<QString, TextureProjectPtr> shaders;
    for (const auto& t : read.textures) {
        if (!t.isShader)
            continue;
        auto shader = createShaderTexture(t.shaderDefinition, t.shaderCode);
        shader->textureId = t.id;
        shader->packageEntry = t.entry;
        shader->name = t.name.isEmpty() ? QStringLiteral("Shader") : t.name;
        shader->document = doc.data();
        doc->resolveIncludesOf(shader);
        shaders.insert(t.id, shader);
    }
    // Graphs after the graphs they use, so a @texture node has its ports
    // and props before the host's variables link to them (cycles, which
    // bindAllInstances refuses, load in file order).
    QMap<QString, TextureProjectPtr> loaded = shaders;
    auto lookup = [&loaded](const QString& id) { return loaded.value(id); };
    QHash<QString, QStringList> uses;
    for (const auto& t : read.textures) {
        if (t.isShader)
            continue;
        for (const auto& v : t.graph.value("nodes").toArray()) {
            const QJsonObject n = v.toObject();
            if (n.value("typeName").toString() == QLatin1String(TextureInstanceNode::kTypeName))
                uses[t.id].append(n.value("ref").toObject().value("texture").toString());
        }
    }
    QList<int> order;
    {
        QSet<QString> done, visiting;
        std::function<void(int)> visit = [&](int i) {
            const auto& t = read.textures[i];
            if (done.contains(t.id) || visiting.contains(t.id))
                return;
            visiting.insert(t.id);
            for (const auto& id : uses.value(t.id))
                for (int j = 0; j < read.textures.size(); ++j)
                    if (read.textures[j].id == id && !read.textures[j].isShader)
                        visit(j);
            visiting.remove(t.id);
            done.insert(t.id);
            order.append(i);
        };
        for (int i = 0; i < read.textures.size(); ++i)
            if (!read.textures[i].isShader)
                visit(i);
    }
    QHash<QString, TextureProjectPtr> graphs;
    for (int i : order) {
        const auto& t = read.textures[i];
        QStringList skipped;
        auto texture = loadTextureFromJson(t.graph, &skipped, lookup);
        texture->textureId = t.id;
        texture->packageEntry = t.entry;
        if (!t.name.isEmpty())
            texture->name = t.name;
        if (skippedTypes)
            for (const auto& type : skipped)
                if (!skippedTypes->contains(type))
                    skippedTypes->append(type);
        texture->document = doc.data();
        loaded.insert(t.id, texture);
        graphs.insert(t.id, texture);
    }
    // In the file's order.
    for (const auto& t : read.textures)
        doc->textures.append(t.isShader ? shaders.value(t.id) : graphs.value(t.id));
    doc->entryTextureId = read.entryTextureId;
    doc->ensureTextureIds();
    // With every texture there: cycles and nesting checked (spec §A6.3).
    doc->bindAllInstances();
    doc->scenes = read.scenes;
    doc->sceneCovers = read.sceneCovers;
    doc->activeScene = doc->sceneById(read.activeSceneId);
    doc->ensureScene();
    if (auto entry = doc->entryTexture()) {
        doc->exportFilePattern = entry->exportFilePattern;
        doc->exportDestination = entry->exportDestination;
    }
    return doc;
}

TextureProjectPtr Project::createShaderTexture(const QJsonObject& definition,
                                               const QString& code)
{
    TextureProjectPtr texture(new TextureProject());
    texture->kind = TextureKind::Shader;
    texture->name = QStringLiteral("Shader");
    auto data = QSharedPointer<ShaderTextureData>::create();
    QList<ShaderProblem> problems;
    data->definition = ShaderDefinition::fromJson(definition, &problems);
    problems += data->definition.validate();
    if (!problems.isEmpty()) {
        // Hand-edited into something unusable: run on an empty interface
        // and keep the file's version for the save (spec §B3.1).
        data->invalidDefinitionJson = definition;
        data->loadProblems = problems;
        ShaderDefinition empty;
        empty.outputs = shadersource::filterTemplateDefinition().outputs;
        data->definition = empty;
    }
    data->code = code;
    texture->shader = data;
    return texture;
}

TextureDocumentPtr Project::loadDocumentFile(const QString& path)
{
    auto read = tlab::readFile(path);
    if (!read.ok)
        return {};
    auto doc = loadDocument(read);
    doc->filePath = path;
    doc->name = QFileInfo(path).completeBaseName();
    for (const auto& t : doc->textures)
        t->filePath = path;
    return doc;
}

void Project::bindShaderInstances(
    const TextureProjectPtr& texture,
    const std::function<TextureProjectPtr(const QString&)>& shaderLookup)
{
    for (const auto& node : std::as_const(texture->nodes)) {
        if (!node || !node->isTextureInstance())
            continue;
        auto* instance = static_cast<TextureInstanceNode*>(node.data());
        QSet<QString> connected;
        for (const auto& con : std::as_const(texture->connections))
            if (con->rightNode == node)
                connected.insert(con->rightNodeInputName);
        auto used = shaderLookup ? shaderLookup(instance->refTextureId)
                                 : TextureProjectPtr();
        // The final check (cycles, depth) is the document's, once every
        // texture is loaded.
        instance->bind(used, connected);
        texture->syncOutputUses(node);
    }
}

TextureProjectPtr Project::loadTextureFromJson(
    QJsonObject json, QStringList* skippedTypes,
    const std::function<TextureProjectPtr(const QString&)>& shaderLookup)
{
    TextureProjectPtr texture(new TextureProject());

    // Pick the library matching this JSON's own version, so legacy
    // typeNames (e.g. "floodfill", "bevel", "perlin3d") that no longer
    // exist in the current library still resolve instead of crashing.
    // Callers that want the file upgraded should run it through
    // LibraryVersionMigrator first and pass in the migrated JSON.
    LibVersion version = LibraryVersionMigrator(json).sourceVersion();
    Library* lib = createLibraryForVersion(version);
    texture->libraryVersion = libVersionToString(version);

    // scene objects
    auto sceneObj = json["scene"].toObject();
    auto sceneNodesObj = sceneObj["nodes"].toObject();

    // load nodes
    auto nodeArray = json["nodes"].toArray();
    for (auto item : nodeArray) {
        auto nodeDef = item.toObject();
        auto nodeName = nodeDef["typeName"].toString();
        auto node = lib->createNode(nodeName);
        // createNode returns null for an unknown/legacy typeName the resolved
        // library can't build; skip it rather than dereferencing null.
        if (!node) {
            if (skippedTypes)
                skippedTypes->append(nodeName);
            // Keep it for the save. A node without an id can't have
            // connections or a position, so there's nothing to keep.
            auto id = nodeDef["id"].toString();
            if (!id.isEmpty() && !texture->preserved.nodeIds.contains(id)) {
                texture->preserved.nodes.append(nodeDef);
                texture->preserved.nodeIds.insert(id);
                if (sceneNodesObj.contains(id))
                    texture->preserved.positions[id] = sceneNodesObj[id];
            }
            continue;
        }
        node->exportName = nodeDef["exportName"].toString("");
        node->id = nodeDef["id"].toString();
        node->randomSeed = jsonutils::getLong(nodeDef["randomSeed"]);

        // get position from scene
        // we're converging the scene and designer props into one
        auto sceneObj = sceneNodesObj[node->id].toObject();
        auto x = jsonutils::getFloat(sceneObj["x"]);
        auto y = jsonutils::getFloat(sceneObj["y"]);
        node->pos = QVector2D(x, y);

        // add props
        auto propObj = nodeDef["properties"].toObject();
        for (auto key : propObj.keys()) {
            auto prop = node->getProp(key);
            if (prop == nullptr) {
                node->unknownProps[key] = propObj[key];
                continue;
            }

            auto jsonProp = propObj[key];
            prop->fromJsonValue(jsonProp);
            // if (jsonProp.isObject())
            //     prop->fromJsonValue(jsonProp.toObject());
            // else
            //     prop->setValue(jsonProp.toVariant());
        }
        node->readJson(nodeDef);

        texture->nodes[node->id] = node;
    }

    // load connections
    auto conArray = json["connections"].toArray();
    for (auto item : conArray) {
        auto conObj = item.toObject();

        QString leftNodeId = conObj["leftNodeId"].toString();
        TextureNodePtr leftNode = texture->getNodeById(leftNodeId);

        QString rightNodeId = conObj["rightNodeId"].toString();
        TextureNodePtr rightNode = texture->getNodeById(rightNodeId);

        // Drop connections whose endpoints didn't load (unknown/legacy node
        // that was skipped, or a hand-edited/migrated file). Storing a
        // connection with a null endpoint would crash save/remove later.
        if (!leftNode || !rightNode) {
            // One end is a node kept for the save: keep the connection too.
            // (Its other end must exist, loaded or kept, or it's just junk.)
            const auto& kept = texture->preserved.nodeIds;
            if ((kept.contains(leftNodeId) || kept.contains(rightNodeId)) &&
                (leftNode || kept.contains(leftNodeId)) &&
                (rightNode || kept.contains(rightNodeId)))
                texture->preserved.connections.append(conObj);
            continue;
        }

        // Older builds allowed cycles, which never finish rendering. Drop
        // the connection that would close one.
        if (feedsInto(texture, rightNodeId, leftNodeId))
            continue;

        QString rightNodeInputId = conObj["rightNodeInput"].toString();
        // "output" when absent (spec §A5): every legacy node has one output.
        const QString leftOutput = conObj["leftNodeOutput"].toString("output");
        texture->addConnection(leftNode, leftOutput.isEmpty() ? QStringLiteral("output") : leftOutput,
                               rightNode, rightNodeInputId);
    }

    // load comments
    auto commentArray = sceneObj["comments"].toArray();
    for (auto item : commentArray) {
        auto obj = item.toObject();
        CommentPtr comment(new Comment());
        auto commentId = obj["id"].toString();
        comment->id = commentId.isEmpty()
                          ? QUuid::createUuid().toString(QUuid::WithoutBraces)
                          : commentId;
        comment->text = obj["text"].toString();
        comment->pos = QVector2D(jsonutils::getFloat(obj["x"]),
                                 jsonutils::getFloat(obj["y"]));
        texture->comments[comment->id] = comment;
    }

    // load frames
    auto frameArray = sceneObj["frames"].toArray();
    for (auto item : frameArray) {
        auto obj = item.toObject();
        FramePtr frame(new Frame());
        auto frameId = obj["id"].toString();
        frame->id = frameId.isEmpty()
                        ? QUuid::createUuid().toString(QUuid::WithoutBraces)
                        : frameId;
        frame->text = obj["title"].toString();
        frame->pos = QVector2D(jsonutils::getFloat(obj["x"]),
                               jsonutils::getFloat(obj["y"]));
        frame->size = QVector2D(jsonutils::getFloat(obj["width"], 300),
                                jsonutils::getFloat(obj["height"], 200));
        auto colorStr = obj["color"].toString();
        if (!colorStr.isEmpty())
            frame->color = QColor(colorStr);
        texture->frames[frame->id] = frame;
    }

    // Project-wide render settings. Older files have none: keep the defaults.
    // Only accept resolutions the toolbar offers (powers of two, 32..4096).
    int res = json["textureWidth"].toInt(texture->textureWidth);
    if (res >= 32 && res <= 4096 && (res & (res - 1)) == 0) {
        texture->textureWidth = res;
        texture->textureHeight = res;
    }
    texture->randomSeed = json["randomSeed"].toInt(texture->randomSeed);

    if (json["export"].isObject()) {
        auto exportObj = json["export"].toObject();
        texture->exportFilePattern =
            exportObj["filePattern"].toString("${project}_${name}");
        texture->exportDestination = exportObj["destination"].toString("");
    }

    if (json["editor"].isObject()) {
        auto editorObject = json["editor"].toObject();
        auto channels = editorObject["textureChannels"].toObject();
        for (auto key : channels.keys()) {
            TextureChannel channel = TextureChannel::None;
            if (key == "albedo")
                channel = TextureChannel::Albedo;
            else if (key == "normal")
                channel = TextureChannel::Normal;
            else if (key == "metalness")
                channel = TextureChannel::Metalness;
            else if (key == "roughness")
                channel = TextureChannel::Roughness;
            else if (key == "height")
                channel = TextureChannel::Height;
            else if (key == "alpha")
                channel = TextureChannel::Alpha;
            else if (key == "ao")
                channel = TextureChannel::AO;

            // A node id (legacy .texture), or {node, port} (.tlab, §A5).
            const auto value = channels[key];
            const QString nodeId = value.isObject()
                                       ? value.toObject()["node"].toString()
                                       : value.toString();
            QString port = value.isObject() ? value.toObject()["port"].toString() : QString();
            if (port.isEmpty())
                port = QStringLiteral("output");
            if (channel != TextureChannel::None && !nodeId.isEmpty())
                texture->textureChannels[channel] = ChannelRef(nodeId, port);
        }
    }

    // @texture nodes take their ports and props from their shader before
    // variables link to the props.
    bindShaderInstances(texture, shaderLookup);

    // Variables last: their links are validated against the loaded nodes.
    // Applying them makes linked props match the variable (the source of
    // truth) even in a hand-edited file.
    texture->variables = variables::fromJson(json["variables"].toArray());
    // validate() drops links whose node didn't load; keep the ones into
    // preserved nodes so the save can put them back.
    if (!texture->preserved.nodeIds.isEmpty()) {
        for (const auto& var : texture->variables) {
            if (!var)
                continue;
            for (const auto& link : var->links) {
                if (texture->preserved.nodeIds.contains(link.nodeId)) {
                    QJsonObject l;
                    l["nodeId"] = link.nodeId;
                    l["name"] = link.propName;
                    texture->preserved.variableLinks[var->id].append(l);
                }
            }
        }
    }
    variables::validate(texture->variables,
                        [&](const QString& nodeId, const QString& propName) {
                            return texture->resolveProp(nodeId, propName);
                        });
    for (const auto& var : texture->variables)
        texture->applyVariable(var);
    texture->variablePresets =
        variables::presetsFromJson(json["variablePresets"].toArray());
    texture->activePresetId = json["activePreset"].toString();
    if (!texture->presetById(texture->activePresetId))
        texture->activePresetId.clear();
    texture->savedVariableValues = variables::captureValues(texture->variables);

    texture->library = lib;

    // Top-level keys this version doesn't read: a newer version's, or the
    // Electron app's (appVersion). Written back as they were.
    static const QSet<QString> knownKeys = {
        "nodes",  "connections", "scene",     "libraryVersion",
        "textureWidth", "textureHeight", "randomSeed", "export",
        "editor", "variables", "variablePresets", "activePreset",
        // Recomputed from the graph (spec §A5): the graph wins.
        "interface"};
    for (auto it = json.begin(); it != json.end(); ++it)
        if (!knownKeys.contains(it.key()))
            texture->preserved.keys[it.key()] = it.value();
    static const QSet<QString> knownSceneKeys = {"nodes", "comments", "frames"};
    for (auto it = sceneObj.begin(); it != sceneObj.end(); ++it)
        if (!knownSceneKeys.contains(it.key()))
            texture->preserved.sceneKeys[it.key()] = it.value();

    return texture;
}

QByteArray Project::saveTexture(TextureProjectPtr texture)
{
    return QJsonDocument(tlab::inlineAssets(saveTextureJson(texture)).toObject())
        .toJson();
}

QJsonObject Project::saveTextureJson(TextureProjectPtr texture)
{
    QJsonObject json;

    // nodes
    QJsonArray nodeArray;
    for (auto& node : texture->nodes) {
        QJsonObject nodeDef;
        nodeDef["typeName"] = node->typeName;
        nodeDef["id"] = node->id;
        nodeDef["exportName"] = node->exportName;
        nodeDef["randomSeed"] = (double)node->randomSeed;

        QJsonObject propObj = node->unknownProps;
        for (auto key : node->props.keys()) {
            propObj[key] = node->props[key]->toJsonValue();
        }
        nodeDef["properties"] = propObj;
        node->writeJson(nodeDef);

        nodeArray.append(nodeDef);
    }
    // Nodes this build couldn't load, exactly as they were read. An id that
    // has since been reused by a loaded node (it can't be, ids are UUIDs, but
    // a hand-edited file could) keeps the loaded one.
    for (const auto& item : texture->preserved.nodes) {
        if (!texture->nodes.contains(item.toObject()["id"].toString()))
            nodeArray.append(item);
    }
    json["nodes"] = nodeArray;

    // scene (node positions, comments, frames)
    QJsonObject sceneObj;

    QJsonObject sceneNodesObj;
    for (auto& node : texture->nodes) {
        QJsonObject posObj;
        posObj["x"] = node->pos.x();
        posObj["y"] = node->pos.y();
        sceneNodesObj[node->id] = posObj;
    }
    for (auto it = texture->preserved.positions.begin();
         it != texture->preserved.positions.end(); ++it)
        if (!sceneNodesObj.contains(it.key()))
            sceneNodesObj[it.key()] = it.value();
    sceneObj["nodes"] = sceneNodesObj;

    QJsonArray commentArray;
    for (auto& comment : texture->comments) {
        QJsonObject obj;
        obj["id"] = comment->id;
        obj["text"] = comment->text;
        obj["x"] = comment->pos.x();
        obj["y"] = comment->pos.y();
        commentArray.append(obj);
    }
    sceneObj["comments"] = commentArray;

    QJsonArray frameArray;
    for (auto& frame : texture->frames) {
        QJsonObject obj;
        obj["id"] = frame->id;
        obj["title"] = frame->text;
        obj["color"] = frame->color.name(QColor::HexRgb);
        obj["x"] = frame->pos.x();
        obj["y"] = frame->pos.y();
        obj["width"] = frame->size.x();
        obj["height"] = frame->size.y();
        frameArray.append(obj);
    }
    sceneObj["frames"] = frameArray;
    for (auto it = texture->preserved.sceneKeys.begin();
         it != texture->preserved.sceneKeys.end(); ++it)
        if (!sceneObj.contains(it.key()))
            sceneObj[it.key()] = it.value();

    json["scene"] = sceneObj;

    // connections, in a stable order: they're keyed by an id made up fresh on
    // every load, so map order would reshuffle them on every save.
    QList<QJsonObject> conList;
    for (auto& con : texture->connections) {
        // Never serialize a connection with a missing endpoint (would crash on
        // the deref below and produce an unloadable file).
        if (!con || !con->leftNode || !con->rightNode)
            continue;
        QJsonObject conObj;
        conObj["leftNodeId"] = con->leftNode->id;
        // Only a port other than the default: a legacy .texture has none.
        const QString output = con->leftNode->fileOutputName(con->leftNodeOutputName);
        if (!output.isEmpty() && output != QLatin1String("output"))
            conObj["leftNodeOutput"] = output;
        conObj["rightNodeId"] = con->rightNode->id;
        conObj["rightNodeInput"] = con->rightNodeInputName;
        conList.append(conObj);
    }
    auto conKey = [](const QJsonObject& c) {
        return c["leftNodeId"].toString() + "\n" + c["leftNodeOutput"].toString() + "\n" +
               c["rightNodeId"].toString() + "\n" + c["rightNodeInput"].toString();
    };
    std::sort(conList.begin(), conList.end(),
              [&](const QJsonObject& a, const QJsonObject& b) {
                  return conKey(a) < conKey(b);
              });
    QJsonArray conArray;
    for (const auto& c : conList)
        conArray.append(c);
    // Connections touching a preserved node, as long as their other end is
    // still there (the user may have deleted the loaded node since).
    auto exists = [&](const QString& id) {
        return texture->preserved.nodeIds.contains(id) ||
               texture->nodes.contains(id);
    };
    for (const auto& item : texture->preserved.connections) {
        auto conObj = item.toObject();
        if (exists(conObj["leftNodeId"].toString()) &&
            exists(conObj["rightNodeId"].toString()))
            conArray.append(conObj);
    }
    json["connections"] = conArray;

    // library version this project's nodes/properties were saved against
    json["libraryVersion"] = texture->libraryVersion;

    // project-wide render settings
    json["textureWidth"] = texture->textureWidth;
    json["textureHeight"] = texture->textureHeight;
    json["randomSeed"] = texture->randomSeed;

    // export settings
    QJsonObject exportObj;
    exportObj["filePattern"] = texture->exportFilePattern;
    exportObj["destination"] = texture->exportDestination;
    json["export"] = exportObj;

    // editor texture channels
    QJsonObject channelsObj;
    for (auto it = texture->textureChannels.begin();
         it != texture->textureChannels.end(); ++it) {
        QString key;
        switch (it.key()) {
        case TextureChannel::Albedo:    key = "albedo";    break;
        case TextureChannel::Normal:    key = "normal";    break;
        case TextureChannel::Metalness: key = "metalness"; break;
        case TextureChannel::Roughness: key = "roughness"; break;
        case TextureChannel::Height:    key = "height";    break;
        case TextureChannel::Alpha:     key = "alpha";     break;
        case TextureChannel::AO:        key = "ao";        break;
        default: continue;
        }
        // The legacy form (a node id) for a node's only output.
        const auto channelNode = texture->nodes.value(it.value().node);
        const QString port =
            channelNode ? channelNode->fileOutputName(it.value().port) : it.value().port;
        if (port == QLatin1String("output"))
            channelsObj[key] = it.value().node;
        else
            channelsObj[key] = QJsonObject{{"node", it.value().node}, {"port", port}};
    }
    QJsonObject editorObj;
    editorObj["textureChannels"] = channelsObj;
    json["editor"] = editorObj;

    // Exposed variables. Linked props already hold the variables' values in
    // their node's "properties", so readers that ignore this key still render
    // the texture identically.
    auto variableArray = variables::toJson(texture->variables);
    if (!texture->preserved.variableLinks.isEmpty()) {
        for (int i = 0; i < variableArray.size(); ++i) {
            auto obj = variableArray[i].toObject();
            auto kept = texture->preserved.variableLinks.value(obj["id"].toString());
            if (kept.isEmpty())
                continue;
            auto links = obj["linkedProperties"].toArray();
            for (const auto& l : kept)
                links.append(l);
            obj["linkedProperties"] = links;
            variableArray[i] = obj;
        }
    }
    json["variables"] = variableArray;
    if (!texture->variablePresets.isEmpty()) {
        json["variablePresets"] = variables::presetsToJson(
            texture->variablePresets, texture->variables);
        if (!texture->activePresetId.isEmpty())
            json["activePreset"] = texture->activePresetId;
    }
    // Unknown top-level keys, unless this version now writes the key itself.
    for (auto it = texture->preserved.keys.begin();
         it != texture->preserved.keys.end(); ++it)
        if (!json.contains(it.key()))
            json[it.key()] = it.value();

    // What "Saved values" reverts to from now on.
    texture->savedVariableValues = variables::captureValues(texture->variables);

    return json;
}

QJsonObject Project::textureInterface(const TextureProject& texture)
{
    // Top to bottom as laid out in the graph, then by id: the order a host
    // node shows its ports in.
    QList<TextureNodePtr> graphInputs, outputs;
    for (const auto& node : texture.nodes) {
        if (!node)
            continue;
        if (node->typeName == QLatin1String(GraphInputNode::kTypeName))
            graphInputs.append(node);
        else if (node->typeName == QLatin1String("output"))
            outputs.append(node);
    }
    auto byPosition = [](const TextureNodePtr& a, const TextureNodePtr& b) {
        if (a->pos.y() != b->pos.y())
            return a->pos.y() < b->pos.y();
        if (a->pos.x() != b->pos.x())
            return a->pos.x() < b->pos.x();
        return a->id < b->id;
    };
    std::sort(graphInputs.begin(), graphInputs.end(), byPosition);
    std::sort(outputs.begin(), outputs.end(), byPosition);

    QJsonArray inputArray;
    for (const auto& node : graphInputs) {
        const auto* input = static_cast<const GraphInputNode*>(node.data());
        inputArray.append(QJsonObject{{"id", node->id},
                                      {"name", input->portName()},
                                      {"kind", GraphInputNode::kindName(input->kind())}});
    }

    // An output's kind follows the channel it's shown in, else what it
    // writes: one component is grayscale.
    QJsonArray outputArray;
    for (const auto& node : outputs) {
        TextureChannel channel = TextureChannel::None;
        for (auto it = texture.textureChannels.begin(); it != texture.textureChannels.end(); ++it)
            if (it.value().node == node->id)
                channel = it.key();
        auto* components = node->props.value("components");
        const bool single = components && components->getValue().toInt() >= 2;
        QString kind = QStringLiteral("color");
        if (channel == TextureChannel::Normal)
            kind = QStringLiteral("normal");
        else if (single || channel == TextureChannel::Height ||
                 channel == TextureChannel::Roughness || channel == TextureChannel::Metalness ||
                 channel == TextureChannel::AO || channel == TextureChannel::Alpha)
            kind = QStringLiteral("grayscale");
        auto* name = node->props.value("name");
        outputArray.append(QJsonObject{{"id", node->id},
                                       {"name", name ? name->getValue().toString() : QString()},
                                       {"kind", kind}});
    }

    // Exposed variables, in display order. An enum carries a hash of its
    // options, so a host can tell when they changed under it (§A6.1).
    QJsonArray parameterArray;
    for (const auto& var : texture.variables) {
        if (!var || !var->exposed)
            continue;
        QJsonObject parameter{{"id", var->id},
                              {"name", var->name()},
                              {"type", TextureVariable::typeToString(var->type)}};
        if (var->type == VariableType::Enum) {
            QStringList labels;
            for (const auto& option : var->effectiveOptions())
                labels << QString::number(option.index) + ':' + option.label;
            parameter.insert("optionsHash",
                             QString::fromLatin1(
                                 QCryptographicHash::hash(labels.join('\n').toUtf8(),
                                                          QCryptographicHash::Sha1)
                                     .toHex()));
        }
        parameterArray.append(parameter);
    }

    return QJsonObject{{"inputs", inputArray},
                       {"outputs", outputArray},
                       {"parameters", parameterArray}};
}
