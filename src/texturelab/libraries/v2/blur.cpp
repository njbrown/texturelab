#include "../../models.h"
#include "../../props.h"
#include "../libv2.h"

// uses single pass gaussian
// https://www.shadertoy.com/view/4tSyzy
// https://stackoverflow.com/questions/2157920/why-define-pi-4atan1-d0
void BlurNodeV2::init()
{
    this->title = "Blur";

    this->addInput("image");

    this->addFloatProp("intensity", "Intensity", 1, 0, 10, 0.1);
    this->addIntProp("samples", "Samples", 50, 0, 100, 1);

    auto source = R""""(
        #define pow2(x) (x * x)

        const float pi = atan(1.0) * 4.0;

        float gaussian(vec2 i, float sigma) {
            return 1.0 / (2.0 * pi * pow2(sigma)) * exp(-((pow2(i.x) + pow2(i.y)) / (2.0 * pow2(sigma))));
        }

        vec3 blur(sampler2D sp, vec2 uv, vec2 scale) {
            vec3 col = vec3(0.0);
            float accum = 0.0;
            float weight;
            vec2 offset;

            float sigma = float(prop_samples) * 0.25;
            int half_samples = prop_samples / 2;
            // 0 or 1 samples: nothing to average (it was 0/0, a NaN).
            if (half_samples < 1)
                return texture(sp, uv).rgb;

            // As Masked Blur: ~1e10 fetches per draw stays under the Windows GPU
            // watchdog. Unchanged at 1K and below; larger kernels at higher
            // resolutions keep their radius and sigma and sample with a stride.
            float tapBudget = 1.0e10 / (_textureSize.x * _textureSize.y);
            int maxHalf = max(1, int(sqrt(tapBudget) * 0.5));
            int stride = (half_samples + maxHalf - 1) / maxHalf;

            for (int x = -half_samples; x < half_samples; x += stride) {
                for (int y = -half_samples; y < half_samples; y += stride) {
                    offset = vec2(x, y);
                    weight = gaussian(offset, sigma);
                    col += texture(sp, uv + scale * offset).rgb * weight;
                    accum += weight;
                }
            }
            
            return col / accum;
        }

        vec4 process(vec2 uv)
        {
            if (!image_connected)
                return vec4(0,0,0,1.0);

            vec4 color = vec4(0.0);
            vec2 ps = vec2(1.0, 1.0) / _textureSize;
            color.rgb = blur(image, uv, ps * prop_intensity);
            color.a = 1.0;

            return color;
        }
        )"""";

    this->setShaderSource(source);
}
