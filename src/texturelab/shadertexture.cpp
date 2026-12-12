#include "shadertexture.h"

#include <QJsonDocument>

#include "graphics/noderenderer.h"
#include "shaders/glslvalidator.h"

#include <QJsonArray>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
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
            error(id, QStringLiteral("A %1 has no id.").arg(what));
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

    if (outputs.size() != kMaxOutputs)
        error(QString(), QStringLiteral("A shader has exactly one output."));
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

namespace shadersource {

QString assemble(const ShaderDefinition& def, const QString& code, bool es,
                 int* codeLine)
{
    QString preamble = RenderResourceCache::fragmentPreamble();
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
                     RenderResourceCache::curveLib() + QLatin1Char('\n') +
                     def.declarations();
    if (!source.endsWith(QLatin1Char('\n')))
        source += QLatin1Char('\n');
    if (codeLine)
        *codeLine = int(source.count(QLatin1Char('\n'))) + 1;
    return source + code + QLatin1Char('\n');
}

static QList<ShaderProblem> toProblems(const glsl::Result& r, int codeLine,
                                       const QString& suffix)
{
    QList<ShaderProblem> problems;
    for (const auto& d : r.diagnostics) {
        // Warnings about the generated code (the shared libraries) aren't
        // the user's to fix.
        if (d.severity != glsl::Diagnostic::Error && d.line < codeLine)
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
        p.line = d.line >= codeLine ? d.line - codeLine + 1 : 0;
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

QList<ShaderProblem> validate(const ShaderDefinition& def, const QString& code)
{
    int esLine = 0;
    const QString es = assemble(def, code, true, &esLine);
    const auto esResult = glsl::validateFragmentEs300(es);
    if (!esResult.ok)
        return toProblems(esResult, esLine, QString());

    // Valid ES can still be invalid desktop GLSL (precision rules, a few
    // built-ins); the desktop renders it, so check that too.
    int deskLine = 0;
    const QString desk = assemble(def, code, false, &deskLine);
    const auto deskResult = glsl::validateFragmentDesktop150(desk);
    if (!deskResult.ok)
        return toProblems(deskResult, deskLine, QStringLiteral(" (desktop GLSL 1.50)"));

    // Warnings from the ES pass (the stricter one).
    return toProblems(esResult, esLine, QString());
}

QList<ShaderProblem> parseDriverLog(const QString& log, int codeLine)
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
            p.line = l >= codeLine ? l - codeLine + 1 : 0;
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
