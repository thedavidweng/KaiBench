#pragma once

#include "bench/cpu_workloads.hpp"
#include "gpu/vulkan_backend.hpp"

#include <memory>
#include <string>
#include <vector>

namespace kaibench::bench {

/// Builds the P0 offscreen Vulkan compute & buffer-bandwidth workload suite.
[[nodiscard]] std::vector<CpuWorkloadOps> build_p0_gpu_suite(
    RunProfile profile,
    std::shared_ptr<gpu::IGpuComputeBackend> backend);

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

}  // namespace kaibench::bench
