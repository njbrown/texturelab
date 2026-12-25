#include "../../models.h"
#include "../../props.h"
#include "../libv4.h"

// Tile Sampler for library v4. Same properties, same random sequence and
// same placement as the v2 node, so an upgraded graph keeps its layout. What
// changed:
//
//  - It tiles. v2 drew each instance again one tile away in eight
//    directions, but one diagonal was missing (it drew (+1,+1) twice and
//    never (-1,-1)), and Random Position could throw an instance further
//    than those copies reached. Here every instance is drawn at its nearest
//    copy to the pixel, and at every copy around that when it is larger
//    than a tile.
//  - A stamp ends at its edge. v2 clamped the lookup, which smeared the
//    stamp's border pixels across the whole tile.
//  - The Intensity map is read at the instance's position, like Mask, Size
//    and Vector. v2 read it half a tile away.
//  - Each instance has its own random values. v2 numbered instances by
//    row * rows + column, so with more columns than rows two instances
//    could share a number and come out identical. The numbering is
//    unchanged for every other grid.
//  - A Color map tints each instance with the colour under it. With Max
//    blending the brightest stamp then wins a pixel outright, so colours
//    don't mix where instances overlap.
//  - Only the instances that can reach a pixel are visited, and none is
//    sampled outside its own bounds, so the grid can be much denser.
//  - Smooth Small Stamps: a stamp drawn smaller than its image is averaged
//    over the part of the image each pixel covers. v2 read one point of it,
//    so thin lines in a stamp came out dotted. A v3 graph that is upgraded
//    gets this switched off, to keep its look (see the migrator's table).
//  - Alternate: every other instance, by checker, row or column, is turned
//    by Alternate Rotation. Tread patterns (lentils at right angles, plus
//    and X studs) used to need two samplers and a checker mask. Off unless
//    asked for.
void TileSamplerV4Node::init()
{
    this->title = "Tile Sampler";

    this->addInput("image");
    this->addInput("mask");
    this->addInput("size");
    this->addInput("intensity");
    this->addInput("vector");
    this->addInput("color");

    this->addEnumProp("blendType", "Blend Type", {"Max", "Add"});

    this->addIntProp("rows", "Row Count", 8, 0, 128, 1);
    this->addIntProp("columns", "Column Count", 8, 0, 128, 1);

    auto posProps = this->createGroup("Position");
    posProps->add(this->addFloatProp("offset", "Offset", 0.0, 0, 1, 0.1));
    posProps->add(
        this->addEnumProp("offset_axis", "Offset Axis", {"X Axis", "Y Axis"}));
    posProps->add(
        this->addIntProp("offset_interval", "Offset Interval", 2, 1, 5, 1));

    auto rotProps = this->createGroup("Rotation");
    rotProps->add(this->addFloatProp("rot", "Rotation", 0, 0, 360, 0.1));
    rotProps->add(this->addEnumProp("alternate", "Alternate",
                                    {"None", "Checker", "Rows", "Columns"}));
    rotProps->add(this->addFloatProp("altRot", "Alternate Rotation", 90, 0,
                                     360, 0.1));
    rotProps->add(
        this->addFloatProp("rotRand", "Random Rotation", 0, 0, 1.0, 0.01));
    rotProps->add(
        this->addFloatProp("posRand", "Random Position", 0, 0, 1.0, 0.01));
    rotProps->add(this->addFloatProp("intensityRand", "Random Intensity", 0, 0,
                                     1.0, 0.01));

    rotProps->add(this->addFloatProp(
        "vector_influence", "Vector Rotation Influence", 1, 0, 1, 0.1));

    auto scaleProps = this->createGroup("Scale");
    scaleProps->add(
        this->addEnumProp("sizeMode", "Size Mode", {"Normal", "Keep Aspect"}));
    scaleProps->add(this->addFloatProp("scale", "Scale", 1, 0, 4, 0.1));
    scaleProps->add(
        this->addFloatProp("scaleRand", "Scale random", 0, 0, 1, 0.1));
    scaleProps->add(this->addBoolProp("smooth", "Smooth Small Stamps", true));

    auto source = R""""(

        // The v2 node's generator, index for index.
        float randomFloatRange(int index, float fmin, float fmax)
        {
            float r = _rand(vec2(_seed) + vec2(float(index) * 0.0001));

            return fmin + (fmax - fmin) * r;
        }

        vec2 calcScale(float colSpacing, float rowSpacing)
        {
            if (prop_sizeMode == 1)
                return vec2(min(rowSpacing, colSpacing));
            return vec2(colSpacing, rowSpacing);
        }

        // The cells along one axis whose instances can reach p, given how far
        // an instance gets from its cell (reach, in tiles). Indices run past
        // either end of the grid and are wrapped by the caller; when the
        // window is as wide as the grid it becomes the grid, once.
        void cellWindow(float p, float reach, int count, out int lo, out int hi)
        {
            lo = int(floor((p - reach) * float(count) - 0.5));
            hi = int(ceil((p + reach) * float(count) - 0.5));
            if (hi - lo + 1 >= count) {
                lo = 0;
                hi = count - 1;
            }
        }

        int wrapIndex(int i, int count)
        {
            return i - count * int(floor(float(i) / float(count)));
        }

        vec4 process(vec2 uv)
        {
            vec4 result = vec4(0.0, 0.0, 0.0, 1.0);
            int rows = prop_rows;
            int cols = prop_columns;
            if (rows < 1 || cols < 1)
                return result;

            float rowSpacing = 1.0 / float(rows);
            float colSpacing = 1.0 / float(cols);
            vec2 baseScale = calcScale(colSpacing, rowSpacing) * prop_scale;

            // How far from its cell an instance can touch a pixel: the
            // position jitter and row offset, plus half the diagonal of the
            // largest stamp. A Size map can ask for any size, so with one
            // connected every instance is a candidate.
            vec2 maxScale = max(baseScale, mix(baseScale, vec2(1.0), prop_scaleRand));
            float maxRadius = 0.5 * length(maxScale);
            vec2 reach = vec2(prop_posRand + maxRadius);
            if (prop_offset_axis == 0)
                reach.x += colSpacing * prop_offset;
            else
                reach.y += rowSpacing * prop_offset;
            if (size_connected)
                reach = vec2(1.0);

            int c0, c1, r0, r1;
            cellWindow(uv.x, reach.x, cols, c0, c1);
            cellWindow(uv.y, reach.y, rows, r0, r1);

            float best = 0.0; // brightest stamp so far, for coloured Max

            for (int ri = r0; ri <= r1; ri++)
                for (int ci = c0; ci <= c1; ci++)
                {
                    int row = wrapIndex(ri, rows);
                    int col = wrapIndex(ci, cols);
                    // v2's numbering wherever that gave each instance its own
                    // number (rows >= columns), so those grids keep their look
                    int i = row * max(rows, cols) + col;

                    // the instance's centre, with the tile's centre at 0
                    float x = float(col) * colSpacing + colSpacing * 0.5 - 0.5;
                    float y = float(row) * rowSpacing + rowSpacing * 0.5 - 0.5;

                    // random offset
                    float randPosX = randomFloatRange(i*17 + 4, -1.0, 1.0);
                    float randPosY = randomFloatRange(i*21 + 5, -1.0, 1.0);
                    vec2 randPos = normalize(vec2(randPosX, randPosY)) * prop_posRand;
                    x += randPos.x;
                    y += randPos.y;

                    if (prop_offset_axis == 0) {
                        if (row % prop_offset_interval == 0)
                            x += colSpacing * prop_offset;
                    } else {
                        if (col % prop_offset_interval == 0)
                            y += rowSpacing * prop_offset;
                    }

                    // where every map is read for this instance
                    vec2 centre = vec2(x, y) + vec2(0.5);

                    // scale starts out as the size of the tiles in uv space (0.0 - 1.0)
                    vec2 scale = baseScale;
                    if (size_connected)
                        scale *= texture(size, centre).r;
                    // random scale per tile
                    float randScale = randomFloatRange(i*27 + 3, 0.0, 1.0);
                    scale = mix(scale, vec2(randScale), prop_scaleRand);
                    if (scale.x <= 0.0 || scale.y <= 0.0)
                        continue;

                    // The copy of this instance nearest the pixel. A stamp no
                    // wider than a tile reaches the pixel through that copy
                    // or not at all; a larger one also through the copies
                    // around it.
                    float radius = 0.5 * length(scale);
                    vec2 d = uv - centre;
                    d -= floor(d + 0.5);
                    int copies = int(clamp(ceil(radius - 0.5), 0.0, 3.0));
                    if (copies == 0 && dot(d, d) > radius * radius)
                        continue;

                    if (mask_connected) {
                        if (texture(mask, centre).r < 0.001)
                            continue;
                    }

                    float rot = randomFloatRange(i*15 + 3, -180.0, 180.0) * prop_rotRand + prop_rot;
                    // every other instance turned: by checker, row or column
                    if ((prop_alternate == 1 && (row + col) % 2 == 1) ||
                        (prop_alternate == 2 && row % 2 == 1) ||
                        (prop_alternate == 3 && col % 2 == 1))
                        rot += prop_altRot;
                    if (vector_connected) {
                        vec2 dir = (texture(vector, centre).rg - 0.5) * 2.0;
                        rot += degrees(atan(dir.x, dir.y)) * prop_vector_influence;
                    }

                    // intensity
                    float intens = 1.0;
                    // multiply by texture if available
                    if (intensity_connected)
                        intens *= texture(intensity, centre).r;
                    // random intensity per tile
                    float randIntensity = randomFloatRange(i*21 + 8, 0.0, 1.0);
                    // lerp between random intensity and one by image ( or 1.0 )
                    intens = mix(intens, randIntensity, prop_intensityRand);

                    vec3 tint = vec3(1.0);
                    if (color_connected)
                        tint = texture(color, centre).rgb;

                    float cs = cos(radians(rot));
                    float sn = sin(radians(rot));

                    // The part of the stamp one pixel of the result covers,
                    // and how many points of it to average: one for each of
                    // the stamp's pixels it spans, up to 4 x 4. A stamp at
                    // its own size or larger is read at one point, as v2 did.
                    vec2 foot = vec2(0.0);
                    ivec2 taps = ivec2(1);
                    if (prop_smooth) {
                        foot = 1.0 / (scale * _textureSize);
                        taps = ivec2(clamp(ceil(1.0 / scale - 0.01), vec2(1.0), vec2(4.0)));
                    }
                    for (int oy = -copies; oy <= copies; oy++)
                        for (int ox = -copies; ox <= copies; ox++)
                        {
                            vec2 p = d + vec2(float(ox), float(oy));
                            if (dot(p, p) > radius * radius)
                                continue;

                            // into the stamp's own space: undo the rotation,
                            // then the scale
                            vec2 q = vec2(cs * p.x - sn * p.y, sn * p.x + cs * p.y) / scale + vec2(0.5);
                            vec2 margin = 0.5 * foot;
                            if (q.x < -margin.x || q.x > 1.0 + margin.x || q.y < -margin.y || q.y > 1.0 + margin.y)
                                continue;

                            vec3 stamp = vec3(0.0);
                            for (int ty = 0; ty < taps.y; ty++)
                                for (int tx = 0; tx < taps.x; tx++)
                                {
                                    vec2 at = q + ((vec2(float(tx), float(ty)) + 0.5) / vec2(taps) - 0.5) * foot;
                                    if (at.x >= 0.0 && at.x <= 1.0 && at.y >= 0.0 && at.y <= 1.0)
                                        stamp += texture(image, at).rgb;
                                }
                            stamp *= intens / float(taps.x * taps.y);
                            if (prop_blendType == 1) {
                                result.rgb += stamp * tint;
                            } else if (color_connected) {
                                float key = max(stamp.r, max(stamp.g, stamp.b));
                                if (key > best) {
                                    best = key;
                                    result.rgb = stamp * tint;
                                }
                            } else {
                                result.rgb = max(result.rgb, stamp);
                            }
                        }
                }

            return result;
        }
        )"""";

    this->setShaderSource(source);
}
