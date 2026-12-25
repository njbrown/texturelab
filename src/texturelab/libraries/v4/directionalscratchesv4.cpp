#include "../../models.h"
#include "../../props.h"
#include "../libv4.h"

// Directional Scratches for library v4. The four fixed angles are the v3
// node's, line for line. New is Angle "Any": scratches in up to sixteen
// directions at once, for the scuffed look of a surface things have been
// dragged across every which way.
//
// A direction has to bring the pattern back onto itself across the tile's
// edges, so each is a whole-number step (a, b): 0°, 90°, ±45°, and the
// steps (2,1) (3,1) (3,2) and their mirrors, sixteen in all, about 11° to
// 27° apart. Rotated coordinates come out longer by |(a, b)|, so the band
// count and the scratch length are scaled to keep scratches the same size
// in every direction; a scratch can be at most 1/|(a, b)| of the tile long,
// which caps the steepest directions at about 0.28.
//
// Along one band a direction passes through the tile a*a + b*b times before
// it closes. Each of those stretches gets its own scratch: it is numbered by
// the residue of its place in the rotated grid, which is the same from
// whichever tile it is reached.
void DirectionalScratchesV4Node::init()
{
    this->title = "Directional Scratches";

    auto angleProp = this->addEnumProp("angle", "Angle",
        {"0° (Horizontal)", "45°", "90° (Vertical)", "135°", "Any"});
    angleProp->index = 0;

    this->addIntProp  ("directions", "Directions (Any)", 8,     1,   16,    1);
    this->addIntProp  ("count",      "Count",            80,    10,  500,    5);
    this->addFloatProp("density",    "Density",          0.5,    0.0,   1.0,  0.01);
    this->addFloatProp("length",     "Length",           0.6,    0.05,  1.0,  0.01);
    this->addFloatProp("length_var", "Length Variance",  0.5,    0.0,   1.0,  0.05);
    this->addFloatProp("width",      "Width",            0.3,    0.05,  1.0,  0.01);
    this->addFloatProp("waviness",   "Waviness",         0.0,    0.0,   1.0,  0.01);
    this->addFloatProp("intensity",  "Intensity",        1.0,    0.0,   2.0,  0.05);
    this->addIntProp  ("layers",     "Layers",           1,      1,     4,    1);

    auto source = R""""(
        #define PI 3.14159265358979

        #define ANGLE_0    0
        #define ANGLE_45   1
        #define ANGLE_90   2
        #define ANGLE_135  3
        #define ANGLE_ANY  4

        // Hash with project-wide seed offset
        float scrHash(vec2 p) {
            return hash12(p + vec2(_seed * 0.131, _seed * 0.379));
        }

        // Integer-coefficient rotation: preserves the property that a UV
        // shift of (1,0) or (0,1) produces an integer rotated-coordinate
        // shift, which is what makes the pattern tile perfectly.
        // Diagonal angles (45°/135°) come out scaled by √2 — this just means
        // diagonal patterns appear √2 denser per UV tile than cardinal ones.
        vec2 rotateUV(vec2 uv) {
            if (prop_angle == ANGLE_0)   return uv;
            if (prop_angle == ANGLE_45)  return vec2(uv.x + uv.y, uv.y - uv.x);
            if (prop_angle == ANGLE_90)  return vec2(uv.y, -uv.x);
            /* ANGLE_135 */              return vec2(uv.y - uv.x, -uv.x - uv.y);
        }

        // One layer of discrete scratch line segments.
        // Each band gets at most one scratch with random properties.
        float scratchLayer(vec2 uv, float layerIdx) {
            vec2 rot = rotateUV(uv);

            float bandCount = float(prop_count);

            // mod() wraps band index to [0, bandCount-1] so band hashes match
            // across UV-tile boundaries.  Integer-rotation guarantees that
            // floor(rot.y * bandCount) shifts by exactly bandCount across one
            // UV tile, so the mod is exact.
            float band      = mod(floor(rot.y * bandCount), bandCount);
            float bandFract = fract(rot.y * bandCount);

            // Per-band deterministic random properties
            vec2 seed = vec2(band, layerIdx * 113.7);
            float rExist     = scrHash(seed + vec2(0.11, 0.23));
            float rStartX    = scrHash(seed + vec2(0.37, 0.59));
            float rLength    = scrHash(seed + vec2(0.71, 0.97));
            float rOffset    = scrHash(seed + vec2(1.13, 1.31));
            float rThickness = scrHash(seed + vec2(1.51, 1.79));
            float rIntensity = scrHash(seed + vec2(1.97, 2.13));

            // Sparsity: only a fraction of bands actually contain a scratch
            if (rExist > prop_density) return 0.0;

            // Scratch length, with optional variance pulling shorter
            float lenFactor  = mix(1.0, rLength, prop_length_var);
            float scratchLen = clamp(prop_length * lenFactor, 0.02, 1.0);

            // X-position along the scratch — fract handles tiling automatically
            float xLocal = fract(rot.x - rStartX);
            if (xLocal > scratchLen) return 0.0;

            // Soft fade at both ends, proportional to length
            float fade  = min(0.04, scratchLen * 0.25);
            float xMask = smoothstep(0.0, fade, xLocal)
                        * (1.0 - smoothstep(scratchLen - fade, scratchLen, xLocal));

            // Optional gentle waviness along the scratch
            float wave = sin(xLocal * 28.0 + band * 13.7)
                       * prop_waviness * 0.15;

            // Vertical position within the band
            float lineCenter = 0.5 + (rOffset - 0.5) * 0.3 + wave;

            // Line profile across band; width is fraction of band height
            float dist  = abs(bandFract - lineCenter);
            float halfW = prop_width * 0.25 * mix(0.6, 1.0, rThickness);
            float line  = 1.0 - smoothstep(halfW * 0.5, halfW, dist);

            // Per-scratch brightness variation
            return line * xMask * mix(0.4, 1.0, rIntensity);
        }

        // ---- Angle "Any" ------------------------------------------------

        // The sixteen whole-number directions, spread so that the first few
        // already point all round.
        ivec2 direction(int k) {
            if (k == 0)  return ivec2( 1, 0);
            if (k == 1)  return ivec2( 0, 1);
            if (k == 2)  return ivec2( 1, 1);
            if (k == 3)  return ivec2(-1, 1);
            if (k == 4)  return ivec2( 2, 1);
            if (k == 5)  return ivec2(-1, 2);
            if (k == 6)  return ivec2( 1, 2);
            if (k == 7)  return ivec2(-2, 1);
            if (k == 8)  return ivec2( 3, 1);
            if (k == 9)  return ivec2(-1, 3);
            if (k == 10) return ivec2( 3, 2);
            if (k == 11) return ivec2(-2, 3);
            if (k == 12) return ivec2( 1, 3);
            if (k == 13) return ivec2(-3, 1);
            if (k == 14) return ivec2( 2, 3);
            return ivec2(-3, 2);
        }

        int wrapInt(int v, int n) {
            return v - n * int(floor(float(v) / float(n)));
        }

        // One layer of scratches along the whole-number direction d.
        float scratchLayerAlong(vec2 uv, ivec2 d, float layerIdx) {
            vec2 dir = vec2(d);
            float stretch = length(dir);
            vec2 rot = vec2(dir.x * uv.x + dir.y * uv.y,
                            -dir.y * uv.x + dir.x * uv.y);

            // as many bands across a tile as the fixed angles have
            float bandCount = max(1.0, floor(float(prop_count) / stretch + 0.5));
            float band      = mod(floor(rot.y * bandCount), bandCount);
            float bandFract = fract(rot.y * bandCount);

            vec2 bandSeed = vec2(band, layerIdx * 113.7);
            float rStartX = scrHash(bandSeed + vec2(0.37, 0.59));

            // Which of the direction's passes through the tile this is: the
            // cell of the rotated grid, up to the two steps (a, -b) and
            // (b, a) that a tile to the right or above adds to it.
            int passes = d.x * d.x + d.y * d.y;
            int pass = 0;
            if (passes > 1) {
                int r = 0;
                for (int t = 0; t < passes; t++)
                    if (wrapInt(d.x - d.y * t, passes) == 0)
                        r = t;
                pass = wrapInt(int(floor(rot.x - rStartX)) + int(floor(rot.y)) * r, passes);
            }

            vec2 seed = bandSeed + vec2(float(pass) * 7.31, float(pass) * 3.17);
            float rExist     = scrHash(seed + vec2(0.11, 0.23));
            float rLength    = scrHash(seed + vec2(0.71, 0.97));
            float rOffset    = scrHash(seed + vec2(1.13, 1.31));
            float rThickness = scrHash(seed + vec2(1.51, 1.79));
            float rIntensity = scrHash(seed + vec2(1.97, 2.13));
            float rShift     = scrHash(seed + vec2(2.29, 2.71));

            if (rExist > prop_density) return 0.0;

            // the same length on the tile whatever the direction
            float lenFactor  = mix(1.0, rLength, prop_length_var);
            float scratchLen = clamp(prop_length * lenFactor * stretch, 0.02, 1.0);

            // somewhere within its pass, so passes don't line up
            float xLocal = fract(rot.x - rStartX) - rShift * (1.0 - scratchLen);
            if (xLocal < 0.0 || xLocal > scratchLen) return 0.0;

            float fade  = min(0.04 * stretch, scratchLen * 0.25);
            float xMask = smoothstep(0.0, fade, xLocal)
                        * (1.0 - smoothstep(scratchLen - fade, scratchLen, xLocal));

            float wave = sin(xLocal / stretch * 28.0 + band * 13.7 + float(pass))
                       * prop_waviness * 0.15;

            float lineCenter = 0.5 + (rOffset - 0.5) * 0.3 + wave;

            float dist  = abs(bandFract - lineCenter);
            float halfW = prop_width * 0.25 * mix(0.6, 1.0, rThickness);
            float line  = 1.0 - smoothstep(halfW * 0.5, halfW, dist);

            return line * xMask * mix(0.4, 1.0, rIntensity);
        }

        vec4 process(vec2 uv)
        {
            float result = 0.0;
            if (prop_angle == ANGLE_ANY) {
                // which directions: a run through the sixteen that depends
                // on the seed, five apart so it never repeats one
                int first = int(floor(scrHash(vec2(4.7, 9.1)) * 16.0));
                for (int k = 0; k < prop_directions; k++) {
                    ivec2 d = direction(wrapInt(first + k * 5, 16));
                    for (int i = 0; i < prop_layers; i++)
                        result = max(result, scratchLayerAlong(
                            uv, d, float(i) + 1.0 + float(k) * 17.0));
                }
            } else {
                for (int i = 0; i < prop_layers; i++) {
                    // Each layer generates an independent scratch set via the hash
                    result = max(result, scratchLayer(uv, float(i) + 1.0));
                }
            }
            return vec4(vec3(clamp(result * prop_intensity, 0.0, 1.0)), 1.0);
        }
    )"""";

    this->setShaderSource(source);
}
