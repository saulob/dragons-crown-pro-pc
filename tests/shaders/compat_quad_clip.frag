#version 450
layout(push_constant) uniform Push {
    int mode;
    int clip_mask;
} push;
layout(location = 0) in vec4 clip_distances;
layout(location = 1) in vec4 smooth_attr;
layout(location = 2) flat in vec4 flat_attr;
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) out vec4 out_color;
void main() {
    if (any(lessThan(clip_distances, vec4(0.0)))) {
        discard;
    }
    out_color = smooth_attr;
}
