#version 450
/* The triangle's corners, in NDC, all carrying the same green: the varying
 * path (VS -> FS) is exercised, and every covered pixel comes out the same. */
layout(location = 0) out vec3 v_color;

const vec2 positions[3] = vec2[3](
    vec2(-0.7, -0.7),
    vec2( 0.7, -0.7),
    vec2( 0.0,  0.7));

void main() {
    gl_Position = vec4(positions[gl_VertexIndex], 0.0, 1.0);
    v_color = vec3(0.2, 0.6, 0.3);
}
