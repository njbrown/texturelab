// Ported from src/texturelab/libraries/v4/maprangev4.cpp by scripts/port-node.ts.
// Keep the GLSL and props in sync with the C++ when either changes.

import { TextureNode } from "../../node.js";

export class MapRangeV4Node extends TextureNode {
    override init(): void {
        this.title = "Map Range";
        this.addInput("color");
        this.addFloatProp("in_min", "Input Minimum", 0, 0, 1.0, 0.01);
        this.addFloatProp("in_max", "Input Maximum", 1, 0, 1.0, 0.01);
        this.addFloatProp("out_min", "Output Minimum", 0, 0, 1.0, 0.01);
        this.addFloatProp("out_max", "Output Maximum", 1, 0, 1.0, 0.01);
        this.addBoolProp("clamp", "Clamp Output", false);
        const source = /* glsl */ `
        vec4 process(vec2 uv)
        {
            vec4 col = texture(color,uv);

            float inDiff = prop_in_max - prop_in_min;
            col.rgb = (col.rgb - prop_in_min) / inDiff;

            float outDiff = prop_out_max - prop_out_min;
            col.rgb = prop_out_min + col.rgb * vec3(outDiff);

            // Output Minimum may be the larger of the two (an inverted range).
            if (prop_clamp)
                col.rgb = clamp(col.rgb, vec3(min(prop_out_min, prop_out_max)),
                                vec3(max(prop_out_min, prop_out_max)));
            return col;
        }
        `;
        this.setShaderSource(source);
    }
}
