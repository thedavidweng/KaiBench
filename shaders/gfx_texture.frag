#version 450

layout(set = 0, binding = 0) uniform sampler2D u_tex;

layout(push_constant) uniform PushConstants {
    uint u0;  // layer_index
    uint u1;  // total_layers
    float f0; // z_depth
    float f1; // texel_step (e.g. 1.0 / 256.0)
} pc;

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_rgba;

void main() {
    vec4 acc = vec4(0.0);
    float step_uv = pc.f1;
    for (int i = 0; i < 8; ++i) {
        float off = float(i) * step_uv * 0.5;
        acc += texture(u_tex, in_uv + vec2(off, off * 0.5));
    }
    float layer_scale = 0.85 + 0.15 * (float(pc.u0 + 1u) / float(max(pc.u1, 1u)));
    vec3 col = (acc.rgb * 0.125) * layer_scale;
    out_rgba = vec4(clamp(col, 0.0, 1.0), 1.0);
}
