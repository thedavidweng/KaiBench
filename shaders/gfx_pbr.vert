#version 450

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_norm;
layout(location = 2) in vec2 in_uv;

layout(push_constant) uniform PushConstants {
    uint u0;  // instance_count (4 or 8)
    uint u1;  // frame_index
    float f0; // grid_cols (2.0 or 4.0)
    float f1; // grid_rows (2.0)
} pc;

layout(location = 0) out vec3 out_normal;
layout(location = 1) out vec2 out_mat;

void main() {
    uint cols = max(uint(pc.f0 + 0.5), 1u);
    uint rows = max(uint(pc.f1 + 0.5), 1u);
    uint col = gl_InstanceIndex % cols;
    uint row = gl_InstanceIndex / cols;

    float cell_w = 1.64 / float(cols);
    float cell_h = 1.64 / float(rows);
    float cx = -0.82 + (float(col) + 0.5) * cell_w;
    float cy = -0.82 + (float(row) + 0.5) * cell_h;
    float radius = min(cell_w, cell_h) * 0.38;

    vec2 p_xy = vec2(cx, cy) + in_pos.xy * radius;
    float z = clamp(0.5 - in_pos.z * 0.25, 0.05, 0.95);

    gl_Position = vec4(p_xy, z, 1.0);
    out_normal = normalize(in_norm);
    float metallic = float(col) / float(max(cols - 1u, 1u));
    float roughness = clamp(0.18 + 0.65 * (float(row) / float(max(rows - 1u, 1u))), 0.15, 0.90);
    out_mat = vec2(metallic, roughness);
}
