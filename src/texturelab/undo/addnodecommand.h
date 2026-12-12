#pragma once

#include "../models.h"
#include <QUndoCommand>
#include <QVector2D>

class TextureRenderer;

namespace nodegraph {
class Scene;
typedef QSharedPointer<Scene> ScenePtr;
} // namespace nodegraph

class AddNodeCommand : public QUndoCommand {
public:
    AddNodeCommand(TextureProjectPtr project,
                   nodegraph::ScenePtr scene,
                   TextureRenderer* renderer,
                   const QString& typeName,
                   QVector2D pos);

    void redo() override;
    void undo() override;

    // The id the node gets, fixed when the command is made.
    QString nodeId() const { return _nodeId; }

    // Makes the node a @texture node using `shader`. With `addTexture`, the
    // shader texture is new: redo adds it to the document and undo takes it
    // out again, so "Add Custom Shader" is one step.
    void useShader(TextureDocument* document, const TextureProjectPtr& shader,
                   bool addTexture);

private:
    TextureProjectPtr _project;
    nodegraph::ScenePtr _scene;
    TextureRenderer* _renderer;
    QString _typeName;
    QVector2D _pos;
    QString _nodeId; // generated in constructor, reused on re-redo
    TextureDocument* _document = nullptr;
    TextureProjectPtr _shader;
    bool _addShaderTexture = false;
};
