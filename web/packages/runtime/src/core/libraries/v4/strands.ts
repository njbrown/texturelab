// Ported from src/texturelab/libraries/v4/strands.cpp by scripts/port-node.ts.
// Keep the GLSL and props in sync with the C++ when either changes.

import { TextureNode } from "../../node.js";

export class StrandsNode extends TextureNode {
    override init(): void {
        this.title = "Strands";
        this.addIntProp("count", "Strands", 14, 1, 64, 1);
        this.addFloatProp("length", "Length", 0.9, 0.05, 1.0, 0.01);
        this.addFloatProp("width", "Width", 0.3, 0.0, 1.0, 0.01);
        const shape = this.createGroup("Shape");
        shape.add(this.addFloatProp("rootSpread", "Root Spread", 0.3, 0, 1, 0.01));
        shape.add(this.addFloatProp("tipSpread", "Tip Spread", 0.0, 0, 1, 0.01));
        shape.add(this.addFloatProp("bulge", "Bulge", 1.0, 0, 1, 0.01));
        shape.add(this.addFloatProp("bend", "Bend", 0.0, -1, 1, 0.01));
        const strand = this.createGroup("Strand");
        strand.add(this.addFloatProp("thickness", "Thickness", 0.6, 0.01, 2, 0.01));
        strand.add(this.addFloatProp("taper", "Tip Taper", 1.0, 0, 1, 0.01));
        strand.add(this.addFloatProp("softness", "Softness", 0.15, 0, 1, 0.01));
        strand.add(this.addFloatProp("rootValue", "Root Value", 0.3, 0, 1, 0.01));
        const random = this.createGroup("Random");
        random.add(this.addFloatProp("lengthRand", "Random Length", 0.3, 0, 1, 0.01));
        random.add(this.addFloatProp("bendRand", "Random Bend", 0.2, 0, 1, 0.01));
        random.add(this.addFloatProp("valueRand", "Random Value", 0.3, 0, 1, 0.01));
        random.add(this.addFloatProp("spacingRand", "Random Spacing", 0.8, 0, 1, 0.01));
        const source = /* glsl */ `
        float strandRand(int strand, int which)
        {
            return _rand(vec2(_seed) + vec2(float(strand * 7 + which) * 0.0137 + 0.31));
        }

        vec4 process(vec2 uv)
        {
            float len = max(prop_length, 0.001);
            float y0 = 0.5 - 0.5 * len;                 // the root, centred vertically
            float along = (uv.y - y0) / len;            // 0 at the root, 1 at the longest tip
            float pixel = 1.0 / _textureSize.x;

            // How wide the clump is at this height, as a fraction of Width:
            // from Root Spread to Tip Spread, swelling in between by Bulge.
            float spread = mix(prop_rootSpread, prop_tipSpread, clamp(along, 0.0, 1.0));
            spread += prop_bulge * (1.0 - spread) * sin(3.14159265 * clamp(along, 0.0, 1.0));

            float spacing = prop_width / float(prop_count);
            float halfWidth = prop_thickness * spacing;
            if (prop_count == 1)
                halfWidth = 0.5 * prop_thickness * prop_width;

            float value = 0.0;
            for (int i = 0; i < prop_count; i++)
            {
                // this strand's own length, measured from the same root
                float strandLen = len * (1.0 - prop_lengthRand * strandRand(i, 1));
                float t = (uv.y - y0) / strandLen;
                if (t < 0.0 || t > 1.0)
                    continue;

                // where it sits across the clump, -1 to 1
                float slot = float(i) + 0.5 + (strandRand(i, 2) - 0.5) * prop_spacingRand;
                float across = prop_count > 1 ? slot / float(prop_count) * 2.0 - 1.0 : 0.0;

                float curl = prop_bend * 0.5 * len + (strandRand(i, 3) - 0.5) * 0.5 * prop_bendRand * len;
                float centre = 0.5 + across * 0.5 * prop_width * spread + curl * t * t;

                // narrowing to a point at the tip
                float hw = halfWidth * mix(1.0, sqrt(1.0 - t), prop_taper);
                float inner = hw * (1.0 - prop_softness);
                float cover = 1.0 - smoothstep(inner - pixel, hw + pixel, abs(uv.x - centre));
                // a clean cut at the root, and at the tip when it isn't tapered
                cover *= smoothstep(0.0, 2.0 * pixel / strandLen, t);
                cover *= 1.0 - smoothstep(1.0 - 2.0 * pixel / strandLen, 1.0, t);

                float tone = 1.0 - prop_valueRand * strandRand(i, 4);
                value = max(value, cover * mix(prop_rootValue, 1.0, t) * tone);
            }

            return vec4(vec3(value), 1.0);
        }
        `;
        this.setShaderSource(source);
    }
}
