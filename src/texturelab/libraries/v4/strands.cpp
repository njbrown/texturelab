#include "../../models.h"
#include "../../props.h"
#include "../libv4.h"

// A clump of tapered strands growing up the image from a common root: a hair
// lock, a grass tuft, a feather barb, a brush stroke. One strand with the
// spreads at zero is a single blade. The value climbs from root to tip, so
// the output is a height as well as a mask, and it is black at the image's
// edge unless the clump is made to fill it, which is what a Tile Sampler
// wants from a stamp.
void StrandsNode::init()
{
    this->title = "Strands";

    this->addIntProp("count", "Strands", 14, 1, 64, 1);
    this->addFloatProp("length", "Length", 0.9, 0.05, 1.0, 0.01);
    this->addFloatProp("width", "Width", 0.3, 0.0, 1.0, 0.01);

    auto shape = this->createGroup("Shape");
    shape->add(this->addFloatProp("rootSpread", "Root Spread", 0.3, 0, 1, 0.01));
    shape->add(this->addFloatProp("tipSpread", "Tip Spread", 0.0, 0, 1, 0.01));
    shape->add(this->addFloatProp("bulge", "Bulge", 1.0, 0, 1, 0.01));
    shape->add(this->addFloatProp("bend", "Bend", 0.0, -1, 1, 0.01));

    auto strand = this->createGroup("Strand");
    strand->add(this->addFloatProp("thickness", "Thickness", 0.6, 0.01, 2, 0.01));
    strand->add(this->addFloatProp("taper", "Tip Taper", 1.0, 0, 1, 0.01));
    strand->add(this->addFloatProp("softness", "Softness", 0.15, 0, 1, 0.01));
    strand->add(this->addFloatProp("rootValue", "Root Value", 0.3, 0, 1, 0.01));

    auto random = this->createGroup("Random");
    random->add(this->addFloatProp("lengthRand", "Random Length", 0.3, 0, 1, 0.01));
    random->add(this->addFloatProp("bendRand", "Random Bend", 0.2, 0, 1, 0.01));
    random->add(this->addFloatProp("valueRand", "Random Value", 0.3, 0, 1, 0.01));
    random->add(this->addFloatProp("spacingRand", "Random Spacing", 0.8, 0, 1, 0.01));

    auto source = R""""(
        float strandRand(int strand, int which)
        {
            return _rand(vec2(_seed) + vec2(float(strand * 7 + which) * 0.0137 + 0.31));
        }

        vec4 process(vec2 uv)
        {
            float len = max(prop_length, 0.001);
            float y0 = 0.5 - 0.5 * len;                 // the root, centred vertically
            float along = clamp((uv.y - y0) / len, 0.0, 1.0); // 0 at the root, 1 at the longest tip
            float pixel = 1.0 / _textureSize.x;

            // How wide the clump is at this height, as a fraction of Width:
            // from Root Spread to Tip Spread, swelling in between by Bulge.
            float lin = mix(prop_rootSpread, prop_tipSpread, along);
            float arch = sin(3.14159265 * along);
            float spread = lin + prop_bulge * (1.0 - lin) * arch;
            // ...and how fast that changes with height, which is what leans
            // the outer strands over
            float dLin = (prop_tipSpread - prop_rootSpread) / len;
            float dSpread = dLin + prop_bulge * ((1.0 - lin) * 3.14159265 * cos(3.14159265 * along) / len - dLin * arch);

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

                // The distance to the strand's centre line, measured across
                // the strand rather than along the row of pixels, so a
                // leaning strand keeps its thickness and its edge keeps its
                // softening.
                float lean = across * 0.5 * prop_width * dSpread + 2.0 * curl * t / strandLen;
                float d = abs(uv.x - centre) / sqrt(1.0 + lean * lean);

                // Narrowing to a point at the tip. The edge is softened over
                // a pixel either side (more with Softness), and a strand
                // thinner than that fades out instead of leaving a dotted
                // line.
                float hw = halfWidth * mix(1.0, sqrt(1.0 - t), prop_taper);
                float inner = hw * (1.0 - prop_softness);
                float mid = 0.5 * (hw + inner);
                float ramp = max(0.5 * (hw - inner), pixel);
                float cover = smoothstep(-ramp, ramp, mid - d) - smoothstep(-ramp, ramp, -mid - d);
                // a clean cut at the root, and at the tip when it isn't tapered
                cover *= smoothstep(0.0, 2.0 * pixel / strandLen, t);
                cover *= 1.0 - smoothstep(1.0 - 2.0 * pixel / strandLen, 1.0, t);

                float tone = 1.0 - prop_valueRand * strandRand(i, 4);
                value = max(value, cover * mix(prop_rootValue, 1.0, t) * tone);
            }

            return vec4(vec3(value), 1.0);
        }
        )"""";

    this->setShaderSource(source);
}
