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

// Vignette amount (0 off), and the sharpen amount done here (0 when the
// capture sharpens its final pixels instead).
uniform float u_vignette;
uniform float u_sharpen;

// The final colour at a pixel of this pass, before vignette and sharpen.
vec4 composite(vec2 uv, vec2 fragCoord)
{
    vec4 s = texture(u_scene, uv);
    // The scene is premultiplied (alpha blended over alpha 0): undo that
    // before tonemapping, so edges keep their colour.
    float a = clamp(s.a, 0.0, 1.0);
    vec3 color = a > 0.0 ? tonemapped(s.rgb / a) : vec3(0.0);

    if (u_background == 1)
        return vec4(mix(u_color, color, a), 1.0);
    if (u_background == 2) {
        vec3 bg = mix(u_gradientBottom, u_gradientTop, u_tile.y + uv.y * u_tile.w);
        return vec4(mix(bg, color, a), 1.0);
    }
    if (u_background == 3) {
        if (u_checker) {
            vec2 cell = floor(fragCoord / 8.0);
            float even = mod(cell.x + cell.y, 2.0);
            vec3 bg = mix(vec3(0.26), vec3(0.32), even);
            return vec4(mix(bg, color, a), 1.0);
        }
        return vec4(color, a);
    }
    return vec4(color, 1.0);
}

void main()
{
    vec4 c = composite(v_texCoord, gl_FragCoord.xy);
    if (u_sharpen > 0.0) {
        // An unsharp mask on the four neighbours (alpha untouched), the same
        // as Viewer3D's for captures.
        vec2 texel = 1.0 / vec2(textureSize(u_scene, 0));
        vec3 sum = composite(v_texCoord + vec2(texel.x, 0.0), gl_FragCoord.xy + vec2(1.0, 0.0)).rgb +
                   composite(v_texCoord - vec2(texel.x, 0.0), gl_FragCoord.xy - vec2(1.0, 0.0)).rgb +
                   composite(v_texCoord + vec2(0.0, texel.y), gl_FragCoord.xy + vec2(0.0, 1.0)).rgb +
                   composite(v_texCoord - vec2(0.0, texel.y), gl_FragCoord.xy - vec2(0.0, 1.0)).rgb;
        c.rgb = clamp(c.rgb + u_sharpen * (c.rgb - sum * 0.25), 0.0, 1.0);
    }
    if (u_vignette > 0.0) {
        // Distance from the centre of the whole image: 0 there, 1 in the corners.
        vec2 p = u_tile.xy + v_texCoord * u_tile.zw;
        float d = length((p - 0.5) * 2.0) * 0.70710678;
        c.rgb *= 1.0 - u_vignette * smoothstep(0.25, 1.0, d);
    }
    fragColor = c;
}
