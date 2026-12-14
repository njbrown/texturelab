#pragma once

// Create Texture from Selection (spec §A8): the selected nodes move into a
// new graph texture, used in their place by one @texture node. What fed
// the selection from outside comes in through @graphinput nodes; what the
// rest of the graph took from it (connections, texture channels) leaves
// through output nodes. Host variables linked into the selection become
// exposed variables of the new texture, and the node's matching
// parameters stay linked to them, so the result renders the same.
//
// One undo step on the texture's stack: undo puts the nodes, connections,
// links and channels back and takes the new texture out of the document.
// The graph view follows through `SceneHooks` (none in tests): this lives
// in the core library, which doesn't know the node graph widgets.

#include "../models.h"

#include <QList>
#include <QMap>
#include <QStringList>
#include <QUndoCommand>

#include <functional>

class TextureRenderer;
class TextureDocument;

class ExtractTextureCommand : public QUndoCommand {
public:
    struct SceneHooks {
        std::function<void(const TextureNodePtr&)> addNode;
        std::function<void(const QString& nodeId)> removeNode;
        std::function<void(const QString& leftId, const QString& leftOutput,
                           const QString& rightId, const QString& rightInput)>
            connect;
    };

    // The nodes of `nodeIds` that can move: not the texture's own outputs
    // or graph inputs, which stay its interface. None when the selection
    // routes out through other nodes and back in (see routesOutside).
    static QStringList extractable(const TextureProjectPtr& project,
                                   const QStringList& nodeIds);
    // Some path leaves `ids` and comes back into them through nodes outside:
    // the new node would feed itself, a cycle.
    static bool routesOutside(const TextureProjectPtr& project, const QStringList& ids);

    ExtractTextureCommand(TextureDocument* document, TextureProjectPtr project,
                          SceneHooks scene, TextureRenderer* renderer,
                          const QStringList& nodeIds, const QString& name);

    void redo() override;
    void undo() override;

    // False when nothing in the selection could move.
    bool isValid() const { return !_moved.isEmpty(); }
    TextureProjectPtr texture() const { return _texture; }
    QString instanceId() const { return _instance ? _instance->id : QString(); }

private:
    struct Link {
        QString leftNodeId, leftOutput, rightNodeId, rightInput;
    };
    struct VarLink {
        QString variableId, nodeId, propName;
    };

    void connect(const Link& link);
    void addToScene(const TextureNodePtr& node);
    void removeFromHost(const QString& nodeId);
    void refresh(const QList<TextureNodePtr>& dirty);

    TextureDocument* _document;
    TextureProjectPtr _project;
    SceneHooks _scene;
    TextureRenderer* _renderer;

    TextureProjectPtr _texture;
    TextureNodePtr _instance;

    // The host as it was: its node objects (put back by undo), every
    // connection touching them, their variable links and the channels.
    QList<TextureNodePtr> _moved;
    QList<Link> _cutLinks;
    QList<VarLink> _cutVarLinks;
    QMap<TextureChannel, ChannelRef> _channelsBefore;

    // The host after: the instance's connections and variable links.
    QList<Link> _instanceLinks;
    QList<VarLink> _instanceVarLinks;
    QMap<TextureChannel, ChannelRef> _channelsAfter;
};
