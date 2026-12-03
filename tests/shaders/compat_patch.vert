#version 450
// Corners of a quad list (perimeter order) or a rect list (right angle at vertex 1) covering the render area.
layout(push_constant) uniform Push {
    int rect;
} push;
layout(location = 0) out vec4 out_color;
const vec2 quad[4] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));
const vec2 rect[3] = vec2[](vec2(1.0, -1.0), vec2(-1.0, -1.0), vec2(-1.0, 1.0));
const vec4 colors[4] = vec4[](vec4(1.0, 0.0, 0.0, 1.0), vec4(0.0, 1.0, 0.0, 1.0), vec4(0.0, 0.0, 1.0, 1.0),
                              vec4(1.0, 1.0, 1.0, 1.0));
void main() {
    gl_Position = vec4(push.rect != 0 ? rect[gl_VertexIndex] : quad[gl_VertexIndex], 0.5, 1.0);
    out_color = colors[gl_VertexIndex];
}
