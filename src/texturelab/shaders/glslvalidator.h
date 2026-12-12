#pragma once

// Checks GLSL against the WebGL2 / OpenGL ES 3.0 guaranteed minimums with
// glslang, independent of the driver (spec §B3.7). User shader code must
// compile here, so a file authored on a desktop GPU with more headroom still
// renders on any WebGL2 device.
//
// Built and linked in M0, used by shader textures from M4 on.

#include <QList>
#include <QString>

namespace glsl {

// The WebGL 2.0 guaranteed minimums (ES 3.0 §6.2 plus the WebGL 2.0 spec).
struct WebGL2Limits {
    static constexpr int maxDrawBuffers = 4;
    static constexpr int maxTextureImageUnits = 16;       // fragment samplers
    static constexpr int maxCombinedTextureImageUnits = 32;
    static constexpr int maxVertexTextureImageUnits = 16;
    static constexpr int maxFragmentUniformVectors = 224;
    static constexpr int maxVertexUniformVectors = 256;
    static constexpr int maxVaryingVectors = 15;
    static constexpr int maxVertexAttribs = 16;
    static constexpr int minProgramTexelOffset = -8;
    static constexpr int maxProgramTexelOffset = 7;
};

struct Diagnostic {
    enum Severity { Error, Warning };
    Severity severity = Error;
    int line = 0; // 1-based in the source passed in; 0 if unknown
    QString message;
};

struct Result {
    bool ok = false;
    QList<Diagnostic> diagnostics;
    QString log; // glslang's raw info log
};

// Compiles a complete GLSL ES 3.00 fragment shader ("#version 300 es" first)
// against the WebGL2 limits. Thread-safe.
Result validateFragmentEs300(const QString& source);

// The same for desktop GLSL 1.50 core ("#version 150 core" first), which is
// what the desktop renderer compiles.
Result validateFragmentDesktop150(const QString& source);

} // namespace glsl
