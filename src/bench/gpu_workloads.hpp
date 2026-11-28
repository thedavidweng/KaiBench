#pragma once

#include "bench/cpu_workloads.hpp"
#include "gpu/vulkan_backend.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace kaibench::bench {

/// Builds the P0 offscreen Vulkan compute & buffer-bandwidth workload suite.
[[nodiscard]] std::vector<CpuWorkloadOps> build_p0_gpu_suite(
    RunProfile profile,
    std::shared_ptr<gpu::IGpuComputeBackend> backend);

/// Builds the P0 offscreen fixed-resolution Vulkan graphics benchmark suite
/// (1280x720 Quick, 1920x1080 Standard; geometry, fill-rate, texture, technical PBR, draw-call submission).
[[nodiscard]] std::vector<CpuWorkloadOps> build_p0_gpu_graphics_suite(
    RunProfile profile,
    std::shared_ptr<gpu::IGpuGraphicsBackend> backend);

/// Builds the combined P0 GPU suite (compute + offscreen graphics) sharing one IGpuBackend when null.
[[nodiscard]] std::vector<CpuWorkloadOps> build_p0_gpu_full_suite(
    RunProfile profile,
    std::shared_ptr<gpu::IGpuComputeBackend> compute_backend,
    std::shared_ptr<gpu::IGpuGraphicsBackend> graphics_backend);

/// Canonical comparability group key for a WorkloadResult per SPEC.md.
/// Isolates vk_timestamp vs wall_clock_fence, precision, backend, resolution, digest, and profile.
[[nodiscard]] std::string comparability_group_key(const WorkloadResult& result);

/// Returns true iff both results are completed/comparable and share identical comparability keys.
[[nodiscard]] bool are_workloads_comparable(const WorkloadResult& a, const WorkloadResult& b);

/// Reference FP32 FMA computation matching shaders/fma_fp32.comp (for validation & host testing).
[[nodiscard]] float reference_fma_fp32_element(float a,
                                               std::uint32_t iterations,
                                               float scale,
                                               float bias);

/// IEEE-754 binary16 <-> binary32 helpers + reference FP16 FMA matching shaders/fma_fp16.comp.
[[nodiscard]] std::uint16_t float32_to_fp16_bits(float v) noexcept;
[[nodiscard]] float fp16_bits_to_float32(std::uint16_t h) noexcept;
[[nodiscard]] float reference_fma_fp16_element(float a,
                                               std::uint32_t iterations,
                                               float scale,
                                               float bias);

/// Deterministic 256x256 RGBA8 calibration texture used by gpu.graphics.texture.
[[nodiscard]] std::vector<std::uint8_t> build_reference_calibration_texture_256();

/// Analytical reference RGBA pixel for offscreen graphics workloads (for validation & host testing).
void reference_graphics_pixel(gpu::GpuGraphicsWorkloadKind kind,
                              std::uint32_t width,
                              std::uint32_t height,
                              std::uint32_t batch_count,
                              std::uint32_t px,
                              std::uint32_t py,
                              std::uint8_t out_rgba[4]);

/// Renders a full analytical reference RGBA8 frame for host tests using FakeGpuGraphicsBackend.
void render_reference_graphics_frame(gpu::GpuGraphicsWorkloadKind kind,
                                     std::uint32_t width,
                                     std::uint32_t height,
                                     std::uint32_t batch_count,
                                     std::vector<std::uint8_t>& out_rgba);

}  // namespace kaibench::bench
