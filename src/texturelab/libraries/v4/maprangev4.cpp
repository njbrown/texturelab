#include "../../models.h"
#include "../../props.h"
#include "../libv4.h"

// Map Range as in v1, plus Clamp Output: the result stops at Output Minimum
// and Output Maximum. Off by default, so a graph upgraded from v3 renders the
// same pixels. Every node's output already stops at 0 and 1, so this matters
// for any other output range, which used to need a Clamp node behind it.
void MapRangeV4Node::init()
{
    this->title = "Map Range";

    this->addInput("color");

    this->addFloatProp("in_min", "Input Minimum", 0, 0, 1.0, 0.01);
    this->addFloatProp("in_max", "Input Maximum", 1, 0, 1.0, 0.01);
    this->addFloatProp("out_min", "Output Minimum", 0, 0, 1.0, 0.01);
    this->addFloatProp("out_max", "Output Maximum", 1, 0, 1.0, 0.01);
    this->addBoolProp("clamp", "Clamp Output", false);

    auto source = R""""(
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
        )"""";

    this->setShaderSource(source);
}
