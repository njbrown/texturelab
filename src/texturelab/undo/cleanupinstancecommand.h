#pragma once

#include "../models.h"
#include <QJsonObject>
#include <QUndoCommand>
#include <functional>

class TextureDocument;
class TextureRenderer;

namespace nodegraph {
class Scene;
typedef QSharedPointer<Scene> ScenePtr;
} // namespace nodegraph

// "Clean Up" on a @texture node (spec §A6.1): drops what interface drift
// left behind — connections to ports the used texture no longer has, and
// overrides for parameters it no longer has — on the host's undo stack.
// `sync` brings the graph node in line with the node's ports.
class CleanUpInstanceCommand : public QUndoCommand {
public:
    CleanUpInstanceCommand(TextureDocument* document, TextureProjectPtr project,
                           nodegraph::ScenePtr scene, TextureRenderer* renderer,
                           const QString& nodeId, std::function<void()> sync);

    void redo() override;
    void undo() override;

private:
    struct Link {
        QString left, leftOutput, right, rightInput;
    };
    TextureDocument* _document;
    TextureProjectPtr _project;
    nodegraph::ScenePtr _scene;
    TextureRenderer* _renderer;
    QString _nodeId;
    std::function<void()> _sync;
    QList<Link> _links;
    QJsonObject _kept;
    bool _recorded = false;
};
