// The one tonemapper for everything (spec §C4 step 4): reads the resolved
// HDR image and writes display colour with straight alpha.

#include <tonemapping.glsl>

in vec2 v_texCoord;
out vec4 fragColor;

uniform sampler2D u_scene;
// 0 environment (opaque already), 1 colour, 2 gradient, 3 transparent
uniform int u_background;
uniform vec3 u_color;
uniform vec3 u_gradientTop;
uniform vec3 u_gradientBottom;
// Transparent, on screen: show a checkerboard behind instead of alpha.
uniform bool u_checker;
// The part of the whole image this pass draws (a render tile): offset in
// xy, size in zw, in 0..1.
uniform vec4 u_tile;

vec3 tonemapped(vec3 c)
{
#ifdef TONEMAP_NONE
    return linearTosRGB(clamp(c * u_Exposure, 0.0, 1.0));
#else
    return clamp(toneMap(c), 0.0, 1.0);
#endif
}

void main()
{
    vec4 s = texture(u_scene, v_texCoord);
    // The scene is premultiplied (alpha blended over alpha 0): undo that
    // before tonemapping, so edges keep their colour.
    float a = clamp(s.a, 0.0, 1.0);
    vec3 color = a > 0.0 ? tonemapped(s.rgb / a) : vec3(0.0);

    if (u_background == 1) {
        fragColor = vec4(mix(u_color, color, a), 1.0);
    }
    else if (u_background == 2) {
        vec3 bg = mix(u_gradientBottom, u_gradientTop, u_tile.y + v_texCoord.y * u_tile.w);
        fragColor = vec4(mix(bg, color, a), 1.0);
    }
    else if (u_background == 3) {
        if (u_checker) {
            vec2 cell = floor(gl_FragCoord.xy / 8.0);
            float even = mod(cell.x + cell.y, 2.0);
            vec3 bg = mix(vec3(0.26), vec3(0.32), even);
            fragColor = vec4(mix(bg, color, a), 1.0);
        }
        else {
            fragColor = vec4(color, a);
        }
    }
    else {
        fragColor = vec4(color, 1.0);
    }
}
