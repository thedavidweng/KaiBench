#version 450

layout(location = 0) in vec3 in_color;
layout(location = 0) out vec4 out_rgba;

void main() {
    out_rgba = vec4(clamp(in_color, 0.0, 1.0), 1.0);
}
