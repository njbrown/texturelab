#include "shaderconvert.h"

#include "props.h"
#include "textureinstancenode.h"

#include <algorithm>

namespace shaderconvert {

QString unsupportedReason(const TextureNodePtr& node)
{
    if (!node)
        return QStringLiteral("No node.");
    if (node->isTextureInstance() || node->typeName.startsWith(QLatin1Char('@')))
        return QStringLiteral("This node already uses a shader texture.");
    if (node->usesCpuProcessing)
        return QStringLiteral("This node is processed on the CPU, not by a shader.");
    if (node->createRenderer())
        return QStringLiteral("This node renders in several passes; only "
                              "single-pass nodes can be converted.");
    if (node->shaderSource.trimmed().isEmpty())
        return QStringLiteral("This node has no shader code.");
    return {};
}

QString dedent(const QString& code)
{
    QStringList lines = code.split(QLatin1Char('\n'));
    for (auto& l : lines)
        while (l.endsWith(QLatin1Char(' ')) || l.endsWith(QLatin1Char('\t')) ||
               l.endsWith(QLatin1Char('\r')))
            l.chop(1);
    while (!lines.isEmpty() && lines.first().isEmpty())
        lines.removeFirst();
    while (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();

    int common = -1;
    for (const auto& l : std::as_const(lines)) {
        if (l.isEmpty())
            continue;
        int n = 0;
        while (n < l.size() && (l[n] == QLatin1Char(' ') || l[n] == QLatin1Char('\t')))
            ++n;
        common = common < 0 ? n : std::min(common, n);
    }
    if (common > 0)
        for (auto& l : lines)
            if (!l.isEmpty())
                l.remove(0, common);
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

static ShaderParam paramFromProp(const Prop* prop, Prop* defaultProp)
{
    ShaderParam p;
    p.name = prop->name;
    p.label = prop->displayName == prop->name ? QString() : prop->displayName;
    p.group = prop->group ? prop->group->name : QString();
    p.type = prop->type;

    Prop* source = defaultProp ? defaultProp : const_cast<Prop*>(prop);
    if (prop->type == PropType::Float) {
        auto* f = static_cast<const FloatProp*>(prop);
        p.hasMin = p.hasMax = p.hasStep = true;
        p.min = f->minValue;
        p.max = f->maxValue;
        p.step = f->step;
    }
    else if (prop->type == PropType::Int) {
        auto* i = static_cast<const IntProp*>(prop);
        p.hasMin = p.hasMax = p.hasStep = true;
        p.min = double(i->minValue);
        p.max = double(i->maxValue);
        p.step = double(i->step);
    }
    else if (prop->type == PropType::Enum) {
        p.options = static_cast<const EnumProp*>(prop)->values;
    }
    if (prop->type != PropType::Image)
        p.defaultValue = source->toJsonValue();
    return p;
}

Conversion fromNode(const TextureNodePtr& node, const TextureNodePtr& defaults)
{
    Conversion c;
    if (!node)
        return c;

    for (const auto& input : std::as_const(node->inputs)) {
        ShaderPort port;
        port.id = c.definition.newId(QStringLiteral("i"));
        port.name = input;
        c.definition.inputs.append(port);
        c.inputIds.insert(input, port.id);
    }

    // In the order the Properties panel shows them.
    QList<Prop*> props = node->props.values();
    std::stable_sort(props.begin(), props.end(),
                     [](const Prop* a, const Prop* b) { return a->order < b->order; });
    for (const auto* prop : std::as_const(props)) {
        if (!prop || prop->type == PropType::Unknown)
            continue;
        Prop* defaultProp = defaults ? defaults->props.value(prop->name) : nullptr;
        if (defaultProp && defaultProp->type != prop->type)
            defaultProp = nullptr;
        ShaderParam p = paramFromProp(prop, defaultProp);
        p.id = c.definition.newId(QStringLiteral("p"));
        c.definition.params.append(p);
        c.paramIds.insert(prop->name, p.id);
    }

    ShaderPort out;
    out.id = c.definition.newId(QStringLiteral("o"));
    out.name = QStringLiteral("output");
    c.definition.outputs.append(out);
    // Library nodes clamp their output.
    c.definition.clampOutput = true;

    c.code = dedent(node->shaderSource);
    return c;
}

QJsonObject overridesFor(const Conversion& conversion, const TextureNodePtr& node)
{
    QJsonObject overrides;
    if (!node)
        return overrides;
    for (const auto& p : std::as_const(conversion.definition.params)) {
        Prop* prop = node->props.value(conversion.paramIds.key(p.id));
        if (!prop)
            continue;
        const QJsonValue value = prop->toJsonValue();
        if (value != p.defaultJson())
            overrides[p.id] = QJsonObject{{"type", p.typeName()}, {"value", value}};
    }
    return overrides;
}

TextureNodePtr makeInstance(const Conversion& conversion, const TextureNodePtr& node,
                            const QString& shaderTextureId)
{
    auto* instance = new TextureInstanceNode();
    TextureNodePtr result(instance);
    instance->typeName = QLatin1String(TextureInstanceNode::kTypeName);
    instance->refTextureId = shaderTextureId;
    if (node) {
        instance->id = node->id;
        instance->pos = node->pos;
        instance->exportName = node->exportName;
        instance->randomSeed = node->randomSeed;
        instance->setOverrides(overridesFor(conversion, node));
    }
    return result;
}

} // namespace shaderconvert
