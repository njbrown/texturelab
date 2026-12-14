#include "../../graphics/noderenderer.h"
#include "../../models.h"
#include "../../props.h"
#include "../libv3.h"

#include <QOpenGLFunctions_3_2_Core>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <vector>

// ============================================================================
// FloodFillV2RenderData
// ============================================================================

struct FloodFillV2RenderData : public NodeRenderData {
    float threshold = 0.1f;
};

// ============================================================================
// FloodFillV2Renderer — CPU BFS flood fill via NodeTextureRenderer
//
// Output encoding (RGBA32F per pixel):
//   R = island origin x (UV, wrapped to [0,1], quantized to texel center)
//   G = island origin y (same)
//   B = bbox width / texture width
//   A = bbox height / texture height
//   Background = (0, 0, 0, 0)
//
// The origin is stored directly — downstream nodes use it as a per-island
// identity without reconstruction arithmetic, eliminating precision issues.
// UV-within-bbox is derived by downstream nodes as (uv - origin) / bbox_size.
// ============================================================================

class FloodFillV2Renderer : public NodeTextureRenderer {
public:
    void render(NodeRenderContext& ctx,
                const NodeRenderData& baseData) override
    {
        auto& data = static_cast<const FloodFillV2RenderData&>(baseData);
        auto gl = ctx.gl;
        auto cache = ctx.cache;

        int w = ctx.textureWidth;
        int h = ctx.textureHeight;

        // Guard against zero/negative dimensions: wrapAround() below divides by
        // w/h, and a negative product would wrap to a huge size_t allocation.
        if (w <= 0 || h <= 0)
            return;

        // No input — output black
        if (ctx.inputs.isEmpty() || ctx.inputs[0].textureId == 0) {
            cache->bindFboToTexture(ctx.outputTextureId);
            gl->glViewport(0, 0, w, h);
            gl->glClearColor(0, 0, 0, 1);
            gl->glClear(GL_COLOR_BUFFER_BIT);
            return;
        }

        // size_t so w*h*4 can't overflow int for large textures.
        size_t gridSize = (size_t)w * h;

        // Read input pixels via FBO. After the threshold pass below this
        // buffer is reused for the output, so a 4096^2 fill holds one
        // RGBA32F image instead of two.
        std::vector<float> pixels(gridSize * 4);
        cache->bindFboToTexture(ctx.inputs[0].textureId);
        gl->glReadPixels(0, 0, w, h, GL_RGBA, GL_FLOAT, pixels.data());

        // Helper: wrap pixel coordinate into [0, bound)
        auto wrapAround = [](int value, int bound) -> int {
            return ((value % bound) + bound) % bound;
        };

        // Pixels below the threshold never join an island, so they start out
        // visited. Everything else is visited when first queued.
        std::vector<uint8_t> visited(gridSize);
        for (size_t i = 0; i < gridSize; i++) {
            const float* p = &pixels[4 * i];
            // Intensity = average of RGB.
            visited[i] = (p[0] + p[1] + p[2]) / 3.0f < data.threshold;
        }

        // Output encoding: (origin_x, origin_y, bbox_w, bbox_h); background
        // is all zeros.
        std::fill(pixels.begin(), pixels.end(), 0.0f);
        float* results = pixels.data();

        // BFS flood fill with wrap-around. Global (unwrapped) coordinates are
        // kept so an island crossing the edge gets a contiguous bbox. The
        // queue holds each pixel at most once, so after an island's search
        // queue[0, tail) is exactly that island's pixels and is replayed to
        // write the output — no per-island pixel lists.
        std::vector<int32_t> queueX(gridSize);
        std::vector<int32_t> queueY(gridSize);

        float invW = 1.0f / w;
        float invH = 1.0f / h;

        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                if (visited[(size_t)y * w + x])
                    continue;

                int left = INT_MAX, top = INT_MAX;
                int right = INT_MIN, bottom = INT_MIN;
                size_t head = 0, tail = 0;

                auto enqueue = [&](int gx, int gy) {
                    size_t idx =
                        (size_t)wrapAround(gy, h) * w + wrapAround(gx, w);
                    if (visited[idx])
                        return;
                    visited[idx] = 1;
                    queueX[tail] = gx;
                    queueY[tail] = gy;
                    tail++;
                };
                enqueue(x, y);

                while (head < tail) {
                    int gx = queueX[head];
                    int gy = queueY[head];
                    head++;

                    left = std::min(left, gx);
                    top = std::min(top, gy);
                    right = std::max(right, gx);
                    bottom = std::max(bottom, gy);

                    enqueue(gx + 1, gy);
                    enqueue(gx - 1, gy);
                    enqueue(gx, gy + 1);
                    enqueue(gx, gy - 1);
                }

                // Inclusive pixel extent: a one-pixel-wide island is 1 wide.
                float bboxW = (right - left + 1) * invW;
                float bboxH = (bottom - top + 1) * invH;

                // Origin in UV space, wrapped to [0,1] and quantized to texel
                // center for consistency across all pixels of the island.
                float originU = (wrapAround(left, w) + 0.5f) * invW;
                float originV = (wrapAround(top, h) + 0.5f) * invH;

                for (size_t i = 0; i < tail; i++) {
                    size_t idx = 4 * ((size_t)wrapAround(queueY[i], h) * w +
                                      wrapAround(queueX[i], w));
                    results[idx + 0] = originU;
                    results[idx + 1] = originV;
                    results[idx + 2] = bboxW;
                    results[idx + 3] = bboxH;
                }
            }
        }

        // Upload result to output texture
        gl->glBindTexture(GL_TEXTURE_2D, ctx.outputTextureId);
        gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, w, h, 0, GL_RGBA,
                         GL_FLOAT, results);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        gl->glBindTexture(GL_TEXTURE_2D, 0);
    }
};

// ============================================================================
// FloodFillV2Node
// ============================================================================

void FloodFillV2Node::init()
{
    this->title = "Flood Fill V2";
    this->addInput("image");
    this->addFloatProp("threshold", "Threshold", 0.1, 0.0, 1.0, 0.01);

    auto source = R""""(
        vec4 process(vec2 uv)
        {
            return texture(image, uv);
        }
    )"""";
    this->setShaderSource(source);
}

std::shared_ptr<NodeTextureRenderer> FloodFillV2Node::createRenderer()
{
    return std::make_shared<FloodFillV2Renderer>();
}

std::shared_ptr<NodeRenderData> FloodFillV2Node::createRenderData()
{
    auto data = std::make_shared<FloodFillV2RenderData>();

    auto threshProp = static_cast<FloatProp*>(this->getProp("threshold"));
    if (threshProp)
        data->threshold = threshProp->value;

    return data;
}
