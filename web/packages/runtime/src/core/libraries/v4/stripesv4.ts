// Ported from src/texturelab/libraries/v4/stripesv4.cpp by scripts/port-node.ts.
// Keep the GLSL and props in sync with the C++ when either changes.

import { TextureNode } from "../../node.js";

export class StripesV4Node extends TextureNode {
    override init(): void {
        this.title = "Stripes";
        this.addIntProp("stripes", "Stripes", 10, 0, 30, 1);
        this.addIntProp("shift", "Shift", 0, 0, 30, 1);
        this.addFloatProp("width", "Width", 0.5, 0.0, 1.0, 0.01);
        this.addBoolProp("reverse", "Lean The Other Way", false);
        this.addBoolProp("smooth", "Smooth Edges", true);
        this.setShaderSource(/* glsl */ `
        vec4 process(vec2 uv)
        {
            float fx = uv.x * 3.142 * 2.0 * float(prop_stripes);
            float fy = uv.y * 3.142 * 2.0 * float(prop_shift);
            if (prop_reverse)
                fy = -fy;
            float phase = fx + fy;

            if (!prop_smooth) {
                // the v2 node
                float wave = sin(phase);

                // bring wave to range 0...1
                wave = wave * 0.5 + 0.5;
                wave = step(prop_width, wave);

                return vec4(vec3(wave), 1.0);
            }

            // The same stripe, measured: it is white where the wave is above
            // Width, which is within \`reach\` of the wave's crest. How far
            // inside that a pixel's centre lies, in pixels, is its coverage.
            const float pi = 3.14159265358979;
            float reach = 0.5 * pi - asin(clamp(2.0 * prop_width - 1.0, -1.0, 1.0));
            float fromCrest = abs(mod(phase - 0.5 * pi + pi, 2.0 * pi) - pi);
            float perPixel = 3.142 * 2.0 *
                length(vec2(float(prop_stripes), float(prop_shift))) / _textureSize.x;
            float cover = reach <= 0.0 ? 0.0
                : clamp((reach - fromCrest) / max(perPixel, 1e-6) + 0.5, 0.0, 1.0);

            return vec4(vec3(cover), 1.0);
        }
        `);
    }
}
