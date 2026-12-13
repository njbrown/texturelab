// The shadow catcher (spec §C3): an invisible floor that only shows the
// shadows falling on it. It writes black with alpha = how much light the
// shadows take away, so blending darkens what's behind it, and on a
// transparent background the shadow becomes alpha.

#include <functions.glsl>
#include <brdf.glsl>
#include <punctual.glsl>
#include <shadows.glsl>

// v_Position comes from functions.glsl.

uniform samplerCube u_LambertianEnvSampler;
uniform mat3 u_EnvRotation;
uniform float u_EnvIntensity;
uniform float u_Opacity;

out vec4 g_finalColor;

float luminance(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

void main()
{
    vec3 n = vec3(0.0, 1.0, 0.0);
    // Light the floor gets with and without the shadows. The environment
    // counts as unshadowed light, so a bright sky softens shadows the way
    // it would on a real floor.
    float ambient = luminance(texture(u_LambertianEnvSampler, u_EnvRotation * n).rgb) * u_EnvIntensity;
    float lit = ambient;
    float total = ambient;
#ifdef USE_PUNCTUAL
    for (int i = 0; i < LIGHT_COUNT; ++i) {
        Light light = u_Lights[i];
        vec3 pointToLight = light.type != LightType_Directional ? light.position - v_Position
                                                                : -light.direction;
        vec3 l = normalize(pointToLight);
        float NdotL = clamp(dot(n, l), 0.0, 1.0);
        // Lambertian, as the PBR shader lights a white floor; the
        // irradiance map already includes the 1 / pi.
        float e = luminance(getLighIntensity(light, pointToLight)) * NdotL / M_PI;
        total += e;
        lit += e * getShadow(light.shadow, v_Position, n, l);
    }
#endif
    float coverage = total > 0.0 ? clamp(1.0 - lit / total, 0.0, 1.0) : 0.0;
    g_finalColor = vec4(0.0, 0.0, 0.0, coverage * u_Opacity);
}
