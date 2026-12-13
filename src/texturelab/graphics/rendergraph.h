#pragma once

// The renderer's side of a texture graph (spec §A6.2, §A7.1). The edit model
// (TextureProject, TextureNode) says what to render; a RenderGraph holds what
// has been rendered: each node's output textures, its program, and which
// revision and inputs those textures were made from. Nodes are addressed by
// id, so a node recreated with the same id (undo of a delete) keeps its
// textures.

#include <QList>
#include <QMap>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QWeakPointer>

class QOpenGLFramebufferObject;
class QOpenGLShaderProgram;
class TextureNode;
class TextureProject;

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

    // A port's texture; the first port's for an empty name.
    QOpenGLFramebufferObject* output(const QString& port = QString()) const
    {
        return outputs.value(port.isEmpty() ? ports.value(0) : port);
    }
    bool hasResources() const { return output() && program; }
};

struct RenderGraph {
    QWeakPointer<TextureProject> project;
    // By id, in the same order as TextureProject::nodes.
    QMap<QString, RenderNode> nodes;
};
