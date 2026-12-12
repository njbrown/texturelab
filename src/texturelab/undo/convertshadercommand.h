#pragma once

// Convert to Custom Shader (spec §B3.5) as one undo step on the texture's
// stack: adds the new shader texture to the document and swaps the library
// node for a @texture node using it. The node keeps its id, position, seed,
// export name, connections, values and variable links; undo puts the
// library node back and takes the shader texture out again.

#include "../models.h"
#include "../shaderconvert.h"

#include <QJsonObject>
#include <QList>
#include <QUndoCommand>
#include <QVector2D>

#include <functional>

class TextureRenderer;
class TextureDocument;

namespace nodegraph {
class Scene;
typedef QSharedPointer<Scene> ScenePtr;
} // namespace nodegraph

class ConvertShaderCommand : public QUndoCommand {
public:
    // `shader` is the new shader texture holding `conversion`.
    ConvertShaderCommand(TextureDocument* document, TextureProjectPtr project,
                         nodegraph::ScenePtr scene, TextureRenderer* renderer,
                         const QString& nodeId, TextureProjectPtr shader,
                         shaderconvert::Conversion conversion);

    void redo() override;
    void undo() override;

    TextureProjectPtr shader() const { return _shader; }

private:
    struct Link {
        QString id, leftNodeId, leftOutput, rightNodeId, rightInput;
    };
    struct VarLink {
        QString variableId, propName;
    };

    void removeNode();
    void placeNode(const TextureNodePtr& node, const QList<Link>& links,
                   const QList<VarLink>& varLinks);

    TextureDocument* _document;
    TextureProjectPtr _project;
    nodegraph::ScenePtr _scene;
    TextureRenderer* _renderer;
    TextureProjectPtr _shader;
    shaderconvert::Conversion _conversion;

    QString _nodeId, _typeName, _title, _exportName;
    long _randomSeed = 0;
    QVector2D _pos;
    QJsonObject _props;      // the library node's values, by prop name
    QJsonObject _overrides;  // the same values for the @texture node
    QList<Link> _links;      // as the library node had them
    QList<VarLink> _varLinks;
};

// Duplicate as new shader (spec §B4.1): adds `copy` (a new shader texture)
// to the document and points one @texture node at it instead of its
// current shader, keeping the node's values. One undo step; undo points the
// node back and takes the copy out. `changed` runs after redo and undo
// (the graph widget redraws the node).
class RetargetShaderCommand : public QUndoCommand {
public:
    RetargetShaderCommand(TextureDocument* document, TextureProjectPtr project,
                          TextureRenderer* renderer, const QString& nodeId,
                          TextureProjectPtr copy, std::function<void()> changed);

    void redo() override;
    void undo() override;

private:
    void point(const QString& shaderId);

    TextureDocument* _document;
    TextureProjectPtr _project;
    TextureRenderer* _renderer;
    QString _nodeId, _fromId;
    TextureProjectPtr _copy;
    std::function<void()> _changed;
};
