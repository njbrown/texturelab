// ID picking (spec §C5.3): what's under a pixel, where, and which way it
// faces. Rendered into a 1 x 1 float target around the clicked pixel.
in vec3 v_Position;
in mat3 v_TBN;

uniform float u_ObjectId;
uniform int u_Mode; // 0: position, 1: normal

out vec4 g_finalColor;

void main()
{
    vec3 n = normalize(v_TBN[2]);
    if (!gl_FrontFacing)
        n = -n;
    g_finalColor = u_Mode == 0 ? vec4(v_Position, u_ObjectId) : vec4(n, u_ObjectId);
}
