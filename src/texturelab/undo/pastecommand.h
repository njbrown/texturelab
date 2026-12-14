#pragma once

#include "../clipboard.h"
#include "../models.h"
#include "../shadertexture.h"
#include <QPointF>
#include <QUndoCommand>

class TextureRenderer;

namespace nodegraph {
class Scene;
typedef QSharedPointer<Scene> ScenePtr;
} // namespace nodegraph

class PasteCommand : public QUndoCommand {
public:
    PasteCommand(TextureProjectPtr project,
                 nodegraph::ScenePtr scene,
                 TextureRenderer* renderer,
                 QPointF viewCenter);

    void redo() override;
    void undo() override;

    bool isEmpty() const;

private:
    void addNodeToScene(const TextureNodePtr& node);

    TextureProjectPtr _project;
    nodegraph::ScenePtr _scene;
    TextureRenderer* _renderer;

    QList<TextureNodePtr> _nodes;
    QList<ConnectionPtr> _connections;
    QList<CommentPtr> _comments;
    QList<FramePtr> _frames;
    QList<PastedVariableLink> _variableLinks;
    // Textures the pasted nodes use that the file didn't have: added with
    // the paste, removed by its undo.
    QList<TextureProjectPtr> _textures;
    // Shader libraries those textures include that the file didn't have.
    QList<ShaderLibrary> _libraries;
};
