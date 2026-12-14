#include "extracttexturecommand.h"

#include "../document.h"
#include "../graphics/texturerenderer.h"
#include "../graphinputnode.h"
#include "../libraries/library.h"
#include "../package/tlab.h"
#include "../project.h"
#include "../textureinstancenode.h"
#include "../variables.h"

#include <QJsonArray>
#include <QSet>

#include <algorithm>
#include <limits>

namespace {
// How far the new graph inputs and outputs sit from the moved nodes.
constexpr float kPortGap = 250.0f;

QString outputOf(const ConnectionPtr& con)
{
    return con->leftNodeOutputName.isEmpty() ? QStringLiteral("output")
                                             : con->leftNodeOutputName;
}

QString uniqueIn(QStringList& taken, QString base)
{
    if (base.trimmed().isEmpty())
        base = QStringLiteral("input");
    QString name = base;
    for (int i = 2; taken.contains(name); ++i)
        name = QStringLiteral("%1 %2").arg(base).arg(i);
    taken << name;
    return name;
}
} // namespace

QStringList ExtractTextureCommand::extractable(const TextureProjectPtr& project,
                                               const QStringList& nodeIds)
{
    QStringList ids;
    for (const auto& id : nodeIds) {
        auto node = project->getNodeById(id);
        if (!node || ids.contains(id) || node->typeName == QLatin1String("output") ||
            node->typeName == QLatin1String(GraphInputNode::kTypeName))
            continue;
        ids << id;
    }
    if (routesOutside(project, ids))
        return {};
    return ids;
}

bool ExtractTextureCommand::routesOutside(const TextureProjectPtr& project,
                                          const QStringList& ids)
{
    // From what the selection feeds outside it, downstream through nodes
    // outside it: reaching the selection again means the new node would
    // feed itself (A -> B -> C with A and C taken makes B <-> instance).
    const QSet<QString> inside(ids.cbegin(), ids.cend());
    QStringList todo;
    for (const auto& con : std::as_const(project->connections))
        if (con && con->leftNode && con->rightNode && inside.contains(con->leftNode->id) &&
            !inside.contains(con->rightNode->id))
            todo << con->rightNode->id;
    QSet<QString> seen;
    while (!todo.isEmpty()) {
        const QString id = todo.takeLast();
        if (seen.contains(id))
            continue;
        seen.insert(id);
        for (const auto& con : std::as_const(project->connections)) {
            if (!con || !con->leftNode || !con->rightNode || con->leftNode->id != id)
                continue;
            if (inside.contains(con->rightNode->id))
                return true;
            todo << con->rightNode->id;
        }
    }
    return false;
}

ExtractTextureCommand::ExtractTextureCommand(TextureDocument* document,
                                             TextureProjectPtr project,
                                             SceneHooks scene,
                                             TextureRenderer* renderer,
                                             const QStringList& nodeIds,
                                             const QString& name)
    : _document(document)
    , _project(project)
    , _scene(std::move(scene))
    , _renderer(renderer)
{
    setText(QStringLiteral("Create Texture from Selection"));
    const QStringList ids = extractable(project, nodeIds);
    if (ids.isEmpty())
        return;
    const QSet<QString> moving(ids.cbegin(), ids.cend());
    for (const auto& id : ids)
        _moved << project->getNodeById(id);

    // The boundary. Sources outside feeding the selection, and ports of the
    // selection used outside it, each keyed by (node, port) in first-seen
    // order so one source feeding several nodes is one graph input.
    using Port = QPair<QString, QString>;
    QList<Port> inPorts, outPorts;
    QMultiHash<Port, Link> inUses, outUses;
    QSet<QString> feedsInside;
    for (const auto& con : std::as_const(project->connections)) {
        if (!con || !con->leftNode || !con->rightNode)
            continue;
        const bool left = moving.contains(con->leftNode->id);
        const bool right = moving.contains(con->rightNode->id);
        if (!left && !right)
            continue;
        const Link link{con->leftNode->id, outputOf(con), con->rightNode->id,
                        con->rightNodeInputName};
        _cutLinks << link;
        const Port port{link.leftNodeId, link.leftOutput};
        if (left && right)
            feedsInside.insert(link.leftNodeId);
        else if (right) {
            if (!inPorts.contains(port))
                inPorts << port;
            inUses.insert(port, link);
        }
        else {
            if (!outPorts.contains(port))
                outPorts << port;
            outUses.insert(port, link);
        }
    }
    _channelsBefore = project->textureChannels;
    for (const auto& ref : std::as_const(project->textureChannels))
        if (moving.contains(ref.node) && !outPorts.contains(Port{ref.node, ref.port}))
            outPorts << Port{ref.node, ref.port};
    // Nothing used outside: the selection's last nodes are what it makes.
    if (outPorts.isEmpty())
        for (const auto& node : std::as_const(_moved))
            if (!feedsInside.contains(node->id))
                outPorts << Port{node->id, node->outputs.value(0, QStringLiteral("output"))};

    // The new texture: the host's file form cut down to the selection.
    QJsonObject json = Project::saveTextureJson(project);
    QJsonArray nodes, connections, variables;
    for (const auto& n : json["nodes"].toArray())
        if (moving.contains(n.toObject()["id"].toString()))
            nodes << n;
    for (const auto& c : json["connections"].toArray())
        if (moving.contains(c.toObject()["leftNodeId"].toString()) &&
            moving.contains(c.toObject()["rightNodeId"].toString()))
            connections << c;
    for (const auto& var : std::as_const(project->variables)) {
        QList<VariableLink> inside;
        for (const auto& link : var->links)
            if (moving.contains(link.nodeId)) {
                inside << link;
                _cutVarLinks << VarLink{var->id, link.nodeId, link.propName};
            }
        if (inside.isEmpty())
            continue;
        QJsonObject obj = var->toJson();
        QJsonArray links;
        for (const auto& link : inside)
            links << QJsonObject{{"nodeId", link.nodeId}, {"name", link.propName}};
        obj["linkedProperties"] = links;
        // The host sets it through the node, as it did through the variable.
        obj["exposed"] = true;
        variables << obj;
    }
    json["nodes"] = nodes;
    json["connections"] = connections;
    json["variables"] = variables;
    json.remove("variablePresets");
    // Node positions stay; the host's comments, frames and channels don't.
    QJsonObject positions;
    const QJsonObject allPositions = json["scene"].toObject()["nodes"].toObject();
    for (const auto& id : ids)
        positions[id] = allPositions[id];
    json["scene"] = QJsonObject{{"nodes", positions}};
    json.remove("editor");
    _texture = Project::loadTextureFromJson(json, nullptr, [document](const QString& id) {
        return document ? document->textureById(id) : TextureProjectPtr();
    });
    _texture->name = name;
    _texture->filePath = project->filePath;
    _texture->textureId = tlab::newTextureId();
    _texture->textureChannels.clear();

    // Place the interface around the moved nodes.
    float minX = std::numeric_limits<float>::max(), maxX = -minX;
    QVector2D center;
    for (const auto& node : std::as_const(_moved)) {
        minX = std::min(minX, node->pos.x());
        maxX = std::max(maxX, node->pos.x());
        center += node->pos;
    }
    center /= float(_moved.size());
    auto yOf = [&](const QString& id) {
        auto node = _texture->getNodeById(id);
        return node ? node->pos.y() : center.y();
    };

    auto* instance = new TextureInstanceNode();
    instance->refTextureId = _texture->textureId;
    instance->pos = center;
    // Inner seeds are the host's plus this offset: 0 renders as before.
    instance->randomSeed = 0;
    _instance = TextureNodePtr(instance);

    QStringList inputNames;
    for (const auto& port : std::as_const(inPorts)) {
        const auto uses = inUses.values(port);
        auto input = _texture->library->createNode(GraphInputNode::kTypeName);
        input->setProp("name", uniqueIn(inputNames, uses.last().rightInput));
        float y = 0;
        for (const auto& use : uses)
            y += yOf(use.rightNodeId);
        input->pos = QVector2D(minX - kPortGap, y / float(uses.size()));
        _texture->addNode(input);
        for (const auto& use : uses)
            _texture->addConnection(input, QStringLiteral("output"),
                                    _texture->getNodeById(use.rightNodeId), use.rightInput);
        _instanceLinks << Link{port.first, port.second, _instance->id, input->id};
    }

    QStringList outputNames;
    for (const auto& port : std::as_const(outPorts)) {
        auto source = _texture->getNodeById(port.first);
        QString base = source->title.isEmpty() ? source->typeName : source->title;
        if (source->outputs.size() > 1)
            base += QLatin1Char(' ') + port.second;
        auto output = _texture->library->createNode(QStringLiteral("output"));
        output->setProp("name", uniqueIn(outputNames, base));
        output->pos = QVector2D(maxX + kPortGap, source->pos.y());
        _texture->addNode(output);
        _texture->addConnection(source, port.second, output, QStringLiteral("image"));
        for (const auto& use : outUses.values(port))
            _instanceLinks << Link{_instance->id, output->id, use.rightNodeId, use.rightInput};
        // Every port leaving has an output node now; channels follow.
        for (auto it = project->textureChannels.cbegin(); it != project->textureChannels.cend();
             ++it)
            if (it.value() == ChannelRef(port.first, port.second))
                _channelsAfter[it.key()] = ChannelRef(_instance->id, output->id);
    }
    for (auto it = project->textureChannels.cbegin(); it != project->textureChannels.cend(); ++it)
        if (!moving.contains(it.value().node))
            _channelsAfter[it.key()] = it.value();

    for (const auto& obj : variables)
        _instanceVarLinks << VarLink{obj.toObject()["id"].toString(), _instance->id,
                                     obj.toObject()["id"].toString()};
}

void ExtractTextureCommand::connect(const Link& link)
{
    auto left = _project->getNodeById(link.leftNodeId);
    auto right = _project->getNodeById(link.rightNodeId);
    if (!left || !right)
        return;
    _project->addConnection(left, link.leftOutput, right, link.rightInput);
    if (_scene.connect)
        _scene.connect(link.leftNodeId, link.leftOutput, link.rightNodeId, link.rightInput);
}

void ExtractTextureCommand::addToScene(const TextureNodePtr& node)
{
    if (_scene.addNode)
        _scene.addNode(node);
}

void ExtractTextureCommand::removeFromHost(const QString& nodeId)
{
    for (const auto& key : _project->connections.keys()) {
        auto con = _project->connections.value(key);
        if (con && ((con->leftNode && con->leftNode->id == nodeId) ||
                    (con->rightNode && con->rightNode->id == nodeId)))
            _project->removeConnection(con);
    }
    if (_scene.removeNode)
        _scene.removeNode(nodeId);
    _project->removeVariableLinksForNode(nodeId);
    _project->nodes.remove(nodeId);
}

void ExtractTextureCommand::refresh(const QList<TextureNodePtr>& dirty)
{
    for (const auto& node : dirty)
        _project->markNodeAsDirty(node);
    if (_renderer)
        _renderer->update();
}

void ExtractTextureCommand::redo()
{
    if (!isValid())
        return;
    if (_document && !_document->textures.contains(_texture))
        _document->insertTexture(int(_document->textures.size()), _texture, false);
    if (_document)
        for (const auto& node : std::as_const(_texture->nodes))
            if (node->isTextureInstance())
                _document->bindInstance(_texture, node);

    for (const auto& node : std::as_const(_moved))
        removeFromHost(node->id);

    _project->addNode(_instance);
    if (_document)
        _document->bindInstance(_project, _instance);
    addToScene(_instance);
    for (const auto& link : std::as_const(_instanceLinks))
        connect(link);
    // Bound again now its inputs are wired.
    if (_document)
        _document->bindInstance(_project, _instance);

    for (const auto& v : std::as_const(_instanceVarLinks)) {
        auto var = _project->getVariableById(v.variableId);
        auto* prop = _instance->getProp(v.propName);
        if (!var || !prop)
            continue;
        var->links.append({v.nodeId, v.propName});
        var->writeTo(prop);
    }
    _project->textureChannels = _channelsAfter;
    refresh({_instance});
}

void ExtractTextureCommand::undo()
{
    if (!isValid())
        return;
    removeFromHost(_instance->id);

    for (const auto& node : std::as_const(_moved)) {
        _project->nodes[node->id] = node;
        addToScene(node);
    }
    for (const auto& link : std::as_const(_cutLinks))
        connect(link);
    for (const auto& v : std::as_const(_cutVarLinks))
        if (auto var = _project->getVariableById(v.variableId))
            var->links.append({v.nodeId, v.propName});
    _project->textureChannels = _channelsBefore;

    if (_document && _document->textures.contains(_texture))
        _document->removeTexture(_texture);
    refresh(_moved);
}
