#include "cleanupinstancecommand.h"

#include "../document.h"
#include "../graphics/texturerenderer.h"
#include "../textureinstancenode.h"
#include "graph/scene.h"

CleanUpInstanceCommand::CleanUpInstanceCommand(TextureDocument* document,
                                               TextureProjectPtr project,
                                               nodegraph::ScenePtr scene,
                                               TextureRenderer* renderer,
                                               const QString& nodeId,
                                               std::function<void()> sync)
    : _document(document)
    , _project(project)
    , _scene(scene)
    , _renderer(renderer)
    , _nodeId(nodeId)
    , _sync(std::move(sync))
{
    setText(QStringLiteral("Clean Up"));
}

void CleanUpInstanceCommand::redo()
{
    auto node = _project->getNodeById(_nodeId);
    if (!node || !node->isTextureInstance())
        return;
    auto* instance = static_cast<TextureInstanceNode*>(node.data());
    if (!_recorded) {
        // What's dangling now: wires into missing inputs, out of missing
        // outputs.
        const QStringList missingOut = instance->missingOutputs();
        for (const auto& con : std::as_const(_project->connections)) {
            if (!con->leftNode || !con->rightNode)
                continue;
            if ((con->rightNode == node && instance->isInputMissing(con->rightNodeInputName)) ||
                (con->leftNode == node && missingOut.contains(con->leftNodeOutputName)))
                _links.append({con->leftNode->id, con->leftNodeOutputName, con->rightNode->id,
                               con->rightNodeInputName});
        }
        _kept = instance->keptOverridesJson();
        _recorded = true;
    }
    for (const auto& l : std::as_const(_links)) {
        if (auto right = _scene ? _scene->getNodeById(l.right) : nodegraph::NodePtr())
            if (auto port = right->getInPortByName(l.rightInput))
                for (const auto& c : port->connections)
                    if (c->startPort && c->startPort->node && c->startPort->node.toStrongRef()->id() == l.left &&
                        c->startPort->name == l.leftOutput) {
                        _scene->removeConnection(c);
                        break;
                    }
        _project->removeConnection(l.left, l.right, l.rightInput);
    }
    instance->setKeptOverrides(QJsonObject());
    if (_document)
        _document->bindInstance(_project, node);
    _project->markNodeAsDirty(node);
    if (_sync)
        _sync();
    if (_renderer)
        _renderer->update();
}

void CleanUpInstanceCommand::undo()
{
    auto node = _project->getNodeById(_nodeId);
    if (!node || !node->isTextureInstance())
        return;
    auto* instance = static_cast<TextureInstanceNode*>(node.data());
    // Model first: the missing ports come back with the connections using
    // them, then the graph node gets them, then the wires.
    for (const auto& l : std::as_const(_links)) {
        auto left = _project->getNodeById(l.left);
        auto right = _project->getNodeById(l.right);
        if (left && right)
            _project->addConnection(left, l.leftOutput, right, l.rightInput);
    }
    instance->setKeptOverrides(_kept);
    if (_document)
        _document->bindInstance(_project, node);
    _project->markNodeAsDirty(node);
    if (_sync)
        _sync();
    for (const auto& l : std::as_const(_links)) {
        auto leftG = _scene ? _scene->getNodeById(l.left) : nodegraph::NodePtr();
        auto rightG = _scene ? _scene->getNodeById(l.right) : nodegraph::NodePtr();
        if (leftG && rightG)
            _scene->connectNodes(leftG, l.leftOutput, rightG, l.rightInput);
    }
    if (_renderer)
        _renderer->update();
}
