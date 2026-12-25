#include "textureinstancenode.h"

#include "props.h"
#include "project.h"
#include "shadertexture.h"

TextureInstanceNode::TextureInstanceNode()
{
    typeName = QLatin1String(kTypeName);
    title = QStringLiteral("Missing Shader");
}

TextureInstanceNode::~TextureInstanceNode()
{
    qDeleteAll(retiredProps);
}

QString TextureInstanceNode::inputUniformName(const QString& port) const
{
    return inputNames.value(port, port);
}

QString TextureInstanceNode::propUniformName(const QString& prop) const
{
    return propNames.value(prop, prop);
}

QString TextureInstanceNode::inputLabel(const QString& port) const
{
    if (missingInputs.contains(port))
        return QStringLiteral("%1 (missing)").arg(inputLabels.value(port, port));
    return inputLabels.value(port, port);
}

QString TextureInstanceNode::outputLabel(const QString& port) const
{
    if (usedMissingOutputs.contains(port))
        return QStringLiteral("%1 (missing)").arg(outputLabels.value(port, port));
    return outputLabels.value(port, port);
}

void TextureInstanceNode::setUsedOutputs(const QSet<QString>& ports)
{
    usedMissingOutputs.clear();
    // Unbound, the node keeps whatever ports it had; nothing is "missing"
    // beyond the whole shader.
    if (!isBound())
        return;
    for (const auto& port : ports)
        if (!outputs.contains(port))
            usedMissingOutputs.append(port);
    usedMissingOutputs.sort();
}

QStringList TextureInstanceNode::missingOutputs() const
{
    return usedMissingOutputs;
}

bool TextureInstanceNode::isInputMissing(const QString& port) const
{
    return missingInputs.contains(port);
}

QJsonObject TextureInstanceNode::overrides() const
{
    QJsonObject out = keptOverrides;
    for (auto it = props.begin(); it != props.end(); ++it) {
        Prop* prop = it.value();
        const QJsonValue value = prop->toJsonValue();
        if (boundDefaults.contains(it.key()) && boundDefaults.value(it.key()) == value)
            continue;
        QJsonObject o{{"type", ShaderParam::typeToString(prop->type)}, {"value", value}};
        if (optionHashes.contains(it.key()))
            o.insert("optionsHash", optionHashes.value(it.key()));
        out.insert(it.key(), o);
    }
    return out;
}

void TextureInstanceNode::setOverrides(const QJsonObject& value)
{
    // Props built before this (none, normally) take their values from it at
    // the next bind.
    for (auto* prop : std::as_const(props))
        retiredProps.append(prop);
    props.clear();
    boundDefaults.clear();
    keptOverrides = value;
}

QStringList TextureInstanceNode::driftWarnings() const
{
    QStringList warnings;
    const QString what = graphRef ? QStringLiteral("texture") : QStringLiteral("shader");
    if (!missing.isEmpty())
        warnings.append(missing);
    else if (!isBound())
        warnings.append(graphRef ? QStringLiteral("The texture this node uses is missing.")
                                 : QStringLiteral("The shader texture this node uses is missing."));
    for (const auto& name : typeMismatches)
        warnings.append(QStringLiteral("\"%1\" changed type: the value set here "
                                       "is kept but not used.")
                            .arg(name));
    for (const auto& port : missingInputs)
        warnings.append(QStringLiteral("Input \"%1\" was removed from the %2; "
                                       "its connection is kept.")
                            .arg(inputLabels.value(port, port), what));
    for (const auto& port : usedMissingOutputs)
        warnings.append(QStringLiteral("Output \"%1\" was removed from the %2; "
                                       "what uses it is kept.")
                            .arg(outputLabels.value(port, port), what));
    return warnings;
}

namespace {
// Keeps a value set by an override inside the param's current bounds.
void clampToBounds(Prop* prop)
{
    if (prop->type == PropType::Float) {
        auto* f = static_cast<FloatProp*>(prop);
        if (f->minValue <= f->maxValue)
            f->value = qBound(f->minValue, f->value, f->maxValue);
    }
    else if (prop->type == PropType::Int) {
        auto* i = static_cast<IntProp*>(prop);
        if (i->minValue <= i->maxValue)
            i->value = qBound(i->minValue, i->value, i->maxValue);
    }
    else if (prop->type == PropType::Enum) {
        auto* e = static_cast<EnumProp*>(prop);
        e->index = qBound(0, e->index, qMax(0, int(e->values.size()) - 1));
        if (!e->offered.isEmpty() && !e->offered.contains(e->index))
            e->index = e->offered.first();
    }
}
} // namespace

void TextureInstanceNode::bind(const TextureProjectPtr& texture,
                               const QSet<QString>& connectedInputs,
                               const QString& missingReason)
{
    const bool usable = texture && (texture->isShader() ? bool(texture->shader) : true) &&
                        missingReason.isEmpty();
    if (!usable) {
        // Nothing to build from: keep what the node has so a save writes it
        // back unchanged, and show every wired port as missing.
        boundTexture.clear();
        boundRevision = 0;
        missing = missingReason;
        // Refused rather than gone (a cycle, nested too deep): what it is
        // is still known, even for a node that was never bound.
        if (texture)
            graphRef = !texture->isShader();
        title = graphRef ? QStringLiteral("Missing Texture") : QStringLiteral("Missing Shader");
        for (const auto& port : connectedInputs)
            if (!inputs.contains(port))
                inputs.append(port);
        missingInputs = QSet<QString>(inputs.begin(), inputs.end());
        return;
    }
    missing.clear();
    boundTexture = texture;
    graphRef = !texture->isShader();
    title = texture->name;
    if (graphRef)
        bindGraph(texture);
    else
        bindShader(texture);

    QList<QPair<QString, QString>> ins, outs;
    if (graphRef) {
        const QJsonObject iface = Project::textureInterface(*texture);
        for (const auto& v : iface.value("inputs").toArray()) {
            const auto o = v.toObject();
            ins.append({o.value("id").toString(), o.value("name").toString()});
        }
        for (const auto& v : iface.value("outputs").toArray()) {
            const auto o = v.toObject();
            const QString name = o.value("name").toString();
            outs.append({o.value("id").toString(), name.isEmpty() ? QStringLiteral("output") : name});
        }
    }
    else {
        const ShaderDefinition& def = texture->shader->definition;
        for (const auto& in : def.inputs)
            ins.append({in.id, in.displayLabel()});
        for (const auto& out : def.outputs)
            outs.append({out.id, out.displayLabel()});
    }
    bindPorts(ins, outs, connectedInputs);
    if (!graphRef) {
        const ShaderDefinition& def = texture->shader->definition;
        for (const auto& in : def.inputs)
            inputNames.insert(in.id, in.name);
    }
}

void TextureInstanceNode::bindShader(const TextureProjectPtr& shader)
{
    QJsonObject pending = overrides();
    const ShaderDefinition& def = shader->shader->definition;
    boundRevision = shader->shader->revision;

    // Props. Ones whose param is still there with the same type are kept as
    // objects (the Properties panel may be showing them) and reset to the
    // override or the default.
    QMap<QString, Prop*> old = props;
    props.clear();
    for (auto* group : std::as_const(propertyGroups))
        delete group;
    propertyGroups.clear();
    boundDefaults.clear();
    propNames.clear();
    typeMismatches.clear();
    optionHashes.clear();

    int order = 0;
    for (const auto& param : def.params) {
        if (param.type == PropType::Unknown)
            continue;
        Prop* prop = old.value(param.id);
        if (prop && prop->type == param.type) {
            old.remove(param.id);
            param.applyTo(prop);
        }
        else {
            prop = param.createProp();
            if (!prop)
                continue;
        }
        const QJsonValue defaultValue = param.defaultJson();
        prop->fromJsonValue(defaultValue);
        if (pending.contains(param.id)) {
            const QJsonObject o = pending.value(param.id).toObject();
            if (o.value("type").toString() == param.typeName()) {
                prop->fromJsonValue(o.value("value"));
                param.applyTo(prop); // clamp into the current range
                pending.remove(param.id);
            }
            else {
                typeMismatches.append(param.displayLabel());
            }
        }
        prop->group = nullptr;
        prop->order = order++;
        props.insert(param.id, prop);
        boundDefaults.insert(param.id, defaultValue);
        propNames.insert(param.id, param.name);

        if (!param.group.isEmpty()) {
            PropertyGroup* group = nullptr;
            for (auto* g : std::as_const(propertyGroups))
                if (g->name == param.group)
                    group = g;
            if (!group) {
                group = new PropertyGroup();
                group->name = param.group;
                group->collapsed = false;
                propertyGroups.append(group);
            }
            group->add(prop);
        }
    }
    // Overrides for params that are gone, or changed type: kept verbatim.
    keptOverrides = pending;
    for (auto* prop : std::as_const(old))
        retiredProps.append(prop);
}

void TextureInstanceNode::bindGraph(const TextureProjectPtr& graph)
{
    QJsonObject pending = overrides();
    boundRevision = 0;

    QMap<QString, Prop*> old = props;
    props.clear();
    for (auto* group : std::as_const(propertyGroups))
        delete group;
    propertyGroups.clear();
    boundDefaults.clear();
    propNames.clear();
    typeMismatches.clear();
    optionHashes.clear();

    // The exposed variables, in the interface's order. Each prop starts as a
    // copy of the variable's (value, bounds, options), named by its id.
    const QJsonObject iface = Project::textureInterface(*graph);
    int order = 0;
    for (const auto& v : iface.value("parameters").toArray()) {
        const QJsonObject param = v.toObject();
        const QString id = param.value("id").toString();
        auto var = graph->getVariableById(id);
        if (!var || !var->prop)
            continue;
        Prop* prop = var->prop->clone();
        prop->name = id;
        prop->id = id;
        prop->displayName = var->displayName().isEmpty() ? var->name() : var->displayName();
        if (var->type == VariableType::Enum && !var->options.isEmpty()) {
            // The labels the variable gives its options.
            auto* e = static_cast<EnumProp*>(prop);
            // Only those are offered.
            e->offered.clear();
            for (const auto& option : var->options)
                if (option.index >= 0 && option.index < e->values.size()) {
                    e->values[option.index] = option.label;
                    e->offered.append(option.index);
                }
        }
        const QString typeName = param.value("type").toString();
        const QString hash = param.value("optionsHash").toString();
        if (!hash.isEmpty())
            optionHashes.insert(id, hash);
        const QJsonValue defaultValue = prop->toJsonValue();
        if (pending.contains(id)) {
            const QJsonObject o = pending.value(id).toObject();
            const bool sameOptions = hash.isEmpty() || !o.contains("optionsHash") ||
                                     o.value("optionsHash").toString() == hash;
            if (o.value("type").toString() == typeName && sameOptions) {
                prop->fromJsonValue(o.value("value"));
                clampToBounds(prop);
                pending.remove(id);
            }
            else {
                typeMismatches.append(prop->displayName);
            }
        }
        prop->group = nullptr;
        prop->order = order++;
        props.insert(id, prop);
        boundDefaults.insert(id, defaultValue);
    }
    keptOverrides = pending;
    // Props of the previous bind: the Properties panel may still show them.
    for (auto* prop : std::as_const(old))
        retiredProps.append(prop);
}

void TextureInstanceNode::bindPorts(const QList<QPair<QString, QString>>& ins,
                                    const QList<QPair<QString, QString>>& outs,
                                    const QSet<QString>& connectedInputs)
{
    // Output ports: the texture's output ids, in its order. Labels of
    // dropped ones stay known, for the missing ports that still have
    // connections.
    outputs.clear();
    for (const auto& [id, label] : outs) {
        outputs.append(id);
        outputLabels.insert(id, label);
    }

    const auto oldLabels = inputLabels;
    inputs.clear();
    inputNames.clear();
    inputLabels.clear();
    missingInputs.clear();
    for (const auto& [id, label] : ins) {
        inputs.append(id);
        inputLabels.insert(id, label);
    }
    for (const auto& port : connectedInputs) {
        if (inputs.contains(port))
            continue;
        inputs.append(port);
        missingInputs.insert(port);
        inputLabels.insert(port, oldLabels.value(port, port));
    }
}

void TextureInstanceNode::readJson(const QJsonObject& nodeDef)
{
    refTextureId = nodeDef.value("ref").toObject().value("texture").toString();
    randomSeed = long(nodeDef.value("seedOffset").toDouble(0));
    setOverrides(nodeDef.value("overrides").toObject());
    static const QStringList known = {"typeName", "id", "exportName", "ref",
                                      "seedOffset", "overrides", "x", "y",
                                      "variableLinks", "randomSeed",
                                      "properties"};
    unknownKeys = QJsonObject();
    for (auto it = nodeDef.begin(); it != nodeDef.end(); ++it)
        if (!known.contains(it.key()))
            unknownKeys.insert(it.key(), it.value());
}

void TextureInstanceNode::writeJson(QJsonObject& nodeDef) const
{
    for (auto it = unknownKeys.begin(); it != unknownKeys.end(); ++it)
        nodeDef.insert(it.key(), it.value());
    nodeDef.insert("typeName", QLatin1String(kTypeName));
    nodeDef.insert("ref", QJsonObject{{"texture", refTextureId}});
    nodeDef.insert("seedOffset", double(randomSeed));
    nodeDef.insert("overrides", overrides());
    nodeDef.remove("properties");
    nodeDef.remove("randomSeed");
}
