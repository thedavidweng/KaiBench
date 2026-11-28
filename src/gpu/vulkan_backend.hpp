#pragma once

#include "gpu/vulkan_probe.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kaibench::gpu {

enum class GpuKernelKind {
    Fp32Fma,
    Fp16Fma,
    BufferBandwidth,
};

struct GpuDispatchParams {
    GpuKernelKind kernel{GpuKernelKind::Fp32Fma};
    std::string test_id{};
    const std::uint32_t* spirv_words{nullptr};
    std::size_t spirv_word_count{0};
    std::string spirv_sha256{};
    std::uint32_t workgroup_size_x{64U};
    std::uint32_t element_count{0U};
    std::uint32_t iterations{0U};
    float scale{0.0f};
    float bias{0.0f};
    std::uint32_t passes{1U};
    std::uint64_t fence_timeout_ns{500'000'000ULL};
};

struct GpuDispatchResult {
    bool ok{false};
    std::int32_t vk_result{0};
    bool device_lost{false};
    bool timed_out{false};
    bool unsupported{false};
    std::string timing_method{"wall_clock_fence"};
    std::uint64_t duration_ns{0};
    std::optional<VulkanErrorRecord> error{};
};

/// Narrow seam owning Vulkan compute device, pipelines, buffers, fences, and timestamp queries.
class IGpuComputeBackend {
public:
    virtual ~IGpuComputeBackend() = default;

    [[nodiscard]] virtual const VulkanCapabilityReport& capabilities() const noexcept = 0;
    [[nodiscard]] virtual bool is_device_lost() const noexcept = 0;

    /// Executes one bounded GPU compute dispatch. Buffer allocation, upload, and readback
    /// occur outside the timed window; timing uses vk_timestamp or wall_clock_fence fallback.
    virtual GpuDispatchResult dispatch_compute(const GpuDispatchParams& params,
                                               const std::vector<std::uint8_t>& input_bytes,
                                               std::vector<std::uint8_t>& output_bytes,
                                               const std::atomic<bool>& cancel_flag) = 0;
};

/// Creates the platform default GPU compute backend (OunceVK on Switch 2; explicit unavailable on host).
[[nodiscard]] std::shared_ptr<IGpuComputeBackend> create_default_gpu_backend(
    const VulkanCapabilityReport& caps);

/// Probes default Vulkan capabilities and creates a GPU compute backend for the process lifetime.
[[nodiscard]] std::shared_ptr<IGpuComputeBackend> probe_and_create_default_gpu_backend(
    VulkanCapabilityReport& out_caps);

}  // namespace kaibench::gpu
