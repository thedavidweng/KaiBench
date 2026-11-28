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
    std::uint64_t required_bytes{0ULL};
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
    bool insufficient_memory{false};
    std::uint64_t required_bytes{0ULL};
    std::optional<std::uint64_t> available_bytes{};
};

enum class GpuGraphicsWorkloadKind {
    GeometryThroughput,
    FillRate,
    TextureSampling,
    TechnicalPbr,
    DrawSubmission,
};

struct GpuGraphicsParams {
    GpuGraphicsWorkloadKind kind{GpuGraphicsWorkloadKind::GeometryThroughput};
    std::string test_id{};
    std::uint32_t width{1280U};
    std::uint32_t height{720U};
    const std::uint32_t* vert_spirv_words{nullptr};
    std::size_t vert_spirv_word_count{0};
    const std::uint32_t* frag_spirv_words{nullptr};
    std::size_t frag_spirv_word_count{0};
    std::string vert_sha256{};
    std::string frag_sha256{};
    std::uint32_t frames_per_slice{4U};
    std::uint32_t batch_count{1U};
    std::uint64_t required_bytes{0ULL};
    std::uint64_t fence_timeout_ns{500'000'000ULL};
};

struct GpuGraphicsResult {
    bool ok{false};
    std::int32_t vk_result{0};
    bool device_lost{false};
    bool timed_out{false};
    bool unsupported{false};
    bool insufficient_memory{false};
    std::uint64_t required_bytes{0ULL};
    std::optional<std::uint64_t> available_bytes{};
    std::string timing_method{"wall_clock_fence"};
    std::string color_format{"R8G8B8A8_UNORM"};
    std::string depth_format{"D32_SFLOAT"};
    std::vector<std::uint64_t> frame_gpu_ns{};
    std::vector<std::uint64_t> frame_cpu_submit_ns{};
    std::uint64_t total_gpu_ns{0ULL};
    std::uint64_t total_cpu_submit_ns{0ULL};
    std::optional<VulkanErrorRecord> error{};
};

/// Shared capability/device-loss base for Vulkan compute and graphics backend seams.
class IGpuBackendBase {
public:
    virtual ~IGpuBackendBase() = default;

    [[nodiscard]] virtual const VulkanCapabilityReport& capabilities() const noexcept = 0;
    [[nodiscard]] virtual bool is_device_lost() const noexcept = 0;
};

/// Narrow seam owning Vulkan compute dispatch execution.
class IGpuComputeBackend : public virtual IGpuBackendBase {
public:
    ~IGpuComputeBackend() override = default;

    /// Executes one bounded GPU compute dispatch. Buffer allocation, upload, and readback
    /// occur outside the timed window; timing uses vk_timestamp or wall_clock_fence fallback.
    virtual GpuDispatchResult dispatch_compute(const GpuDispatchParams& params,
                                               const std::vector<std::uint8_t>& input_bytes,
                                               std::vector<std::uint8_t>& output_bytes,
                                               const std::atomic<bool>& cancel_flag) = 0;
};

/// Narrow seam owning offscreen fixed-resolution Vulkan graphics execution.
class IGpuGraphicsBackend : public virtual IGpuBackendBase {
public:
    ~IGpuGraphicsBackend() override = default;

    /// Executes one bounded offscreen graphics slice at params.width x params.height.
    /// Render target allocation, asset upload, and readback occur outside timed windows.
    virtual GpuGraphicsResult execute_graphics(const GpuGraphicsParams& params,
                                               std::vector<std::uint8_t>& out_rgba_bytes,
                                               const std::atomic<bool>& cancel_flag) = 0;
};

/// Unified Vulkan backend owning one VkInstance/VkDevice for both compute and offscreen graphics.
class IGpuBackend : public IGpuComputeBackend, public IGpuGraphicsBackend {
public:
    ~IGpuBackend() override = default;
};

/// Creates the platform default GPU backend (OunceVK on Switch 2; explicit unavailable on host).
[[nodiscard]] std::shared_ptr<IGpuBackend> create_default_gpu_backend(
    const VulkanCapabilityReport& caps);

/// Probes default Vulkan capabilities and creates a GPU backend for the process lifetime.
[[nodiscard]] std::shared_ptr<IGpuBackend> probe_and_create_default_gpu_backend(
    VulkanCapabilityReport& out_caps);

/// Checks VK_EXT_memory_budget device-local heap budget (when reported) against required_bytes.
/// Returns false and sets out_available_bytes when any reported device-local heap budget is insufficient.
[[nodiscard]] bool check_vulkan_device_memory_budget(const VulkanCapabilityReport& caps,
                                                     std::uint64_t required_bytes,
                                                     std::uint64_t& out_available_bytes) noexcept;

/// Returns true if vk_result is VK_ERROR_OUT_OF_HOST_MEMORY (-1) or VK_ERROR_OUT_OF_DEVICE_MEMORY (-2).
[[nodiscard]] bool is_vulkan_oom_result(std::int32_t vk_result) noexcept;

/// Merges GPU timing methods across frames or slices so any wall_clock_fence fallback taints the whole subtest.
[[nodiscard]] std::string merge_gpu_timing_methods(const std::string& current_method,
                                                   const std::string& next_method);

}  // namespace kaibench::gpu
