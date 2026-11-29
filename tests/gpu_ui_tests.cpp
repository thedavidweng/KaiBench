#include "test_runner.hpp"
#include "bench/runner.hpp"
#include "gpu/vulkan_probe.hpp"
#include "platform/system_probes.hpp"
#include "ui/app_state.hpp"
#include "ui/canvas.hpp"
#include "ui/renderer.hpp"

#include <string>
#include <vector>

namespace {

using namespace kaibench::bench;
using namespace kaibench::gpu;
using namespace kaibench::platform;
using namespace kaibench::ui;

SystemProbeSnapshot make_gpu_probe_snapshot(bool vk_ok, bool timestamps_ok) {
    SystemProbeSnapshot snap{};
    snap.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000010000ULL, "svcGetInfo");
    snap.hos_version_raw = (20U << 16U);
    snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(4ULL * 1024ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.used_memory_bytes = ProbeValue<std::uint64_t>::ok(256ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(0x3FULL, "svcGetInfo");
    snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(0U, "svcGetCurrentProcessorNumber");
    snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Handheld, "appletGetOperationMode");
    snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apmGetPerformanceMode");

    VulkanCapabilityReport caps{};
    caps.available = vk_ok;
    caps.init_result = vk_ok ? 0 : -3;
    if (!vk_ok) {
        caps.fatal_error = VulkanErrorRecord{
            "vulkan",
            -3,
            format_vk_result(-3),
            "OunceVK unavailable in compatibility mode",
            "vkCreateInstance",
        };
        snap.vulkan_available = false;
        snap.vk_init_result = -3;
    } else {
        caps.device_count = 1U;
        caps.device_api_version = (1U << 22U) | (3U << 12U);
        caps.device_type = VulkanDeviceType::IntegratedGpu;
        caps.device_name = "NVIDIA Tegra T239 (OunceVK)";
        caps.driver_name = "OunceVK";
        caps.driver_info = "26.2.2";
        caps.is_unified_memory = true;
        caps.memory_budget_ext_supported = true;
        caps.features.shader_float16 = true;
        caps.features.storage_buffer_16bit_access = true;
        caps.selected_compute_queue_family = 0U;
        caps.timestamp_valid_bits = timestamps_ok ? 64U : 0U;
        caps.timestamp_period_ns = timestamps_ok ? 1.0f : 0.0f;
        caps.timestamps_supported = timestamps_ok;
        caps.recommended_timing_method = timestamps_ok ? "vk_timestamp" : "wall_clock_fence";
        VulkanMemoryHeapInfo heap{};
        heap.heap_index = 0U;
        heap.is_device_local = true;
        heap.capacity_bytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
        heap.budget_bytes = 5ULL * 1024ULL * 1024ULL * 1024ULL;
        heap.usage_bytes = 300ULL * 1024ULL * 1024ULL;
        caps.memory_heaps.push_back(heap);
        snap.vulkan_available = true;
        snap.vk_device_count = 1U;
        snap.vk_api_version = caps.device_api_version;
        snap.vk_device_name = caps.device_name;
    }
    snap.gpu_capabilities = caps;
    snap.launch_context = classify_launch_context(snap);
    return snap;
}

KB_TEST(gpu_page_triggers_quick_and_standard_and_cancel_with_b) {
    AppState state;
    // Sidebar -> GPU (index 2)
    state.apply_buttons(NavButton::Left);
    state.apply_buttons(NavButton::Down);
    state.apply_buttons(NavButton::Down);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.active_page, PageId::Gpu);

    // Move into content -> RunQuick
    state.apply_buttons(NavButton::Right);
    KB_EXPECT_EQ(state.focus_zone, FocusZone::Content);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
    state.apply_buttons(NavButton::Right);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.pending_run_request, std::optional<RunProfile>(RunProfile::Quick));
    KB_EXPECT_EQ(state.pending_run_suite, "gpu");
    state.pending_run_request.reset();

    // Right -> RunStandard
    state.apply_buttons(NavButton::Right);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
    state.apply_buttons(NavButton::Right);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.pending_run_request, std::optional<RunProfile>(RunProfile::Standard));
    KB_EXPECT_EQ(state.pending_run_suite, "gpu");
    state.pending_run_request.reset();

    // Active run: B cancels, Plus blocked
    state.benchmark_running = true;
    state.active_run_suite = "gpu";
    state.apply_buttons(NavButton::Plus);
    KB_EXPECT_FALSE(state.should_exit);
    state.apply_buttons(NavButton::B);
    KB_EXPECT_TRUE(state.pending_cancel_request);
}

KB_TEST(gpu_detail_rows_distinguish_heap_capacity_budget_usage_timing_and_vk_errors) {
    // 1. Available Vulkan with wall_clock_fence fallback & completed GPU results
    {
        const auto snap = make_gpu_probe_snapshot(/*vk_ok=*/true, /*timestamps_ok=*/false);
        BenchmarkReport rep{};
        rep.run_id = "gpu-ui-1";
        rep.suite = "gpu";
        rep.profile = RunProfile::Quick;
        rep.status = RunStatus::Completed;

        WorkloadResult fp32{};
        fp32.test_id = "gpu.compute.fp32.fma";
        fp32.display_name = "GPU Compute FP32 FMA";
        fp32.suite = "gpu";
        fp32.timing_method = "wall_clock_fence";
        fp32.status = SubtestStatus::Completed;
        fp32.metrics.unit = "GFLOP/s";
        fp32.metrics.median_value = 312.4;
        fp32.metrics.cv_percent = 1.2;
        rep.results.push_back(fp32);

        const auto rows = build_gpu_result_rows(snap, &rep);
        bool saw_heap_distinction = false;
        bool saw_timing_badge = false;
        bool saw_result_row = false;
        for (const auto& r : rows) {
            if (r.label.find("Heap 0") != std::string::npos &&
                r.value.find("Cap ") != std::string::npos &&
                r.value.find("Budget ") != std::string::npos &&
                r.value.find("Used ") != std::string::npos &&
                r.value.find("Unified") != std::string::npos) {
                saw_heap_distinction = true;
            }
            if (r.label == "Compute Timing" &&
                r.value.find("wall_clock_fence") != std::string::npos) {
                saw_timing_badge = true;
            }
            if (r.label == "GPU Compute FP32 FMA" &&
                r.value.find("GFLOP/s") != std::string::npos &&
                r.value.find("wall_clock_fence") != std::string::npos) {
                saw_result_row = true;
            }
        }
        KB_EXPECT_TRUE(saw_heap_distinction);
        KB_EXPECT_TRUE(saw_timing_badge);
        KB_EXPECT_TRUE(saw_result_row);
    }

    // 2. Unavailable Vulkan preserves raw VkResult and explicit no-CPU-fallback notice
    {
        const auto snap = make_gpu_probe_snapshot(/*vk_ok=*/false, /*timestamps_ok=*/false);
        const auto rows = build_gpu_result_rows(snap, nullptr);
        bool saw_vk_error = false;
        bool saw_no_fallback = false;
        for (const auto& r : rows) {
            saw_no_fallback |= r.value.find("no CPU fallback") != std::string::npos;
            if (r.value.find("VK_ERROR_INITIALIZATION_FAILED") != std::string::npos ||
                r.value.find("-3") != std::string::npos) {
                saw_vk_error = true;
            }
        }
        KB_EXPECT_TRUE(saw_vk_error);
        KB_EXPECT_TRUE(saw_no_fallback);
    }
}

KB_TEST(gpu_page_and_progress_view_render_cleanly_at_1280x720) {
    constexpr int kW = 1280;
    constexpr int kH = 720;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
    Canvas canvas(pixels.data(), kW, kH, kW);
    AppState state;
    state.active_page = PageId::Gpu;
    state.focus_zone = FocusZone::Content;
    const auto snap = make_gpu_probe_snapshot(true, true);

    render_app_frame(canvas, state, snap, nullptr, nullptr);
    const auto gpu_rows = build_gpu_result_rows(snap, nullptr).size();
    KB_EXPECT_TRUE(gpu_rows > 6U);
    KB_EXPECT_EQ(state.max_content_scroll, gpu_rows - 6U);
    KB_EXPECT_EQ(pixels[10 * kW + 10], palette::kBackground.to_abgr8888());

    // Progress view for GPU suite
    RunnerProgress prog{};
    prog.state = RunnerState::Measure;
    prog.profile = RunProfile::Quick;
    prog.current_test_id = "gpu.compute.fp32.fma";
    prog.current_test_name = "GPU Compute FP32 FMA";
    prog.completed_steps = 2U;
    prog.total_steps = 12U;
    state.benchmark_running = true;
    state.active_run_suite = "gpu";
    render_app_frame(canvas, state, snap, &prog, nullptr);
    KB_EXPECT_EQ(pixels[340 * kW + 400], palette::kSidebar.to_abgr8888());
}

KB_TEST(gpu_detail_rows_and_overview_card_show_graphics_metrics_spread_and_comparability_metadata) {
    const auto snap = make_gpu_probe_snapshot(/*vk_ok=*/true, /*timestamps_ok=*/true);
    BenchmarkReport rep{};
    rep.run_id = "gfx-ui-1";
    rep.probes = snap;
    rep.environment.operation_mode = OperationMode::Handheld;
    rep.environment.performance_mode = PerformanceMode::Normal;
    rep.suite = "gpu";
    rep.profile = RunProfile::Standard;
    rep.status = RunStatus::Completed;

    WorkloadResult gfx{};
    gfx.test_id = "gpu.graphics.pbr";
    gfx.display_name = "GPU Graphics Technical PBR";
    gfx.suite = "gpu";
    gfx.workload_version = "1.0";
    gfx.dataset_digest = "spv:0b220166e574+7fb33d9a3f44:1920x1080:s1";
    gfx.resolution = "1920x1080";
    gfx.precision = "rgba8_unorm_d32f";
    gfx.backend = "vulkan_ouncevk";
    gfx.timing_method = "vk_timestamp";
    gfx.profile = RunProfile::Standard;
    gfx.comparable = true;
    gfx.status = SubtestStatus::Completed;
    gfx.metrics.unit = "FPS";
    gfx.metrics.median_value = 88.5;
    gfx.metrics.cv_percent = 1.8;

    GraphicsWorkloadMeta gm{};
    gm.width = 1920U;
    gm.height = 1080U;
    gm.completed_frames = 30ULL;
    gm.median_frame_ns = 11'300'000ULL;
    gm.p95_frame_ns = 11'900'000ULL;
    gm.p99_frame_ns = 12'100'000ULL;
    gm.cpu_submit_median_ns = 420'000ULL;
    gm.gpu_exec_median_ns = 11'300'000ULL;
    gm.presentation_mode = "offscreen_only";
    gfx.graphics_meta = gm;
    rep.results.push_back(gfx);

    const auto rows = build_gpu_result_rows(snap, &rep);
    bool saw_gfx_metric = false;
    bool saw_timing_breakdown = false;
    bool saw_comparability_meta = false;
    for (const auto& r : rows) {
        if (r.label == "GPU Graphics Technical PBR" &&
            r.value.find("88.50 FPS") != std::string::npos &&
            r.value.find("CV 1.8%") != std::string::npos &&
            r.value.find("vk_timestamp") != std::string::npos &&
            r.value.find("1920x1080") != std::string::npos) {
            saw_gfx_metric = true;
        }
        if (r.label.find("Timing") != std::string::npos &&
            r.value.find("p95") != std::string::npos &&
            r.value.find("p99") != std::string::npos &&
            r.value.find("CPU") != std::string::npos) {
            saw_timing_breakdown = true;
        }
        if (r.label.find("Meta") != std::string::npos &&
            r.value.find("v1.0") != std::string::npos &&
            r.value.find("1920x1080") != std::string::npos &&
            r.value.find("rgba8_unorm_d32f") != std::string::npos &&
            r.value.find("vulkan_ouncevk") != std::string::npos &&
            r.value.find("vk_timestamp") != std::string::npos &&
            r.value.find("spv:0b220166e574") != std::string::npos) {
            saw_comparability_meta = true;
        }
    }
    KB_EXPECT_TRUE(saw_gfx_metric);
    KB_EXPECT_TRUE(saw_timing_breakdown);
    KB_EXPECT_TRUE(saw_comparability_meta);

    // Graphics FPS cannot masquerade as the fixed FP32 compute headline.
    constexpr int kW = 1280;
    constexpr int kH = 720;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
    Canvas canvas(pixels.data(), kW, kH, kW);
    AppState state;
    state.active_page = PageId::Overview;
    render_app_frame(canvas, state, snap, nullptr, &rep);

    // GPU Vulkan card is card index 2 (logical x=477..618, y=158..234 -> px=954..1236, py=316..468)
    bool saw_green_measured = false;
    for (int py = 370; py < 430; ++py) {
        for (int px = 970; px < 1180; ++px) {
            if (pixels[static_cast<std::size_t>(py) * kW + px] ==
                palette::kAccent.to_abgr8888()) {
                saw_green_measured = true;
                break;
            }
        }
        if (saw_green_measured) break;
    }
    KB_EXPECT_FALSE(saw_green_measured);
    KB_EXPECT_FALSE(build_overview_metrics(nullptr, &rep)[2].measured);
    WorkloadResult compute{};
    compute.test_id = "gpu.compute.fp32.fma";
    compute.suite = "gpu";
    compute.status = SubtestStatus::Completed;
    compute.metrics.unit = "GFLOP/s";
    compute.metrics.median_value = 412.5;
    rep.results.push_back(compute);
    KB_EXPECT_EQ(build_overview_metrics(nullptr, &rep)[2].value, "412.50");
    render_app_frame(canvas, state, snap, nullptr, &rep);
    saw_green_measured = false;
    for (int py = 370; py < 430; ++py) {
        for (int px = 970; px < 1180; ++px) {
            saw_green_measured |= pixels[static_cast<std::size_t>(py) * kW + px] ==
                                  palette::kAccent.to_abgr8888();
        }
    }
    KB_EXPECT_TRUE(saw_green_measured);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
