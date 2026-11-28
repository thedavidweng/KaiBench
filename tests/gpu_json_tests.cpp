#include "test_runner.hpp"
#include "compiled_shaders.hpp"
#include "report/json_v1.hpp"

#include <cmath>
#include <limits>
#include <string>

namespace {

using namespace kaibench::bench;
using namespace kaibench::gpu;
using namespace kaibench::platform;
using namespace kaibench::report;

KB_TEST(gpu_capabilities_and_shader_metadata_round_trip_json_v1) {
    BenchmarkReport rep{};
    rep.schema_version = "1.0";
    rep.run_id = "kb-gpu-json-1";
    rep.suite = "gpu";
    rep.profile = RunProfile::Standard;
    rep.status = RunStatus::Partial;
    rep.build_info.shader_compiler = std::string(shaders::kShaderCompiler);
    rep.build_info.shader_flags = std::string(shaders::kShaderCompilerFlags);
    rep.build_info.shader_catalog_digest = std::string(shaders::kShaderCatalogSha256);

    VulkanCapabilityReport caps{};
    caps.available = true;
    caps.init_result = 0;
    caps.device_count = 1U;
    caps.device_api_version = (1U << 22U) | (3U << 12U);
    caps.driver_version = 26U;
    caps.vendor_id = 0x10DE;
    caps.device_id = 0x2800;
    caps.device_type = VulkanDeviceType::IntegratedGpu;
    caps.device_name = "NVIDIA Tegra T239 (OunceVK)";
    caps.driver_name = "OunceVK";
    caps.driver_info = "26.2.2";
    caps.is_unified_memory = true;
    caps.memory_budget_ext_supported = true;
    caps.features.shader_float16 = true;
    caps.features.storage_buffer_16bit_access = true;
    caps.selected_compute_queue_family = 0U;
    caps.timestamp_valid_bits = 64U;
    caps.timestamp_period_ns = 1.0f;
    caps.timestamps_supported = true;
    caps.recommended_timing_method = "vk_timestamp";

    VulkanMemoryHeapInfo h0{};
    h0.heap_index = 0U;
    h0.is_device_local = true;
    h0.capacity_bytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
    h0.budget_bytes = 5ULL * 1024ULL * 1024ULL * 1024ULL;
    h0.usage_bytes = 256ULL * 1024ULL * 1024ULL;
    caps.memory_heaps.push_back(h0);

    VulkanMemoryHeapInfo h1{};
    h1.heap_index = 1U;
    h1.is_device_local = false;
    h1.capacity_bytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
    caps.memory_heaps.push_back(h1);

    caps.sub_errors.push_back(
        VulkanErrorRecord{"vulkan", -8, "VK_ERROR_FEATURE_NOT_PRESENT (-8)", "No RT", "rt_probe"});

    rep.probes.vulkan_available = true;
    rep.probes.vk_device_count = 1U;
    rep.probes.vk_device_name = caps.device_name;
    rep.probes.gpu_capabilities = caps;

    WorkloadResult gpu_res{};
    gpu_res.test_id = "gpu.compute.fp32.fma";
    gpu_res.display_name = "GPU Compute FP32 FMA";
    gpu_res.suite = "gpu";
    gpu_res.dataset_digest = "spv:" + std::string(shaders::kFmaFp32SpvSha256.substr(0, 16)) + ":s1";
    gpu_res.precision = "fp32";
    gpu_res.backend = "vulkan_ouncevk";
    gpu_res.timing_method = "vk_timestamp";
    gpu_res.profile = RunProfile::Standard;
    gpu_res.workload_mode = "offscreen_compute";
    gpu_res.comparable = true;
    gpu_res.status = SubtestStatus::Completed;
    gpu_res.metrics.unit = "GFLOP/s";
    gpu_res.metrics.median_value = 420.5;
    rep.results.push_back(gpu_res);

    const std::string json = serialize_report_json_v1(rep);
    KB_EXPECT_TRUE(json.find("\"shader_compiler\"") != std::string::npos);
    KB_EXPECT_TRUE(json.find("\"vulkan_capabilities\"") != std::string::npos);
    KB_EXPECT_TRUE(json.find("\"is_unified_memory\":true") != std::string::npos);
    KB_EXPECT_TRUE(json.find("\"recommended_timing_method\":\"vk_timestamp\"") != std::string::npos);

    BenchmarkReport parsed{};
    std::string err;
    KB_EXPECT_TRUE(deserialize_report_json_v1(json, parsed, err));
    KB_EXPECT_EQ(parsed.build_info.shader_compiler, rep.build_info.shader_compiler);
    KB_EXPECT_EQ(parsed.build_info.shader_catalog_digest, rep.build_info.shader_catalog_digest);
    KB_EXPECT_TRUE(parsed.probes.gpu_capabilities.has_value());
    KB_EXPECT_EQ(parsed.probes.gpu_capabilities->device_name, "NVIDIA Tegra T239 (OunceVK)");
    KB_EXPECT_TRUE(parsed.probes.gpu_capabilities->is_unified_memory);
    KB_EXPECT_TRUE(parsed.probes.gpu_capabilities->timestamps_supported);
    KB_EXPECT_EQ(parsed.probes.gpu_capabilities->memory_heaps.size(), 2U);
    KB_EXPECT_EQ(parsed.probes.gpu_capabilities->memory_heaps[0].budget_bytes,
                 std::optional<std::uint64_t>(5ULL * 1024ULL * 1024ULL * 1024ULL));
    KB_EXPECT_FALSE(parsed.probes.gpu_capabilities->memory_heaps[1].budget_bytes.has_value());
    KB_EXPECT_EQ(parsed.probes.gpu_capabilities->sub_errors.size(), 1U);
    KB_EXPECT_EQ(parsed.results.size(), 1U);
    KB_EXPECT_EQ(parsed.results[0].suite, "gpu");
    KB_EXPECT_EQ(parsed.results[0].timing_method, "vk_timestamp");
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
