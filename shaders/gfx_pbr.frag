#version 450

layout(location = 0) in vec3 in_normal;
layout(location = 1) in vec2 in_mat;

layout(location = 0) out vec4 out_rgba;

const float kPi = 3.14159265;

float distribution_ggx(float ndoth, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float d = ndoth * ndoth * (a2 - 1.0) + 1.0;
    return a2 / max(kPi * d * d, 0.0001);
}

float geometry_schlick(float ndotv, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return ndotv / max(ndotv * (1.0 - k) + k, 0.0001);
}

vec3 eval_light(vec3 N, vec3 V, vec3 L, vec3 lcol, vec3 albedo, float metallic, float roughness) {
    vec3 H = normalize(V + L);
    float ndotl = max(dot(N, L), 0.0);
    float ndotv = max(dot(N, V), 0.001);
    float ndoth = max(dot(N, H), 0.0);
    float hdotv = max(dot(H, V), 0.0);

    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    vec3 F = F0 + (1.0 - F0) * pow(clamp(1.0 - hdotv, 0.0, 1.0), 5.0);
    float NDF = distribution_ggx(ndoth, roughness);
    float G = geometry_schlick(ndotv, roughness) * geometry_schlick(ndotl, roughness);

    vec3 spec = (NDF * G * F) / max(4.0 * ndotv * ndotl, 0.001);
    vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
    return (kD * albedo / kPi + spec) * lcol * ndotl;
}

void main() {
    vec3 N = normalize(in_normal);
    vec3 V = vec3(0.0, 0.0, 1.0);
    vec3 albedo = vec3(0.42, 0.72, 0.58);
    float metallic = clamp(in_mat.x, 0.0, 1.0);
    float roughness = clamp(in_mat.y, 0.15, 0.95);

    vec3 L0 = normalize(vec3(0.57735, 0.57735, 0.57735));
    vec3 L1 = normalize(vec3(-0.60, 0.30, 0.74162));

    vec3 lo = vec3(0.04) * albedo;
    lo += eval_light(N, V, L0, vec3(2.4, 2.35, 2.25), albedo, metallic, roughness);
    lo += eval_light(N, V, L1, vec3(0.95, 1.10, 1.35), albedo, metallic, roughness);

    vec3 mapped = lo / (lo + vec3(1.0));
    out_rgba = vec4(clamp(mapped, 0.0, 1.0), 1.0);
}
