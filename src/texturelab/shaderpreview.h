#pragma once

// Standalone preview (spec §B4.3): a shader texture that no graph being
// edited uses is shown through a small hidden graph: a @texture node using
// the shader, fed by its preview sources (a color or an image per input,
// from shader.json's "preview"). Never saved.

#include "models.h"

class Library;

namespace shaderpreview {

struct Preview {
    TextureProjectPtr graph;
    TextureNodePtr node; // the @texture node
};

// The preview graph for `shader` at `resolution`; empty when `shader` isn't a
// shader texture.
Preview build(const TextureProjectPtr& shader, Library* library, int resolution);

} // namespace shaderpreview
