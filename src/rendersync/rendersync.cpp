#include "rendersync.h"

#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>

namespace rendersync {
namespace {
GLsync newest = nullptr;

bool syncSupported(QOpenGLContext* ctx)
{
    // Sync objects: core in GL 3.2 and ES 3.0, else ARB_sync.
    const auto fmt = ctx->format();
    if (ctx->isOpenGLES())
        return fmt.majorVersion() >= 3;
    return fmt.version() >= qMakePair(3, 2) ||
           ctx->hasExtension(QByteArrayLiteral("GL_ARB_sync"));
}
} // namespace

GLsync publish(GLsync fence)
{
    GLsync previous = newest;
    newest = fence;
    return previous;
}

GLsync latest() { return newest; }

void waitOnCurrentContext()
{
    if (!newest)
        return;
    QOpenGLContext* ctx = QOpenGLContext::currentContext();
    if (!ctx || !syncSupported(ctx))
        return;
    ctx->extraFunctions()->glWaitSync(newest, 0, GL_TIMEOUT_IGNORED);
}

} // namespace rendersync
