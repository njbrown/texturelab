// Shadow maps (spec §C4): one depth map per shadow-casting light, sampled
// with hardware comparison and filtered with a fixed Poisson kernel (fixed,
// so captures are deterministic). SHADOW_COUNT is 1..4.

#ifdef SHADOW_COUNT

// Slot k is a point light's cube map when SHADOW_CUBEk is defined.
#ifdef SHADOW_CUBE0
uniform samplerCubeShadow u_ShadowMap0;
#else
uniform sampler2DShadow u_ShadowMap0;
#endif
#if SHADOW_COUNT > 1
#ifdef SHADOW_CUBE1
uniform samplerCubeShadow u_ShadowMap1;
#else
uniform sampler2DShadow u_ShadowMap1;
#endif
#endif
#if SHADOW_COUNT > 2
#ifdef SHADOW_CUBE2
uniform samplerCubeShadow u_ShadowMap2;
#else
uniform sampler2DShadow u_ShadowMap2;
#endif
#endif
#if SHADOW_COUNT > 3
#ifdef SHADOW_CUBE3
uniform samplerCubeShadow u_ShadowMap3;
#else
uniform sampler2DShadow u_ShadowMap3;
#endif
#endif

// World -> shadow map texture space (0..1, depth included). Unused by cubes.
uniform mat4 u_ShadowMatrix[SHADOW_COUNT];
// x: filter radius in texels, y: 1 / resolution, z: depth bias,
// w: world size of a texel at the receiver (cubes: per unit of distance).
uniform vec4 u_ShadowParams[SHADOW_COUNT];
// 1 for a perspective (spot) map: its texel grows with distance.
uniform float u_ShadowPerspective[SHADOW_COUNT];
// Cubes: the light's position and the far plane the distances are over.
uniform vec4 u_ShadowLight[SHADOW_COUNT];

const vec2 c_Poisson[16] = vec2[](
    vec2(-0.94201624, -0.39906216), vec2(0.94558609, -0.76890725),
    vec2(-0.09418410, -0.92938870), vec2(0.34495938, 0.29387760),
    vec2(-0.91588581, 0.45771432), vec2(-0.81544232, -0.87912464),
    vec2(-0.38277543, 0.27676845), vec2(0.97484398, 0.75648379),
    vec2(0.44323325, -0.97511554), vec2(0.53742981, -0.47373420),
    vec2(-0.26496911, -0.41893023), vec2(0.79197514, 0.19090188),
    vec2(-0.24188840, 0.99706507), vec2(-0.81409955, 0.91437590),
    vec2(0.19984126, 0.78641367), vec2(0.14383161, -0.14100790));

bool isCubeShadow(int index)
{
#ifdef SHADOW_CUBE0
    if (index == 0)
        return true;
#endif
#ifdef SHADOW_CUBE1
    if (index == 1)
        return true;
#endif
#ifdef SHADOW_CUBE2
    if (index == 2)
        return true;
#endif
#ifdef SHADOW_CUBE3
    if (index == 3)
        return true;
#endif
    return false;
}

float sampleShadowMap(int index, vec3 coord)
{
#ifndef SHADOW_CUBE0
    if (index == 0)
        return texture(u_ShadowMap0, coord);
#endif
#if SHADOW_COUNT > 1 && !defined(SHADOW_CUBE1)
    if (index == 1)
        return texture(u_ShadowMap1, coord);
#endif
#if SHADOW_COUNT > 2 && !defined(SHADOW_CUBE2)
    if (index == 2)
        return texture(u_ShadowMap2, coord);
#endif
#if SHADOW_COUNT > 3 && !defined(SHADOW_CUBE3)
    if (index == 3)
        return texture(u_ShadowMap3, coord);
#endif
    return 1.0;
}

// dir: from the light; ref: distance over far, to compare with.
float sampleShadowCube(int index, vec3 dir, float ref)
{
#ifdef SHADOW_CUBE0
    if (index == 0)
        return texture(u_ShadowMap0, vec4(dir, ref));
#endif
#if SHADOW_COUNT > 1 && defined(SHADOW_CUBE1)
    if (index == 1)
        return texture(u_ShadowMap1, vec4(dir, ref));
#endif
#if SHADOW_COUNT > 2 && defined(SHADOW_CUBE2)
    if (index == 2)
        return texture(u_ShadowMap2, vec4(dir, ref));
#endif
#if SHADOW_COUNT > 3 && defined(SHADOW_CUBE3)
    if (index == 3)
        return texture(u_ShadowMap3, vec4(dir, ref));
#endif
    return 1.0;
}

// A point light: every direction around it, from its cube map.
float getCubeShadow(int index, vec3 worldPos, vec3 n, vec3 l)
{
    vec4 params = u_ShadowParams[index];
    vec4 light = u_ShadowLight[index];
    float NdotL = clamp(dot(n, l), 0.0, 1.0);

    // Normal offset, by about a texel at this distance.
    float dist = length(worldPos - light.xyz);
    vec3 offsetPos = worldPos + n * params.w * dist * (1.0 - NdotL + 0.5);
    vec3 dir = offsetPos - light.xyz;
    float len = length(dir);
    if (len >= light.w)
        return 1.0;

    float slope = sqrt(max(1.0 - NdotL * NdotL, 0.0)) / max(NdotL, 0.05);
    float ref = len / light.w - params.z * (1.0 + min(slope, 8.0));

    // The kernel on a disc across the direction, a texel being 2/size of
    // the distance at a 90 degree face.
    float radius = max(params.x, 0.0) * params.y * 2.0 * len;
    if (radius <= 0.0)
        return sampleShadowCube(index, dir, ref);
    vec3 axis = abs(dir.y) < 0.99 * len ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 t = normalize(cross(axis, dir));
    vec3 b = normalize(cross(dir, t));
    float sum = 0.0;
    for (int k = 0; k < 16; ++k)
        sum += sampleShadowCube(index, dir + (t * c_Poisson[k].x + b * c_Poisson[k].y) * radius, ref);
    return sum / 16.0;
}

// How much of the light reaches worldPos: 1 lit, 0 in shadow.
float getShadow(int index, vec3 worldPos, vec3 n, vec3 l)
{
    if (index < 0)
        return 1.0;
    if (isCubeShadow(index))
        return getCubeShadow(index, worldPos, n, l);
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
