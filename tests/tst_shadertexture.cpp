// Shader textures (spec Part B, M4): the shader.json interface, validation
// and budgets, generated declarations, glslang diagnostics on the right
// lines, the @texture node's binding and drift rules, and package round
// trips.

#include "document.h"
#include "libraries/library.h"
#include "models.h"
#include "package/tlab.h"
#include "package/assetstore.h"
#include "project.h"
#include "props.h"
#include "textureinstancenode.h"
#include "shadertexture.h"
#include "shaderconvert.h"
#include "libraries/libversion.h"
#include "undo/documentcommands.h"
#include "clipboard.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QUndoStack>
#include <QtTest>

#include <miniz.h>

namespace {

struct Fixture {
    TextureDocumentPtr doc;
    TextureProjectPtr graph;
    TextureProjectPtr shader;
    TextureNodePtr instance;
    TextureNodePtr color;

    TextureInstanceNode* node() const
    {
        return static_cast<TextureInstanceNode*>(instance.data());
    }
};

Fixture makeFixture()
{
    Fixture f;
    f.graph = TextureProject::createEmpty();
    f.graph->name = QStringLiteral("Graph");
    f.doc = TextureDocument::wrap(f.graph);

    f.shader = Project::createShaderTexture(
        shadersource::filterTemplateDefinition().toJson(),
        shadersource::filterTemplateCode());
    f.shader->name = QStringLiteral("Checker");
    f.doc->insertTexture(1, f.shader);

    f.color = f.graph->library->createNode(QStringLiteral("color"));
    f.graph->addNode(f.color);
    auto* inst = new TextureInstanceNode();
    inst->refTextureId = f.shader->textureId;
    f.instance = TextureNodePtr(inst);
    f.graph->addNode(f.instance);
    f.graph->addConnection(f.color, f.instance, QStringLiteral("i_image"));
    return f;
}

QJsonObject jsonEntryOf(const QByteArray& zipBytes, const QString& name)
{
    mz_zip_archive zip = {};
    if (!mz_zip_reader_init_mem(&zip, zipBytes.constData(), size_t(zipBytes.size()), 0))
        return {};
    size_t size = 0;
    void* data = mz_zip_reader_extract_file_to_heap(&zip, name.toUtf8().constData(), &size, 0);
    QJsonObject obj;
    if (data) {
        obj = QJsonDocument::fromJson(QByteArray(static_cast<const char*>(data), int(size))).object();
        mz_free(data);
    }
    mz_zip_reader_end(&zip);
    return obj;
}

QJsonObject manifestOf(const QByteArray& zipBytes)
{
    mz_zip_archive zip = {};
    if (!mz_zip_reader_init_mem(&zip, zipBytes.constData(), size_t(zipBytes.size()), 0))
        return {};
    size_t size = 0;
    void* data = mz_zip_reader_extract_file_to_heap(&zip, "manifest.json", &size, 0);
    QJsonObject obj;
    if (data) {
        obj = QJsonDocument::fromJson(QByteArray(static_cast<const char*>(data), int(size))).object();
        mz_free(data);
    }
    mz_zip_reader_end(&zip);
    return obj;
}

// The package with its manifest replaced.
QByteArray withManifest(const QByteArray& zipBytes, const QJsonObject& manifest)
{
    mz_zip_archive in = {}, out = {};
    mz_zip_reader_init_mem(&in, zipBytes.constData(), size_t(zipBytes.size()), 0);
    mz_zip_writer_init_heap(&out, 0, 0);
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&in); ++i) {
        mz_zip_archive_file_stat st;
        mz_zip_reader_file_stat(&in, i, &st);
        if (QByteArray(st.m_filename) == "manifest.json") {
            const QByteArray m = QJsonDocument(manifest).toJson();
            mz_zip_writer_add_mem(&out, "manifest.json", m.constData(), size_t(m.size()),
                                  MZ_DEFAULT_LEVEL);
        }
        else {
            mz_zip_writer_add_from_zip_reader(&out, &in, i);
        }
    }
    void* buf = nullptr;
    size_t size = 0;
    mz_zip_writer_finalize_heap_archive(&out, &buf, &size);
    QByteArray result(static_cast<const char*>(buf), int(size));
    mz_zip_writer_end(&out);
    mz_zip_reader_end(&in);
    mz_free(buf);
    return result;
}

} // namespace

class TestShaderTexture : public QObject {
    Q_OBJECT

private slots:
    void definitionRoundTripsAndKeepsUnknownKeys();
    void validationRejectsBadInterfaces();
    void budgetsFollowWebGL2();
    void declarationsMatchBuiltInNodes();
    void templateCompilesEverywhere();
    void everyNewParamCompiles();
    void interfaceRenamesFollowInTheCode();
    void errorsLandOnTheEditorLine();
    void desktopOnlyGlslIsAnError();
    void driverLogsAreParsed();
    void instanceTakesPortsAndPropsFromTheShader();
    void onlyOverridesAreSaved();
    void renamesKeepConnectionsAndOverrides();
    void removedItemsDriftAndUndoHeals();
    void typeChangeKeepsOverrideButIgnoresIt();
    void packageRoundTripKeepsCodeAndOverrides();
    void packageRequiresShaderFeatures();
    void invalidDefinitionIsKeptForTheSave();
    void deletingShaderLeavesNodesMissing();
    void everySinglePassNodeConverts();
    void everyTemplateCompilesEverywhere();
    void apiReferenceComesFromThePreamble();
    void typosGetASuggestion();
    void usagesSkipComments();
    void previewSourcesRoundTripAndKeepImages();
    void sharedFixturesMatch();
    void multiOutputCodeRewrites();
    void multiOutputShadersSaveAndRequireTheFeature();
    void includesResolveInDependencyOrder();
    void pastedShadersBringTheirLibraries();
    void olderTexturesDontTakeTextureNodes();
    void shaderTexturesAreNeverOutdated();
    void includeProblemsAndLibraryLines();
    void librariesRoundTripAndRequireTheFeature();
    void libraryEditsUndo();
};

void TestShaderTexture::definitionRoundTripsAndKeepsUnknownKeys()
{
    auto def = shadersource::filterTemplateDefinition();
    QJsonObject json = def.toJson();
    json.insert("futureKey", 42);
    QJsonArray params = json.value("params").toArray();
    QJsonObject p0 = params[0].toObject();
    p0.insert("futureParamKey", "x");
    params[0] = p0;
    json.insert("params", params);

    QList<ShaderProblem> problems;
    auto back = ShaderDefinition::fromJson(json, &problems);
    QVERIFY(problems.isEmpty());
    QCOMPARE(back.toJson(), json);
    QVERIFY(back.isValid());
}

// Adding a parameter of any type from the Interface panel must leave the
// shader compiling: the generated declarations are ours, not the user's.
void TestShaderTexture::everyNewParamCompiles()
{
    const QList<PropType::Value> types = {
        PropType::Float, PropType::Int,      PropType::Bool,  PropType::Color, PropType::Enum,
        PropType::Gradient, PropType::Curve, PropType::Image, PropType::String};
    auto all = shadersource::filterTemplateDefinition();
    for (auto type : types) {
        auto def = shadersource::filterTemplateDefinition();
        def.params.append(def.newParam(type));
        all.params.append(all.newParam(type));
        for (const auto& d : {def}) {
            const auto problems = d.validate() +
                                  shadersource::validate(d, shadersource::filterTemplateCode());
            QStringList text;
            for (const auto& p : problems)
                text << QString("%1: %2").arg(p.line).arg(p.message);
            QVERIFY2(problems.isEmpty(),
                     qPrintable(QString("type %1:\n%2\n%3")
                                    .arg(int(type))
                                    .arg(text.join("\n"), d.declarations())));
        }
    }
    // And all of them together.
    const auto problems = all.validate() +
                          shadersource::validate(all, shadersource::filterTemplateCode());
    QStringList text;
    for (const auto& p : problems)
        text << QString("%1: %2").arg(p.line).arg(p.message);
    QVERIFY2(problems.isEmpty(), qPrintable(text.join("\n") + "\n" + all.declarations()));

    // Code using every one of them, the way the Interface panel says to.
    const QString code = QStringLiteral(
        "vec4 process(vec2 uv)\n"
        "{\n"
        "    vec4 c = texture(image, uv) * prop_scale * prop_tint;\n"
        "    c.rgb += vec3(prop_amount) + vec3(float(prop_amount2));\n"
        "    if (prop_enabled) c *= prop_color;\n"
        "    if (prop_mode == 1) c.r = 0.0;\n"
        "    c.rgb *= sampleGradient(prop_gradient, uv.x);\n"
        "    c.g *= evalCurve(prop_curve, uv.y);\n"
        "    c += texture(prop_image2, uv);\n"
        "    return c;\n"
        "}\n");
    const auto used = shadersource::validate(all, code);
    text.clear();
    for (const auto& p : used)
        text << QString("%1: %2").arg(p.line).arg(p.message);
    QVERIFY2(used.isEmpty(), qPrintable(text.join("\n")));
}

void TestShaderTexture::interfaceRenamesFollowInTheCode()
{
    // Whole identifiers only, comments untouched.
    QCOMPARE(shadersource::renameIdentifier(
                 "float a = prop_scale * prop_scale2; // prop_scale\n/* prop_scale */ x(prop_scale)",
                 "prop_scale", "prop_size"),
             QString("float a = prop_size * prop_scale2; // prop_scale\n/* prop_scale */ x(prop_size)"));

    // The template, its input and a parameter renamed: still compiles.
    const auto before = shadersource::filterTemplateDefinition();
    auto after = before;
    after.inputs[0].name = "source";
    for (auto& p : after.params)
        if (p.name == "scale")
            p.name = "size";
    const QString code =
        shadersource::renameInCode(shadersource::filterTemplateCode(), before, after);
    QVERIFY(code.contains("texture(source, uv)"));
    QVERIFY(code.contains("source_connected"));
    QVERIFY(code.contains("prop_size"));
    QVERIFY(!code.contains("prop_scale"));
    QVERIFY(shadersource::validate(after, code).isEmpty());
    // Unchanged names leave the code as it is.
    QCOMPARE(shadersource::renameInCode(code, after, after), code);
}

void TestShaderTexture::validationRejectsBadInterfaces()
{
    auto base = shadersource::filterTemplateDefinition();
    QVERIFY(base.validate().isEmpty());

    auto dup = base;
    dup.params[1].name = dup.params[0].name;
    QVERIFY(!dup.isValid());

    auto reserved = base;
    reserved.params[0].name = QStringLiteral("_seed");
    QVERIFY(!reserved.isValid());

    auto keyword = base;
    keyword.inputs[0].name = QStringLiteral("float");
    QVERIFY(!keyword.isValid());

    auto badIdent = base;
    badIdent.params[0].name = QStringLiteral("2fast");
    QVERIFY(!badIdent.isValid());

    auto outOfRange = base;
    outOfRange.params[0].defaultValue = 100.0; // max 32
    QVERIFY(!outOfRange.isValid());

    auto twoOutputs = base;
    auto out = twoOutputs.outputs[0];
    out.id = QStringLiteral("o_2");
    out.name = QStringLiteral("second");
    twoOutputs.outputs.append(out);
    QVERIFY(twoOutputs.isValid()); // up to 4 (B-4)
    auto fiveOutputs = twoOutputs;
    for (int i = 3; i <= 5; ++i) {
        out.id = QStringLiteral("o_%1").arg(i);
        out.name = QStringLiteral("extra%1").arg(i);
        fiveOutputs.outputs.append(out);
    }
    QVERIFY(!fiveOutputs.isValid());
    auto noOutputs = base;
    noOutputs.outputs.clear();
    QVERIFY(!noOutputs.isValid());

    auto noOptions = base;
    ShaderParam e;
    e.id = QStringLiteral("p_e");
    e.name = QStringLiteral("mode");
    e.type = PropType::Enum;
    noOptions.params.append(e);
    QVERIFY(!noOptions.isValid());
}

void TestShaderTexture::budgetsFollowWebGL2()
{
    ShaderDefinition def = shadersource::filterTemplateDefinition();
    // 1 input (+1 connected flag) and two scalars.
    QCOMPARE(def.uniformVectors(), 3);
    QCOMPARE(def.samplers(), 1);

    ShaderParam curve;
    curve.type = PropType::Curve;
    ShaderParam gradient;
    gradient.type = PropType::Gradient;
    for (int i = 0; i < 2; ++i) {
        curve.id = QStringLiteral("p_c%1").arg(i);
        curve.name = QStringLiteral("c%1").arg(i);
        def.params.append(curve);
    }
    // 3 + 2*97 = 197: fits.
    QCOMPARE(def.uniformVectors(), 197);
    QVERIFY(def.isValid());
    gradient.id = QStringLiteral("p_g");
    gradient.name = QStringLiteral("g");
    def.params.append(gradient);
    QCOMPARE(def.uniformVectors(), 262);
    QVERIFY(!def.isValid());

    ShaderDefinition samplers = shadersource::filterTemplateDefinition();
    for (int i = 0; i < 15; ++i) {
        ShaderPort in;
        in.id = QStringLiteral("i_%1").arg(i);
        in.name = QStringLiteral("in%1").arg(i);
        samplers.inputs.append(in);
    }
    QCOMPARE(samplers.samplers(), 16);
    QVERIFY(!samplers.isValid());
}

void TestShaderTexture::declarationsMatchBuiltInNodes()
{
    auto def = shadersource::filterTemplateDefinition();
    const QString decl = def.declarations();
    QVERIFY(decl.contains("uniform sampler2D image;"));
    QVERIFY(decl.contains("uniform bool image_connected;"));
    QVERIFY(decl.contains("uniform float prop_scale;"));
    QVERIFY(decl.contains("uniform vec4 prop_tint;"));
}

void TestShaderTexture::templateCompilesEverywhere()
{
    const auto problems = shadersource::validate(shadersource::filterTemplateDefinition(),
                                                 shadersource::filterTemplateCode());
    for (const auto& p : problems)
        qWarning() << p.line << p.message;
    QVERIFY(problems.isEmpty());

    // No clamp: the assembled main writes the result as it is.
    auto def = shadersource::filterTemplateDefinition();
    def.clampOutput = false;
    const QString src = shadersource::assemble(def, shadersource::filterTemplateCode(), false);
    QVERIFY(!src.contains("clamp(result"));
    QVERIFY(shadersource::validate(def, shadersource::filterTemplateCode()).isEmpty());
}

void TestShaderTexture::errorsLandOnTheEditorLine()
{
    const QString code = QStringLiteral("vec4 process(vec2 uv)\n"
                                        "{\n"
                                        "    return vec4(prop_scal);\n"
                                        "}\n");
    const auto problems =
        shadersource::validate(shadersource::filterTemplateDefinition(), code);
    QVERIFY(!problems.isEmpty());
    QCOMPARE(problems.first().line, 3);
    QCOMPARE(problems.first().severity, ShaderProblem::Error);
    QVERIFY2(problems.first().message.contains("prop_scal"),
             qPrintable(problems.first().message));

    // The same on the first line.
    const auto first = shadersource::validate(shadersource::filterTemplateDefinition(),
                                              QStringLiteral("vec4 process(vec2 uv) { return nope; }\n"));
    QVERIFY(!first.isEmpty());
    QCOMPARE(first.first().line, 1);
}

void TestShaderTexture::desktopOnlyGlslIsAnError()
{
    // texture2D is desktop-compatibility GLSL, not ES 3.00.
    const auto t2d = shadersource::validate(
        shadersource::filterTemplateDefinition(),
        QStringLiteral("vec4 process(vec2 uv)\n{\n    return texture2D(image, uv);\n}\n"));
    QVERIFY(!t2d.isEmpty());
    QCOMPARE(t2d.first().line, 3);

    // Implicit int -> float works on some desktop drivers, never in ES.
    const auto implicit = shadersource::validate(
        shadersource::filterTemplateDefinition(),
        QStringLiteral("vec4 process(vec2 uv)\n{\n    float x = 1;\n    return vec4(x);\n}\n"));
    QVERIFY(!implicit.isEmpty());
    QCOMPARE(implicit.first().line, 3);
}

void TestShaderTexture::driverLogsAreParsed()
{
    // codeLine 100: the code's line 1 is the source's line 100.
    const auto mesa = shadersource::parseDriverLog(
        "0:102(7): error: `foo' undeclared\n", 100);
    QCOMPARE(mesa.size(), 1);
    QCOMPARE(mesa[0].line, 3);
    QVERIFY(mesa[0].message.contains("foo"));

    const auto nvidia = shadersource::parseDriverLog(
        "0(101) : error C1008: undefined variable \"foo\"\n", 100);
    QCOMPARE(nvidia.size(), 1);
    QCOMPARE(nvidia[0].line, 2);

    const auto amd = shadersource::parseDriverLog(
        "ERROR: 0:104: 'foo' : undeclared identifier\n", 100);
    QCOMPARE(amd.size(), 1);
    QCOMPARE(amd[0].line, 5);

    const auto unknown = shadersource::parseDriverLog("something odd happened", 100);
    QCOMPARE(unknown.size(), 1);
    QCOMPARE(unknown[0].line, 0);
    QCOMPARE(unknown[0].message, QStringLiteral("something odd happened"));
}

void TestShaderTexture::instanceTakesPortsAndPropsFromTheShader()
{
    auto f = makeFixture();
    QVERIFY(f.node()->isBound());
    QCOMPARE(f.instance->title, QStringLiteral("Checker"));
    QCOMPARE(f.instance->inputs, QStringList{"i_image"});
    QCOMPARE(f.instance->inputLabel("i_image"), QStringLiteral("Image"));
    QCOMPARE(f.instance->inputUniformName("i_image"), QStringLiteral("image"));
    QVERIFY(f.instance->props.contains("p_scale"));
    QVERIFY(f.instance->props.contains("p_tint"));
    QCOMPARE(f.instance->propUniformName("p_scale"), QStringLiteral("scale"));
    QCOMPARE(static_cast<FloatProp*>(f.instance->props["p_scale"])->value, 8.0);
    QCOMPARE(f.instance->props["p_scale"]->displayName, QStringLiteral("Scale"));
    QCOMPARE(f.doc->textureInstances(f.shader->textureId).size(), 1);
}

void TestShaderTexture::onlyOverridesAreSaved()
{
    auto f = makeFixture();
    QVERIFY(f.node()->overrides().isEmpty());
    f.instance->setProp("p_scale", 4.0);
    const QJsonObject ov = f.node()->overrides();
    QCOMPARE(ov.size(), 1);
    QCOMPARE(ov["p_scale"].toObject()["type"].toString(), QStringLiteral("float"));
    QCOMPARE(ov["p_scale"].toObject()["value"].toDouble(), 4.0);

    // A new default reaches the nodes that didn't override it.
    const quint64 revision = f.instance->revision;
    auto def = f.shader->shader->definition;
    def.params[1].defaultValue = QJsonObject{{"r", 0.0}, {"g", 1.0}, {"b", 0.0}, {"a", 1.0}};
    f.doc->setShaderDefinition(f.shader, def);
    QCOMPARE(static_cast<ColorProp*>(f.instance->props["p_tint"])->value, QColor(0, 255, 0));
    QCOMPARE(static_cast<FloatProp*>(f.instance->props["p_scale"])->value, 4.0);
    QVERIFY(f.instance->revision != revision);
}

void TestShaderTexture::renamesKeepConnectionsAndOverrides()
{
    auto f = makeFixture();
    f.instance->setProp("p_scale", 4.0);
    Prop* scaleProp = f.instance->props["p_scale"];

    auto def = f.shader->shader->definition;
    def.params[0].name = QStringLiteral("size");
    def.params[0].label = QStringLiteral("Size");
    def.inputs[0].name = QStringLiteral("source");
    f.doc->setShaderDefinition(f.shader, def);

    QCOMPARE(f.instance->propUniformName("p_scale"), QStringLiteral("size"));
    QCOMPARE(f.instance->inputUniformName("i_image"), QStringLiteral("source"));
    QCOMPARE(f.instance->props["p_scale"]->displayName, QStringLiteral("Size"));
    // Same prop object: the Properties panel's pointer stays good.
    QCOMPARE(f.instance->props["p_scale"], scaleProp);
    QCOMPARE(static_cast<FloatProp*>(scaleProp)->value, 4.0);
    QCOMPARE(f.graph->connections.size(), 1);
    QVERIFY(!f.instance->isInputMissing("i_image"));
}

void TestShaderTexture::removedItemsDriftAndUndoHeals()
{
    auto f = makeFixture();
    f.instance->setProp("p_scale", 4.0);
    QUndoStack stack;
    const auto before = f.shader->shader->definition;

    auto def = before;
    def.inputs.clear();
    def.params.removeFirst(); // scale
    stack.push(new ShaderDefinitionCommand(f.doc, f.shader, before, def,
                                           QStringLiteral("Remove")));

    // The connection stays, on a port drawn as missing.
    QCOMPARE(f.graph->connections.size(), 1);
    QVERIFY(f.instance->isInputMissing("i_image"));
    QVERIFY(f.instance->inputs.contains("i_image"));
    QVERIFY(f.instance->inputLabel("i_image").contains("missing"));
    // The override is kept verbatim.
    QVERIFY(!f.instance->props.contains("p_scale"));
    QCOMPARE(f.node()->overrides()["p_scale"].toObject()["value"].toDouble(), 4.0);
    QVERIFY(!f.node()->driftWarnings().isEmpty());

    stack.undo();
    QVERIFY(!f.instance->isInputMissing("i_image"));
    QCOMPARE(static_cast<FloatProp*>(f.instance->props["p_scale"])->value, 4.0);
    QCOMPARE(f.shader->shader->definition, before);
    QVERIFY(f.node()->driftWarnings().isEmpty());
}

void TestShaderTexture::typeChangeKeepsOverrideButIgnoresIt()
{
    auto f = makeFixture();
    f.instance->setProp("p_scale", 4.0);
    auto def = f.shader->shader->definition;
    def.params[0].type = PropType::Int;
    def.params[0].defaultValue = 2;
    f.doc->setShaderDefinition(f.shader, def);

    QCOMPARE(f.instance->props["p_scale"]->type, PropType::Int);
    QCOMPARE(static_cast<IntProp*>(f.instance->props["p_scale"])->value, 2L);
    const auto ov = f.node()->overrides()["p_scale"].toObject();
    QCOMPARE(ov["type"].toString(), QStringLiteral("float"));
    QCOMPARE(ov["value"].toDouble(), 4.0);
    QCOMPARE(f.node()->driftWarnings().size(), 1);
}

void TestShaderTexture::packageRoundTripKeepsCodeAndOverrides()
{
    auto f = makeFixture();
    f.instance->setProp("p_scale", 4.0);
    f.instance->randomSeed = 7;
    const QString code = f.shader->shader->code + QStringLiteral("// trailing — ünïcode\n");
    f.doc->setShaderCode(f.shader, code);

    auto written = tlab::write(*f.doc, QByteArray(), QStringLiteral("test"));
    QVERIFY2(written.ok, qPrintable(written.error));
    auto read = tlab::readBytes(written.bytes);
    QVERIFY2(read.ok, qPrintable(read.error));
    auto doc = Project::loadDocument(read);

    QCOMPARE(doc->textures.size(), 2);
    QCOMPARE(doc->graphTextureCount(), 1);
    auto shader = doc->textureById(f.shader->textureId);
    QVERIFY(shader && shader->isShader());
    QCOMPARE(shader->name, QStringLiteral("Checker"));
    QCOMPARE(shader->shader->code, code);
    QCOMPARE(shader->shader->definition, f.shader->shader->definition);
    QCOMPARE(doc->entryTexture()->name, QStringLiteral("Graph"));

    auto graph = doc->entryTexture();
    auto node = graph->getNodeById(f.instance->id);
    QVERIFY(node && node->isTextureInstance());
    auto* inst = static_cast<TextureInstanceNode*>(node.data());
    QVERIFY(inst->isBound());
    QCOMPARE(node->randomSeed, 7L);
    QCOMPARE(static_cast<FloatProp*>(node->props["p_scale"])->value, 4.0);
    QCOMPARE(graph->connections.size(), 1);
    QCOMPARE(graph->connections.first()->rightNodeInputName, QStringLiteral("i_image"));
}

void TestShaderTexture::packageRequiresShaderFeatures()
{
    auto f = makeFixture();
    auto written = tlab::write(*f.doc, QByteArray(), QStringLiteral("test"));
    QVERIFY(written.ok);
    // The manifest lists the features, so older readers refuse the file.
    const QJsonObject manifest = manifestOf(written.bytes);
    const QJsonArray required = manifest.value("requiredFeatures").toArray();
    QVERIFY(required.contains(QJsonValue("customShaders")));
    QVERIFY(required.contains(QJsonValue("textureInstances")));
    QVERIFY(tlab::knownFeatures().contains("customShaders"));
    QVERIFY(tlab::knownFeatures().contains("textureInstances"));
    // The manifest entry points at both files, flat (no folders).
    bool sawShader = false;
    for (const auto& t : manifest.value("textures").toArray()) {
        const auto e = t.toObject();
        if (e.value("kind").toString() == "shader") {
            sawShader = true;
            QCOMPARE(e.value("path").toString(), f.shader->textureId + ".shader.json");
            QCOMPARE(e.value("code").toString(), f.shader->textureId + ".shader.glsl");
        }
    }
    QVERIFY(sawShader);

    // A graph-only document still writes no required features.
    auto plain = TextureDocument::wrap(TextureProject::createEmpty());
    auto plainWritten = tlab::write(*plain, QByteArray(), QStringLiteral("test"));
    QVERIFY(plainWritten.ok);
    QVERIFY(manifestOf(plainWritten.bytes).value("requiredFeatures").toArray().isEmpty());

    // A reader without the feature refuses it: simulate with an unknown one.
    QJsonObject newer = manifest;
    QJsonArray req = required;
    req.append("someFutureFeature");
    newer.insert("requiredFeatures", req);
    QVERIFY(!tlab::readBytes(withManifest(written.bytes, newer)).ok);
}

void TestShaderTexture::invalidDefinitionIsKeptForTheSave()
{
    auto def = shadersource::filterTemplateDefinition().toJson();
    QJsonArray params = def["params"].toArray();
    QJsonObject p1 = params[1].toObject();
    p1["name"] = "scale"; // duplicate
    params[1] = p1;
    def["params"] = params;

    auto shader = Project::createShaderTexture(def, QStringLiteral("vec4 process(vec2 uv) { return vec4(1.0); }"));
    QVERIFY(!shader->shader->loadProblems.isEmpty());
    QVERIFY(shader->shader->definition.params.isEmpty());
    QCOMPARE(shader->shader->invalidDefinitionJson, def);

    auto graph = TextureProject::createEmpty();
    auto doc = TextureDocument::wrap(graph);
    shader->name = "Broken";
    doc->insertTexture(1, shader);
    auto written = tlab::write(*doc, QByteArray(), QStringLiteral("test"));
    QVERIFY(written.ok);
    auto read = tlab::readBytes(written.bytes);
    QVERIFY(read.ok);
    bool found = false;
    for (const auto& t : read.textures)
        if (t.isShader) {
            QCOMPARE(t.shaderDefinition, def);
            found = true;
        }
    QVERIFY(found);
}

void TestShaderTexture::deletingShaderLeavesNodesMissing()
{
    auto f = makeFixture();
    f.instance->setProp("p_scale", 4.0);
    f.doc->removeTexture(f.shader);
    QVERIFY(!f.node()->isBound());
    QVERIFY(f.instance->isInputMissing("i_image"));
    // The node's values survive for the undo.
    QCOMPARE(f.node()->overrides()["p_scale"].toObject()["value"].toDouble(), 4.0);

    f.doc->insertTexture(1, f.shader);
    QVERIFY(f.node()->isBound());
    QVERIFY(!f.instance->isInputMissing("i_image"));
    QCOMPARE(static_cast<FloatProp*>(f.instance->props["p_scale"])->value, 4.0);
}

void TestShaderTexture::everySinglePassNodeConverts()
{
    // Convert to Custom Shader (spec §B3.5, §B9): every single-pass library
    // node's code is valid as a shader texture, on WebGL2 and desktop.
    for (auto version : {LibVersion::V1, LibVersion::V2, LibVersion::V3}) {
        QScopedPointer<Library> lib(createLibraryForVersion(version));
        QStringList failures;
        int converted = 0;
        for (const auto& name : lib->items.keys()) {
            auto node = lib->createNode(name);
            if (!shaderconvert::unsupportedReason(node).isEmpty())
                continue;
            auto c = shaderconvert::fromNode(node, lib->createNode(name));
            const auto defProblems = c.definition.validate();
            const auto problems = shadersource::validate(c.definition, c.code);
            for (const auto& p : defProblems + problems)
                failures << QStringLiteral("%1 v%2: %3 (line %4)")
                                .arg(name).arg(int(version)).arg(p.message).arg(p.line);
            ++converted;
        }
        QVERIFY2(failures.isEmpty(), qPrintable(failures.join("\n")));
        QVERIFY(converted > 20);
    }
}

void TestShaderTexture::everyTemplateCompilesEverywhere()
{
    const auto list = shadersource::templates();
    QCOMPARE(list.size(), 5);
    QSet<QString> ids;
    for (const auto& t : list) {
        ids.insert(t.id);
        QVERIFY2(!t.definition.outputs.isEmpty(), qPrintable(t.id));
        QStringList text;
        for (const auto& p : t.definition.validate() + shadersource::validate(t.definition, t.code))
            text << QString("%1: %2").arg(p.line).arg(p.message);
        QVERIFY2(text.isEmpty(), qPrintable(t.id + "\n" + text.join("\n")));
        QCOMPARE(shadersource::shaderTemplate(t.id).id, t.id);
    }
    QCOMPARE(ids.size(), list.size());
    QCOMPARE(shadersource::shaderTemplate("nope").id, QStringLiteral("filter"));
}

void TestShaderTexture::apiReferenceComesFromThePreamble()
{
    const auto api = shadersource::apiReference();
    QStringList signatures;
    for (const auto& e : api) {
        signatures << e.signature;
        // Every entry is documented, so a new library function gets a line.
        QVERIFY2(!e.doc.isEmpty(), qPrintable(e.signature));
    }
    QVERIFY(signatures.contains("float randomFloat(int index)"));
    QVERIFY(signatures.contains("float randomFloat(int index, float start, float end)"));
    QVERIFY(signatures.contains("vec3 sampleGradient(Gradient gradient, float t)"));
    QVERIFY(signatures.contains("float evalCurve(Curve c, float x)"));
    QVERIFY(signatures.contains("vec2 _textureSize"));
    QVERIFY(signatures.contains("float _seed"));
    QVERIFY(signatures.contains("vec4 process(vec2 uv)"));
    for (const auto& sig : signatures)
        QVERIFY2(!sig.contains("_rand(") && !sig.contains("initRandom") && !sig.contains("["),
                 qPrintable(sig));
}

void TestShaderTexture::typosGetASuggestion()
{
    const auto def = shadersource::filterTemplateDefinition();
    QCOMPARE(shadersource::suggestName(def, "prop_scal"), QStringLiteral("prop_scale"));
    QCOMPARE(shadersource::suggestName(def, "imgae"), QStringLiteral("image"));
    QCOMPARE(shadersource::suggestName(def, "randomFlaot"), QStringLiteral("randomFloat"));
    QVERIFY(shadersource::suggestName(def, "completelyDifferent").isEmpty());

    const auto problems = shadersource::validate(
        def, "vec4 process(vec2 uv)\n{\n    return prop_tint * prop_scal;\n}\n");
    QVERIFY(!problems.isEmpty());
    QVERIFY2(problems.first().message.endsWith("did you mean prop_scale?"),
             qPrintable(problems.first().message));
}

void TestShaderTexture::usagesSkipComments()
{
    const QString code = "// prop_scale here is a comment\n"
                         "float a = prop_scale; /* prop_scale */ float b = prop_scale2 + prop_scale;\n";
    const auto found = shadersource::findIdentifier(code, "prop_scale");
    QCOMPARE(found.size(), 2);
    for (const auto& [start, length] : found)
        QCOMPARE(code.mid(start, length), QStringLiteral("prop_scale"));
    const auto def = shadersource::filterTemplateDefinition();
    QCOMPARE(shadersource::codeNamesFor(def, "i_image"),
             QStringList({"image", "image_connected"}));
    QCOMPARE(shadersource::codeNamesFor(def, "p_scale"), QStringList({"prop_scale"}));
}

void TestShaderTexture::previewSourcesRoundTripAndKeepImages()
{
    auto def = shadersource::filterTemplateDefinition();
    QCOMPARE(def.previewSource("i_image").kind, PreviewSource::None);
    PreviewSource color;
    color.kind = PreviewSource::Color;
    color.color = QColor(255, 0, 0);
    def.setPreviewSource("i_image", color);
    auto back = ShaderDefinition::fromJson(def.toJson());
    QCOMPARE(back.previewSource("i_image"), color);
    QVERIFY(back.validate().isEmpty());

    // An image only a shader uses (here its preview) isn't "unused".
    const QString assetId = AssetStore::instance().addImage(QImage(4, 4, QImage::Format_RGBA8888));
    PreviewSource image;
    image.kind = PreviewSource::Image;
    image.image = AssetStore::refForId(assetId);
    def.setPreviewSource("i_image", image);
    auto graph = TextureProject::createEmpty();
    auto doc = TextureDocument::wrap(graph);
    auto shader = Project::createShaderTexture(def.toJson(), shadersource::filterTemplateCode());
    doc->insertTexture(1, shader);
    QVERIFY(doc->usedAssetIds().contains(assetId));

    def.setPreviewSource("i_image", PreviewSource());
    QVERIFY(!def.preview.contains("inputs"));
}

// tests/fixtures/shaders: shader.json files with the declarations and the
// problems they must produce. The web runtime checks the same files
// (web/tests/shaders.ts), so the two generators can't drift apart. Run with
// TEXTURELAB_UPDATE_FIXTURES=1 to rewrite the expected files.
void TestShaderTexture::sharedFixturesMatch()
{
    const QDir dir(QStringLiteral(TEXTURELAB_FIXTURES_DIR "/shaders"));
    const QStringList files = dir.entryList({"*.shader.json"}, QDir::Files, QDir::Name);
    QVERIFY(files.size() >= 4);
    const bool update = qEnvironmentVariableIsSet("TEXTURELAB_UPDATE_FIXTURES");
    for (const QString& file : files) {
        const QString base = dir.filePath(file.chopped(QStringLiteral(".shader.json").size()));
        QFile in(dir.filePath(file));
        QVERIFY(in.open(QIODevice::ReadOnly));
        QList<ShaderProblem> problems;
        const ShaderDefinition def =
            ShaderDefinition::fromJson(QJsonDocument::fromJson(in.readAll()).object(), &problems);
        problems += def.validate();
        QStringList messages;
        for (const auto& p : problems)
            messages << (p.itemId.isEmpty() ? QString() : p.itemId + QStringLiteral(": ")) + p.message;
        const QByteArray decl = def.declarations().toUtf8();
        const QByteArray probs = (messages.join('\n') + (messages.isEmpty() ? "" : "\n")).toUtf8();

        if (update) {
            QFile d(base + QStringLiteral(".decl.glsl"));
            QVERIFY(d.open(QIODevice::WriteOnly));
            d.write(decl);
            QFile pr(base + QStringLiteral(".problems.txt"));
            QVERIFY(pr.open(QIODevice::WriteOnly));
            pr.write(probs);
            continue;
        }
        QFile d(base + QStringLiteral(".decl.glsl"));
        QVERIFY2(d.open(QIODevice::ReadOnly), qPrintable(file));
        QCOMPARE(QString::fromUtf8(decl), QString::fromUtf8(d.readAll()));
        QFile pr(base + QStringLiteral(".problems.txt"));
        QVERIFY2(pr.open(QIODevice::ReadOnly), qPrintable(file));
        QCOMPARE(QString::fromUtf8(probs), QString::fromUtf8(pr.readAll()));
    }
}

// Adding a second output rewrites process() to write out_<name> (spec
// §B3.6); going back to one output undoes it. Both forms compile.
void TestShaderTexture::multiOutputCodeRewrites()
{
    const QString single = QStringLiteral(
        "// returns the tint\n"
        "vec4 helper(vec2 uv) { return vec4(uv, 0.0, 1.0); }\n"
        "vec4 process(vec2 uv)\n{\n"
        "    if (uv.x > 0.5) return helper(uv);\n"
        "    return mix(vec4(0.0), prop_tint, (uv.y));\n}\n");
    const QString multi = shadersource::toMultiOutputCode(single, "output");
    QCOMPARE(multi, QStringLiteral(
        "// returns the tint\n"
        "vec4 helper(vec2 uv) { return vec4(uv, 0.0, 1.0); }\n"
        "void process(vec2 uv)\n{\n"
        "    if (uv.x > 0.5) { out_output = helper(uv); return; }\n"
        "    { out_output = mix(vec4(0.0), prop_tint, (uv.y)); return; }\n}\n"));
    QCOMPARE(shadersource::toSingleOutputCode(multi, "output"), single);
    // No process to rewrite: unchanged.
    QCOMPARE(shadersource::toMultiOutputCode("float f() { return 1.0; }", "output"),
             QStringLiteral("float f() { return 1.0; }"));

    ShaderDefinition def;
    ShaderParam tint;
    tint.id = "p_tint";
    tint.name = "tint";
    tint.type = PropType::Color;
    def.params.append(tint);
    def.outputs = shadersource::filterTemplateDefinition().outputs;
    QVERIFY2(shadersource::validate(def, single).isEmpty(), "one output compiles");
    ShaderPort second;
    second.id = "o_second";
    second.name = "second";
    def.outputs.append(second);
    const auto problems = shadersource::validate(def, multi + "\n");
    QVERIFY2(problems.isEmpty(), qPrintable(problems.isEmpty() ? QString() : problems.first().message));
    // ES output locations are explicit; desktop ones are bound at link.
    const QString es = shadersource::assemble(def, multi, true);
    QVERIFY(es.contains("layout(location = 1) out vec4 _fragOut1;"));
    QVERIFY(es.contains("vec4 out_second = vec4(0.0, 0.0, 0.0, 1.0);"));
    QVERIFY(es.contains("_fragOut1 = clamp(out_second, 0.0, 1.0);"));
    def.clampOutput = false;
    QVERIFY(shadersource::assemble(def, multi, false).contains("_fragOut1 = out_second;"));
}

// A single-output shader's instance keeps the legacy file form; a second
// output makes the file require multiOutput and connections name it.
void TestShaderTexture::multiOutputShadersSaveAndRequireTheFeature()
{
    auto f = makeFixture();
    auto out = f.graph->library->createNode("output");
    f.graph->addNode(out);
    auto con = f.graph->addConnection(f.instance, out, out->inputs.value(0));
    QCOMPARE(con->leftNodeOutputName, QStringLiteral("o_out"));

    auto written = tlab::write(*f.doc, QByteArray(), QStringLiteral("test"));
    QVERIFY(written.ok);
    QVERIFY(!manifestOf(written.bytes).value("requiredFeatures").toArray().contains(QJsonValue("multiOutput")));
    const QString graphPath = f.graph->textureId + ".graph.json";
    for (const auto& c : jsonEntryOf(written.bytes, graphPath).value("connections").toArray())
        QCOMPARE(c.toObject().value("leftNodeOutput").toString(), QStringLiteral("output"));

    // A second output.
    auto def = f.shader->shader->definition;
    ShaderPort mask;
    mask.id = "o_mask";
    mask.name = "mask";
    mask.kind = "grayscale";
    def.outputs.append(mask);
    f.doc->setShaderCode(f.shader, shadersource::toMultiOutputCode(f.shader->shader->code, "output"));
    f.doc->setShaderDefinition(f.shader, def);
    QCOMPARE(f.instance->outputs, QStringList({"o_out", "o_mask"}));
    auto out2 = f.graph->library->createNode("output");
    f.graph->addNode(out2);
    f.graph->addConnection(f.instance, "o_mask", out2, out2->inputs.value(0));

    written = tlab::write(*f.doc, QByteArray(), QStringLiteral("test"));
    QVERIFY(written.ok);
    QVERIFY(manifestOf(written.bytes).value("requiredFeatures").toArray().contains(QJsonValue("multiOutput")));
    QStringList ports;
    for (const auto& c : jsonEntryOf(written.bytes, graphPath).value("connections").toArray())
        if (c.toObject().value("leftNodeId").toString() == f.instance->id)
            ports << c.toObject().value("leftNodeOutput").toString();
    ports.sort();
    QCOMPARE(ports, QStringList({"o_mask", "o_out"}));
    QCOMPARE(jsonEntryOf(written.bytes, f.shader->textureId + ".shader.json")
                 .value("outputs").toArray().size(), 2);

    auto read = tlab::readBytes(written.bytes);
    QVERIFY2(read.ok, qPrintable(read.error));
    auto doc = Project::loadDocument(read);
    auto graph = doc->entryTexture();
    auto inst = graph->getNodeById(f.instance->id);
    QCOMPARE(inst->outputs, QStringList({"o_out", "o_mask"}));
    QStringList loaded;
    for (const auto& con : graph->connections)
        if (con->leftNode == inst)
            loaded << con->leftNodeOutputName;
    loaded.sort();
    QCOMPARE(loaded, QStringList({"o_mask", "o_out"}));
}

namespace {
ShaderLibrary lib(const QString& name, const QString& code, const QStringList& includes = {})
{
    return ShaderLibrary{name, code, includes};
}
QStringList namesOf(const QList<ResolvedInclude>& resolved)
{
    QStringList names;
    for (const auto& r : resolved)
        names << r.name;
    return names;
}
} // namespace

// Dependencies come first and each library once, whoever includes it.
void TestShaderTexture::includesResolveInDependencyOrder()
{
    const QList<ShaderLibrary> libs = {lib("a", "float a() { return b() + c(); }", {"b", "c"}),
                                       lib("b", "float b() { return c(); }", {"c"}),
                                       lib("c", "float c() { return 1.0; }"),
                                       lib("d", "float d() { return 2.0; }")};
    QList<ShaderProblem> problems;
    QCOMPARE(namesOf(shadersource::resolveIncludes({"a", "d", "c"}, libs, &problems)),
             QStringList({"c", "b", "a", "d"}));
    QVERIFY(problems.isEmpty());

    ShaderDefinition def = shadersource::filterTemplateDefinition();
    def.includes = {"a"};
    const auto resolved = shadersource::resolveIncludes(def.includes, libs, nullptr);
    const QString code = shadersource::filterTemplateCode() + "\nfloat useA() { return a(); }\n";
    const auto compiled = shadersource::validate(def, code, resolved);
    QVERIFY2(compiled.isEmpty(), qPrintable(compiled.isEmpty() ? QString() : compiled.first().message));
    // Without the include the call is an error.
    QVERIFY(!shadersource::validate(def, code).isEmpty());
}

void TestShaderTexture::includeProblemsAndLibraryLines()
{
    // Unknown, cycle and depth: errors, named after the library holding them.
    QList<ShaderProblem> problems;
    shadersource::resolveIncludes({"missing"}, {}, &problems);
    QCOMPARE(problems.size(), 1);
    QVERIFY(problems.first().message.contains("missing"));
    QVERIFY(problems.first().library.isEmpty());

    problems.clear();
    const QList<ShaderLibrary> loop = {lib("x", "", {"y"}), lib("y", "", {"x"})};
    const auto resolved = shadersource::resolveIncludes({"x"}, loop, &problems);
    QCOMPARE(problems.size(), 1);
    QVERIFY(problems.first().message.contains("x → y → x"));
    QCOMPARE(problems.first().library, QStringLiteral("y"));
    QCOMPARE(namesOf(resolved), QStringList({"y", "x"}));

    problems.clear();
    QList<ShaderLibrary> chain;
    for (int i = 0; i <= shadersource::kMaxIncludeDepth; ++i)
        chain << lib(QString("l%1").arg(i), "",
                     i < shadersource::kMaxIncludeDepth ? QStringList{QString("l%1").arg(i + 1)}
                                                        : QStringList{});
    shadersource::resolveIncludes({"l0"}, chain, &problems);
    QCOMPARE(problems.size(), 1);
    QVERIFY(problems.first().message.contains("deep"));

    // An error in a library lands on the library's own line.
    const QList<ShaderLibrary> bad = {lib("good", "float g() { return 1.0; }\n"),
                                      lib("bad", "float h() {\n  return 1.0\n}\n", {"good"})};
    ShaderDefinition def = shadersource::filterTemplateDefinition();
    def.includes = {"bad"};
    const auto errors = shadersource::validate(
        def, shadersource::filterTemplateCode(),
        shadersource::resolveIncludes(def.includes, bad, nullptr));
    QVERIFY(!errors.isEmpty());
    QCOMPARE(errors.first().library, QStringLiteral("bad"));
    QVERIFY2(errors.first().line == 2 || errors.first().line == 3,
             qPrintable(QString::number(errors.first().line)));
    const auto libProblems = shadersource::validateLibrary("bad", bad);
    QVERIFY(!libProblems.isEmpty());
    QCOMPARE(libProblems.first().library, QStringLiteral("bad"));
    QVERIFY(shadersource::validateLibrary("good", bad).isEmpty());

    // Driver logs map the same way.
    QList<IncludeSpan> spans = {{"bad", 10, 3}};
    const auto mapped = shadersource::parseDriverLog("0:11(5): error: syntax error", 20, spans);
    QCOMPARE(mapped.size(), 1);
    QCOMPARE(mapped.first().library, QStringLiteral("bad"));
    QCOMPARE(mapped.first().line, 2);
}

// Libraries save as flat `<name>.lib.glsl` entries, need the feature, and
// load back resolved into the shaders that include them.
void TestShaderTexture::librariesRoundTripAndRequireTheFeature()
{
    auto f = makeFixture();
    QVERIFY(!manifestOf(tlab::write(*f.doc, QByteArray(), "test").bytes).contains("shaderLibraries"));

    f.doc->insertShaderLibrary(0, lib("base", "float base() { return 0.25; }\n"));
    f.doc->insertShaderLibrary(1, lib("noise", "float n() { return base(); }\n", {"base"}));
    auto def = f.shader->shader->definition;
    def.includes = {"noise"};
    f.doc->setShaderDefinition(f.shader, def);
    QCOMPARE(namesOf(f.shader->shader->includes), QStringList({"base", "noise"}));
    QVERIFY(f.shader->shader->includeProblems.isEmpty());

    const auto written = tlab::write(*f.doc, QByteArray(), "test");
    QVERIFY(written.ok);
    const auto manifest = manifestOf(written.bytes);
    QVERIFY(manifest.value("requiredFeatures").toArray().contains(QJsonValue("shaderLibraries")));
    const auto entries = manifest.value("shaderLibraries").toArray();
    QCOMPARE(entries.size(), 2);
    QCOMPARE(entries[1].toObject().value("path").toString(), QStringLiteral("noise.lib.glsl"));
    QCOMPARE(entries[1].toObject().value("includes").toArray().first().toString(),
             QStringLiteral("base"));

    auto read = tlab::readBytes(written.bytes);
    QVERIFY2(read.ok, qPrintable(read.error));
    QCOMPARE(read.shaderLibraries.size(), 2);
    auto doc = Project::loadDocument(read);
    QCOMPARE(doc->shaderLibraries, f.doc->shaderLibraries);
    auto shader = doc->textureById(f.shader->textureId);
    QVERIFY(shader && shader->shader);
    QCOMPARE(namesOf(shader->shader->includes), QStringList({"base", "noise"}));

    // Renaming follows into includes; removing leaves the shader an error.
    const int revision = f.shader->shader->revision;
    f.doc->renameShaderLibrary("base", "core");
    QCOMPARE(f.doc->shaderLibraries[1].includes, QStringList({"core"}));
    QCOMPARE(namesOf(f.shader->shader->includes), QStringList({"core", "noise"}));
    QVERIFY(f.shader->shader->revision > revision);
    f.doc->removeShaderLibrary("noise");
    QCOMPARE(f.shader->shader->includeProblems.size(), 1);

    // A bad name in the manifest fails the file.
    auto broken = manifest;
    auto list = broken.value("shaderLibraries").toArray();
    auto first = list[0].toObject();
    first["name"] = "../evil";
    list[0] = first;
    broken["shaderLibraries"] = list;
    QVERIFY(!tlab::readBytes(withManifest(written.bytes, broken)).ok);
}

void TestShaderTexture::libraryEditsUndo()
{
    auto f = makeFixture();
    QUndoStack stack;
    stack.push(new AddShaderLibraryCommand(f.doc, 0, lib("base", "float b() { return 1.0; }\n")));
    auto def = f.shader->shader->definition;
    def.includes = {"base"};
    stack.push(new ShaderDefinitionCommand(f.doc, f.shader, f.shader->shader->definition, def, "Include"));
    stack.push(new RenameShaderLibraryCommand(f.doc, "base", "core"));
    QCOMPARE(f.shader->shader->definition.includes, QStringList({"core"}));
    stack.push(new ShaderLibraryCodeCommand(f.doc, "core", "float b() { return 1.0; }\n", "x"));
    stack.push(new ShaderLibraryCodeCommand(f.doc, "core", "x", "float b() { return 2.0; }\n"));
    QCOMPARE(stack.count(), 4); // typing merged
    stack.push(new RemoveShaderLibraryCommand(f.doc, "core"));
    QVERIFY(f.doc->shaderLibraries.isEmpty());
    QCOMPARE(f.shader->shader->includeProblems.size(), 1);

    stack.undo(); // remove
    QCOMPARE(f.doc->shaderLibraries.size(), 1);
    QVERIFY(f.shader->shader->includeProblems.isEmpty());
    stack.undo(); // code
    QCOMPARE(f.doc->shaderLibraries[0].code, QStringLiteral("float b() { return 1.0; }\n"));
    stack.undo(); // rename
    QCOMPARE(f.doc->shaderLibraries[0].name, QStringLiteral("base"));
    QCOMPARE(f.shader->shader->definition.includes, QStringList({"base"}));
    QCOMPARE(f.shader->shader->includes.first().name, QStringLiteral("base"));
    stack.undo();
    stack.undo();
    QVERIFY(f.doc->shaderLibraries.isEmpty());
    QVERIFY(f.shader->shader->includeProblems.isEmpty());
}

// A shader pasted into another file brings the libraries it includes, and
// the ones those include, unless that file has a library of the name.
// Texture nodes are library v4: a v3 texture keeps the nodes it had.
void TestShaderTexture::olderTexturesDontTakeTextureNodes()
{
    auto graph = TextureProject::createEmpty();
    auto doc = TextureDocument::wrap(graph);
    auto shader = Project::createShaderTexture(shadersource::filterTemplateDefinition().toJson(),
                                               shadersource::filterTemplateCode());
    doc->insertTexture(1, shader);
    auto* inst = new TextureInstanceNode();
    inst->refTextureId = shader->textureId;
    inst->id = "inst";
    graph->addNode(TextureNodePtr(inst));
    auto plain = graph->library->createNode("checkerboard");
    QVERIFY(plain);
    plain->id = "plain";
    graph->addNode(plain);
    doc->bindAllInstances();
    Clipboard::copyItems(graph, {"inst", "plain"}, {}, {});

    auto old = TextureProject::createEmpty(libraryForVersion(LibVersion::V3));
    old->libraryVersion = "v3";
    auto oldDoc = TextureDocument::wrap(old);
    QList<TextureNodePtr> nodes;
    QList<ConnectionPtr> connections;
    QList<CommentPtr> comments;
    QList<FramePtr> frames;
    QList<TextureProjectPtr> textures;
    QList<ShaderLibrary> libraries;
    QVERIFY(Clipboard::pasteItems(old, {}, nodes, connections, comments, frames, nullptr,
                                  &textures, &libraries));
    QCOMPARE(nodes.size(), 1);
    QCOMPARE(nodes[0]->typeName, QStringLiteral("checkerboard"));
    QVERIFY(textures.isEmpty());

    // Loading stays tolerant: a v3 graph that has one (saved by a 0.5
    // development build) keeps it, and is offered the upgrade.
    QVERIFY(old->library->createNode(TextureInstanceNode::kTypeName));
}

// A shader texture has no node library, so its missing libraryVersion must
// not read as "older": a project saved by this build offered an upgrade.
void TestShaderTexture::shaderTexturesAreNeverOutdated()
{
    auto graph = TextureProject::createEmpty();
    auto doc = TextureDocument::wrap(graph);
    doc->insertTexture(1, Project::createShaderTexture(
                              shadersource::filterTemplateDefinition().toJson(),
                              shadersource::filterTemplateCode()));
    auto written = tlab::write(*doc, QByteArray(), QStringLiteral("test"));
    QVERIFY(written.ok);
    auto read = tlab::readBytes(written.bytes);
    QVERIFY(read.ok);
    QCOMPARE(read.textures.size(), 2);
    QVERIFY(tlab::outdatedTextures(read).isEmpty());

    // An older graph texture next to it is still found, alone.
    auto old = TextureProject::createEmpty(libraryForVersion(LibVersion::V3));
    old->libraryVersion = "v3";
    old->name = "Old";
    doc->insertTexture(2, old);
    written = tlab::write(*doc, QByteArray(), QStringLiteral("test"));
    QVERIFY(written.ok);
    read = tlab::readBytes(written.bytes);
    QVERIFY(read.ok);
    const auto outdated = tlab::outdatedTextures(read);
    QCOMPARE(outdated.size(), 1);
    QCOMPARE(read.textures[outdated[0]].name, QStringLiteral("Old"));
}

void TestShaderTexture::pastedShadersBringTheirLibraries()
{
    auto graph = TextureProject::createEmpty();
    auto doc = TextureDocument::wrap(graph);
    doc->insertShaderLibrary(0, lib("base", "float base1() { return 1.0; }"));
    doc->insertShaderLibrary(1, lib("noise", "float noise1() { return base1(); }", {"base"}));
    doc->insertShaderLibrary(2, lib("unused", "float unused1() { return 0.0; }"));
    auto def = shadersource::filterTemplateDefinition().toJson();
    def["includes"] = QJsonArray{"noise"};
    auto shader = Project::createShaderTexture(def, shadersource::filterTemplateCode());
    shader->name = "Uses Noise";
    doc->insertTexture(1, shader);
    auto* inst = new TextureInstanceNode();
    inst->refTextureId = shader->textureId;
    inst->id = "inst";
    graph->addNode(TextureNodePtr(inst));
    doc->bindAllInstances();
    Clipboard::copyItems(graph, {"inst"}, {}, {});

    auto other = TextureProject::createEmpty();
    auto otherDoc = TextureDocument::wrap(other);
    otherDoc->insertShaderLibrary(0, lib("base", "float base1() { return 2.0; }"));
    QList<TextureNodePtr> nodes;
    QList<ConnectionPtr> connections;
    QList<CommentPtr> comments;
    QList<FramePtr> frames;
    QList<TextureProjectPtr> textures;
    QList<ShaderLibrary> libraries;
    QVERIFY(Clipboard::pasteItems(other, {}, nodes, connections, comments, frames, nullptr,
                                  &textures, &libraries));
    QCOMPARE(textures.size(), 1);
    // "base" is the other file's own; "unused" isn't included by anything.
    QCOMPARE(libraries.size(), 1);
    QCOMPARE(libraries[0], lib("noise", "float noise1() { return base1(); }", {"base"}));

    // Added as the paste command does, the shader resolves its includes.
    for (const auto& l : libraries)
        otherDoc->insertShaderLibrary(int(otherDoc->shaderLibraries.size()), l);
    otherDoc->insertTexture(1, textures[0], false);
    QCOMPARE(textures[0]->shader->includes.size(), 2);
    QVERIFY(textures[0]->shader->includeProblems.isEmpty());

    // The same file: nothing comes along.
    libraries.clear();
    textures.clear();
    nodes.clear();
    QVERIFY(Clipboard::pasteItems(graph, {}, nodes, connections, comments, frames, nullptr,
                                  &textures, &libraries));
    QVERIFY(libraries.isEmpty());
}

QTEST_MAIN(TestShaderTexture)
#include "tst_shadertexture.moc"
