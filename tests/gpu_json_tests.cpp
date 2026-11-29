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
    rep.created_at_utc = "2026-11-27T12:00:00Z";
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
    rep.errors.push_back(
        StructuredError{"vulkan", "VK_ERROR_FEATURE_NOT_PRESENT (-8)", "No RT", "rt_probe"});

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
    gpu_res.metrics.warmup_count = 2U;
    gpu_res.metrics.sample_count = 1U;
    gpu_res.raw_samples.push_back(SampleRecord{10000000ULL, 420.5});
    gpu_res.validation = ValidationReport{true, true, "0x1", "0x1", "FP32 FMA verified"};
    rep.results.push_back(gpu_res);

    const std::string json = serialize_report_json_v1(rep);
    KB_EXPECT_TRUE(json.find("\"shader_compiler\"") != std::string::npos);
    KB_EXPECT_TRUE(json.find("\"vulkan_capabilities\"") != std::string::npos);
    KB_EXPECT_TRUE(json.find("\"is_unified_memory\":true") != std::string::npos);
    KB_EXPECT_TRUE(json.find("\"recommended_timing_method\":\"vk_timestamp\"") != std::string::npos);

    BenchmarkReport parsed{};
    std::string err;
    KB_EXPECT_TRUE(deserialize_report_json_v1(json, parsed, err));
    ReportValidationOptions val_opts{};
    val_opts.require_profile_sample_floors = false;
    KB_EXPECT_TRUE(validate_report_semantics(parsed, err, val_opts));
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

KB_TEST(gpu_graphics_metadata_and_frame_intervals_round_trip_json_v1) {
    BenchmarkReport rep{};
    rep.schema_version = "1.0";
    rep.run_id = "kb-gfx-json-1";
    rep.suite = "gpu";
    rep.profile = RunProfile::Standard;
    rep.status = RunStatus::Completed;

    VulkanCapabilityReport caps{};
    caps.available = true;
    caps.device_count = 1U;
    caps.device_name = "NVIDIA Tegra T239 (OunceVK)";
    caps.selected_compute_queue_family = 0U;
    caps.selected_graphics_queue_family = 0U;
    caps.timestamp_valid_bits = 64U;
    caps.graphics_timestamp_valid_bits = 64U;
    caps.timestamp_period_ns = 1.0f;
    caps.timestamps_supported = true;
    caps.graphics_timestamps_supported = true;
    caps.recommended_timing_method = "vk_timestamp";
    caps.graphics_recommended_timing_method = "vk_timestamp";
    rep.probes.gpu_capabilities = caps;

    WorkloadResult gfx{};
    gfx.test_id = "gpu.graphics.pbr";
    gfx.display_name = "GPU Graphics Technical PBR";
    gfx.suite = "gpu";
    gfx.workload_version = "1.0";
    gfx.dataset_digest = "spv:" + std::string(shaders::kGfxPbrVertSpvSha256.substr(0, 12)) + "+" +
                         std::string(shaders::kGfxPbrFragSpvSha256.substr(0, 12)) + ":1920x1080:s1";
    gfx.resolution = "1920x1080";
    gfx.precision = "rgba8_unorm_d32f";
    gfx.backend = "vulkan_ouncevk";
    gfx.timing_method = "vk_timestamp";
    gfx.profile = RunProfile::Standard;
    gfx.workload_mode = "offscreen_graphics";
    gfx.comparable = true;
    gfx.status = SubtestStatus::Completed;
    gfx.metrics.unit = "FPS";
    gfx.metrics.median_value = 94.2;
    gfx.metrics.cv_percent = 1.4;
    gfx.metrics.warmup_count = 2U;
    gfx.metrics.sample_count = 1U;
    gfx.validation = ValidationReport{true, true, "16,17,20,255", "16,17,20,255#abcd", "Offscreen verified"};
    gfx.raw_samples.push_back(SampleRecord{
        63694267ULL,
        94.2,
        std::nullopt,
        std::nullopt,
        std::nullopt,
        std::nullopt,
        410000ULL,
        {10500000ULL, 10600000ULL, 10700000ULL},
        {},
        150000ULL,
        260000ULL,
    });

    GraphicsWorkloadMeta gm{};
    gm.width = 1920U;
    gm.height = 1080U;
    gm.sample_count_msaa = 1U;
    gm.color_format = "R8G8B8A8_UNORM";
    gm.depth_format = "D32_SFLOAT";
    gm.triangles_per_frame = 32768ULL;
    gm.draw_calls_per_frame = 1ULL;
    gm.completed_frames = 3ULL;
    gm.mean_fps = 94.2;
    gm.median_frame_ms = 10.61;
    gm.median_frame_ns = 10610000ULL;
    gm.p95_frame_ns = 11200000ULL;
    gm.p99_frame_ns = 11500000ULL;
    gm.cpu_submit_median_ns = 410000ULL;
    gm.gpu_exec_median_ns = 10610000ULL;
    gm.fps_basis = "offscreen_gpu_execution";
    gm.presented_fps = std::nullopt;
    gm.cpu_record_median_ns = 150000ULL;
    gm.cpu_queue_submit_median_ns = 260000ULL;
    gm.presentation_mode = "offscreen_only";
    gm.vertex_shader_sha256 = std::string(shaders::kGfxPbrVertSpvSha256);
    gm.fragment_shader_sha256 = std::string(shaders::kGfxPbrFragSpvSha256);
    gfx.graphics_meta = gm;
    rep.results.push_back(gfx);

    const std::string json = serialize_report_json_v1(rep);
    KB_EXPECT_TRUE(json.find("\"graphics_meta\"") != std::string::npos);
    KB_EXPECT_TRUE(json.find("\"1920x1080\"") != std::string::npos);
    KB_EXPECT_TRUE(json.find("\"offscreen_only\"") != std::string::npos);

    BenchmarkReport parsed{};
    std::string err;
    KB_EXPECT_TRUE(deserialize_report_json_v1(json, parsed, err));
    KB_EXPECT_TRUE(parsed.probes.gpu_capabilities.has_value());
    KB_EXPECT_EQ(parsed.probes.gpu_capabilities->selected_graphics_queue_family,
                 std::optional<std::uint32_t>(0U));
    KB_EXPECT_TRUE(parsed.probes.gpu_capabilities->graphics_timestamps_supported);
    KB_EXPECT_EQ(parsed.probes.gpu_capabilities->graphics_recommended_timing_method, "vk_timestamp");

    KB_EXPECT_EQ(parsed.results.size(), 1U);
    const auto& r = parsed.results[0];
    KB_EXPECT_EQ(r.resolution, std::optional<std::string>("1920x1080"));
    KB_EXPECT_EQ(r.precision, "rgba8_unorm_d32f");
    KB_EXPECT_EQ(r.backend, "vulkan_ouncevk");
    KB_EXPECT_EQ(r.timing_method, "vk_timestamp");
    KB_EXPECT_EQ(r.raw_samples.size(), 1U);
    KB_EXPECT_EQ(r.raw_samples[0].cpu_submit_ns, std::optional<std::uint64_t>(410000ULL));
    KB_EXPECT_EQ(r.raw_samples[0].cpu_record_ns, std::optional<std::uint64_t>(150000ULL));
    KB_EXPECT_EQ(r.raw_samples[0].cpu_queue_submit_ns, std::optional<std::uint64_t>(260000ULL));
    KB_EXPECT_EQ(r.raw_samples[0].frame_durations_ns.size(), 3U);
    KB_EXPECT_TRUE(r.graphics_meta.has_value());
    KB_EXPECT_EQ(r.graphics_meta->width, 1920U);
    KB_EXPECT_EQ(r.graphics_meta->height, 1080U);
    KB_EXPECT_EQ(r.graphics_meta->completed_frames, 3ULL);
    KB_EXPECT_EQ(r.graphics_meta->p95_frame_ns, std::optional<std::uint64_t>(11200000ULL));
    KB_EXPECT_EQ(r.graphics_meta->p99_frame_ns, std::optional<std::uint64_t>(11500000ULL));
    KB_EXPECT_EQ(r.graphics_meta->cpu_submit_median_ns, std::optional<std::uint64_t>(410000ULL));
    KB_EXPECT_EQ(r.graphics_meta->gpu_exec_median_ns, std::optional<std::uint64_t>(10610000ULL));
    KB_EXPECT_EQ(r.graphics_meta->fps_basis, "offscreen_gpu_execution");
    KB_EXPECT_EQ(r.graphics_meta->cpu_record_median_ns, std::optional<std::uint64_t>(150000ULL));
    KB_EXPECT_EQ(r.graphics_meta->cpu_queue_submit_median_ns, std::optional<std::uint64_t>(260000ULL));
    KB_EXPECT_EQ(r.graphics_meta->vertex_shader_sha256, std::string(shaders::kGfxPbrVertSpvSha256));
    KB_EXPECT_EQ(r.graphics_meta->fragment_shader_sha256, std::string(shaders::kGfxPbrFragSpvSha256));
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
