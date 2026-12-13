#include "graphinputnode.h"
#include "props.h"

QString GraphInputNode::kindName(Kind kind)
{
    switch (kind) {
    case Kind::Grayscale:
        return QStringLiteral("grayscale");
    case Kind::Normal:
        return QStringLiteral("normal");
    case Kind::Color:
    default:
        return QStringLiteral("color");
    }
}

GraphInputNode::Kind GraphInputNode::kindFromName(const QString& name)
{
    if (name == QLatin1String("grayscale"))
        return Kind::Grayscale;
    if (name == QLatin1String("normal"))
        return Kind::Normal;
    return Kind::Color;
}

GraphInputNode::GraphInputNode()
{
    typeName = QLatin1String(kTypeName);
    title = QStringLiteral("Graph Input");
    addStringProp("name", "Name", "input");
    addEnumProp("kind", "Kind", {"Color", "Grayscale", "Normal"});
    addBoolProp("useFallback", "Custom Preview", false);
    addColorProp("fallback", "Preview Color", QColor(0, 0, 0));

    // What a texture viewed on its own shows for the input. The same
    // values as the web runtime's (runtime.ts).
    setShaderSource(R"(
vec4 process(vec2 uv)
{
    if (prop_useFallback)
        return prop_fallback;
    if (prop_kind == 1)
        return vec4(0.5, 0.5, 0.5, 1.0);
    if (prop_kind == 2)
        return vec4(0.5, 0.5, 1.0, 1.0);
    return vec4(0.0, 0.0, 0.0, 1.0);
}
)");
}

QString GraphInputNode::portName() const
{
    auto* prop = props.value("name");
    return prop ? prop->getValue().toString() : QString();
}

GraphInputNode::Kind GraphInputNode::kind() const
{
    auto* prop = props.value("kind");
    return prop ? Kind(prop->getValue().toInt()) : Kind::Color;
}

void GraphInputNode::readJson(const QJsonObject& nodeDef)
{
    const QJsonValue kind = nodeDef.value("properties").toObject().value("kind");
    if (kind.isString())
        props.value("kind")->setValue(int(kindFromName(kind.toString())));
    unknownProps.remove("kind");
}

void GraphInputNode::writeJson(QJsonObject& nodeDef) const
{
    QJsonObject properties = nodeDef.value("properties").toObject();
    properties.insert("kind", kindName(kind()));
    nodeDef.insert("properties", properties);
    nodeDef.insert("typeName", QLatin1String(kTypeName));
}
