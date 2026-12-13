#include "shaderinstancenode.h"

#include "props.h"
#include "shadertexture.h"

ShaderInstanceNode::ShaderInstanceNode()
{
    typeName = QLatin1String(kTypeName);
    title = QStringLiteral("Missing Shader");
}

ShaderInstanceNode::~ShaderInstanceNode()
{
    qDeleteAll(retiredProps);
}

QString ShaderInstanceNode::inputUniformName(const QString& port) const
{
    return inputNames.value(port, port);
}

QString ShaderInstanceNode::propUniformName(const QString& prop) const
{
    return propNames.value(prop, prop);
}

QString ShaderInstanceNode::inputLabel(const QString& port) const
{
    if (missingInputs.contains(port))
        return QStringLiteral("%1 (missing)").arg(inputLabels.value(port, port));
    return inputLabels.value(port, port);
}

QString ShaderInstanceNode::outputLabel(const QString& port) const
{
    if (usedMissingOutputs.contains(port))
        return QStringLiteral("%1 (missing)").arg(outputLabels.value(port, port));
    return outputLabels.value(port, port);
}

void ShaderInstanceNode::setUsedOutputs(const QSet<QString>& ports)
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

QStringList ShaderInstanceNode::missingOutputs() const
{
    return usedMissingOutputs;
}

bool ShaderInstanceNode::isInputMissing(const QString& port) const
{
    return missingInputs.contains(port);
}

QJsonObject ShaderInstanceNode::overrides() const
{
    QJsonObject out = keptOverrides;
    for (auto it = props.begin(); it != props.end(); ++it) {
        Prop* prop = it.value();
        const QJsonValue value = prop->toJsonValue();
        if (boundDefaults.contains(it.key()) && boundDefaults.value(it.key()) == value)
            continue;
        out.insert(it.key(),
                   QJsonObject{{"type", ShaderParam::typeToString(prop->type)},
                               {"value", value}});
    }
    return out;
}

void ShaderInstanceNode::setOverrides(const QJsonObject& value)
{
    // Props built before this (none, normally) take their values from it at
    // the next bind.
    for (auto* prop : std::as_const(props))
        retiredProps.append(prop);
    props.clear();
    boundDefaults.clear();
    keptOverrides = value;
}

QStringList ShaderInstanceNode::driftWarnings() const
{
    QStringList warnings;
    if (!isBound())
        warnings.append(QStringLiteral("The shader texture this node uses is missing."));
    for (const auto& name : typeMismatches)
        warnings.append(QStringLiteral("\"%1\" changed type: the value set here "
                                       "is kept but not used.")
                            .arg(name));
    for (const auto& port : missingInputs)
        warnings.append(QStringLiteral("Input \"%1\" was removed from the shader; "
                                       "its connection is kept.")
                            .arg(inputLabels.value(port, port)));
    for (const auto& port : usedMissingOutputs)
        warnings.append(QStringLiteral("Output \"%1\" was removed from the shader; "
                                       "what uses it is kept.")
                            .arg(outputLabels.value(port, port)));
    return warnings;
}

void ShaderInstanceNode::bind(const TextureProjectPtr& shader,
                              const QSet<QString>& connectedInputs)
{
    QJsonObject pending = overrides();
    shaderTexture = shader;

    if (!shader || !shader->shader) {
        // Nothing to build from: keep what the node has so a save writes it
        // back unchanged, and show every wired port as missing.
        boundRevision = 0;
        title = QStringLiteral("Missing Shader");
        for (const auto& port : connectedInputs)
            if (!inputs.contains(port))
                inputs.append(port);
        missingInputs = QSet<QString>(inputs.begin(), inputs.end());
        return;
    }

    const ShaderDefinition& def = shader->shader->definition;
    boundRevision = shader->shader->revision;
    title = shader->name;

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

    // Output ports: the shader's output ids. Labels of dropped ones stay
    // known, for the missing ports that still have connections.
    outputs.clear();
    for (const auto& out : def.outputs) {
        outputs.append(out.id);
        outputLabels.insert(out.id, out.displayLabel());
    }

    // Ports.
    const auto oldLabels = inputLabels;
    inputs.clear();
    inputNames.clear();
    inputLabels.clear();
    missingInputs.clear();
    for (const auto& in : def.inputs) {
        inputs.append(in.id);
        inputNames.insert(in.id, in.name);
        inputLabels.insert(in.id, in.displayLabel());
    }
    for (const auto& port : connectedInputs) {
        if (inputs.contains(port))
            continue;
        inputs.append(port);
        missingInputs.insert(port);
        inputLabels.insert(port, oldLabels.value(port, port));
    }
}

void ShaderInstanceNode::readJson(const QJsonObject& nodeDef)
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

void ShaderInstanceNode::writeJson(QJsonObject& nodeDef) const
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
