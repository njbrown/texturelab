#include <atomic>
#include "document.h"
#include "models.h"
#include "libraries/library.h"
#include "libraries/libversion.h"
#include "props.h"
#include <QOpenGLFramebufferObject>
#include <QQueue>
#include <QRandomGenerator>
#include <QSet>
#include <algorithm>

TextureNodePtr TextureProject::getNodeById(const QString& id)
{
    // .value() (not operator[]): a read-only lookup must never default-insert a
    // null entry into the map, which the renderer would later dereference.
    return nodes.value(id);
}

ConnectionPtr TextureProject::getConnectionById(const QString& id)
{
    return connections.value(id);
}

QVector<TextureNodePtr> TextureProject::getNodeDependencies(const QString& id)
{
    auto node = nodes.value(id);

    QVector<TextureNodePtr> cons;
    for (auto con : connections) {
        if (con->rightNode == node) {
            auto depNode = con->leftNode;
            cons.append(depNode);
        }
    }

    return cons;
}

QVector<TextureNodePtr> TextureProject::getNodeRightOfNode(const QString& id)
{
    auto node = nodes.value(id);

    QVector<TextureNodePtr> cons;
    for (auto con : connections) {
        if (con->leftNode == node) {
            auto nextNode = con->rightNode;
            cons.append(nextNode);
        }
    }

    return cons;
}

void TextureProject::addNode(const TextureNodePtr& node)
{
    // todo: check if node already exists
    this->nodes[node->id] = node;
    // A @texture node takes its ports from the shader it uses.
    if (document && node->isTextureInstance())
        document->bindInstance(sharedFromThis(), node);
}

ConnectionPtr TextureProject::addConnection(TextureNodePtr leftNode,
                                            const QString& leftNodeOutput,
                                            TextureNodePtr rightNode,
                                            const QString& rightNodeInput)
{
    QSharedPointer<Connection> con(new Connection());
    con->id = createGuid();

    con->leftNode = leftNode;
    con->rightNode = rightNode;

    con->leftNodeOutputName =
        leftNode ? leftNode->resolveOutput(leftNodeOutput)
                 : (leftNodeOutput.isEmpty() ? QStringLiteral("output") : leftNodeOutput);
    con->rightNodeInputName = rightNodeInput;

    this->connections[con->id] = con;

    // the right node now has a different input, so it and everything
    // downstream of it must re-render
    markNodeAsDirty(rightNode);
    return con;
}

void TextureProject::syncOutputUses(const TextureNodePtr& node)
{
    if (!node)
        return;
    QSet<QString> used;
    for (const auto& con : std::as_const(connections)) {
        if (con->leftNode != node)
            continue;
        con->leftNodeOutputName = node->resolveOutput(con->leftNodeOutputName);
        used.insert(con->leftNodeOutputName);
    }
    for (auto it = textureChannels.begin(); it != textureChannels.end(); ++it) {
        if (it->node != node->id)
            continue;
        it->port = node->resolveOutput(it->port);
        used.insert(it->port);
    }
    node->setUsedOutputs(used);
}

ConnectionPtr TextureProject::addConnection(TextureNodePtr leftNode,
                                            TextureNodePtr rightNode,
                                            QString rightNodeInput)
{
    return addConnection(leftNode, QStringLiteral("output"), rightNode, rightNodeInput);
}

ConnectionPtr TextureProject::removeConnection(const QString& leftNode,
                                               const QString& rightNode,
                                               const QString& rightNodeInput)
{
    for (auto conKey : connections.keys()) {
        auto con = connections[conKey];

        if (!con || !con->leftNode || !con->rightNode)
            continue;

        if (con->leftNode->id == leftNode && con->rightNode->id == rightNode &&
            con->rightNodeInputName == rightNodeInput) {
            connections.remove(conKey);

            // the input is gone: the right node and its whole downstream
            // chain render from stale textures until they're re-rendered
            markNodeAsDirty(con->rightNode);

            return con;
        }
    }

    return ConnectionPtr(nullptr);
}

void TextureProject::removeConnection(ConnectionPtr con)
{
    if (!con)
        return;

    this->connections.remove(con->id);
    markNodeAsDirty(con->rightNode);
}

void TextureProject::removeConnection(const QString& id)
{
    auto con = connections.value(id);
    this->connections.remove(id);

    if (con)
        markNodeAsDirty(con->rightNode);
}

void TextureProject::removeNode(const QString& id)
{
    // remove every connection touching the node first — removeConnection()
    // marks each affected chain dirty so downstream nodes re-render without
    // this node's output
    for (auto key : connections.keys()) {
        auto con = connections.value(key);
        if (!con)
            continue;

        if ((con->leftNode && con->leftNode->id == id) ||
            (con->rightNode && con->rightNode->id == id))
            removeConnection(con);
    }

    // drop any texture-channel assignment for this node so its stale id can't
    // be looked up after deletion
    for (auto channel : textureChannels.keys()) {
        if (textureChannels.value(channel).node == id)
            textureChannels.remove(channel);
    }

    removeVariableLinksForNode(id);

    nodes.remove(id);
}

void TextureProject::markNodeAsDirty(const TextureNodePtr& node)
{
    if (!node)
        return;

    // visited guards two things: a diamond graph re-walking shared subtrees,
    // and a cyclic graph looping here forever
    QSet<QString> visited;
    visited.insert(node->id);

    QQueue<TextureNodePtr> queue;
    queue.enqueue(node);

    while (!queue.isEmpty()) {
        auto nextNode = queue.dequeue();
        nextNode->markDirty();

        auto list = getNodeRightOfNode(nextNode->id);
        for (auto item : list) {
            if (!item || visited.contains(item->id))
                continue;

            visited.insert(item->id);
            queue.enqueue(item);
        }
    }
}

TextureVariablePtr TextureProject::getVariableById(const QString& id) const
{
    for (const auto& var : variables)
        if (var->id == id)
            return var;
    return {};
}

TextureVariablePtr TextureProject::variableForProp(const QString& nodeId,
                                                   const QString& propName) const
{
    for (const auto& var : variables)
        if (var->hasLink(nodeId, propName))
            return var;
    return {};
}

Prop* TextureProject::resolveProp(const QString& nodeId,
                                  const QString& propName)
{
    auto node = nodes.value(nodeId);
    return node ? node->getProp(propName) : nullptr;
}

void TextureProject::applyVariable(const TextureVariablePtr& var)
{
    if (!var)
        return;
    for (const auto& link : var->links) {
        auto node = nodes.value(link.nodeId);
        if (!node)
            continue;
        auto prop = node->getProp(link.propName);
        if (!prop)
            continue;
        var->writeTo(prop);
        markNodeAsDirty(node);
    }
}

void TextureProject::removeVariableLinksForNode(const QString& nodeId)
{
    for (const auto& var : variables) {
        var->links.erase(std::remove_if(var->links.begin(), var->links.end(),
                                        [&](const VariableLink& l) {
                                            return l.nodeId == nodeId;
                                        }),
                         var->links.end());
    }
}

VariablePreset* TextureProject::presetById(const QString& id)
{
    for (auto& preset : variablePresets)
        if (preset.id == id)
            return &preset;
    return nullptr;
}

QStringList TextureProject::variableNames() const
{
    QStringList names;
    for (const auto& var : variables)
        names.append(var->name());
    return names;
}

TextureProjectPtr TextureProject::createEmpty(Library* library)
{
    auto project = new TextureProject();
    project->randomSeed = 0;
    if (library != nullptr)
        project->library = library;
    else
        project->library = libraryForVersion(currentLibVersion());

    return TextureProjectPtr(project);
}

TextureNode::TextureNode()
{
    id = createGuid();
    markDirty();
}

TextureNode::~TextureNode()
{
    qDeleteAll(props);
    props.clear();
    qDeleteAll(propertyGroups);
    propertyGroups.clear();
}

void TextureNode::markDirty()
{
    static std::atomic<quint64> counter{0};
    revision = ++counter;
}

void TextureNode::addInput(const QString& inputName)
{
    inputs.append(inputName);
}

void TextureNode::setProp(QString propName, QVariant value)
{
    if (props.contains(propName)) {
        props[propName]->setValue(value);
        markDirty();
    }
}

Prop* TextureNode::getProp(QString propName)
{
    if (props.contains(propName)) {
        return props[propName];
    }

    return nullptr;
}

bool TextureNode::hasProp(QString propName) { return props.contains(propName); }

PropertyGroup* TextureNode::createGroup(const QString& name)
{
    auto group = new PropertyGroup();
    group->name = name;
    this->propertyGroups.append(group);

    return group;
}

IntProp* TextureNode::addIntProp(const QString& name,
                                 const QString& displayName, int defaultVal,
                                 int minVal, int maxVal, int increment)
{
    auto prop = new IntProp();
    prop->name = name;
    prop->displayName = displayName;
    prop->minValue = minVal;
    prop->maxValue = maxVal;
    prop->step = increment;
    prop->value = defaultVal;
    prop->order = props.size();

    props[name] = prop;

    return prop;
}

FloatProp* TextureNode::addFloatProp(const QString& name,
                                     const QString& displayName,
                                     double defaultVal, double minVal,
                                     double maxVal, double increment)
{
    auto prop = new FloatProp();
    prop->name = name;
    prop->displayName = displayName;
    prop->minValue = minVal;
    prop->maxValue = maxVal;
    prop->step = increment;
    prop->value = defaultVal;
    prop->order = props.size();

    props[name] = prop;

    return prop;
}

BoolProp* TextureNode::addBoolProp(const QString& name,
                                   const QString& displayName, bool defaultVal)
{
    auto prop = new BoolProp();
    prop->name = name;
    prop->displayName = displayName;
    prop->value = defaultVal;
    prop->order = props.size();

    props[name] = prop;

    return prop;
}

EnumProp* TextureNode::addEnumProp(const QString& name,
                                   const QString& displayName,
                                   QList<QString> values)
{
    auto prop = new EnumProp();
    prop->name = name;
    prop->displayName = displayName;
    prop->values = values;
    prop->index = 0;
    prop->order = props.size();

    props[name] = prop;

    return prop;
}

ColorProp* TextureNode::addColorProp(const QString& name,
                                     const QString& displayName,
                                     const QColor& defaultVal)
{
    auto prop = new ColorProp();
    prop->name = name;
    prop->displayName = displayName;
    prop->value = defaultVal;
    prop->order = props.size();

    props[name] = prop;

    return prop;
}

StringProp* TextureNode::addStringProp(const QString& name,
                                       const QString& displayName,
                                       const QString& defaultVal)
{
    auto prop = new StringProp();
    prop->name = name;
    prop->displayName = displayName;
    prop->value = defaultVal;
    prop->order = props.size();

    props[name] = prop;

    return prop;
}

GradientProp* TextureNode::addGradientProp(const QString& name,
                                           const QString& displayName,
                                           const Gradient& defaultVal)
{
    auto prop = new GradientProp();
    prop->name = name;
    prop->displayName = displayName;
    prop->setValue(QVariant::fromValue(Gradient(defaultVal)));
    prop->order = props.size();

    props[name] = prop;

    return prop;
}

ImageProp* TextureNode::addImageProp(const QString& name,
                                     const QString& displayName)
{
    auto prop = new ImageProp();
    prop->name = name;
    prop->displayName = displayName;
    prop->order = props.size();

    props[name] = prop;

    return prop;
}

CurveProp* TextureNode::addCurveProp(const QString& name,
                                     const QString& displayName)
{
    auto prop = new CurveProp();
    prop->name = name;
    prop->displayName = displayName;
    prop->order = props.size();

    props[name] = prop;

    return prop;
}