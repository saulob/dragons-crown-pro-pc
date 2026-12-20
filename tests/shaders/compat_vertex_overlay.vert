#version 450
// The menu overlay of Issue #84: a position and an 8-bit color read as integers.
layout(location = 0) in vec2 position;
layout(location = 1) in uvec4 color;
layout(location = 0) out vec4 smooth_attr;
layout(location = 1) out vec4 flat_attr;
void main() {
    gl_Position = vec4(position, 0.5, 1.0);
    smooth_attr = vec4(color) / 255.0;
    flat_attr = smooth_attr;
}
