#pragma once

// Shader textures (spec Part B): a texture whose content is GLSL code
// instead of a node graph. `ShaderDefinition` is `<id>.shader.json`, the
// interface (inputs, parameters, outputs) the user builds in the Interface
// panel; the code is `<id>.shader.glsl`. Graphs use a shader through a
// `@texture` node (textureinstancenode.h).

#include "props.h"

#include <QColor>
#include <QJsonObject>
#include <QMetaType>
#include <QJsonValue>
#include <QList>
#include <QString>
#include <QStringList>

// One entry in the Problems list: a definition error or a compiler
// diagnostic.
struct ShaderProblem {
    enum Severity { Error, Warning };
    enum Source { Definition, Compiler };

    Severity severity = Error;
    Source source = Compiler;
    // 1-based line in the user's code; 0 when it isn't about a line.
    int line = 0;
    QString message;
    // The input, param or output a definition problem is about.
    QString itemId;
    // The shader library (§B3.4) `line` is in; empty for the shader's code.
    QString library;

    bool operator==(const ShaderProblem& o) const
    {
        return severity == o.severity && source == o.source &&
               line == o.line && message == o.message && itemId == o.itemId &&
               library == o.library;
    }
};

Q_DECLARE_METATYPE(ShaderProblem)

// An input or output port.
struct ShaderPort {
    QString id;   // stable, never shown; connections are keyed by it
    QString name; // the GLSL identifier
    QString label;
    QString kind = QStringLiteral("color"); // "color" or "grayscale"
    QJsonObject extra; // keys this version doesn't know

    QString displayLabel() const { return label.isEmpty() ? name : label; }
    QJsonObject toJson() const;
    static ShaderPort fromJson(const QJsonObject& obj);
    bool operator==(const ShaderPort& o) const;
};

struct ShaderParam {
    QString id;
    QString name;
    QString label;
    QString group;
    PropType::Value type = PropType::Float;
    // In Prop::toJsonValue form; null for the type's own default.
    QJsonValue defaultValue;
    bool hasMin = false, hasMax = false, hasStep = false;
    double min = 0, max = 1, step = 0.01;
    QStringList options; // enum
    QJsonObject extra;

    QString displayLabel() const { return label.isEmpty() ? name : label; }
    // The type as written in shader.json ("float", "color", …).
    QString typeName() const { return typeToString(type); }
    static QString typeToString(PropType::Value type);
    static PropType::Value typeFromString(const QString& name);

    // A prop for the Properties panel, named by `id`, holding the default.
    Prop* createProp() const;
    // Copies label, range and options onto an existing prop of this type
    // (its value is clamped to the new range).
    void applyTo(Prop* prop) const;
    // The default in Prop::toJsonValue form, so instances can tell an
    // override from a default by comparing values.
    QJsonValue defaultJson() const;

    QJsonObject toJson() const;
    static ShaderParam fromJson(const QJsonObject& obj);
    bool operator==(const ShaderParam& o) const;
};

// What feeds an input in a standalone preview (spec §B4.3): the shader
// shown with no graph using it. Stored in shader.json's "preview".
struct PreviewSource {
    enum Kind { None, Color, Image };
    Kind kind = None;
    QColor color = QColor(128, 128, 128);
    QString image; // "asset:…"
    bool operator==(const PreviewSource& o) const
    {
        return kind == o.kind && color == o.color && image == o.image;
    }
};

struct ShaderDefinition {
    int version = 1;
    QList<ShaderPort> inputs;
    QList<ShaderParam> params;
    QList<ShaderPort> outputs;
    bool clampOutput = true;
    QStringList includes;
    QJsonObject preview;
    QJsonObject extra;

    const ShaderPort* input(const QString& id) const;

    // The standalone preview's source for an input; None when unset.
    PreviewSource previewSource(const QString& inputId) const;
    void setPreviewSource(const QString& inputId, const PreviewSource& source);
    const ShaderParam* param(const QString& id) const;

    QJsonObject toJson() const;
    // Lenient: unknown keys are kept, malformed items skipped (and reported
    // in `problems`). validate() says whether the result can be used.
    static ShaderDefinition fromJson(const QJsonObject& obj,
                                     QList<ShaderProblem>* problems = nullptr);

    // Duplicate or reserved names, invalid identifiers, defaults outside
    // their range, over the WebGL2 budgets (spec §B3.7). Empty when usable.
    QList<ShaderProblem> validate() const;
    bool isValid() const;

    // The WebGL2 budgets (spec §B3.7): uniform vectors used (of 200) and
    // fragment samplers used (of 15).
    int uniformVectors() const;
    int samplers() const;
    static constexpr int kMaxUniformVectors = 200;
    static constexpr int kMaxSamplers = 15;
    // WebGL2's guaranteed MAX_DRAW_BUFFERS: one pass writes them all.
    static constexpr int kMaxOutputs = 4;

    // The uniforms user code can use: `<input>`, `<input>_connected` and
    // `prop_<name>`, as built-in nodes get them.
    QString declarations() const;

    // A fresh id for a new item ("i_…", "p_…", "o_…") that this definition
    // doesn't use.
    QString newId(const QString& prefix) const;
    // `base`, `base2`, `base3`… unused as a GLSL name here.
    QString uniqueName(const QString& base) const;
    // A parameter of `type` as the Interface panel adds it: a fresh id, an
    // unused name and usable defaults. Not added to the definition.
    ShaderParam newParam(PropType::Value type) const;

    bool operator==(const ShaderDefinition& o) const;
    bool operator!=(const ShaderDefinition& o) const { return !(*this == o); }
};

// A shared shader library (spec §B3.4): functions any shader in the file
// can include, as `<name>.lib.glsl`. A library can include others.
struct ShaderLibrary {
    QString name; // [A-Za-z0-9_-]+, unique in the file; the include key
    QString code;
    QStringList includes;
    bool operator==(const ShaderLibrary& o) const
    {
        return name == o.name && code == o.code && includes == o.includes;
    }
};
// A library name a file can hold: letters, digits, _ and -.
bool isValidLibraryName(const QString& name);

// A library as compiled into a shader: in dependency order, each once.
struct ResolvedInclude {
    QString name;
    QString code;
    bool operator==(const ResolvedInclude& o) const { return name == o.name && code == o.code; }
};

// Where an included library sits in the assembled source: lines
// [firstLine, firstLine + lines), 1-based.
struct IncludeSpan {
    QString library;
    int firstLine = 0;
    int lines = 0;
};

// GLSL identifier rules plus the names the generated code already uses.
bool isValidShaderIdentifier(const QString& name);
bool isReservedShaderName(const QString& name);

// A shader texture's content. Lives on its TextureProject (kind Shader).
struct ShaderTextureData {
    ShaderDefinition definition;
    QString code;
    // Bumped by every change to the definition or code: renderers recompile
    // and instances resync when it moves.
    quint64 revision = 1;
    // A shader.json that didn't validate when the file was read: the shader
    // uses `definition` (its last valid interface, or an empty one) and
    // writes this back until the interface is edited, so a hand edit isn't
    // lost.
    QJsonObject invalidDefinitionJson;
    QList<ShaderProblem> loadProblems;
    // The libraries `definition.includes` pulls in, resolved by the
    // document (TextureDocument::resolveShaderIncludes), and what was wrong
    // with them: an unknown name, a cycle, too deep.
    QList<ResolvedInclude> includes;
    QList<ShaderProblem> includeProblems;
};

namespace shadersource {

// The complete fragment shader for the code: the node preamble, the shared
// libraries, the declarations, then the code. `es` gives GLSL ES 3.00 (the
// web, and validation); otherwise desktop GLSL 1.50.
// `codeLine` is set to the 1-based line the code's first line lands on, so
// compiler lines map back with line - codeLine + 1.
//
// One output: `vec4 process(vec2 uv)` returns it. Two to four: `void
// process(vec2 uv)` writes the globals `out_<name>` (opaque black to start),
// and main() copies each to fragment output i (`_fragOut<i>`, bound to
// location i; see fragOutputName).
// `includes` go after the built-in libraries and before the declarations;
// `spans` says where each landed.
QString assemble(const ShaderDefinition& def, const QString& code, bool es,
                 int* codeLine = nullptr, const QList<ResolvedInclude>& includes = {},
                 QList<IncludeSpan>* spans = nullptr);

// The libraries `includes` pulls in from `libraries`, dependencies first,
// each once. Unknown names, cycles and nesting deeper than kMaxIncludeDepth
// are reported in `problems` (and skipped).
QList<ResolvedInclude> resolveIncludes(const QStringList& includes,
                                       const QList<ShaderLibrary>& libraries,
                                       QList<ShaderProblem>* problems = nullptr);
constexpr int kMaxIncludeDepth = 8;

// A library on its own: its includes resolved and its code compiled inside a
// minimal shader, so its problems show before any shader uses it. Problems
// are about `name` (or the libraries it includes).
QList<ShaderProblem> validateLibrary(const QString& name, const QList<ShaderLibrary>& libraries);

// The fragment outputs of a multi-output shader, by location.
QString fragOutputName(int location);

// Code for a shader going from one output to several: `vec4 process` turns
// into `void process`, and each `return x;` in it into
// `{ out_<name> = x; return; }`. Returns `code` unchanged when it has no
// `vec4 process(`.
QString toMultiOutputCode(const QString& code, const QString& outputName);
// The reverse, for a shader going back to one output: `void process` turns
// into `vec4 process`, and `{ out_<name> = x; return; }` (and plain
// `out_<name> = x; return;`) back into `return x;`. Other uses of the
// outputs are left for the user (they show as errors).
QString toSingleOutputCode(const QString& code, const QString& outputName);

// Validates with glslang as GLSL ES 3.00 against the WebGL2 limits and as
// GLSL 1.50, and maps the diagnostics to code lines. Empty when it
// compiles everywhere. Thread-safe.
QList<ShaderProblem> validate(const ShaderDefinition& def, const QString& code,
                              const QList<ResolvedInclude>& includes = {});

// Problems from a driver's info log (Mesa, NVIDIA, AMD/Intel, Apple
// formats), mapped to code lines; a single unplaced problem holding the log
// when nothing matches.
QList<ShaderProblem> parseDriverLog(const QString& log, int codeLine,
                                   const QList<IncludeSpan>& spans = {});

// `code` with every use of the identifier `from` renamed to `to`. Whole
// identifiers only; comments are left as they are.
QString renameIdentifier(const QString& code, const QString& from, const QString& to);

// Where the identifier `name` is used in `code`: {start, length} of every
// whole-identifier occurrence outside comments.
QList<QPair<int, int>> findIdentifier(const QString& code, const QString& name);

// The names code uses for an interface item: an input's `name` and
// `name_connected`, a parameter's `prop_name`, an output's `out_name`.
QStringList codeNamesFor(const ShaderDefinition& def, const QString& itemId);

// What shader code can call or read besides GLSL itself (spec §B5 "Help"),
// read from the generated preamble and libraries so it can't drift from
// them: randomFloat, sampleGradient, evalCurve, _textureSize, _seed, …
struct ApiEntry {
    QString name;      // "randomFloat"
    QString signature; // "float randomFloat(int index, float start, float end)"
    QString doc;       // one line, may be empty
    bool isVariable = false;
};
QList<ApiEntry> apiReference();

// The declared or API name closest to `word` (a likely typo), or empty.
QString suggestName(const ShaderDefinition& def, const QString& word);

// `code` following a rename in the interface of `before` to `after`: every
// input, parameter and output whose name changed is renamed where the code
// uses it (`name`, `name_connected`, `prop_name`, `out_name`).
QString renameInCode(const QString& code, const ShaderDefinition& before,
                     const ShaderDefinition& after);

// The starting point for a new shader: one color input, a scale and tint.
ShaderDefinition filterTemplateDefinition();
QString filterTemplateCode();

// Starting points offered by Add Custom Shader and the editor's Templates
// menu (spec §B5): Generator, Filter, Blend, Normal from Height, Gradient
// Map. Each validates and compiles everywhere.
struct ShaderTemplate {
    QString id;   // "filter"
    QString name; // "Filter"
    QString description;
    ShaderDefinition definition;
    QString code;
};
QList<ShaderTemplate> templates();
// The template with `id`; Filter when there is none.
ShaderTemplate shaderTemplate(const QString& id);

} // namespace shadersource
