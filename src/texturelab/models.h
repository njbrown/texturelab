#ifndef MODELS_H
#define MODELS_H

#include "gradient.h"
#include "variables.h"
#include <QEnableSharedFromThis>
#include <QList>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QSharedPointer>
#include <QString>
#include <QVector2D>
#include <QtOpenGL>
#include <memory>

class TextureProject;
class TextureNode;
class Comment;
class Frame;
class Connection;
typedef QSharedPointer<TextureProject> TextureProjectPtr;
typedef QSharedPointer<TextureNode> TextureNodePtr;
typedef QSharedPointer<Comment> CommentPtr;
typedef QSharedPointer<Frame> FramePtr;
typedef QSharedPointer<Connection> ConnectionPtr;

class Prop;
class PropertyGroup;
class Library;
class NodeTextureRenderer;
struct NodeRenderData;

class IntProp;
class FloatProp;
class BoolProp;
class EnumProp;
class ColorProp;
class StringProp;
class GradientProp;
class ImageProp;
class CurveProp;

enum class PackageFileType { Texture, Image };

enum class TextureChannel : int {
    None = 0,
    Albedo = 1,
    Normal = 2,
    Metalness = 3,
    Roughness = 4,
    Height = 5,
    Alpha = 6,
    AO = 7
};

struct ShaderTextureData;
class TextureDocument;

// A texture channel's source: a node's output port (spec §A5: editor
// textureChannels hold {node, port}).
struct ChannelRef {
    QString node;
    QString port = QStringLiteral("output");

    ChannelRef() = default;
    explicit ChannelRef(const QString& node,
                        const QString& port = QStringLiteral("output"))
        : node(node), port(port)
    {
    }
    bool isEmpty() const { return node.isEmpty(); }
    bool operator==(const ChannelRef& o) const { return node == o.node && port == o.port; }
    bool operator!=(const ChannelRef& o) const { return !(*this == o); }
};

// A graph texture holds nodes; a shader texture holds GLSL code and its
// interface (spec Part B) and is used in graphs through @texture nodes.
enum class TextureKind { Graph, Shader };

class ProjectFile {
public:
    QByteArray contents();
};

class TextureProject : public QEnableSharedFromThis<TextureProject> {
public:
    QString name = "untitled";
    int randomSeed = 0;
    int textureWidth = 1024;
    int textureHeight = 1024;

    // Channel -> the node output it shows.
    QMap<TextureChannel, ChannelRef> textureChannels;

    // Not owned: libraryForVersion()'s shared instance, or one the creator
    // keeps alive for as long as the project (createEmpty(library)).
    Library* library = nullptr;
    QString libraryVersion = "v4"; // currentLibVersion()

    QMap<QString, TextureNodePtr> nodes;
    QMap<QString, ConnectionPtr> connections;
    QMap<QString, CommentPtr> comments;
    QMap<QString, FramePtr> frames;

    // Exposed texture variables, in display order. See variables.h.
    QList<TextureVariablePtr> variables;
    // Named snapshots of the variables' values, and the one last applied.
    QList<VariablePreset> variablePresets;
    QString activePresetId;
    // Variable values as of the last load/save ("Saved values" in the UI).
    QMap<QString, QJsonValue> savedVariableValues;

    // What this build couldn't load from the file: nodes of types its library
    // doesn't have (a newer version's, or a typo), their positions and
    // connections, variable links into them, and top-level keys it doesn't
    // know. None of it is shown or rendered; Project::saveTexture writes it
    // back verbatim, so opening and saving a newer file loses nothing.
    struct Preserved {
        QJsonArray nodes;                       // full node objects
        QJsonObject positions;                  // node id -> scene position
        QJsonArray connections;                 // ones touching a kept node
        QMap<QString, QJsonArray> variableLinks; // variable id -> links
        QJsonObject keys;                       // unknown top-level keys
        QJsonObject sceneKeys;                  // unknown keys under "scene"
        QSet<QString> nodeIds;

        bool isEmpty() const { return nodes.isEmpty() && keys.isEmpty() && sceneKeys.isEmpty(); }
    } preserved;

    TextureKind kind = TextureKind::Graph;
    // The code and interface of a shader texture; null for a graph.
    QSharedPointer<ShaderTextureData> shader;
    bool isShader() const { return kind == TextureKind::Shader; }

    // The document this texture is in (set by TextureDocument), for nodes
    // that refer to other textures. Null for a texture on its own.
    TextureDocument* document = nullptr;

    // This texture's id in its document's package ("tex_…"; spec §A4).
    // Assigned by TextureDocument::ensureTextureIds when empty.
    QString textureId;
    // Keys on the texture's manifest entry other than id/name/path, written
    // back as they were read.
    QJsonObject packageEntry;

    TextureNodePtr getNodeById(const QString& id);
    ConnectionPtr getConnectionById(const QString& id);
    QVector<TextureNodePtr> getNodeDependencies(const QString& id);
    QVector<TextureNodePtr> getNodeRightOfNode(const QString& id);

    QString exportFilePattern = "${project}_${name}";
    QString exportDestination = "";
    QString filePath = nullptr;

    void addNode(const TextureNodePtr& node);

    // Removes the node along with every connection touching it and any
    // texture-channel assignment pointing at it. Downstream nodes are marked
    // dirty so they re-render without this node's output.
    void removeNode(const QString& id);

    // Adding or removing a connection marks the right node and everything
    // downstream of it dirty — callers don't need to do it themselves.
    // From the left node's `leftNodeOutput` port into `rightNodeInput`.
    ConnectionPtr addConnection(TextureNodePtr leftNode, const QString& leftNodeOutput,
                                TextureNodePtr rightNode, const QString& rightNodeInput);
    // From the left node's "output" port.
    ConnectionPtr addConnection(TextureNodePtr leftNode, TextureNodePtr rightNode,
                                QString rightNodeInput);

    // Connections and channels from `node` name its ports as it has them
    // now (see TextureNode::resolveOutput), and the node knows which ports
    // are used. Called when a node's outputs may have changed.
    void syncOutputUses(const TextureNodePtr& node);

    ConnectionPtr removeConnection(const QString& leftNode,
                                   const QString& rightNode,
                                   const QString& rightNodeInput);
    void removeConnection(ConnectionPtr con);
    void removeConnection(const QString& id);

    // Marks the node and every node downstream of it as needing a re-render.
    void markNodeAsDirty(const TextureNodePtr& node);

    // --- variables ---
    TextureVariablePtr getVariableById(const QString& id) const;
    // The variable a node prop is linked to, if any.
    TextureVariablePtr variableForProp(const QString& nodeId,
                                       const QString& propName) const;
    Prop* resolveProp(const QString& nodeId, const QString& propName);
    // Writes the variable's value into every linked prop and marks those
    // nodes (and everything downstream) dirty.
    void applyVariable(const TextureVariablePtr& var);
    // Drops every variable link pointing at this node.
    void removeVariableLinksForNode(const QString& nodeId);
    QStringList variableNames() const;
    VariablePreset* presetById(const QString& id);

    static TextureProjectPtr createEmpty(Library* library = nullptr);
};

class TextureNode : public QEnableSharedFromThis<TextureNode> {
public:
    QString id;
    QString typeName;
    QString title;

    QVector2D pos;

    QList<QString> inputs;
    // Output ports. One, "output", for every library node; shader nodes
    // and graph textures used as nodes can have several (spec §A7.2).
    QStringList outputs{QStringLiteral("output")};

    long randomSeed = 0;
    QString exportName;

    // Owned: the node deletes its props and groups. Nothing else may keep a
    // Prop* past the node (variables hold clones; the Properties panel's
    // widgets keep the node alive through their connections).
    QMap<QString, Prop*> props;
    QList<PropertyGroup*> propertyGroups;

    // Properties in the file this node type doesn't declare (written by a
    // newer TextureLab). Saved back as they were, so a round trip through
    // this build doesn't drop them.
    QJsonObject unknownProps;

    // Bumped by every edit that changes what the node renders. The renderer
    // re-renders a node whose revision differs from the one it last rendered
    // (spec §A7.1: render state lives in the renderer's RenderGraph, not
    // here). Revisions come from one global counter, so a node recreated
    // with the same id (undo) never matches an old render.
    quint64 revision = 0;
    void markDirty();

    // Metadata: the node's output is computed on the CPU (flood fill,
    // bevel). They render through a NodeTextureRenderer like any custom
    // node; this only says the GLSL converter can't use them.
    bool usesCpuProcessing = false;

    QString shaderSource;

    TextureNode();
    TextureNode(const TextureNode&) = delete;
    TextureNode& operator=(const TextureNode&) = delete;
    virtual ~TextureNode();

    virtual void init() {};

    // How an input port or prop is named in the shader. Built-in nodes use
    // their names; a @texture node keys ports and props by stable ids and
    // maps them to the shader's current GLSL names.
    virtual QString inputUniformName(const QString& port) const { return port; }
    virtual QString propUniformName(const QString& prop) const { return prop; }
    // What the graph shows for an input port.
    virtual QString inputLabel(const QString& port) const { return port; }
    // What the graph shows for an output port.
    virtual QString outputLabel(const QString& port) const { return port; }
    // The port a connection or channel naming `port` reads: "output" (the
    // file's default) and empty name a node's first output. A shader
    // instance keys its ports by output id, so its "output" is the first
    // output's id.
    virtual QString resolveOutput(const QString& port) const
    {
        if (outputs.contains(port))
            return port;
        if (port.isEmpty() || port == QLatin1String("output"))
            return outputs.value(0, QStringLiteral("output"));
        return port;
    }
    // How a file names `port`: "output" when it's the node's only output,
    // so single-output graphs keep the legacy form and need no feature.
    virtual QString fileOutputName(const QString& port) const
    {
        return outputs.size() == 1 && port == outputs.first() ? QStringLiteral("output")
                                                              : port;
    }
    // The output ports connections or channels use; ones the node no longer
    // has are drawn as missing (a shader instance whose shader dropped an
    // output).
    virtual void setUsedOutputs(const QSet<QString>& ports) { Q_UNUSED(ports); }
    virtual QStringList missingOutputs() const { return {}; }

    // Node kinds with a file form of their own (the format's `@` nodes)
    // read and write it here: after the props on load, after the common
    // keys on save. `nodeDef` is the node's object in the file or the
    // clipboard.
    virtual void readJson(const QJsonObject& nodeDef) { Q_UNUSED(nodeDef); }
    virtual void writeJson(QJsonObject& nodeDef) const { Q_UNUSED(nodeDef); }
    // A port kept only because a connection still uses it (the shader no
    // longer has it): drawn as missing, not rendered.
    virtual bool isInputMissing(const QString&) const { return false; }
    // A @texture node using a shader texture.
    virtual bool isTextureInstance() const { return false; }

    void addInput(const QString& inputName);

    void setProp(QString propName, QVariant value);

    Prop* getProp(QString propName);

    bool hasProp(QString propName);

    void setShaderSource(const QString& source) { shaderSource = source; }

    // Override to provide a custom renderer for multi-pass or non-standard
    // rendering. Called on the main thread during queueNextNodeToRender().
    // Return nullptr for standard single-pass rendering.
    virtual std::shared_ptr<NodeTextureRenderer> createRenderer()
    {
        return nullptr;
    }

    // Override to provide render-time data for the custom renderer.
    // Called on the main thread. Must not reference GPU resources.
    virtual std::shared_ptr<NodeRenderData> createRenderData()
    {
        return nullptr;
    }

    PropertyGroup* createGroup(const QString& name);

    // add prop functions
    IntProp* addIntProp(const QString& name, const QString& displayName,
                        int defaultVal = 1, int minVal = 1, int maxVal = 100,
                        int increment = 1);
    FloatProp* addFloatProp(const QString& name, const QString& displayName,
                            double defaultVal = 1, double minVal = 1,
                            double maxVal = 100, double increment = 1);
    BoolProp* addBoolProp(const QString& name, const QString& displayName,
                          bool defaultVal = false);
    EnumProp* addEnumProp(const QString& name, const QString& displayName,
                          QList<QString> defaultVal);
    ColorProp* addColorProp(const QString& name, const QString& displayName,
                            const QColor& defaultVal);
    StringProp* addStringProp(const QString& name, const QString& displayName,
                              const QString& defaultVal = "");

    GradientProp* addGradientProp(const QString& name,
                                  const QString& displayName,
                                  const Gradient& defaultVal);

    ImageProp* addImageProp(const QString& name, const QString& displayName);

    CurveProp* addCurveProp(const QString& name, const QString& displayName);
};

class Comment : public QEnableSharedFromThis<Comment> {
public:
    QString id;
    QString text;
    QVector2D pos;
};

class Frame : public QEnableSharedFromThis<Frame> {
public:
    QString id;
    QString text;
    QColor color = QColor(25, 0, 51);

    QVector2D pos;
    QVector2D size;
};

class Connection : public QEnableSharedFromThis<Connection> {
public:
    QString id;

    TextureNodePtr leftNode;
    TextureNodePtr rightNode;

    // The left node's output port ("output" unless it has several).
    QString leftNodeOutputName = QStringLiteral("output");
    QString rightNodeInputName;
};

#endif