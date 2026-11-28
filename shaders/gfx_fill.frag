#version 450

layout(push_constant) uniform PushConstants {
    uint u0;  // layer_index
    uint u1;  // total_layers
    float f0; // z_depth
    float f1; // auxiliary param
} pc;

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_rgba;

void main() {
    float t = float(pc.u0 + 1u) / float(max(pc.u1, 1u));
    vec2 g = fract(in_uv * vec2(8.0, 4.0));
    float r = clamp(0.15 + 0.65 * in_uv.x + 0.10 * t, 0.0, 1.0);
    float g_ch = clamp(0.15 + 0.65 * in_uv.y + 0.10 * g.x, 0.0, 1.0);
    float b = clamp(0.20 + 0.55 * t + 0.10 * g.y, 0.0, 1.0);
    out_rgba = vec4(r, g_ch, b, 1.0);
}
