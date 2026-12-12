#pragma once

// Synchronisation between the texture render worker and everything that
// samples its textures on other GL contexts (2D view, 3D view, node
// thumbnails, readbacks).
//
// The worker renders on its own context and thread. After each node it puts
// a fence (glFenceSync) in its command stream and flushes; the renderer
// publishes the newest fence here on the GUI thread. A consumer calls
// waitOnCurrentContext() before sampling: that makes *its* context's GPU
// command stream wait for the worker's commands so far (glWaitSync), without
// blocking the CPU. Fences in one context complete in order, so the newest
// one covers every earlier render.
//
// All functions are for the GUI thread.

typedef struct __GLsync* GLsync;

namespace rendersync {

// Takes the newest fence, returns the one it replaces (or null) for the
// caller to delete with glDeleteSync on a context in the same share group.
GLsync publish(GLsync fence);

// The newest published fence, or null.
GLsync latest();

// With a context current: makes that context wait (GPU side) for the newest
// published render. No-op without a fence or without sync support.
void waitOnCurrentContext();

} // namespace rendersync
