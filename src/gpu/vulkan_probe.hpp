#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kaibench::gpu {

enum class VulkanDeviceType {
    Other,
    IntegratedGpu,
    DiscreteGpu,
    VirtualGpu,
    Cpu,
    Unknown,
};

struct VulkanMemoryHeapInfo {
    std::uint32_t heap_index{0};
    std::uint32_t flags{0};
    bool is_device_local{false};
    std::uint64_t capacity_bytes{0};
    std::optional<std::uint64_t> budget_bytes{};
    std::optional<std::uint64_t> usage_bytes{};
};

struct VulkanMemoryTypeInfo {
    std::uint32_t type_index{0};
    std::uint32_t heap_index{0};
    std::uint32_t property_flags{0};
};

struct VulkanQueueFamilyInfo {
    std::uint32_t family_index{0};
    std::uint32_t queue_flags{0};
    std::uint32_t queue_count{0};
    std::uint32_t timestamp_valid_bits{0};
    bool supports_compute{false};
    bool supports_graphics{false};
    bool supports_transfer{false};
};

struct VulkanFeatureFlags {
    bool shader_float64{false};
    bool shader_int64{false};
    bool shader_int16{false};
    bool shader_float16{false};
    bool storage_buffer_16bit_access{false};
    bool uniform_and_storage_buffer_16bit_access{false};
    bool subgroup_size_control{false};
};

struct RayTracingProbeInfo {
    bool acceleration_structure_ext{false};
    bool ray_tracing_pipeline_ext{false};
    bool ray_query_ext{false};
    bool acceleration_structure_supported{false};
    bool ray_tracing_pipeline_supported{false};
    bool ray_query_supported{false};
};

struct VulkanErrorRecord {
    std::string domain{"vulkan"};
    std::int32_t vk_result{0};
    std::string code{};
    std::string reason{};
    std::string context{};
};

struct VulkanCapabilityReport {
    bool available{false};
    std::int32_t init_result{0};
    std::optional<VulkanErrorRecord> fatal_error{};

    std::uint32_t instance_api_version{0};
    std::uint32_t device_count{0};
    std::uint32_t device_api_version{0};
    std::uint32_t driver_version{0};
    std::uint32_t vendor_id{0};
    std::uint32_t device_id{0};
    VulkanDeviceType device_type{VulkanDeviceType::Unknown};
    std::string device_name{};

    std::uint32_t driver_id{0};
    std::string driver_name{};
    std::string driver_info{};
    std::string conformance_version{};

    bool is_unified_memory{false};
    bool memory_budget_ext_supported{false};
    VulkanFeatureFlags features{};
    RayTracingProbeInfo ray_tracing{};

    std::vector<VulkanQueueFamilyInfo> queue_families{};
    std::optional<std::uint32_t> selected_compute_queue_family{};
    std::uint32_t timestamp_valid_bits{0};
    float timestamp_period_ns{0.0f};
    bool timestamps_supported{false};
    std::string recommended_timing_method{"wall_clock_fence"};
    std::optional<std::uint32_t> selected_graphics_queue_family{};
    std::uint32_t graphics_timestamp_valid_bits{0};
    bool graphics_timestamps_supported{false};
    std::string graphics_recommended_timing_method{"wall_clock_fence"};

    std::vector<VulkanMemoryHeapInfo> memory_heaps{};
    std::vector<VulkanMemoryTypeInfo> memory_types{};
    std::vector<std::string> extensions{};
    std::uint64_t recorded_extension_count{0};
    std::vector<VulkanErrorRecord> sub_errors{};
};

/// Raw device properties & features returned by IVulkanProbeDriver.
struct VulkanRawDeviceInfo {
    std::uint32_t api_version{0};
    std::uint32_t driver_version{0};
    std::uint32_t vendor_id{0};
    std::uint32_t device_id{0};
    VulkanDeviceType device_type{VulkanDeviceType::Unknown};
    std::string device_name{};
    float timestamp_period_ns{0.0f};
    std::uint32_t driver_id{0};
    std::string driver_name{};
    std::string driver_info{};
    std::string conformance_version{};
    VulkanFeatureFlags features{};
    bool rt_accel_feature_supported{false};
    bool rt_pipeline_feature_supported{false};
    bool rt_query_feature_supported{false};
};

/// Narrow seam abstracting Vulkan instance/physical-device inspection for host tests and OunceVK.
class IVulkanProbeDriver {
public:
    virtual ~IVulkanProbeDriver() = default;

    /// Initializes or attaches an offscreen Vulkan instance (never creates a Vi2Layer surface).
    virtual std::int32_t create_instance(std::uint32_t& out_instance_api_version) = 0;

    /// Enumerates physical devices and returns count.
    virtual std::int32_t enumerate_physical_devices(std::uint32_t& out_device_count) = 0;

    /// Queries extensions for physical device at device_index.
    virtual std::int32_t query_device_extensions(std::uint32_t device_index,
                                                 std::vector<std::string>& out_extensions) = 0;

    /// Queries core + extended properties/features (including 16-bit/FP16 & ray tracing capability).
    virtual std::int32_t query_device_info(std::uint32_t device_index,
                                           const std::vector<std::string>& extensions,
                                           VulkanRawDeviceInfo& out_info) = 0;

    /// Queries queue families for physical device at device_index.
    virtual std::int32_t query_queue_families(std::uint32_t device_index,
                                              std::vector<VulkanQueueFamilyInfo>& out_queues) = 0;

    /// Queries memory heaps/types and VK_EXT_memory_budget when query_budget_ext is true.
    virtual std::int32_t query_memory_info(std::uint32_t device_index,
                                           bool query_budget_ext,
                                           std::vector<VulkanMemoryHeapInfo>& out_heaps,
                                           std::vector<VulkanMemoryTypeInfo>& out_types) = 0;

    /// Releases any instance owned by this probe driver.
    virtual void destroy_instance() = 0;
};

/// Formats a numeric VkResult code into a readable symbolic + numeric string (e.g. "VK_ERROR_DEVICE_LOST (-4)").
[[nodiscard]] std::string format_vk_result(std::int32_t vk_result);

/// Formats a packed Vulkan API version (VK_MAKE_API_VERSION) into "major.minor.patch".
[[nodiscard]] std::string format_vk_api_version(std::uint32_t api_version);

[[nodiscard]] const char* vulkan_device_type_label(VulkanDeviceType type) noexcept;

/// Returns true iff queue_family has a nonzero queue count, 1 <= timestamp_valid_bits <= 64,
/// and timestamp_period_ns is finite and strictly positive.
[[nodiscard]] bool queue_family_supports_timestamps(const VulkanQueueFamilyInfo& queue_family,
                                                   float timestamp_period_ns) noexcept;

/// Computes elapsed GPU nanoseconds from two raw 64-bit timestamp query values,
/// applying timestampValidBits masking, counter wraparound, and timestampPeriod scaling.
/// Returns std::nullopt on invalid bit width, invalid period, zero delta, or overflow.
[[nodiscard]] std::optional<std::uint64_t> compute_vulkan_timestamp_delta_ns(
    std::uint64_t raw_start,
    std::uint64_t raw_end,
    std::uint32_t timestamp_valid_bits,
    float timestamp_period_ns) noexcept;

/// Runs a read-only offscreen Vulkan capability probe through the supplied driver seam.
[[nodiscard]] VulkanCapabilityReport probe_vulkan_capabilities(IVulkanProbeDriver& driver,
                                                             bool retain_instance = false);

/// Runs the platform default Vulkan probe (OunceVK on Switch 2; explicit unavailable on host without Vulkan).
[[nodiscard]] VulkanCapabilityReport probe_default_vulkan_capabilities();

}  // namespace kaibench::gpu
