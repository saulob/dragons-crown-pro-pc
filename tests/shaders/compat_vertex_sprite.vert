#version 450
// A textured sprite's layout: location 1 is a float pair here and an integer color in the overlay.
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in uvec4 color;
layout(location = 0) out vec4 smooth_attr;
layout(location = 1) out vec4 flat_attr;
void main() {
    gl_Position = vec4(position, 1.0);
    smooth_attr = vec4(color) / 255.0 * uv.x * uv.y;
    flat_attr = smooth_attr;
}
