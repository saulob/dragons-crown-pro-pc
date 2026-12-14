#version 450
layout(push_constant) uniform Push {
    int mode;
    int clip_mask;
} push;
layout(location = 0) in vec4 smooth_attr;
layout(location = 1) flat in vec4 flat_attr;
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) out vec4 out_color;
const int kTexture = 2, kFlat = 5;
void main() {
    if (push.mode == kTexture) {
        out_color = texture(tex, smooth_attr.xy);
    } else if (push.mode == kFlat) {
        out_color = flat_attr;
    } else {
        out_color = smooth_attr;
    }
}
