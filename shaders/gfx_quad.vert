#version 450

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_norm;
layout(location = 2) in vec2 in_uv;

layout(push_constant) uniform PushConstants {
    uint u0;  // layer_index
    uint u1;  // total_layers
    float f0; // z_depth
    float f1; // auxiliary param
} pc;

layout(location = 0) out vec2 out_uv;

void main() {
    gl_Position = vec4(in_pos.xy, clamp(pc.f0, 0.0, 1.0), 1.0);
    out_uv = in_uv;
}
