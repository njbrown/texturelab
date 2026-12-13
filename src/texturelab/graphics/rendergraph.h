#pragma once

// The renderer's side of a texture graph (spec §A6.2, §A7.1). The edit model
// (TextureProject, TextureNode) says what to render; a RenderGraph holds what
// has been rendered: each node's output textures, its program, and which
// revision and inputs those textures were made from. Nodes are addressed by
// id, so a node recreated with the same id (undo of a delete) keeps its
// textures.

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QWeakPointer>

#include <memory>

class QOpenGLFramebufferObject;
class QOpenGLShaderProgram;
class TextureNode;
class TextureProject;
struct InstanceExpansion;

// One connected input as it was when the node last rendered.
struct RenderInputState {
    QString port;
    QString upstreamId;
    // The upstream node's output feeding the port.
    QString upstreamPort;
    // The upstream node's generation: bumped every time it renders, so a
    // re-rendered input makes this node stale.
    quint64 generation = 0;

    bool operator==(const RenderInputState& o) const
    {
        return port == o.port && upstreamId == o.upstreamId &&
               upstreamPort == o.upstreamPort && generation == o.generation;
    }
    bool operator!=(const RenderInputState& o) const { return !(*this == o); }
};

struct RenderNode {
    QString id;
    // The edit-model node this renders. Rebound (same id, new object) when
    // undo recreates a node; the textures stay and the node renders again.
    QWeakPointer<TextureNode> node;
    const TextureNode* bound = nullptr;

    // Output textures by port, one per port of the node (spec §A7.2), and
    // the ports in the node's order.
    QMap<QString, QOpenGLFramebufferObject*> outputs;
    QStringList ports;
    int width = 0;
    int height = 0;

    // The program the node renders with. Built-in nodes take it from the
    // renderer's program cache under `programKey`; a @texture node uses its
    // shader texture's program (programKey empty, not owned).
    QOpenGLShaderProgram* program = nullptr;
    QByteArray programKey;
    // The shader source the program was built from, to notice a change.
    QString programSource;

    // What the outputs hold. generation 0 means never rendered.
    quint64 renderedRevision = 0;
    QList<RenderInputState> renderedInputs;
    int renderedWidth = 0;
    int renderedHeight = 0;
    quint64 generation = 0;

    // A graph texture used as a node (spec §A6.2): the copy of the texture
    // it renders from, and what the outputs were rendered from — the used
    // texture's signature (its nodes' revisions and connections, through
    // every texture it uses in turn) and the memo key shared by identical
    // instances.
    std::shared_ptr<InstanceExpansion> expansion;
    QByteArray renderedSignature;
    QByteArray memoKey;

    // A port's texture; the first port's for an empty name.
    QOpenGLFramebufferObject* output(const QString& port = QString()) const
    {
        return outputs.value(port.isEmpty() ? ports.value(0) : port);
    }
    bool hasResources() const { return output() && program; }
};

// A graph texture used as a node, ready to render (spec §A6.2): a copy of
// the texture holding the node's values in its exposed variables and the
// host's seed, the programs its nodes use, and the same for every graph
// texture it uses in turn.
struct InstanceExpansion {
    QSharedPointer<TextureProject> copy;
    // The used texture's signature when copied.
    QByteArray signature;
    // The values last written into the copy's variables, by variable id.
    QJsonObject appliedValues;
    // Program holders, by inner node id.
    QHash<QString, RenderNode> programs;
    // Nested graph instances, by inner node id.
    QHash<QString, std::shared_ptr<InstanceExpansion>> nested;
};

struct RenderGraph {
    QWeakPointer<TextureProject> project;
    // By id, in the same order as TextureProject::nodes.
    QMap<QString, RenderNode> nodes;
};
