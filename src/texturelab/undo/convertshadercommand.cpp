#include "convertshadercommand.h"

#include "../document.h"
#include "../graphics/texturerenderer.h"
#include "../graphnodes.h"
#include "../libraries/library.h"
#include "../textureinstancenode.h"
#include "../variables.h"
#include "graph/scene.h"

ConvertShaderCommand::ConvertShaderCommand(TextureDocument* document,
                                           TextureProjectPtr project,
                                           nodegraph::ScenePtr scene,
                                           TextureRenderer* renderer,
                                           const QString& nodeId,
                                           TextureProjectPtr shader,
                                           shaderconvert::Conversion conversion)
    : _document(document)
    , _project(project)
    , _scene(scene)
    , _renderer(renderer)
    , _shader(shader)
    , _conversion(std::move(conversion))
    , _nodeId(nodeId)
{
    setText(QStringLiteral("Convert to Custom Shader"));

    auto node = _project->getNodeById(nodeId);
    if (!node)
        return;
    _typeName = node->typeName;
    _title = node->title;
    _exportName = node->exportName;
    _randomSeed = node->randomSeed;
    _pos = node->pos;
    if (auto gnode = _scene ? _scene->getNodeById(nodeId) : nullptr)
        _pos = QVector2D(gnode->getCenter());
    for (auto it = node->props.cbegin(); it != node->props.cend(); ++it)
        if (it.value())
            _props[it.key()] = it.value()->toJsonValue();
    _overrides = shaderconvert::overridesFor(_conversion, node);

    for (const auto& con : std::as_const(_project->connections)) {
        if (!con || (con->leftNode != node && con->rightNode != node))
            continue;
        _links.append({con->id, con->leftNode->id,
                       con->leftNodeOutputName.isEmpty() ? QStringLiteral("output")
                                                         : con->leftNodeOutputName,
                       con->rightNode->id, con->rightNodeInputName});
    }
    for (const auto& var : std::as_const(_project->variables))
        for (const auto& link : var->links)
            if (link.nodeId == nodeId)
                _varLinks.append({var->id, link.propName});
}

void ConvertShaderCommand::removeNode()
{
    for (auto key : _project->connections.keys()) {
        auto con = _project->connections.value(key);
        if (con && ((con->leftNode && con->leftNode->id == _nodeId) ||
                    (con->rightNode && con->rightNode->id == _nodeId)))
            _project->removeConnection(con);
    }
    if (auto gnode = _scene->getNodeById(_nodeId))
        _scene->removeNode(gnode);
    // Texture channels stay: the node keeps its id.
    _project->removeVariableLinksForNode(_nodeId);
    _project->nodes.remove(_nodeId);
}

void ConvertShaderCommand::placeNode(const TextureNodePtr& node,
                                     const QList<Link>& links,
                                     const QList<VarLink>& varLinks)
{
    _project->addNode(node);
    _scene->addNode(createGraphNode(node));

    for (const auto& l : links) {
        auto left = _project->getNodeById(l.leftNodeId);
        auto right = _project->getNodeById(l.rightNodeId);
        if (!left || !right)
            continue;
        _project->addConnection(left, l.leftOutput, right, l.rightInput);
        auto leftG = _scene->getNodeById(l.leftNodeId);
        auto rightG = _scene->getNodeById(l.rightNodeId);
        if (leftG && rightG)
            _scene->connectNodes(leftG, l.leftOutput, rightG, l.rightInput);
    }
    // A @texture node binds before its connections exist; bind again so
    // the wired inputs are known.
    if (node->isTextureInstance() && _document)
        _document->bindInstance(_project, node);

    for (const auto& v : varLinks) {
        auto var = _project->getVariableById(v.variableId);
        if (var && node->props.contains(v.propName))
            var->links.append({_nodeId, v.propName});
    }
    _project->markNodeAsDirty(node);
    if (_renderer)
        _renderer->update();
}

void ConvertShaderCommand::redo()
{
    if (_typeName.isEmpty())
        return;
    if (_document && !_document->textures.contains(_shader))
        _document->insertTexture(int(_document->textures.size()), _shader);

    removeNode();

    auto node = shaderconvert::makeInstance(_conversion, {}, _shader->textureId);
    node->id = _nodeId;
    node->pos = _pos;
    node->exportName = _exportName;
    node->randomSeed = _randomSeed;
    static_cast<TextureInstanceNode*>(node.data())->setOverrides(_overrides);

    QList<Link> links = _links;
    for (auto& l : links) {
        if (l.rightNodeId == _nodeId)
            l.rightInput = _conversion.inputIds.value(l.rightInput, l.rightInput);
        if (l.leftNodeId == _nodeId)
            l.leftOutput = QStringLiteral("output");
    }
    QList<VarLink> varLinks = _varLinks;
    for (auto& v : varLinks)
        v.propName = _conversion.paramIds.value(v.propName, v.propName);

    placeNode(node, links, varLinks);
}

void ConvertShaderCommand::undo()
{
    if (_typeName.isEmpty())
        return;
    removeNode();

    auto node = _project->library->createNode(_typeName);
    node->id = _nodeId;
    node->pos = _pos;
    node->exportName = _exportName;
    node->randomSeed = _randomSeed;
    for (auto it = _props.constBegin(); it != _props.constEnd(); ++it)
        if (auto* prop = node->getProp(it.key()))
            prop->fromJsonValue(it.value());
    placeNode(node, _links, _varLinks);

    if (_document && _document->textures.contains(_shader))
        _document->removeTexture(_shader);
}

RetargetShaderCommand::RetargetShaderCommand(TextureDocument* document,
                                             TextureProjectPtr project,
                                             TextureRenderer* renderer,
                                             const QString& nodeId,
                                             TextureProjectPtr copy,
                                             std::function<void()> changed)
    : _document(document)
    , _project(project)
    , _renderer(renderer)
    , _nodeId(nodeId)
    , _copy(copy)
    , _changed(std::move(changed))
{
    setText(QStringLiteral("Duplicate as New Shader"));
    auto node = _project->getNodeById(nodeId);
    if (node && node->isTextureInstance())
        _fromId = static_cast<TextureInstanceNode*>(node.data())->refTextureId;
}

void RetargetShaderCommand::point(const QString& shaderId)
{
    auto node = _project->getNodeById(_nodeId);
    if (!node || !node->isTextureInstance())
        return;
    auto* instance = static_cast<TextureInstanceNode*>(node.data());
    // The props hold the node's values; carry them over as overrides (the
    // copy has the same parameter ids).
    instance->setOverrides(instance->overrides());
    instance->refTextureId = shaderId;
    if (_document)
        _document->bindInstance(_project, node);
    _project->markNodeAsDirty(node);
    if (_renderer)
        _renderer->update();
    if (_changed)
        _changed();
}

void RetargetShaderCommand::redo()
{
    if (_fromId.isEmpty())
        return;
    if (_document && !_document->textures.contains(_copy))
        _document->insertTexture(int(_document->textures.size()), _copy);
    point(_copy->textureId);
}

void RetargetShaderCommand::undo()
{
    if (_fromId.isEmpty())
        return;
    point(_fromId);
    if (_document && _document->textures.contains(_copy))
        _document->removeTexture(_copy);
}
