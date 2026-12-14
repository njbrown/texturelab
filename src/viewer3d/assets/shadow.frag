// Shadow map pass: depth only. A point light's cube map stores the linear
// distance to the light over its far plane instead, the same in every face,
// so a lookup needs only the direction.
#ifdef POINT_SHADOW
in vec3 v_Position;
uniform vec4 u_ShadowLight; // xyz: light position, w: far
void main()
{
    gl_FragDepth = clamp(length(v_Position - u_ShadowLight.xyz) / u_ShadowLight.w, 0.0, 1.0);
}
#else
void main() {}
#endif
