#pragma once

// Helpers shared by the renderer's source files.

#include "../models.h"

#include <QOpenGLContext>
#include <QStringList>
#include <QSurface>

// Makes the renderer's context current for a scope and puts back whatever
// was current before (a widget's, usually), as readNodeImage does.
struct ContextScope {
    QOpenGLContext* previous;
    QSurface* previousSurface;
    QOpenGLContext* ctx;
    ContextScope(QOpenGLContext* c, QSurface* s) : ctx(c)
    {
        previous = QOpenGLContext::currentContext();
        previousSurface = previous ? previous->surface() : nullptr;
        if (previous != ctx)
            ctx->makeCurrent(s);
    }
    ~ContextScope()
    {
        if (previous == ctx)
            return;
        ctx->doneCurrent();
        if (previous && previousSurface)
            previous->makeCurrent(previousSurface);
    }
};

// The ports a node renders: its outputs, or "output" for one that (briefly,
// while a shader's interface is edited) has none.
inline QStringList portsOf(const TextureNode& node)
{
    return node.outputs.isEmpty() ? QStringList{QStringLiteral("output")} : node.outputs;
}

// Test hook for the out-of-VRAM paths (texturerenderer.cpp): true when an
// allocation at `resolution` should fail. Always false in release builds.
bool shouldFailTextureAllocation(int resolution);
