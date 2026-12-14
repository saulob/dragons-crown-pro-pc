#version 450
// One quad list primitive (perimeter order) with the attributes the interpolation cases read.
layout(push_constant) uniform Push {
    int mode;
    int clip_mask;
} push;
layout(location = 0) out vec4 smooth_attr;
layout(location = 1) out vec4 flat_attr;
const vec2 corners[4] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));
const vec4 colors[4] = vec4[](vec4(1.0, 0.0, 0.0, 1.0), vec4(0.0, 1.0, 0.0, 1.0), vec4(0.0, 0.0, 1.0, 1.0),
                              vec4(1.0, 1.0, 1.0, 1.0));
const int kColors = 0, kTranslucent = 3, kPerspective = 4;
void main() {
    int corner = gl_VertexIndex & 3;
    vec2 p = corners[corner];
    float w = push.mode == kPerspective && p.x > 0.0 ? 3.0 : 1.0;
    gl_Position = vec4(p * w, 0.5 * w, w);
    if (gl_InstanceIndex != 0) {
        gl_Position.x += 8.0 * w;
    }
    vec2 uv = p * 0.5 + 0.5;
    smooth_attr = push.mode == kColors ? colors[corner] : vec4(uv, 0.0, push.mode == kTranslucent ? 0.5 : 1.0);
    flat_attr = colors[corner];
}
