#include "graphnodes.h"
#include "textureinstancenode.h"

static QList<nodegraph::PortSpec> portSpecs(const TextureNodePtr& node)
{
    QList<nodegraph::PortSpec> specs;
    for (const auto& input : node->inputs) {
        nodegraph::PortSpec spec;
        spec.name = input;
        const QString label = node->inputLabel(input);
        spec.label = label == input ? QString() : label;
        spec.missing = node->isInputMissing(input);
        specs.append(spec);
    }
    return specs;
}

static QList<nodegraph::PortSpec> outputSpecs(const TextureNodePtr& node)
{
    QList<nodegraph::PortSpec> specs;
    for (const auto& output : node->outputs) {
        nodegraph::PortSpec spec;
        spec.name = output;
        const QString label = node->outputLabel(output);
        spec.label = label == output ? QString() : label;
        specs.append(spec);
    }
    for (const auto& output : node->missingOutputs()) {
        nodegraph::PortSpec spec;
        spec.name = output;
        const QString label = node->outputLabel(output);
        spec.label = label == output ? QString() : label;
        spec.missing = true;
        specs.append(spec);
    }
    return specs;
}

nodegraph::NodePtr createGraphNode(const TextureNodePtr& node)
{
    auto gnode = nodegraph::Node::create();
    gnode->setId(node->id);
    gnode->setName(node->title);
    for (const auto& spec : portSpecs(node))
        gnode->addInPort(spec.name, spec.label);
    gnode->setOutPorts(outputSpecs(node));
    gnode->setCenter(node->pos.x(), node->pos.y());
    syncGraphNode(gnode, node);
    return gnode;
}

void syncGraphNode(const nodegraph::NodePtr& gnode, const TextureNodePtr& node,
                   bool error)
{
    if (!gnode || !node)
        return;
    gnode->setName(node->title);
    gnode->setInPorts(portSpecs(node));
    gnode->setOutPorts(outputSpecs(node));
    // A shader is "</>", a graph texture "▣".
    if (node->isTextureInstance())
        gnode->setBadge(static_cast<const TextureInstanceNode*>(node.data())->refersToGraph()
                            ? QStringLiteral("▣")
                            : QStringLiteral("</>"),
                        error);
}
