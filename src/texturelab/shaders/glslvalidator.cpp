#include "glslvalidator.h"

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>

#include <QRegularExpression>
#include <QStringList>

#include <mutex>

namespace glsl {
namespace {

// glslang's defaults (generous desktop values), with every limit that ES 3.0
// defines lowered to the WebGL2 minimum. Fields with no ES 3.0 counterpart
// (geometry, tessellation, compute, mesh) keep the defaults: they size
// built-in declarations glslang always makes, and 0 would be invalid there.
TBuiltInResource webgl2Resources()
{
    TBuiltInResource r = *GetDefaultResources();
    r.maxVertexAttribs = WebGL2Limits::maxVertexAttribs;
    r.maxVertexUniformComponents = WebGL2Limits::maxVertexUniformVectors * 4;
    r.maxVaryingFloats = WebGL2Limits::maxVaryingVectors * 4;
    r.maxVertexTextureImageUnits = WebGL2Limits::maxVertexTextureImageUnits;
    r.maxCombinedTextureImageUnits = WebGL2Limits::maxCombinedTextureImageUnits;
    r.maxTextureImageUnits = WebGL2Limits::maxTextureImageUnits;
    r.maxFragmentUniformComponents = WebGL2Limits::maxFragmentUniformVectors * 4;
    r.maxDrawBuffers = WebGL2Limits::maxDrawBuffers;
    r.maxVertexUniformVectors = WebGL2Limits::maxVertexUniformVectors;
    r.maxVaryingVectors = WebGL2Limits::maxVaryingVectors;
    r.maxFragmentUniformVectors = WebGL2Limits::maxFragmentUniformVectors;
    r.maxVertexOutputVectors = 16;   // ES 3.0: MAX_VERTEX_OUTPUT_COMPONENTS 64
    r.maxFragmentInputVectors = 15;  // ES 3.0: MAX_FRAGMENT_INPUT_COMPONENTS 60
    r.minProgramTexelOffset = WebGL2Limits::minProgramTexelOffset;
    r.maxProgramTexelOffset = WebGL2Limits::maxProgramTexelOffset;
    r.maxSamples = 4;

    // Loops and indexing: ES 3.00 allows all of these (unlike ES 1.00),
    // except sampler arrays, which need constant or dynamically uniform
    // indices.
    r.limits.nonInductiveForLoops = true;
    r.limits.whileLoops = true;
    r.limits.doWhileLoops = true;
    r.limits.generalUniformIndexing = true;
    r.limits.generalAttributeMatrixVectorIndexing = true;
    r.limits.generalVaryingIndexing = true;
    r.limits.generalSamplerIndexing = false;
    r.limits.generalVariableIndexing = true;
    r.limits.generalConstantMatrixVectorIndexing = true;
    return r;
}

// "ERROR: 0:12: 'foo' : undeclared identifier" -> line 12
const QRegularExpression& diagnosticPattern()
{
    static const QRegularExpression re(
        R"(^(ERROR|WARNING):\s*(?:\d+:(\d+):)?\s*(.*)$)");
    return re;
}

std::once_flag initOnce;

} // namespace

static Result validateFragment(const QString& source, int version,
                               EProfile profile)
{
    // InitializeProcess is process-wide and cheap to keep; it's never
    // finalized, since glslang may be used again at any point.
    std::call_once(initOnce, [] { glslang::InitializeProcess(); });

    static const TBuiltInResource resources = webgl2Resources();

    glslang::TShader shader(EShLangFragment);
    const QByteArray utf8 = source.toUtf8();
    const char* text = utf8.constData();
    shader.setStrings(&text, 1);
    // No setEnv*: plain GLSL ES semantics. Naming an OpenGL client would
    // switch on GL_ARB_gl_spirv rules (explicit uniform locations etc.),
    // which WebGL doesn't have.

    Result result;
    const auto messages =
        static_cast<EShMessages>(EShMsgDefault | EShMsgRelaxedErrors);
    result.ok = shader.parse(&resources, version, profile, false, false,
                             messages);
    result.log = QString::fromUtf8(shader.getInfoLog());

    for (const auto& line : result.log.split('\n', Qt::SkipEmptyParts)) {
        auto m = diagnosticPattern().match(line.trimmed());
        if (!m.hasMatch())
            continue;
        Diagnostic d;
        d.severity = m.captured(1) == "ERROR" ? Diagnostic::Error
                                              : Diagnostic::Warning;
        d.line = m.captured(2).toInt();
        d.message = m.captured(3).trimmed();
        // glslang ends with a summary ("1 compilation errors. No code
        // generated."), which isn't a diagnostic of its own.
        if (d.message.contains("compilation errors"))
            continue;
        result.diagnostics.append(d);
    }
    return result;
}

Result validateFragmentEs300(const QString& source)
{
    return validateFragment(source, 300, EEsProfile);
}

Result validateFragmentDesktop150(const QString& source)
{
    return validateFragment(source, 150, ECoreProfile);
}

} // namespace glsl
