#include "addnodecommand.h"

#include "../graphics/texturerenderer.h"
#include "../libraries/library.h"
#include "../telemetry.h"
#include "graph/scene.h"
#include "../document.h"
#include "../graphnodes.h"
#include "../textureinstancenode.h"

#include <QUuid>

static QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

static void addNodeToScene(nodegraph::ScenePtr scene, const TextureNodePtr& node)
{
    scene->addNode(createGraphNode(node));
}

AddNodeCommand::AddNodeCommand(TextureProjectPtr project,
                               nodegraph::ScenePtr scene,
                               TextureRenderer* renderer,
                               const QString& typeName,
                               QVector2D pos)
    : QUndoCommand(QString("Add %1 Node").arg(typeName))
    , _project(project)
    , _scene(scene)
    , _renderer(renderer)
    , _typeName(typeName)
    , _pos(pos)
    , _nodeId(newId())
{}

void AddNodeCommand::useShader(TextureDocument* document,
                               const TextureProjectPtr& shader, bool addTexture)
{
    _document = document;
    _shader = shader;
    _addShaderTexture = addTexture;
    _typeName = QLatin1String(TextureInstanceNode::kTypeName);
    setText(addTexture ? QStringLiteral("Add Custom Shader")
                       : QStringLiteral("Add %1 Node").arg(shader->name));
}

void AddNodeCommand::redo()
{
    if (_shader && _addShaderTexture && _document &&
        !_document->textures.contains(_shader))
        _document->insertTexture(int(_document->textures.size()), _shader);

    auto node = _project->library->createNode(_typeName);
    node->id  = _nodeId;
    node->pos = _pos;
    if (_shader && node->isTextureInstance())
        static_cast<TextureInstanceNode*>(node.data())->refTextureId = _shader->textureId;
    _project->addNode(node);
    addNodeToScene(_scene, node);
    Telemetry::breadcrumb("graph.node", "node added",
                          {{"node_count", (int64_t)_project->nodes.size()}});
    Telemetry::setTag("project.node_count",
                      std::to_string(_project->nodes.size()));
    if (_renderer)
        _renderer->update();
}

void AddNodeCommand::undo()
{
    auto sceneNode = _scene->getNodeById(_nodeId);
    if (sceneNode)
        _scene->removeNode(sceneNode);

    // also drops the node's connections, marking every downstream chain dirty
    _project->removeNode(_nodeId);
    if (_shader && _addShaderTexture && _document)
        _document->removeTexture(_shader);
    Telemetry::breadcrumb("graph.node", "node add undone",
                          {{"node_count", (int64_t)_project->nodes.size()}});
    Telemetry::setTag("project.node_count",
                      std::to_string(_project->nodes.size()));
    if (_renderer)
        _renderer->update();
}
