#include "shadertexture.h"

#include <QJsonDocument>

#include "graphics/noderenderer.h"
#include "shaders/glslvalidator.h"

#include <QJsonArray>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <functional>
#include <cmath>

namespace {

QJsonObject withoutKeys(QJsonObject obj, std::initializer_list<const char*> keys)
{
    for (const char* k : keys)
        obj.remove(QLatin1String(k));
    return obj;
}

bool isNumeric(PropType::Value type)
{
    return type == PropType::Float || type == PropType::Int;
}

} // namespace

// --- ports -----------------------------------------------------------------

QJsonObject ShaderPort::toJson() const
{
    QJsonObject obj = extra;
    obj.insert("id", id);
    obj.insert("name", name);
    if (!label.isEmpty())
        obj.insert("label", label);
    obj.insert("kind", kind);
    return obj;
}

ShaderPort ShaderPort::fromJson(const QJsonObject& obj)
{
    ShaderPort p;
    p.id = obj.value("id").toString();
    p.name = obj.value("name").toString();
    p.label = obj.value("label").toString();
    p.kind = obj.value("kind").toString(QStringLiteral("color"));
    p.extra = withoutKeys(obj, {"id", "name", "label", "kind"});
    return p;
}

bool ShaderPort::operator==(const ShaderPort& o) const
{
    return toJson() == o.toJson();
}

// --- params ----------------------------------------------------------------

QString ShaderParam::typeToString(PropType::Value type)
{
    switch (type) {
    case PropType::Float: return QStringLiteral("float");
    case PropType::Int: return QStringLiteral("int");
    case PropType::Bool: return QStringLiteral("bool");
    case PropType::Color: return QStringLiteral("color");
    case PropType::Enum: return QStringLiteral("enum");
    case PropType::String: return QStringLiteral("string");
    case PropType::Gradient: return QStringLiteral("gradient");
    case PropType::Image: return QStringLiteral("image");
    case PropType::Curve: return QStringLiteral("curve");
    default: return QString();
    }
}

PropType::Value ShaderParam::typeFromString(const QString& name)
{
    static const QList<PropType::Value> all = {
        PropType::Float, PropType::Int,      PropType::Bool,
        PropType::Color, PropType::Enum,     PropType::String,
        PropType::Gradient, PropType::Image, PropType::Curve};
    for (auto t : all)
        if (typeToString(t) == name)
            return t;
    return PropType::Unknown;
}

Prop* ShaderParam::createProp() const
{
    Prop* prop = nullptr;
    switch (type) {
    case PropType::Float: prop = new FloatProp(); break;
    case PropType::Int: prop = new IntProp(); break;
    case PropType::Bool: prop = new BoolProp(); break;
    case PropType::Color: {
        auto* c = new ColorProp();
        c->value = QColor(255, 255, 255);
        prop = c;
    } break;
    case PropType::Enum: prop = new EnumProp(); break;
    case PropType::String: prop = new StringProp(); break;
    case PropType::Gradient: prop = new GradientProp(); break;
    case PropType::Image: prop = new ImageProp(); break;
    case PropType::Curve: prop = new CurveProp(); break;
    default: return nullptr;
    }
    prop->id = id;
    prop->name = id;
    // Numbers start at their minimum when there's no default, like a slider
    // pushed to the left.
    if (type == PropType::Float)
        static_cast<FloatProp*>(prop)->value = hasMin ? min : 0;
    if (type == PropType::Int)
        static_cast<IntProp*>(prop)->value = hasMin ? long(min) : 0;
    applyTo(prop);
    if (!defaultValue.isNull() && !defaultValue.isUndefined())
        prop->fromJsonValue(defaultValue);
    applyTo(prop); // clamp the default into range
    return prop;
}

void ShaderParam::applyTo(Prop* prop) const
{
    if (!prop)
        return;
    prop->displayName = displayLabel();
    if (type == PropType::Float) {
        auto* p = static_cast<FloatProp*>(prop);
        p->minValue = hasMin ? min : 0;
        p->maxValue = hasMax ? max : 1;
        p->step = hasStep ? step : 0.01;
        if (hasMin && p->value < p->minValue)
            p->value = p->minValue;
        if (hasMax && p->value > p->maxValue)
            p->value = p->maxValue;
    }
    else if (type == PropType::Int) {
        auto* p = static_cast<IntProp*>(prop);
        p->minValue = hasMin ? long(min) : 0;
        p->maxValue = hasMax ? long(max) : 100;
        p->step = hasStep ? std::max(1L, long(step)) : 1;
        if (hasMin && p->value < p->minValue)
            p->value = p->minValue;
        if (hasMax && p->value > p->maxValue)
            p->value = p->maxValue;
    }
    else if (type == PropType::Enum) {
        auto* p = static_cast<EnumProp*>(prop);
        p->values = options;
        if (p->index >= options.size())
            p->index = options.isEmpty() ? 0 : int(options.size()) - 1;
        if (p->index < 0)
            p->index = 0;
    }
}

QJsonValue ShaderParam::defaultJson() const
{
    Prop* prop = createProp();
    if (!prop)
        return QJsonValue();
    QJsonValue value = prop->toJsonValue();
    delete prop;
    return value;
}

QJsonObject ShaderParam::toJson() const
{
    QJsonObject obj = extra;
    obj.insert("id", id);
    obj.insert("name", name);
    if (!label.isEmpty())
        obj.insert("label", label);
    obj.insert("type", typeName());
    if (!defaultValue.isNull() && !defaultValue.isUndefined())
        obj.insert("default", defaultValue);
    else if (type == PropType::Image)
        obj.insert("default", QJsonValue::Null);
    if (hasMin)
        obj.insert("min", min);
    if (hasMax)
        obj.insert("max", max);
    if (hasStep)
        obj.insert("step", step);
    if (type == PropType::Enum)
        obj.insert("options", QJsonArray::fromStringList(options));
    if (!group.isEmpty())
        obj.insert("group", group);
    return obj;
}

ShaderParam ShaderParam::fromJson(const QJsonObject& obj)
{
    ShaderParam p;
    p.id = obj.value("id").toString();
    p.name = obj.value("name").toString();
    p.label = obj.value("label").toString();
    p.group = obj.value("group").toString();
    p.type = typeFromString(obj.value("type").toString());
    p.defaultValue = obj.value("default");
    if (p.defaultValue.isUndefined())
        p.defaultValue = QJsonValue();
    p.hasMin = obj.value("min").isDouble();
    p.hasMax = obj.value("max").isDouble();
    p.hasStep = obj.value("step").isDouble();
    p.min = obj.value("min").toDouble(0);
    p.max = obj.value("max").toDouble(1);
    p.step = obj.value("step").toDouble(0.01);
    for (const auto& o : obj.value("options").toArray())
        p.options.append(o.toString());
    p.extra = withoutKeys(obj, {"id", "name", "label", "group", "type", "default",
                                "min", "max", "step", "options"});
    return p;
}

bool ShaderParam::operator==(const ShaderParam& o) const
{
    return toJson() == o.toJson();
}

// --- definition --------------------------------------------------------------

const ShaderPort* ShaderDefinition::input(const QString& id) const
{
    for (const auto& p : inputs)
        if (p.id == id)
            return &p;
    return nullptr;
}

const ShaderParam* ShaderDefinition::param(const QString& id) const
{
    for (const auto& p : params)
        if (p.id == id)
            return &p;
    return nullptr;
}

QJsonObject ShaderDefinition::toJson() const
{
    QJsonObject obj = extra;
    obj.insert("version", version);
    QJsonArray in, pa, out;
    for (const auto& p : inputs)
        in.append(p.toJson());
    for (const auto& p : params)
        pa.append(p.toJson());
    for (const auto& p : outputs)
        out.append(p.toJson());
    obj.insert("inputs", in);
    obj.insert("params", pa);
    obj.insert("outputs", out);
    obj.insert("clampOutput", clampOutput);
    obj.insert("includes", QJsonArray::fromStringList(includes));
    if (!preview.isEmpty())
        obj.insert("preview", preview);
    return obj;
}

ShaderDefinition ShaderDefinition::fromJson(const QJsonObject& obj,
                                            QList<ShaderProblem>* problems)
{
    auto report = [&](const QString& message) {
        if (problems)
            problems->append({ShaderProblem::Error, ShaderProblem::Definition, 0,
                              message, QString()});
    };

    ShaderDefinition def;
    def.version = obj.value("version").toInt(1);
    for (const auto& v : obj.value("inputs").toArray()) {
        if (!v.isObject()) {
            report(QStringLiteral("An input isn't an object."));
            continue;
        }
        def.inputs.append(ShaderPort::fromJson(v.toObject()));
    }
    for (const auto& v : obj.value("params").toArray()) {
        if (!v.isObject()) {
            report(QStringLiteral("A parameter isn't an object."));
            continue;
        }
        def.params.append(ShaderParam::fromJson(v.toObject()));
    }
    for (const auto& v : obj.value("outputs").toArray()) {
        if (!v.isObject()) {
            report(QStringLiteral("An output isn't an object."));
            continue;
        }
        def.outputs.append(ShaderPort::fromJson(v.toObject()));
    }
    def.clampOutput = obj.value("clampOutput").toBool(true);
    for (const auto& v : obj.value("includes").toArray())
        def.includes.append(v.toString());
    def.preview = obj.value("preview").toObject();
    def.extra = withoutKeys(obj, {"version", "inputs", "params", "outputs",
                                  "clampOutput", "includes", "preview"});
    return def;
}

bool isValidShaderIdentifier(const QString& name)
{
    static const QRegularExpression re(QStringLiteral("^[A-Za-z][A-Za-z0-9_]*$"));
    // GLSL reserves names with "__" and the gl_ prefix.
    return re.match(name).hasMatch() && !name.contains(QLatin1String("__")) &&
           !name.startsWith(QLatin1String("gl_"));
}

bool isReservedShaderName(const QString& name)
{
    static const QSet<QString> reserved = {
        // What the generated code declares.
        "uv", "process", "main", "fragColor", "v_texCoord", "initRandom",
        "Gradient", "Curve", "randomFloat", "randomVec2", "randomVec3",
        "sampleGradient", "evalCurve",
        // GLSL ES 3.00 keywords and types.
        "attribute", "const", "uniform", "varying", "layout", "centroid", "flat",
        "smooth", "break", "continue", "do", "for", "while", "switch", "case",
        "default", "if", "else", "in", "out", "inout", "float", "int", "void",
        "bool", "true", "false", "invariant", "discard", "return", "mat2",
        "mat3", "mat4", "vec2", "vec3", "vec4", "ivec2", "ivec3", "ivec4",
        "bvec2", "bvec3", "bvec4", "uint", "uvec2", "uvec3", "uvec4",
        "sampler2D", "sampler3D", "samplerCube", "struct", "lowp", "mediump",
        "highp", "precision", "texture", "input", "output", "filter", "sample",
        "common", "partition", "active", "asm", "class", "union", "enum",
        "typedef", "template", "this", "goto", "inline", "noinline", "volatile",
        "public", "static", "extern", "external", "interface", "long", "short",
        "double", "half", "fixed", "unsigned", "superp", "sizeof", "cast",
        "namespace", "using", "patch", "subroutine", "resource"};
    return name.startsWith(QLatin1Char('_')) || reserved.contains(name);
}

PreviewSource ShaderDefinition::previewSource(const QString& inputId) const
{
    PreviewSource source;
    const QJsonObject obj =
        preview.value(QStringLiteral("inputs")).toObject().value(inputId).toObject();
    const QString kind = obj.value(QStringLiteral("source")).toString();
    if (kind == QLatin1String("color")) {
        source.kind = PreviewSource::Color;
        const QJsonObject c = obj.value(QStringLiteral("color")).toObject();
        source.color = QColor::fromRgbF(float(c.value("r").toDouble(0.5)),
                                        float(c.value("g").toDouble(0.5)),
                                        float(c.value("b").toDouble(0.5)),
                                        float(c.value("a").toDouble(1)));
    }
    else if (kind == QLatin1String("image")) {
        source.kind = PreviewSource::Image;
        source.image = obj.value(QStringLiteral("image")).toString();
    }
    return source;
}

void ShaderDefinition::setPreviewSource(const QString& inputId, const PreviewSource& source)
{
    QJsonObject inputsObj = preview.value(QStringLiteral("inputs")).toObject();
    if (source.kind == PreviewSource::None) {
        inputsObj.remove(inputId);
    }
    else {
        QJsonObject obj;
        if (source.kind == PreviewSource::Color) {
            obj.insert("source", "color");
            obj.insert("color", QJsonObject{{"r", source.color.redF()},
                                            {"g", source.color.greenF()},
                                            {"b", source.color.blueF()},
                                            {"a", source.color.alphaF()}});
        }
        else {
            obj.insert("source", "image");
            obj.insert("image", source.image);
        }
        inputsObj.insert(inputId, obj);
    }
    if (inputsObj.isEmpty())
        preview.remove(QStringLiteral("inputs"));
    else
        preview.insert(QStringLiteral("inputs"), inputsObj);
}

QList<ShaderProblem> ShaderDefinition::validate() const
{
    QList<ShaderProblem> problems;
    auto error = [&](const QString& itemId, const QString& message) {
        problems.append({ShaderProblem::Error, ShaderProblem::Definition, 0,
                         message, itemId});
    };

    QSet<QString> ids;
    QSet<QString> glslNames;
    auto checkIdAndName = [&](const QString& id, const QString& name,
                              const QString& glslName, const QString& what) {
        if (id.isEmpty())
            error(id, QStringLiteral("%1 %2 has no id.")
                          .arg(what.startsWith(QLatin1Char('i')) || what.startsWith(QLatin1Char('o'))
                                   ? QStringLiteral("An")
                                   : QStringLiteral("A"),
                               what));
        else if (ids.contains(id))
            error(id, QStringLiteral("Two items share the id \"%1\".").arg(id));
        ids.insert(id);
        if (what == QLatin1String("output") || what == QLatin1String("parameter")) {
            // Outputs are out_<name> and parameters prop_<name> in code: only
            // the identifier rules (a parameter may be called "precision").
            if (!isValidShaderIdentifier(name))
                error(id, QStringLiteral("\"%1\" isn't a valid name.").arg(name));
            else if (glslNames.contains(glslName))
                error(id, QStringLiteral("The name \"%1\" is used twice.").arg(name));
            glslNames.insert(glslName);
            return;
        }
        if (!isValidShaderIdentifier(name))
            error(id, QStringLiteral("\"%1\" isn't a valid name: use letters, "
                                     "digits and _, starting with a letter.")
                          .arg(name));
        else if (isReservedShaderName(name))
            error(id, QStringLiteral("\"%1\" is reserved.").arg(name));
        else if (glslNames.contains(glslName))
            error(id, QStringLiteral("The name \"%1\" is used twice.").arg(name));
        glslNames.insert(glslName);
    };

    for (const auto& in : inputs) {
        checkIdAndName(in.id, in.name, in.name, QStringLiteral("input"));
        // <name>_connected is declared too.
        glslNames.insert(in.name + QStringLiteral("_connected"));
        if (in.kind != QLatin1String("color") && in.kind != QLatin1String("grayscale"))
            error(in.id, QStringLiteral("Input \"%1\" has an unknown kind.").arg(in.name));
    }
    for (const auto& p : params) {
        checkIdAndName(p.id, p.name, QStringLiteral("prop_") + p.name,
                       QStringLiteral("parameter"));
        if (p.type == PropType::Unknown) {
            error(p.id, QStringLiteral("Parameter \"%1\" has an unknown type.").arg(p.name));
            continue;
        }
        if (isNumeric(p.type)) {
            if (p.hasMin && p.hasMax && p.min > p.max)
                error(p.id, QStringLiteral("Parameter \"%1\": min is above max.").arg(p.name));
            if (p.defaultValue.isDouble()) {
                const double d = p.defaultValue.toDouble();
                if ((p.hasMin && d < p.min) || (p.hasMax && d > p.max))
                    error(p.id, QStringLiteral("Parameter \"%1\": the default is "
                                               "outside min and max.")
                                    .arg(p.name));
            }
        }
        if (p.type == PropType::Enum && p.options.isEmpty())
            error(p.id, QStringLiteral("Parameter \"%1\" has no options.").arg(p.name));
    }
    for (const auto& out : outputs)
        checkIdAndName(out.id, out.name, QStringLiteral("out_") + out.name,
                       QStringLiteral("output"));

    if (outputs.isEmpty() || outputs.size() > kMaxOutputs)
        error(QString(), QStringLiteral("A shader has 1 to %1 outputs.").arg(kMaxOutputs));
    if (samplers() > kMaxSamplers)
        error(QString(), QStringLiteral("Inputs and image parameters use %1 "
                                        "texture units; the limit is %2.")
                             .arg(samplers())
                             .arg(kMaxSamplers));
    if (uniformVectors() > kMaxUniformVectors)
        error(QString(), QStringLiteral("Parameters use %1 uniform vectors; "
                                        "the limit is %2.")
                             .arg(uniformVectors())
                             .arg(kMaxUniformVectors));
    return problems;
}

bool ShaderDefinition::isValid() const
{
    return validate().isEmpty();
}

int ShaderDefinition::uniformVectors() const
{
    int n = int(inputs.size()); // bool <in>_connected each
    for (const auto& p : params) {
        switch (p.type) {
        case PropType::Gradient: n += 65; break; // vec3[32] + float[32] + int
        case PropType::Curve: n += 97; break;    // int + 3 x vec2[32]
        case PropType::Image:
        case PropType::String:
        case PropType::Unknown: break;
        default: n += 1; break;
        }
    }
    return n;
}

int ShaderDefinition::samplers() const
{
    int n = int(inputs.size());
    for (const auto& p : params)
        if (p.type == PropType::Image)
            n++;
    return n;
}

QString ShaderDefinition::declarations() const
{
    QStringList inputNames;
    for (const auto& in : inputs)
        inputNames.append(in.name);
    QList<QPair<QString, int>> propTypes;
    for (const auto& p : params)
        if (p.type != PropType::String && p.type != PropType::Unknown)
            propTypes.append({p.name, int(p.type)});
    return RenderResourceCache::generateInputDeclarations(inputNames) +
           RenderResourceCache::generatePropDeclarations(propTypes);
}

QString ShaderDefinition::newId(const QString& prefix) const
{
    for (;;) {
        const QString id =
            prefix + QStringLiteral("_") +
            QString::number(QRandomGenerator::global()->generate() & 0xffffff, 16)
                .rightJustified(6, QLatin1Char('0'));
        bool used = false;
        for (const auto& p : inputs)
            used |= p.id == id;
        for (const auto& p : params)
            used |= p.id == id;
        for (const auto& p : outputs)
            used |= p.id == id;
        if (!used)
            return id;
    }
}

ShaderParam ShaderDefinition::newParam(PropType::Value type) const
{
    ShaderParam p;
    p.id = newId("p");
    p.type = type;
    const QString base = type == PropType::Color      ? "color"
                         : type == PropType::Gradient ? "gradient"
                         : type == PropType::Curve    ? "curve"
                         : type == PropType::Image    ? "image"
                         : type == PropType::Enum     ? "mode"
                         : type == PropType::Bool     ? "enabled"
                         : type == PropType::String   ? "text"
                                                      : "amount";
    p.name = uniqueName(base);
    p.label = p.name.left(1).toUpper() + p.name.mid(1);
    if (type == PropType::Float) {
        p.hasMin = p.hasMax = p.hasStep = true;
        p.min = 0;
        p.max = 1;
        p.step = 0.01;
        p.defaultValue = 0.5;
    }
    else if (type == PropType::Int) {
        p.hasMin = p.hasMax = true;
        p.min = 0;
        p.max = 10;
        p.defaultValue = 1;
    }
    else if (type == PropType::Enum) {
        p.options = {"A", "B"};
    }
    return p;
}

QString ShaderDefinition::uniqueName(const QString& base) const
{
    QSet<QString> used;
    for (const auto& p : inputs)
        used.insert(p.name);
    for (const auto& p : params)
        used.insert(p.name);
    for (const auto& p : outputs)
        used.insert(p.name);
    if (!used.contains(base) && !isReservedShaderName(base))
        return base;
    for (int i = 2;; ++i)
        if (!used.contains(base + QString::number(i)))
            return base + QString::number(i);
}

bool ShaderDefinition::operator==(const ShaderDefinition& o) const
{
    return toJson() == o.toJson();
}

// --- source ------------------------------------------------------------------

bool isValidLibraryName(const QString& name)
{
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_-]{1,64}$"));
    return re.match(name).hasMatch();
}

namespace shadersource {

QString assemble(const ShaderDefinition& def, const QString& code, bool es,
                 int* codeLine, const QList<ResolvedInclude>& includes,
                 QList<IncludeSpan>* spans)
{
    QString preamble = RenderResourceCache::fragmentPreamble();
    if (def.outputs.size() > 1) {
        // process() writes the out_ globals; main() copies them to the
        // fragment outputs. Declared here: main() comes before the code.
        QString outs, copies;
        for (int i = 0; i < def.outputs.size(); ++i) {
            const QString frag = fragOutputName(i);
            const QString global = QStringLiteral("out_") + def.outputs[i].name;
            outs += (es ? QStringLiteral("layout(location = %1) out vec4 %2;\n").arg(i).arg(frag)
                        : QStringLiteral("out vec4 %1;\n").arg(frag));
            outs += QStringLiteral("vec4 %1 = vec4(0.0, 0.0, 0.0, 1.0);\n").arg(global);
            copies += def.clampOutput
                          ? QStringLiteral("%1 = clamp(%2, 0.0, 1.0);\n").arg(frag, global)
                          : QStringLiteral("%1 = %2;\n").arg(frag, global);
        }
        preamble.replace(QStringLiteral("vec4 process(vec2 uv);"),
                         QStringLiteral("void process(vec2 uv);"));
        preamble.replace(QStringLiteral("out vec4 fragColor;"), outs);
        preamble.replace(QStringLiteral("vec4 result = process(v_texCoord);"),
                         QStringLiteral("process(v_texCoord);"));
        preamble.replace(QStringLiteral("fragColor = clamp(result, 0.0, 1.0);"), copies);
    }
    if (!def.clampOutput)
        preamble.replace(QStringLiteral("fragColor = clamp(result, 0.0, 1.0);"),
                         QStringLiteral("fragColor = result;"));
    if (es)
        preamble.replace(QStringLiteral("#version 150 core"),
                         QStringLiteral("#version 300 es\n"
                                        "precision highp float;\n"
                                        "precision highp int;"));
    // #version has to come first; drop the raw string's leading blank line.
    preamble = preamble.trimmed() + QLatin1Char('\n');

    QString source = preamble + RenderResourceCache::randomLib() +
                     RenderResourceCache::gradientLib() +
                     RenderResourceCache::curveLib() + QLatin1Char('\n');
    // Included libraries (§B3.4): they can use the API above, and the
    // shader's code (after its declarations) can use them.
    if (spans)
        spans->clear();
    for (const auto& inc : includes) {
        QString text = inc.code;
        if (!text.endsWith(QLatin1Char('\n')))
            text += QLatin1Char('\n');
        if (spans)
            spans->append({inc.name, int(source.count(QLatin1Char('\n'))) + 1,
                           int(text.count(QLatin1Char('\n')))});
        source += text;
    }
    source += def.declarations();
    if (!source.endsWith(QLatin1Char('\n')))
        source += QLatin1Char('\n');
    if (codeLine)
        *codeLine = int(source.count(QLatin1Char('\n'))) + 1;
    return source + code + QLatin1Char('\n');
}

QString fragOutputName(int location)
{
    return QStringLiteral("_fragOut%1").arg(location);
}

// A line of the assembled source as the user sees it: in the code (from
// `codeLine` on), in an included library, or generated (0, no library).
static int mapLine(int line, int codeLine, const QList<IncludeSpan>& spans, QString* library)
{
    library->clear();
    if (line >= codeLine)
        return line - codeLine + 1;
    for (const auto& span : spans)
        if (line >= span.firstLine && line < span.firstLine + span.lines) {
            *library = span.library;
            return line - span.firstLine + 1;
        }
    return 0;
}

static QList<ShaderProblem> toProblems(const glsl::Result& r, int codeLine,
                                       const QString& suffix,
                                       const QList<IncludeSpan>& spans = {})
{
    QList<ShaderProblem> problems;
    for (const auto& d : r.diagnostics) {
        // Warnings about the generated code (the built-in libraries) aren't
        // the user's to fix; ones in an included library are.
        QString library;
        const int line = mapLine(d.line, codeLine, spans, &library);
        if (d.severity != glsl::Diagnostic::Error && line == 0)
            continue;
        // glslang notes it would use a SPIR-V extension for a constant
        // constructor (in two lines); nothing GLSL compilers care about.
        if (d.severity != glsl::Diagnostic::Error &&
            (d.message.contains(QLatin1String("GL_EXT_spec_constant_composites")) ||
             d.message.startsWith(QLatin1String("The following extension must be enabled"))))
            continue;
        // glslang's closing "'' : compilation terminated" after the first
        // error repeats nothing useful.
        if (d.message.contains(QLatin1String("compilation terminated")))
            continue;
        ShaderProblem p;
        p.severity = d.severity == glsl::Diagnostic::Error ? ShaderProblem::Error
                                                           : ShaderProblem::Warning;
        p.source = ShaderProblem::Compiler;
        p.line = line;
        p.library = library;
        // glslang quotes tokens with single quotes: "'prop_scal' : undeclared
        // identifier". Keep it, it's what users search for.
        p.message = d.message + suffix;
        problems.append(p);
    }
    if (!r.ok && problems.isEmpty())
        problems.append({ShaderProblem::Error, ShaderProblem::Compiler, 0,
                         r.log.trimmed() + suffix, QString()});
    return problems;
}

static QList<ShaderProblem> validateUnsuggested(const ShaderDefinition& def,
                                                const QString& code,
                                                const QList<ResolvedInclude>& includes);

// "'prop_scal' : undeclared identifier" gets "did you mean prop_scale?".
static QList<ShaderProblem> withSuggestions(const ShaderDefinition& def,
                                            QList<ShaderProblem> problems)
{
    static const QRegularExpression undeclared(
        QStringLiteral("^'([A-Za-z_]\\w*)' : (undeclared identifier|no matching overloaded function found)"));
    for (auto& p : problems) {
        const auto m = undeclared.match(p.message);
        if (!m.hasMatch())
            continue;
        const QString suggestion = suggestName(def, m.captured(1));
        if (!suggestion.isEmpty())
            p.message += QStringLiteral(" — did you mean %1?").arg(suggestion);
    }
    return problems;
}

QList<ShaderProblem> validate(const ShaderDefinition& def, const QString& code,
                              const QList<ResolvedInclude>& includes)
{
    return withSuggestions(def, validateUnsuggested(def, code, includes));
}

static QList<ShaderProblem> validateUnsuggested(const ShaderDefinition& def,
                                                const QString& code,
                                                const QList<ResolvedInclude>& includes)
{
    int esLine = 0;
    QList<IncludeSpan> esSpans;
    const QString es = assemble(def, code, true, &esLine, includes, &esSpans);
    const auto esResult = glsl::validateFragmentEs300(es);
    if (!esResult.ok)
        return toProblems(esResult, esLine, QString(), esSpans);

    // Valid ES can still be invalid desktop GLSL (precision rules, a few
    // built-ins); the desktop renders it, so check that too.
    int deskLine = 0;
    QList<IncludeSpan> deskSpans;
    const QString desk = assemble(def, code, false, &deskLine, includes, &deskSpans);
    const auto deskResult = glsl::validateFragmentDesktop150(desk);
    if (!deskResult.ok)
        return toProblems(deskResult, deskLine, QStringLiteral(" (desktop GLSL 1.50)"), deskSpans);

    // Warnings from the ES pass (the stricter one).
    return toProblems(esResult, esLine, QString(), esSpans);
}

QList<ResolvedInclude> resolveIncludes(const QStringList& includes,
                                       const QList<ShaderLibrary>& libraries,
                                       QList<ShaderProblem>* problems)
{
    QList<ResolvedInclude> resolved;
    QSet<QString> done;
    QStringList stack; // the include chain being followed, for cycles
    auto report = [&](const QString& message, const QString& library) {
        if (!problems)
            return;
        ShaderProblem p;
        p.severity = ShaderProblem::Error;
        p.source = ShaderProblem::Definition;
        p.message = message;
        p.library = library;
        if (!problems->contains(p))
            problems->append(p);
    };
    std::function<void(const QString&, const QString&)> visit = [&](const QString& name,
                                                                   const QString& from) {
        if (done.contains(name))
            return;
        if (stack.contains(name)) {
            report(QStringLiteral("Libraries include each other: %1.")
                       .arg((stack.mid(stack.indexOf(name)) << name).join(QStringLiteral(" → "))),
                   from);
            return;
        }
        if (stack.size() >= kMaxIncludeDepth) {
            report(QStringLiteral("Includes nest more than %1 deep (%2).")
                       .arg(kMaxIncludeDepth)
                       .arg((stack << name).join(QStringLiteral(" → "))),
                   from);
            stack.removeLast();
            return;
        }
        const ShaderLibrary* lib = nullptr;
        for (const auto& l : libraries)
            if (l.name == name)
                lib = &l;
        if (!lib) {
            report(QStringLiteral("There's no shader library \"%1\" in this file.").arg(name), from);
            return;
        }
        stack.append(name);
        for (const auto& inner : lib->includes)
            visit(inner, name);
        stack.removeLast();
        done.insert(name);
        resolved.append({lib->name, lib->code});
    };
    for (const auto& name : includes)
        visit(name, QString());
    return resolved;
}

QList<ShaderProblem> validateLibrary(const QString& name, const QList<ShaderLibrary>& libraries)
{
    QList<ShaderProblem> problems;
    const auto includes = resolveIncludes({name}, libraries, &problems);
    for (const auto& p : problems)
        if (p.severity == ShaderProblem::Error)
            return problems;
    ShaderDefinition def;
    ShaderPort out;
    out.id = QStringLiteral("o_out");
    out.name = QStringLiteral("output");
    def.outputs.append(out);
    for (auto p : validate(def, QStringLiteral("vec4 process(vec2 uv) { return vec4(0.0); }\n"),
                           includes)) {
        // Only what's in a library: the stand-in shader around it is ours.
        if (p.library.isEmpty() && p.line > 0)
            continue;
        problems.append(p);
    }
    return problems;
}

QList<ShaderProblem> parseDriverLog(const QString& log, int codeLine,
                                   const QList<IncludeSpan>& spans)
{
    // Mesa "0:12(5): error: …", NVIDIA "0(12) : error C1008: …",
    // AMD/Intel/Apple "ERROR: 0:12: …".
    static const QList<QRegularExpression> patterns = {
        QRegularExpression(R"(^\s*\d+:(\d+)\(\d+\):\s*(error|warning)\s*:?\s*(.*)$)",
                           QRegularExpression::CaseInsensitiveOption),
        QRegularExpression(R"(^\s*\d+\((\d+)\)\s*:\s*(error|warning)\s*\w*\s*:?\s*(.*)$)",
                           QRegularExpression::CaseInsensitiveOption),
        QRegularExpression(R"(^\s*(ERROR|WARNING):\s*\d+:(\d+):\s*(.*)$)",
                           QRegularExpression::CaseInsensitiveOption),
    };
    QList<ShaderProblem> problems;
    for (const auto& line : log.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        for (int i = 0; i < patterns.size(); ++i) {
            auto m = patterns[i].match(line);
            if (!m.hasMatch())
                continue;
            const QString sev = i == 2 ? m.captured(1) : m.captured(2);
            const int l = (i == 2 ? m.captured(2) : m.captured(1)).toInt();
            ShaderProblem p;
            p.severity = sev.compare(QLatin1String("warning"), Qt::CaseInsensitive) == 0
                             ? ShaderProblem::Warning
                             : ShaderProblem::Error;
            p.line = mapLine(l, codeLine, spans, &p.library);
            p.message = m.captured(3).trimmed();
            problems.append(p);
            break;
        }
    }
    bool anyError = false;
    for (const auto& p : problems)
        anyError |= p.severity == ShaderProblem::Error;
    if (!anyError && !log.trimmed().isEmpty())
        problems.append({ShaderProblem::Error, ShaderProblem::Compiler, 0,
                         log.trimmed(), QString()});
    return problems;
}

QList<QPair<int, int>> findIdentifier(const QString& code, const QString& name)
{
    QList<QPair<int, int>> found;
    if (name.isEmpty())
        return found;
    auto isIdent = [](QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); };
    const int n = int(code.size());
    int i = 0;
    while (i < n) {
        const QChar c = code[i];
        if (c == QLatin1Char('/') && i + 1 < n && code[i + 1] == QLatin1Char('/')) {
            const int end = int(code.indexOf(QLatin1Char('\n'), i));
            i = end < 0 ? n : end;
            continue;
        }
        if (c == QLatin1Char('/') && i + 1 < n && code[i + 1] == QLatin1Char('*')) {
            const int end = int(code.indexOf(QLatin1String("*/"), i + 2));
            i = end < 0 ? n : end + 2;
            continue;
        }
        if (isIdent(c)) {
            int end = i;
            while (end < n && isIdent(code[end]))
                ++end;
            if (!c.isDigit() && QStringView(code).mid(i, end - i) == name)
                found.append({i, end - i});
            i = end;
            continue;
        }
        ++i;
    }
    return found;
}

QStringList codeNamesFor(const ShaderDefinition& def, const QString& itemId)
{
    for (const auto& in : def.inputs)
        if (in.id == itemId)
            return {in.name, in.name + QStringLiteral("_connected")};
    for (const auto& p : def.params)
        if (p.id == itemId)
            return p.type == PropType::String ? QStringList()
                                              : QStringList{QStringLiteral("prop_") + p.name};
    for (const auto& o : def.outputs)
        if (o.id == itemId)
            return {QStringLiteral("out_") + o.name};
    return {};
}

QList<ApiEntry> apiReference()
{
    static const QList<ApiEntry> entries = []() {
        // One line each; the signatures come from the code itself.
        const QHash<QString, QString> docs = {
            {"process", "Your entry point: return the output color for this uv."},
            {"randomFloat", "A random number from the node's seed and an index you pick, "
                            "the same for every pixel; with start and end, in that range."},
            {"randomVec2", "Same as randomFloat(index) (kept for older nodes)."},
            {"hash12", "A pseudo-random float in 0-1 from a vec2 (per pixel, unlike randomFloat)."},
            {"hash22", "A pseudo-random vec2 in 0-1 from a vec2."},
            {"randomInt", "A random integer in [start, end) from the seed and an index."},
            {"randomBool", "A random true or false from the seed and an index."},
            {"sampleGradient", "A gradient parameter's color at t (0-1)."},
            {"evalCurve", "A curve parameter's value at x (0-1)."},
            {"_textureSize", "The texture's size in pixels; 1.0 / _textureSize is one texel."},
            {"_seed", "The random seed (the texture's plus the node's)."},
        };
        const QString source = RenderResourceCache::fragmentPreamble() +
                               RenderResourceCache::randomLib() +
                               RenderResourceCache::gradientLib() +
                               RenderResourceCache::curveLib();
        QList<ApiEntry> list;
        QSet<QString> seen;
        static const QRegularExpression function(QStringLiteral(
            "\\b(void|float|int|bool|vec[234]|ivec[234]|mat[234])\\s+([A-Za-z_]\\w*)\\s*\\(([^)]*)\\)"));
        for (auto it = function.globalMatch(source); it.hasNext();) {
            const auto m = it.next();
            const QString name = m.captured(2);
            QString params = m.captured(3).simplified();
            // Internal helpers, and the array form of sampleGradient that
            // the Gradient overload calls.
            if (name.startsWith(QLatin1Char('_')) || name == QLatin1String("main") ||
                name == QLatin1String("initRandom") || params.contains(QLatin1Char('[')))
                continue;
            const QString signature = m.captured(1) + QLatin1Char(' ') + name +
                                      QLatin1Char('(') + params + QLatin1Char(')');
            if (seen.contains(signature))
                continue;
            seen.insert(signature);
            list.append({name, signature, docs.value(name), false});
        }
        static const QRegularExpression uniform(
            QStringLiteral("uniform\\s+(\\w+)\\s+(_\\w+)\\s*;"));
        for (auto it = uniform.globalMatch(source); it.hasNext();) {
            const auto m = it.next();
            list.append({m.captured(2), m.captured(1) + QLatin1Char(' ') + m.captured(2),
                         docs.value(m.captured(2)), true});
        }
        return list;
    }();
    return entries;
}

// Edits (insert, delete, change, or swap two neighbours) from a to b.
static int editDistance(const QString& a, const QString& b)
{
    const int n = int(a.size()), m = int(b.size());
    QVector<QVector<int>> d(n + 1, QVector<int>(m + 1));
    for (int i = 0; i <= n; ++i)
        d[i][0] = i;
    for (int j = 0; j <= m; ++j)
        d[0][j] = j;
    for (int i = 1; i <= n; ++i)
        for (int j = 1; j <= m; ++j) {
            d[i][j] = std::min({d[i - 1][j] + 1, d[i][j - 1] + 1,
                                d[i - 1][j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1)});
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1])
                d[i][j] = std::min(d[i][j], d[i - 2][j - 2] + 1);
        }
    return d[n][m];
}

QString suggestName(const ShaderDefinition& def, const QString& word)
{
    QStringList candidates;
    for (const auto& in : def.inputs)
        candidates << in.name << in.name + QStringLiteral("_connected");
    for (const auto& p : def.params)
        if (p.type != PropType::String)
            candidates << QStringLiteral("prop_") + p.name;
    for (const auto& e : apiReference())
        candidates << e.name;
    QString best;
    int bestDistance = std::max(1, int(word.size()) / 3) + 1;
    for (const auto& c : std::as_const(candidates)) {
        if (c == word)
            continue;
        const int d = editDistance(word.toLower(), c.toLower());
        if (d < bestDistance) {
            bestDistance = d;
            best = c;
        }
    }
    return best;
}

QString renameIdentifier(const QString& code, const QString& from, const QString& to)
{
    if (from.isEmpty() || from == to)
        return code;
    auto isIdent = [](QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); };
    QString out;
    out.reserve(code.size());
    const int n = int(code.size());
    int i = 0;
    while (i < n) {
        const QChar c = code[i];
        // Comments are copied untouched.
        if (c == QLatin1Char('/') && i + 1 < n && code[i + 1] == QLatin1Char('/')) {
            int end = int(code.indexOf(QLatin1Char('\n'), i));
            if (end < 0)
                end = n;
            out += QStringView(code).mid(i, end - i);
            i = end;
            continue;
        }
        if (c == QLatin1Char('/') && i + 1 < n && code[i + 1] == QLatin1Char('*')) {
            int end = int(code.indexOf(QLatin1String("*/"), i + 2));
            end = end < 0 ? n : end + 2;
            out += QStringView(code).mid(i, end - i);
            i = end;
            continue;
        }
        if (isIdent(c)) {
            int end = i;
            while (end < n && isIdent(code[end]))
                ++end;
            const QStringView word = QStringView(code).mid(i, end - i);
            // A number ("1e5", "0x1f") isn't an identifier.
            if (!c.isDigit() && word == from)
                out += to;
            else
                out += word;
            i = end;
            continue;
        }
        out += c;
        ++i;
    }
    return out;
}

// Where `process` is defined with `returnType` in front: the offset of the
// return type, and of the body's braces. False when there is no definition.
static bool findProcess(const QString& code, const QString& returnType, int* typeAt,
                        int* bodyOpen, int* bodyClose)
{
    auto isSpace = [](QChar c) { return c.isSpace(); };
    for (const auto& [at, len] : findIdentifier(code, QStringLiteral("process"))) {
        int b = at - 1;
        while (b >= 0 && isSpace(code[b]))
            --b;
        const int typeStart = b - int(returnType.size()) + 1;
        if (typeStart < 0 || QStringView(code).mid(typeStart, returnType.size()) != returnType)
            continue;
        if (typeStart > 0 && (code[typeStart - 1].isLetterOrNumber() ||
                              code[typeStart - 1] == QLatin1Char('_')))
            continue;
        int i = at + len;
        while (i < code.size() && isSpace(code[i]))
            ++i;
        if (i >= code.size() || code[i] != QLatin1Char('('))
            continue;
        const int close = int(code.indexOf(QLatin1Char(')'), i));
        if (close < 0)
            continue;
        i = close + 1;
        while (i < code.size() && isSpace(code[i]))
            ++i;
        if (i >= code.size() || code[i] != QLatin1Char('{'))
            continue; // a prototype
        // The matching brace, skipping comments.
        int depth = 0;
        for (int j = i; j < code.size(); ++j) {
            const QChar c = code[j];
            if (c == QLatin1Char('/') && j + 1 < code.size() && code[j + 1] == QLatin1Char('/')) {
                const int end = int(code.indexOf(QLatin1Char('\n'), j));
                j = end < 0 ? int(code.size()) : end;
                continue;
            }
            if (c == QLatin1Char('/') && j + 1 < code.size() && code[j + 1] == QLatin1Char('*')) {
                const int end = int(code.indexOf(QLatin1String("*/"), j + 2));
                j = end < 0 ? int(code.size()) : end + 1;
                continue;
            }
            if (c == QLatin1Char('{'))
                ++depth;
            else if (c == QLatin1Char('}') && --depth == 0) {
                *typeAt = typeStart;
                *bodyOpen = i;
                *bodyClose = j;
                return true;
            }
        }
    }
    return false;
}

QString toMultiOutputCode(const QString& code, const QString& outputName)
{
    int typeAt = 0, open = 0, close = 0;
    if (!findProcess(code, QStringLiteral("vec4"), &typeAt, &open, &close))
        return code;
    QString out = code;
    // Last first, so earlier offsets hold.
    auto returns = findIdentifier(code, QStringLiteral("return"));
    for (int r = int(returns.size()) - 1; r >= 0; --r) {
        const int at = returns[r].first;
        if (at < open || at > close)
            continue;
        // The expression: up to the `;` outside parentheses.
        int depth = 0, end = at + 6;
        for (; end < close; ++end) {
            const QChar c = code[end];
            if (c == QLatin1Char('(') || c == QLatin1Char('['))
                ++depth;
            else if (c == QLatin1Char(')') || c == QLatin1Char(']'))
                --depth;
            else if (c == QLatin1Char(';') && depth <= 0)
                break;
        }
        const QString expr = code.mid(at + 6, end - at - 6).trimmed();
        if (end >= close || expr.isEmpty())
            continue;
        out.replace(at, end + 1 - at,
                    QStringLiteral("{ out_%1 = %2; return; }").arg(outputName, expr));
    }
    out.replace(typeAt, 4, QStringLiteral("void"));
    return out;
}

QString toSingleOutputCode(const QString& code, const QString& outputName)
{
    int typeAt = 0, open = 0, close = 0;
    if (!findProcess(code, QStringLiteral("void"), &typeAt, &open, &close))
        return code;
    QString body = code.mid(open, close + 1 - open);
    const QString name = QRegularExpression::escape(QStringLiteral("out_") + outputName);
    body.replace(QRegularExpression(QStringLiteral(R"(\{\s*%1\s*=\s*([^;{}]*?)\s*;\s*return\s*;\s*\})").arg(name)),
                 QStringLiteral("return \\1;"));
    body.replace(QRegularExpression(QStringLiteral(R"(\b%1\s*=\s*([^;{}]*?)\s*;\s*return\s*;)").arg(name)),
                 QStringLiteral("return \\1;"));
    return code.left(typeAt) + QStringLiteral("vec4") + code.mid(typeAt + 4, open - typeAt - 4) +
           body + code.mid(close + 1);
}

QString renameInCode(const QString& code, const ShaderDefinition& before,
                     const ShaderDefinition& after)
{
    QString result = code;
    for (const auto& b : before.inputs)
        if (const auto* a = after.input(b.id); a && a->name != b.name) {
            result = renameIdentifier(result, b.name, a->name);
            result = renameIdentifier(result, b.name + QStringLiteral("_connected"),
                                      a->name + QStringLiteral("_connected"));
        }
    for (const auto& b : before.params)
        for (const auto& a : after.params)
            if (a.id == b.id && a.name != b.name)
                result = renameIdentifier(result, QStringLiteral("prop_") + b.name,
                                          QStringLiteral("prop_") + a.name);
    for (const auto& b : before.outputs)
        for (const auto& a : after.outputs)
            if (a.id == b.id && a.name != b.name)
                result = renameIdentifier(result, QStringLiteral("out_") + b.name,
                                          QStringLiteral("out_") + a.name);
    return result;
}

ShaderDefinition filterTemplateDefinition()
{
    ShaderDefinition def;
    ShaderPort in;
    in.id = QStringLiteral("i_image");
    in.name = QStringLiteral("image");
    in.label = QStringLiteral("Image");
    def.inputs.append(in);

    ShaderParam scale;
    scale.id = QStringLiteral("p_scale");
    scale.name = QStringLiteral("scale");
    scale.label = QStringLiteral("Scale");
    scale.type = PropType::Float;
    scale.defaultValue = 8.0;
    scale.hasMin = scale.hasMax = scale.hasStep = true;
    scale.min = 1;
    scale.max = 32;
    scale.step = 0.1;
    def.params.append(scale);

    ShaderParam tint;
    tint.id = QStringLiteral("p_tint");
    tint.name = QStringLiteral("tint");
    tint.label = QStringLiteral("Tint");
    tint.type = PropType::Color;
    tint.defaultValue = QJsonObject{{"r", 1.0}, {"g", 0.55}, {"b", 0.2}, {"a", 1.0}};
    def.params.append(tint);

    ShaderPort out;
    out.id = QStringLiteral("o_out");
    out.name = QStringLiteral("output");
    out.label = QStringLiteral("Output");
    def.outputs.append(out);
    return def;
}

QString filterTemplateCode()
{
    return QStringLiteral(
        "// Inputs, parameters and outputs are set in the Interface panel.\n"
        "// Read an input with texture(image, uv); image_connected says\n"
        "// whether anything is wired in. Parameters are prop_<name>.\n"
        "vec4 process(vec2 uv)\n"
        "{\n"
        "    vec4 base = image_connected ? texture(image, uv) : vec4(0.5, 0.5, 0.5, 1.0);\n"
        "    vec2 cell = floor(uv * prop_scale);\n"
        "    float checker = mod(cell.x + cell.y, 2.0);\n"
        "    return mix(base, base * prop_tint, checker);\n"
        "}\n");
}

static ShaderDefinition definitionFrom(const char* json)
{
    return ShaderDefinition::fromJson(QJsonDocument::fromJson(QByteArray(json)).object());
}

QList<ShaderTemplate> templates()
{
    QList<ShaderTemplate> list;

    list.append({QStringLiteral("generator"), QStringLiteral("Generator"),
                 QStringLiteral("No inputs: makes a pattern from uv."),
                 definitionFrom(R"({
  "inputs": [],
  "params": [
    {"id": "p_scale", "name": "scale", "label": "Scale", "type": "float",
     "default": 6, "min": 1, "max": 32, "step": 0.1},
    {"id": "p_colorA", "name": "colorA", "label": "Color A", "type": "color",
     "default": {"r": 0.1, "g": 0.1, "b": 0.12, "a": 1}},
    {"id": "p_colorB", "name": "colorB", "label": "Color B", "type": "color",
     "default": {"r": 0.95, "g": 0.75, "b": 0.4, "a": 1}}
  ],
  "outputs": [{"id": "o_out", "name": "output", "label": "Output", "kind": "color"}]
})"),
                 QStringLiteral(
                     "// A generator has no inputs: it makes a pattern from uv.\n"
                     "// randomFloat(i) gives a random number per seed and index.\n"
                     "vec4 process(vec2 uv)\n"
                     "{\n"
                     "    vec2 p = uv * prop_scale * 6.28318530718;\n"
                     "    float waves = sin(p.x + sin(p.y * 0.5) * 2.0) * cos(p.y);\n"
                     "    float t = waves * 0.5 + 0.5;\n"
                     "    return mix(prop_colorA, prop_colorB, t);\n"
                     "}\n")});

    list.append({QStringLiteral("filter"), QStringLiteral("Filter"),
                 QStringLiteral("One input, changed by its parameters."),
                 filterTemplateDefinition(), filterTemplateCode()});

    list.append({QStringLiteral("blend"), QStringLiteral("Blend"),
                 QStringLiteral("Two inputs combined with a blend mode."),
                 definitionFrom(R"({
  "inputs": [
    {"id": "i_fg", "name": "foreground", "label": "Foreground", "kind": "color"},
    {"id": "i_bg", "name": "background", "label": "Background", "kind": "color"}
  ],
  "params": [
    {"id": "p_mode", "name": "mode", "label": "Mode", "type": "enum",
     "options": ["Mix", "Multiply", "Add", "Screen", "Overlay"], "default": 0},
    {"id": "p_opacity", "name": "opacity", "label": "Opacity", "type": "float",
     "default": 1, "min": 0, "max": 1, "step": 0.01}
  ],
  "outputs": [{"id": "o_out", "name": "output", "label": "Output", "kind": "color"}]
})"),
                 QStringLiteral(
                     "// Two inputs and a mode enum: prop_mode is the option's index.\n"
                     "vec3 overlay(vec3 b, vec3 f)\n"
                     "{\n"
                     "    return mix(2.0 * b * f, 1.0 - 2.0 * (1.0 - b) * (1.0 - f), step(0.5, b));\n"
                     "}\n"
                     "\n"
                     "vec4 process(vec2 uv)\n"
                     "{\n"
                     "    vec4 f = foreground_connected ? texture(foreground, uv) : vec4(1.0);\n"
                     "    vec4 b = background_connected ? texture(background, uv) : vec4(0.0, 0.0, 0.0, 1.0);\n"
                     "    vec3 c = f.rgb;\n"
                     "    if (prop_mode == 1) c = b.rgb * f.rgb;\n"
                     "    else if (prop_mode == 2) c = b.rgb + f.rgb;\n"
                     "    else if (prop_mode == 3) c = 1.0 - (1.0 - b.rgb) * (1.0 - f.rgb);\n"
                     "    else if (prop_mode == 4) c = overlay(b.rgb, f.rgb);\n"
                     "    return vec4(mix(b.rgb, c, prop_opacity * f.a), b.a);\n"
                     "}\n")});

    list.append({QStringLiteral("normal"), QStringLiteral("Normal from Height"),
                 QStringLiteral("A normal map from a height input, using _textureSize."),
                 definitionFrom(R"({
  "inputs": [{"id": "i_height", "name": "height", "label": "Height", "kind": "grayscale"}],
  "params": [
    {"id": "p_strength", "name": "strength", "label": "Strength", "type": "float",
     "default": 4, "min": 0, "max": 32, "step": 0.1}
  ],
  "outputs": [{"id": "o_out", "name": "output", "label": "Normal", "kind": "color"}]
})"),
                 QStringLiteral(
                     "// _textureSize is the texture's size in pixels: step one texel.\n"
                     "float h(vec2 uv)\n"
                     "{\n"
                     "    return texture(height, uv).r;\n"
                     "}\n"
                     "\n"
                     "vec4 process(vec2 uv)\n"
                     "{\n"
                     "    if (!height_connected)\n"
                     "        return vec4(0.5, 0.5, 1.0, 1.0);\n"
                     "    vec2 texel = 1.0 / _textureSize;\n"
                     "    float dx = h(uv + vec2(texel.x, 0.0)) - h(uv - vec2(texel.x, 0.0));\n"
                     "    float dy = h(uv + vec2(0.0, texel.y)) - h(uv - vec2(0.0, texel.y));\n"
                     "    vec3 n = normalize(vec3(-dx * prop_strength, -dy * prop_strength, 1.0));\n"
                     "    return vec4(n * 0.5 + 0.5, 1.0);\n"
                     "}\n")});

    list.append({QStringLiteral("gradientmap"), QStringLiteral("Gradient Map"),
                 QStringLiteral("Colors an input's brightness with a gradient."),
                 definitionFrom(R"({
  "inputs": [{"id": "i_image", "name": "image", "label": "Image", "kind": "grayscale"}],
  "params": [
    {"id": "p_gradient", "name": "gradient", "label": "Gradient", "type": "gradient"}
  ],
  "outputs": [{"id": "o_out", "name": "output", "label": "Output", "kind": "color"}]
})"),
                 QStringLiteral(
                     "// sampleGradient(g, t) reads a gradient parameter at t in 0-1.\n"
                     "vec4 process(vec2 uv)\n"
                     "{\n"
                     "    float t = image_connected ? dot(texture(image, uv).rgb, vec3(0.299, 0.587, 0.114)) : uv.x;\n"
                     "    return vec4(sampleGradient(prop_gradient, t), 1.0);\n"
                     "}\n")});
    return list;
}

ShaderTemplate shaderTemplate(const QString& id)
{
    const auto list = templates();
    for (const auto& t : list)
        if (t.id == id)
            return t;
    return list[1];
}

} // namespace shadersource
