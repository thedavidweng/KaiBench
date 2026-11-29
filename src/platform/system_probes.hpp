#pragma once

#include "gpu/vulkan_probe.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kaibench::platform {

enum class ProbeStatus {
    Ok,
    Unavailable,
    Unsupported,
    Failed,
};

template <typename T>
struct ProbeValue {
    ProbeStatus status{ProbeStatus::Unavailable};
    std::uint32_t raw_result{0};
    std::string source{};
    std::string error_reason{};
    std::optional<T> value{};

    [[nodiscard]] bool ok() const noexcept {
        return status == ProbeStatus::Ok && value.has_value();
    }

    static ProbeValue<T> ok(T val, std::string src) {
        ProbeValue<T> p;
        p.status = ProbeStatus::Ok;
        p.raw_result = 0;
        p.source = std::move(src);
        p.value = std::move(val);
        return p;
    }

    static ProbeValue<T> failed(ProbeStatus st,
                                std::uint32_t rc,
                                std::string src,
                                std::string reason) {
        ProbeValue<T> p;
        p.status = (st == ProbeStatus::Ok) ? ProbeStatus::Failed : st;
        p.raw_result = rc;
        p.source = std::move(src);
        p.error_reason = std::move(reason);
        p.value = std::nullopt;
        return p;
    }
};

enum class LaunchContextKind {
    Unknown,
    Ns2Native,
    Ns1Compat,
};

enum class OperationMode {
    Unknown,
    Handheld,
    Docked,
};

enum class PerformanceMode {
    Unknown,
    Normal,
    Boost,
};

struct KaihenHenInfo {
    std::uint64_t hen_process_id{0};
    std::uint32_t protocol_version{0};
    std::uint32_t initialization_result{0};
    std::optional<std::string> build_identity{};
    bool protocol_identifies_build{false};
};

struct RuntimePolicyObservation {
    std::optional<bool> is_application{};
    std::optional<std::uint64_t> allowed_core_mask{};
    std::uint32_t permitted_core_count{0};
    std::optional<std::uint64_t> process_memory_limit_bytes{};
    std::optional<std::uint64_t> process_memory_used_bytes{};
    std::optional<std::uint64_t> process_memory_remaining_bytes{};
    std::optional<std::uint64_t> heap_override_bytes{};
    bool vulkan_available{false};
    std::int32_t vk_init_result{0};
    std::string summary{};
};

struct LaunchContext {
    LaunchContextKind kind{LaunchContextKind::Unknown};
    std::string program_id_classification{"unavailable"};
    bool hardware_limits_inferred_from_program_id{false};
    RuntimePolicyObservation runtime_policy{};
    std::vector<std::string> evidence{};
};

enum class DisplayScalingMode {
    Unknown,
    Native720p,
    Native1080p,
    Upscaled720pTo1080p,
    Custom,
};

struct DisplayScalingInfo {
    std::uint32_t display_width_px{0};
    std::uint32_t display_height_px{0};
    std::uint32_t framebuffer_width_px{0};
    std::uint32_t framebuffer_height_px{0};
    bool display_resolution_available{false};
    DisplayScalingMode mode{DisplayScalingMode::Unknown};
    std::string source{};
};

struct SystemProbeSnapshot {
    // Process & launch context
    ProbeValue<std::uint64_t> program_id{};
    ProbeValue<bool> is_application{};
    std::uint32_t hos_version_raw{0};
    bool hos_is_kaihen{false};
    bool hos_is_atmosphere{false};
    bool env_is_nso{false};
    std::string loader_info{};
    ProbeValue<std::string> firmware_version{};
    ProbeValue<KaihenHenInfo> kaihen_status{};
    std::optional<LaunchContextKind> loader_context_hint{};

    // Process memory budget vs usage & NRO heap vs allocator
    ProbeValue<std::uint64_t> total_memory_bytes{};
    ProbeValue<std::uint64_t> used_memory_bytes{};
    ProbeValue<std::uint64_t> remaining_memory_bytes{};
    ProbeValue<std::uint64_t> total_non_system_memory_bytes{};
    ProbeValue<std::uint64_t> used_non_system_memory_bytes{};
    ProbeValue<std::uint64_t> address_space_size_bytes{};
    ProbeValue<std::uint64_t> heap_region_size_bytes{};
    ProbeValue<std::uint64_t> heap_override_size_bytes{};
    ProbeValue<std::uint64_t> allocator_total_bytes{};
    ProbeValue<std::uint64_t> allocator_used_bytes{};
    ProbeValue<std::uint64_t> allocator_free_bytes{};
    ProbeValue<std::uint64_t> allocator_largest_free_block_bytes{};
    ProbeValue<std::uint64_t> resource_limit_memory_bytes{};

    // CPU core mask & observed processor
    ProbeValue<std::uint64_t> allowed_core_mask{};
    ProbeValue<std::int32_t> thread_preferred_core{};
    ProbeValue<std::uint64_t> thread_affinity_mask{};
    ProbeValue<std::uint32_t> observed_processor_id{};
    ProbeValue<std::uint64_t> tick_freq_hz{};

    // Mode, clocks & thermal
    ProbeValue<OperationMode> operation_mode{};
    ProbeValue<PerformanceMode> performance_mode{};
    ProbeValue<std::uint32_t> performance_config{};
    ProbeValue<std::uint32_t> cpu_clock_hz{};
    ProbeValue<std::uint32_t> gpu_clock_hz{};
    ProbeValue<std::uint32_t> emc_clock_hz{};
    ProbeValue<std::int32_t> soc_temp_mc{};
    ProbeValue<std::int32_t> pcb_temp_mc{};

    // Non-destructive SD card capacity via statvfs
    ProbeValue<std::uint64_t> sd_total_bytes{};
    ProbeValue<std::uint64_t> sd_free_bytes{};

    // Vulkan capability summary (OunceVK)
    bool vulkan_available{false};
    std::int32_t vk_init_result{0};
    std::uint32_t vk_device_count{0};
    std::uint32_t vk_api_version{0};
    std::uint32_t vk_driver_version{0};
    std::string vk_device_name{};
    std::optional<gpu::VulkanCapabilityReport> gpu_capabilities{};

    DisplayScalingInfo display_scaling{};
    LaunchContext launch_context{};
};

/// Classifies raw Program ID range only; never infers hardware limits from Program ID.
[[nodiscard]] const char* classify_program_id_range(std::uint64_t program_id) noexcept;

/// Summarizes observed kernel/runtime resource policy independently of Program ID heuristics.
[[nodiscard]] RuntimePolicyObservation observe_runtime_policy(const SystemProbeSnapshot& snap);

/// Multi-signal launch-context classifier per SPEC.md Launch-Context Classification Rule.
[[nodiscard]] LaunchContext classify_launch_context(const SystemProbeSnapshot& snap);

/// Formats a non-ok probe with explicit status and raw 0xXXXXXXXX Result code.
[[nodiscard]] std::string format_unavailable_status(ProbeStatus status,
                                                    std::uint32_t raw_result,
                                                    const std::string& reason = {});

template <typename T>
[[nodiscard]] std::string format_probe_result(const ProbeValue<T>& probe) {
    if (probe.ok()) {
        return "Ok";
    }
    return format_unavailable_status(probe.status, probe.raw_result, probe.error_reason);
}

[[nodiscard]] const char* launch_context_label(LaunchContextKind kind) noexcept;
[[nodiscard]] const char* launch_context_short_id(LaunchContextKind kind) noexcept;
[[nodiscard]] const char* operation_mode_label(OperationMode mode) noexcept;
[[nodiscard]] const char* performance_mode_label(PerformanceMode mode) noexcept;

[[nodiscard]] std::string format_hex64(std::uint64_t value);
[[nodiscard]] std::string format_hex32(std::uint32_t value);
[[nodiscard]] std::string format_double_2(double value);
[[nodiscard]] std::string format_bytes_mib(std::uint64_t bytes);
[[nodiscard]] std::string format_hz_mhz(std::uint64_t hz);
[[nodiscard]] std::string format_temp_mc(std::int32_t millicelsius);
[[nodiscard]] std::string format_hos_version(std::uint32_t hos_version_raw);
[[nodiscard]] unsigned popcount64(std::uint64_t mask) noexcept;

/// Collects live read-only platform probes on Switch 2 (or returns unavailable defaults on host).
[[nodiscard]] SystemProbeSnapshot collect_system_probes(bool vulkan_available,
                                                        std::int32_t vk_init_result,
                                                        std::uint32_t vk_device_count,
                                                        std::uint32_t vk_api_version,
                                                        std::uint32_t vk_driver_version,
                                                        std::string vk_device_name);

}  // namespace kaibench::platform
