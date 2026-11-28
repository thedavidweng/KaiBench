#version 450

layout(push_constant) uniform PushConstants {
    uint u0;  // draw_index
    uint u1;  // total_draws
    float f0; // grid_cols
    float f1; // grid_rows
} pc;

layout(location = 0) out vec3 out_color;

void main() {
    const vec2 kQuad[6] = vec2[6](
        vec2(0.0, 0.0),
        vec2(1.0, 0.0),
        vec2(1.0, 1.0),
        vec2(0.0, 0.0),
        vec2(1.0, 1.0),
        vec2(0.0, 1.0)
    );

    uint cols = max(uint(pc.f0 + 0.5), 1u);
    uint rows = max(uint(pc.f1 + 0.5), 1u);
    uint cell = pc.u0 % (cols * rows);
    uint col = cell % cols;
    uint row = cell / cols;

    float cell_w = 1.80 / float(cols);
    float cell_h = 1.80 / float(rows);
    vec2 corner = kQuad[gl_VertexIndex % 6u];
    float x = -0.90 + (float(col) + corner.x * 0.92) * cell_w;
    float y = -0.90 + (float(row) + corner.y * 0.92) * cell_h;

    gl_Position = vec4(x, y, 0.5, 1.0);
    float t = float(pc.u0 + 1u) / float(max(pc.u1, 1u));
    out_color = vec3(
        0.20 + 0.65 * (float(col) / float(max(cols - 1u, 1u))),
        0.20 + 0.65 * (float(row) / float(max(rows - 1u, 1u))),
        0.25 + 0.55 * t
    );
}
