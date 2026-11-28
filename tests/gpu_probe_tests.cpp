#include "test_runner.hpp"
#include "gpu/vulkan_probe.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace {

using namespace kaibench::gpu;

KB_TEST(vulkan_result_formats_newer_error_codes) {
    KB_EXPECT_EQ(format_vk_result(-1000069000), "VK_ERROR_OUT_OF_POOL_MEMORY (-1000069000)");
    KB_EXPECT_EQ(format_vk_result(-1000072003), "VK_ERROR_INVALID_EXTERNAL_HANDLE (-1000072003)");
    KB_EXPECT_EQ(format_vk_result(-1000161000), "VK_ERROR_FRAGMENTATION (-1000161000)");
    KB_EXPECT_EQ(format_vk_result(-1000255000), "VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT (-1000255000)");
    KB_EXPECT_EQ(format_vk_result(-1000257000), "VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS (-1000257000)");
}

class FakeVulkanProbeDriver final : public IVulkanProbeDriver {
public:
    std::int32_t instance_rc{0};
    std::uint32_t instance_api_version{(1U << 22U) | (3U << 12U)};
    std::int32_t enum_rc{0};
    std::uint32_t device_count{1U};
    std::int32_t ext_rc{0};
    std::vector<std::string> extensions{};
    std::int32_t info_rc{0};
    VulkanRawDeviceInfo device_info{};
    std::int32_t queue_rc{0};
    std::vector<VulkanQueueFamilyInfo> queues{};
    std::int32_t mem_rc{0};
    std::vector<VulkanMemoryHeapInfo> heaps{};
    std::vector<VulkanMemoryTypeInfo> types{};
    bool destroyed{false};

    std::int32_t create_instance(std::uint32_t& out_instance_api_version) override {
        out_instance_api_version = instance_api_version;
        return instance_rc;
    }

    std::int32_t enumerate_physical_devices(std::uint32_t& out_device_count) override {
        out_device_count = device_count;
        return enum_rc;
    }

    std::int32_t query_device_extensions(std::uint32_t,
                                         std::vector<std::string>& out_extensions) override {
        out_extensions = extensions;
        return ext_rc;
    }

    std::int32_t query_device_info(std::uint32_t,
                                   const std::vector<std::string>&,
                                   VulkanRawDeviceInfo& out_info) override {
        out_info = device_info;
        return info_rc;
    }

    std::int32_t query_queue_families(std::uint32_t,
                                      std::vector<VulkanQueueFamilyInfo>& out_queues) override {
        out_queues = queues;
        return queue_rc;
    }

    std::int32_t query_memory_info(std::uint32_t,
                                   bool query_budget_ext,
                                   std::vector<VulkanMemoryHeapInfo>& out_heaps,
                                   std::vector<VulkanMemoryTypeInfo>& out_types) override {
        out_heaps = heaps;
        if (!query_budget_ext) {
            for (auto& h : out_heaps) {
                h.budget_bytes.reset();
                h.usage_bytes.reset();
            }
        }
        out_types = types;
        return mem_rc;
    }

    void destroy_instance() override { destroyed = true; }
};

FakeVulkanProbeDriver make_ns2_like_driver() {
    FakeVulkanProbeDriver d;
    d.extensions = {
        "VK_EXT_memory_budget",
        "VK_KHR_16bit_storage",
        "VK_KHR_shader_float16_int8",
    };
    d.device_info.api_version = (1U << 22U) | (3U << 12U) | 275U;
    d.device_info.driver_version = (26U << 22U) | (2U << 12U) | 2U;
    d.device_info.vendor_id = 0x10DE;
    d.device_info.device_id = 0x2800;
    d.device_info.device_type = VulkanDeviceType::IntegratedGpu;
    d.device_info.device_name = "NVIDIA Tegra T239 (OunceVK)";
    d.device_info.timestamp_period_ns = 1.0f;
    d.device_info.driver_id = 23U;
    d.device_info.driver_name = "NVK / OunceVK";
    d.device_info.driver_info = "26.2.2";
    d.device_info.conformance_version = "1.3.8.0";
    d.device_info.features.shader_float16 = true;
    d.device_info.features.storage_buffer_16bit_access = true;
    d.device_info.features.shader_float64 = false;
    d.device_info.features.shader_int64 = true;

    VulkanQueueFamilyInfo q0{};
    q0.family_index = 0;
    q0.queue_flags = 0x07;  // graphics | compute | transfer
    q0.queue_count = 1;
    q0.timestamp_valid_bits = 64;
    q0.supports_graphics = true;
    q0.supports_compute = true;
    q0.supports_transfer = true;
    d.queues.push_back(q0);

    VulkanMemoryHeapInfo h0{};
    h0.heap_index = 0;
    h0.flags = 0x01;  // DEVICE_LOCAL
    h0.is_device_local = true;
    h0.capacity_bytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
    h0.budget_bytes = 5ULL * 1024ULL * 1024ULL * 1024ULL;
    h0.usage_bytes = 320ULL * 1024ULL * 1024ULL;
    d.heaps.push_back(h0);

    VulkanMemoryTypeInfo t0{};
    t0.type_index = 0;
    t0.heap_index = 0;
    t0.property_flags = 0x07;  // DEVICE_LOCAL | HOST_VISIBLE | HOST_COHERENT
    d.types.push_back(t0);
    return d;
}

KB_TEST(unavailable_vulkan_context_preserves_vk_result_and_never_substitutes_cpu) {
    FakeVulkanProbeDriver driver;
    driver.instance_rc = -3;  // VK_ERROR_INITIALIZATION_FAILED

    const VulkanCapabilityReport rep = probe_vulkan_capabilities(driver);
    KB_EXPECT_FALSE(rep.available);
    KB_EXPECT_EQ(rep.init_result, -3);
    KB_EXPECT_TRUE(rep.fatal_error.has_value());
    KB_EXPECT_EQ(rep.fatal_error->domain, "vulkan");
    KB_EXPECT_EQ(rep.fatal_error->vk_result, -3);
    KB_EXPECT_TRUE(rep.fatal_error->code.find("VK_ERROR_INITIALIZATION_FAILED") != std::string::npos);
    KB_EXPECT_FALSE(rep.timestamps_supported);
}

KB_TEST(valid_probe_extracts_metadata_budget_features_and_timestamps) {
    FakeVulkanProbeDriver driver = make_ns2_like_driver();
    const VulkanCapabilityReport rep = probe_vulkan_capabilities(driver);

    KB_EXPECT_TRUE(rep.available);
    KB_EXPECT_EQ(rep.init_result, 0);
    KB_EXPECT_EQ(rep.device_name, "NVIDIA Tegra T239 (OunceVK)");
    KB_EXPECT_EQ(format_vk_api_version(rep.device_api_version), "1.3.275");
    KB_EXPECT_EQ(rep.device_type, VulkanDeviceType::IntegratedGpu);
    KB_EXPECT_TRUE(rep.is_unified_memory);
    KB_EXPECT_TRUE(rep.memory_budget_ext_supported);
    KB_EXPECT_EQ(rep.memory_heaps.size(), 1U);
    KB_EXPECT_EQ(rep.memory_heaps[0].capacity_bytes, 8ULL * 1024ULL * 1024ULL * 1024ULL);
    KB_EXPECT_EQ(rep.memory_heaps[0].budget_bytes, std::optional<std::uint64_t>(5ULL * 1024ULL * 1024ULL * 1024ULL));
    KB_EXPECT_EQ(rep.memory_heaps[0].usage_bytes, std::optional<std::uint64_t>(320ULL * 1024ULL * 1024ULL));

    KB_EXPECT_TRUE(rep.features.shader_float16);
    KB_EXPECT_TRUE(rep.features.storage_buffer_16bit_access);
    KB_EXPECT_FALSE(rep.ray_tracing.ray_tracing_pipeline_ext);
    KB_EXPECT_FALSE(rep.ray_tracing.ray_tracing_pipeline_supported);

    KB_EXPECT_EQ(rep.selected_compute_queue_family, std::optional<std::uint32_t>(0U));
    KB_EXPECT_TRUE(rep.timestamps_supported);
    KB_EXPECT_EQ(rep.timestamp_valid_bits, 64U);
    KB_EXPECT_EQ(rep.recommended_timing_method, "vk_timestamp");
    KB_EXPECT_TRUE(driver.destroyed);
}

KB_TEST(missing_timestamps_or_zero_period_falls_back_to_wall_clock_fence) {
    {
        FakeVulkanProbeDriver driver = make_ns2_like_driver();
        driver.queues[0].timestamp_valid_bits = 0U;
        const VulkanCapabilityReport rep = probe_vulkan_capabilities(driver);
        KB_EXPECT_TRUE(rep.available);
        KB_EXPECT_FALSE(rep.timestamps_supported);
        KB_EXPECT_EQ(rep.recommended_timing_method, "wall_clock_fence");
    }
    {
        FakeVulkanProbeDriver driver = make_ns2_like_driver();
        driver.device_info.timestamp_period_ns = 0.0f;
        const VulkanCapabilityReport rep = probe_vulkan_capabilities(driver);
        KB_EXPECT_TRUE(rep.available);
        KB_EXPECT_FALSE(rep.timestamps_supported);
        KB_EXPECT_EQ(rep.recommended_timing_method, "wall_clock_fence");
    }
}

KB_TEST(without_memory_budget_ext_budget_and_usage_remain_nullopt_and_sub_errors_keep_vk_result) {
    FakeVulkanProbeDriver driver = make_ns2_like_driver();
    driver.extensions = {"VK_KHR_shader_float16_int8"};  // no VK_EXT_memory_budget
    driver.queue_rc = -4;  // simulate query failure with VK_ERROR_DEVICE_LOST

    const VulkanCapabilityReport rep = probe_vulkan_capabilities(driver);
    KB_EXPECT_FALSE(rep.memory_budget_ext_supported);
    KB_EXPECT_EQ(rep.memory_heaps.size(), 1U);
    KB_EXPECT_FALSE(rep.memory_heaps[0].budget_bytes.has_value());
    KB_EXPECT_FALSE(rep.memory_heaps[0].usage_bytes.has_value());
    KB_EXPECT_FALSE(rep.sub_errors.empty());
    KB_EXPECT_EQ(rep.sub_errors[0].domain, "vulkan");
    KB_EXPECT_EQ(rep.sub_errors[0].vk_result, -4);
}

KB_TEST(selects_graphics_queue_family_and_validates_graphics_timestamps_independently) {
    FakeVulkanProbeDriver driver = make_ns2_like_driver();
    driver.queues.clear();

    // Queue 0: graphics + transfer, NO timestamps
    VulkanQueueFamilyInfo q_gfx{};
    q_gfx.family_index = 0U;
    q_gfx.queue_flags = 0x05U;  // graphics | transfer
    q_gfx.queue_count = 1U;
    q_gfx.timestamp_valid_bits = 0U;
    q_gfx.supports_graphics = true;
    q_gfx.supports_compute = false;
    q_gfx.supports_transfer = true;
    driver.queues.push_back(q_gfx);

    // Queue 1: dedicated compute WITH timestamps
    VulkanQueueFamilyInfo q_cmp{};
    q_cmp.family_index = 1U;
    q_cmp.queue_flags = 0x02U;  // compute
    q_cmp.queue_count = 1U;
    q_cmp.timestamp_valid_bits = 64U;
    q_cmp.supports_graphics = false;
    q_cmp.supports_compute = true;
    q_cmp.supports_transfer = false;
    driver.queues.push_back(q_cmp);

    const VulkanCapabilityReport rep = probe_vulkan_capabilities(driver);
    KB_EXPECT_TRUE(rep.available);
    KB_EXPECT_EQ(rep.selected_compute_queue_family, std::optional<std::uint32_t>(1U));
    KB_EXPECT_TRUE(rep.timestamps_supported);
    KB_EXPECT_EQ(rep.recommended_timing_method, "vk_timestamp");

    KB_EXPECT_EQ(rep.selected_graphics_queue_family, std::optional<std::uint32_t>(0U));
    KB_EXPECT_EQ(rep.graphics_timestamp_valid_bits, 0U);
    KB_EXPECT_FALSE(rep.graphics_timestamps_supported);
    KB_EXPECT_EQ(rep.graphics_recommended_timing_method, "wall_clock_fence");
}

KB_TEST(timestamp_delta_masks_valid_bits_handles_wraparound_and_scales_period) {
    // 32-bit timestamp counter with upper garbage bits + wraparound (0xFFFFFFF0 -> 0x00000010 = 32 ticks)
    {
        const std::uint64_t raw_start = 0xDEAD0000FFFFFFF0ULL;
        const std::uint64_t raw_end = 0xBEEF000000000010ULL;
        const auto ns = compute_vulkan_timestamp_delta_ns(raw_start, raw_end, 32U, 1000.0f);
        KB_EXPECT_EQ(ns, std::optional<std::uint64_t>(32000ULL));
    }

    // 36-bit timestamp counter wraparound + fractional timestampPeriod
    {
        const std::uint64_t raw_start = 0xABC0000FFFFFFFF0ULL;
        const std::uint64_t raw_end = 0x1230000000000010ULL;
        const auto ns = compute_vulkan_timestamp_delta_ns(raw_start, raw_end, 36U, 16.276042f);
        KB_EXPECT_EQ(ns, std::optional<std::uint64_t>(521ULL));
    }

    // 64-bit wraparound
    {
        const std::uint64_t raw_start = 0xFFFFFFFFFFFFFFF0ULL;
        const std::uint64_t raw_end = 0x0000000000000010ULL;
        const auto ns = compute_vulkan_timestamp_delta_ns(raw_start, raw_end, 64U, 2.0f);
        KB_EXPECT_EQ(ns, std::optional<std::uint64_t>(64ULL));
    }

    // Masked values equal even when upper garbage bits differ -> nullopt (zero delta)
    KB_EXPECT_FALSE(
        compute_vulkan_timestamp_delta_ns(0x1111000000001234ULL, 0x2222000000001234ULL, 32U, 1.0f)
            .has_value());

    // Invalid bit widths & invalid timestampPeriod values -> nullopt
    KB_EXPECT_FALSE(compute_vulkan_timestamp_delta_ns(10ULL, 20ULL, 0U, 1.0f).has_value());
    KB_EXPECT_FALSE(compute_vulkan_timestamp_delta_ns(10ULL, 20ULL, 65U, 1.0f).has_value());
    KB_EXPECT_FALSE(compute_vulkan_timestamp_delta_ns(10ULL, 20ULL, 64U, 0.0f).has_value());
    KB_EXPECT_FALSE(compute_vulkan_timestamp_delta_ns(10ULL, 20ULL, 64U, -5.0f).has_value());
    KB_EXPECT_FALSE(
        compute_vulkan_timestamp_delta_ns(
            10ULL, 20ULL, 64U, std::numeric_limits<float>::quiet_NaN())
            .has_value());
    KB_EXPECT_FALSE(
        compute_vulkan_timestamp_delta_ns(
            10ULL, 20ULL, 64U, std::numeric_limits<float>::infinity())
            .has_value());
}

KB_TEST(probe_rejects_out_of_range_timestamp_valid_bits_per_queue_family) {
    FakeVulkanProbeDriver driver = make_ns2_like_driver();
    driver.queues.clear();

    VulkanQueueFamilyInfo q_gfx{};
    q_gfx.family_index = 0U;
    q_gfx.queue_flags = 0x05U;
    q_gfx.queue_count = 1U;
    q_gfx.timestamp_valid_bits = 65U;  // invalid (> 64)
    q_gfx.supports_graphics = true;
    q_gfx.supports_transfer = true;
    driver.queues.push_back(q_gfx);

    VulkanQueueFamilyInfo q_cmp{};
    q_cmp.family_index = 1U;
    q_cmp.queue_flags = 0x02U;
    q_cmp.queue_count = 1U;
    q_cmp.timestamp_valid_bits = 36U;  // valid 36-bit counter
    q_cmp.supports_compute = true;
    driver.queues.push_back(q_cmp);

    const VulkanCapabilityReport rep = probe_vulkan_capabilities(driver);
    KB_EXPECT_TRUE(rep.available);
    KB_EXPECT_TRUE(rep.timestamps_supported);
    KB_EXPECT_EQ(rep.timestamp_valid_bits, 36U);
    KB_EXPECT_EQ(rep.recommended_timing_method, "vk_timestamp");

    KB_EXPECT_FALSE(rep.graphics_timestamps_supported);
    KB_EXPECT_EQ(rep.graphics_recommended_timing_method, "wall_clock_fence");
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
