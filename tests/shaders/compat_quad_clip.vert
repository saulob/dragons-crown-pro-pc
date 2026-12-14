#version 450
// The renderer's clip distance emulation layout: distances in location 0, parameters one location up.
layout(push_constant) uniform Push {
    int mode;
    int clip_mask;
} push;
layout(location = 0) out vec4 clip_distances;
layout(location = 1) out vec4 smooth_attr;
layout(location = 2) out vec4 flat_attr;
const vec2 corners[4] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));
const vec4 colors[4] = vec4[](vec4(1.0, 0.0, 0.0, 1.0), vec4(0.0, 1.0, 0.0, 1.0), vec4(0.0, 0.0, 1.0, 1.0),
                              vec4(1.0, 1.0, 1.0, 1.0));
void main() {
    int corner = gl_VertexIndex & 3;
    vec2 p = corners[corner];
    gl_Position = vec4(p, 0.5, 1.0);
    vec4 planes = vec4(p.x + 0.5, 0.5 - p.y, 0.5 - p.x, p.y + 0.5);
    bvec4 enabled = bvec4((push.clip_mask & 1) != 0, (push.clip_mask & 2) != 0, (push.clip_mask & 4) != 0,
                                (push.clip_mask & 8) != 0);
    clip_distances = mix(vec4(1.0), planes, enabled);
    smooth_attr = vec4(p * 0.5 + 0.5, 0.0, 1.0);
    flat_attr = colors[corner];
}
