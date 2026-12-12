// The environment behind the model, in linear HDR, before tonemapping.
// Drawn as a fullscreen triangle: each pixel looks up the view ray.

in vec2 v_texCoord;
out vec4 fragColor;

uniform samplerCube u_environmentMap;
uniform float u_lod;
uniform float u_intensity;
// inverse(projection * view rotation): clip space to a world direction
uniform mat4 u_invViewProj;
// same yaw as the image based lighting (u_EnvRotation)
uniform mat3 u_envRotation;

void main()
{
    vec2 ndc = v_texCoord * 2.0 - 1.0;
    vec4 p = u_invViewProj * vec4(ndc, 1.0, 1.0);
    vec3 dir = normalize(p.xyz / p.w);
    vec3 color = textureLod(u_environmentMap, u_envRotation * dir, u_lod).rgb;
    fragColor = vec4(color * u_intensity, 1.0);
}
