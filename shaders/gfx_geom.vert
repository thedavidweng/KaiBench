#version 450

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_norm;
layout(location = 2) in vec2 in_uv;

layout(push_constant) uniform PushConstants {
    uint u0;  // instance_count
    uint u1;  // frame_index
    float f0; // scale (0.85)
    float f1; // z_span (0.70)
} pc;

layout(location = 0) out vec3 out_color;

void main() {
    float denom = float(max(pc.u0, 2u) - 1u);
    float layer_t = float(gl_InstanceIndex) / denom;
    float wave = 0.04 * sin(in_pos.x * 6.2831853 + float(gl_InstanceIndex) * 0.37);
    float z = clamp(0.15 + pc.f1 * layer_t + wave, 0.05, 0.95);

    gl_Position = vec4(in_pos.x * pc.f0, in_pos.y * pc.f0, z, 1.0);
    out_color = vec3(
        0.20 + 0.60 * in_uv.x,
        0.20 + 0.60 * in_uv.y,
        0.25 + 0.55 * (1.0 - layer_t)
    );
}
