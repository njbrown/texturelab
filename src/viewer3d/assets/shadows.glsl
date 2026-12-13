// Shadow maps (spec §C4): one depth map per shadow-casting light, sampled
// with hardware comparison and filtered with a fixed Poisson kernel (fixed,
// so captures are deterministic). SHADOW_COUNT is 1..4.

#ifdef SHADOW_COUNT

uniform sampler2DShadow u_ShadowMap0;
#if SHADOW_COUNT > 1
uniform sampler2DShadow u_ShadowMap1;
#endif
#if SHADOW_COUNT > 2
uniform sampler2DShadow u_ShadowMap2;
#endif
#if SHADOW_COUNT > 3
uniform sampler2DShadow u_ShadowMap3;
#endif

// World -> shadow map texture space (0..1, depth included).
uniform mat4 u_ShadowMatrix[SHADOW_COUNT];
// x: filter radius in texels, y: 1 / resolution, z: depth bias,
// w: world size of a texel at the receiver, for the normal offset.
uniform vec4 u_ShadowParams[SHADOW_COUNT];
// 1 for a perspective (spot) map: its texel grows with distance.
uniform float u_ShadowPerspective[SHADOW_COUNT];

const vec2 c_Poisson[16] = vec2[](
    vec2(-0.94201624, -0.39906216), vec2(0.94558609, -0.76890725),
    vec2(-0.09418410, -0.92938870), vec2(0.34495938, 0.29387760),
    vec2(-0.91588581, 0.45771432), vec2(-0.81544232, -0.87912464),
    vec2(-0.38277543, 0.27676845), vec2(0.97484398, 0.75648379),
    vec2(0.44323325, -0.97511554), vec2(0.53742981, -0.47373420),
    vec2(-0.26496911, -0.41893023), vec2(0.79197514, 0.19090188),
    vec2(-0.24188840, 0.99706507), vec2(-0.81409955, 0.91437590),
    vec2(0.19984126, 0.78641367), vec2(0.14383161, -0.14100790));

float sampleShadowMap(int index, vec3 coord)
{
    if (index == 0)
        return texture(u_ShadowMap0, coord);
#if SHADOW_COUNT > 1
    if (index == 1)
        return texture(u_ShadowMap1, coord);
#endif
#if SHADOW_COUNT > 2
    if (index == 2)
        return texture(u_ShadowMap2, coord);
#endif
#if SHADOW_COUNT > 3
    if (index == 3)
        return texture(u_ShadowMap3, coord);
#endif
    return 1.0;
}

// How much of the light reaches worldPos: 1 lit, 0 in shadow.
float getShadow(int index, vec3 worldPos, vec3 n, vec3 l)
{
    if (index < 0)
        return 1.0;
    vec4 params = u_ShadowParams[index];
    float NdotL = clamp(dot(n, l), 0.0, 1.0);

    // Normal offset: move the lookup off the surface by about a texel,
    // more at grazing angles, which is where acne shows.
    vec4 probe = u_ShadowMatrix[index] * vec4(worldPos, 1.0);
    float texelWorld = params.w * mix(1.0, probe.w, u_ShadowPerspective[index]);
    vec3 offsetPos = worldPos + n * texelWorld * (1.0 - NdotL + 0.5);

    vec4 p = u_ShadowMatrix[index] * vec4(offsetPos, 1.0);
    p.xyz /= p.w;
    if (p.z >= 1.0 || p.x <= 0.0 || p.x >= 1.0 || p.y <= 0.0 || p.y >= 1.0)
        return 1.0;

    float slope = sqrt(max(1.0 - NdotL * NdotL, 0.0)) / max(NdotL, 0.05);
    float depth = p.z - params.z * (1.0 + min(slope, 8.0));

    float radius = max(params.x, 0.0) * params.y;
    if (radius <= 0.0)
        return sampleShadowMap(index, vec3(p.xy, depth));
    float sum = 0.0;
    for (int k = 0; k < 16; ++k)
        sum += sampleShadowMap(index, vec3(p.xy + c_Poisson[k] * radius, depth));
    return sum / 16.0;
}

#else

float getShadow(int index, vec3 worldPos, vec3 n, vec3 l) { return 1.0; }

#endif
