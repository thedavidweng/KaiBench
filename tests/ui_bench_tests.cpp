#include "test_runner.hpp"
#include "bench/runner.hpp"
#include "platform/system_probes.hpp"
#include "ui/app_state.hpp"
#include "ui/canvas.hpp"
#include "ui/renderer.hpp"

#include <vector>

namespace {

using namespace kaibench::bench;
using namespace kaibench::platform;
using namespace kaibench::ui;

namespace pal = kaibench::ui::palette;

SystemProbeSnapshot make_probe_fixture() {
    SystemProbeSnapshot snap{};
    snap.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000010000ULL, "svcGetInfo");
    snap.hos_version_raw = (20U << 16U);
    snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(4ULL * 1024ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.used_memory_bytes = ProbeValue<std::uint64_t>::ok(256ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(0x3FULL, "svcGetInfo");
    snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(0U, "svcGetCurrentProcessorNumber");
    snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Handheld, "appletGetOperationMode");
    snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apmGetPerformanceMode");
    snap.vulkan_available = true;
    snap.launch_context = classify_launch_context(snap);
    return snap;
}

BenchmarkReport make_completed_cpu_report() {
    BenchmarkReport rep{};
    rep.schema_version = "1.0";
    rep.run_id = "kb-ui-test-1";
    rep.suite = "cpu";
    rep.profile = RunProfile::Quick;
    rep.status = RunStatus::Completed;

    WorkloadResult sc{};
    sc.test_id = "cpu.neon.single";
    sc.display_name = "NEON SIMD FP32 (1T)";
    sc.thread_count = 1U;
    sc.status = SubtestStatus::Completed;
    sc.metrics.unit = "GFLOP/s";
    sc.metrics.median_value = 18.42;
    sc.metrics.cv_percent = 0.8;
    rep.results.push_back(sc);

    WorkloadResult mc{};
    mc.test_id = "cpu.neon.mt.6t";
    mc.display_name = "NEON SIMD Scaling (6T)";
    mc.thread_count = 6U;
    mc.status = SubtestStatus::Completed;
    mc.scaling_ratio = 5.4;
    mc.metrics.unit = "GFLOP/s";
    mc.metrics.median_value = 99.5;
    mc.metrics.cv_percent = 1.4;
    rep.results.push_back(mc);

    WorkloadResult zstd_skip{};
    zstd_skip.test_id = "cpu.zstd.compress.single";
    zstd_skip.display_name = "Zstd Compress L3 (1T)";
    zstd_skip.thread_count = 1U;
    zstd_skip.status = SubtestStatus::SkippedInsufficientMemory;
    zstd_skip.required_bytes = 64ULL * 1024ULL * 1024ULL;
    zstd_skip.available_bytes = 24ULL * 1024ULL * 1024ULL;
    zstd_skip.metrics.unit = "MiB/s";
    rep.results.push_back(zstd_skip);

    return rep;
}

KB_TEST(cpu_page_triggers_quick_and_standard_runs_and_blocks_plus_while_running) {
    AppState state;
    // Navigate to CPU page
    state.apply_buttons(NavButton::Left);
    state.apply_buttons(NavButton::Down);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.active_page, PageId::Cpu);

    // Move into content -> RunQuick is focused
    state.apply_buttons(NavButton::Right);
    KB_EXPECT_EQ(state.focus_zone, FocusZone::Content);
    KB_EXPECT_EQ(state.cpu_focus, CpuFocusItem::RunQuick);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.pending_run_request, std::optional<RunProfile>(RunProfile::Quick));
    state.pending_run_request.reset();

    // Move Right to RunStandard and trigger via A
    state.apply_buttons(NavButton::Right);
    KB_EXPECT_EQ(state.cpu_focus, CpuFocusItem::RunStandard);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.pending_run_request, std::optional<RunProfile>(RunProfile::Standard));
    state.pending_run_request.reset();

    // While benchmark_running is true: Plus must not exit, B must request cancel
    state.benchmark_running = true;
    state.apply_buttons(NavButton::Plus);
    KB_EXPECT_FALSE(state.should_exit);

    state.apply_buttons(NavButton::B);
    KB_EXPECT_TRUE(state.pending_cancel_request);
    KB_EXPECT_EQ(state.active_page, PageId::Cpu);
}

KB_TEST(cpu_detail_rows_expose_canonical_units_and_skip_status) {
    const SystemProbeSnapshot snap = make_probe_fixture();
    const BenchmarkReport rep = make_completed_cpu_report();
    const auto rows = build_cpu_result_rows(snap, &rep);

    bool saw_gflops = false;
    bool saw_scaling = false;
    bool saw_lowmem = false;
    for (const auto& r : rows) {
        if (r.label == "NEON SIMD FP32 (1T)" && r.value.find("GFLOP/s") != std::string::npos) {
            saw_gflops = true;
        }
        if (r.label == "NEON SIMD Scaling (6T)" && r.value.find("5.4x") != std::string::npos) {
            saw_scaling = true;
        }
        if (r.label == "Zstd Compress L3 (1T)" &&
            r.value.find("SKIPPED_INSUFFICIENT_MEMORY") != std::string::npos) {
            saw_lowmem = true;
        }
    }
    KB_EXPECT_TRUE(saw_gflops);
    KB_EXPECT_TRUE(saw_scaling);
    KB_EXPECT_TRUE(saw_lowmem);
}

KB_TEST(renders_progress_view_and_overview_measured_cards_without_errors) {
    constexpr int kW = 1280;
    constexpr int kH = 720;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
    Canvas canvas(pixels.data(), kW, kH, kW);
    AppState state;
    const SystemProbeSnapshot snap = make_probe_fixture();

    // 1. Active progress view renders dark canvas + progress card + cancel CTA
    RunnerProgress prog{};
    prog.state = RunnerState::Measure;
    prog.profile = RunProfile::Standard;
    prog.current_test_id = "cpu.neon.single";
    prog.current_test_name = "NEON SIMD FP32 (1T)";
    prog.completed_steps = 5U;
    prog.total_steps = 20U;
    prog.current_sample = 2U;
    prog.total_samples = 5U;
    prog.status_detail = "Measuring sample 2/5";
    state.benchmark_running = true;

    render_app_frame(canvas, state, snap, &prog, nullptr);
    KB_EXPECT_EQ(pixels[10 * kW + 10], pal::kHeaderBg.to_abgr8888());
    KB_EXPECT_EQ(pixels[340 * kW + 400], pal::kCardBg.to_abgr8888());

    // 2. Completed run renders Overview cards cleanly with Measured / Score pending
    state.benchmark_running = false;
    const BenchmarkReport rep = make_completed_cpu_report();
    render_app_frame(canvas, state, snap, nullptr, &rep);
    KB_EXPECT_EQ(pixels[530 * kW + 400], pal::kCtaBg.to_abgr8888());
}

KB_TEST(memory_page_triggers_quick_and_standard_runs_and_cancels_with_b) {
    AppState state;
    // Navigate to Memory page (index 3)
    state.apply_buttons(NavButton::Left);
    state.apply_buttons(NavButton::Down);
    state.apply_buttons(NavButton::Down);
    state.apply_buttons(NavButton::Down);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.active_page, PageId::Memory);

    // Move into content -> RunQuick is focused
    state.apply_buttons(NavButton::Right);
    KB_EXPECT_EQ(state.focus_zone, FocusZone::Content);
    KB_EXPECT_EQ(state.memory_focus, MemoryFocusItem::RunQuick);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.pending_run_request, std::optional<RunProfile>(RunProfile::Quick));
    KB_EXPECT_EQ(state.pending_run_suite, "memory");
    state.pending_run_request.reset();

    // Move Right to RunStandard and trigger via A
    state.apply_buttons(NavButton::Right);
    KB_EXPECT_EQ(state.memory_focus, MemoryFocusItem::RunStandard);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.pending_run_request, std::optional<RunProfile>(RunProfile::Standard));
    KB_EXPECT_EQ(state.pending_run_suite, "memory");
    state.pending_run_request.reset();

    // While benchmark_running is true: Plus must not exit, B must request cancel
    state.benchmark_running = true;
    state.apply_buttons(NavButton::Plus);
    KB_EXPECT_FALSE(state.should_exit);

    state.apply_buttons(NavButton::B);
    KB_EXPECT_TRUE(state.pending_cancel_request);
    KB_EXPECT_EQ(state.active_page, PageId::Memory);

    // Touch on Quick/Standard Memory buttons also sets memory suite
    state.benchmark_running = false;
    state.pending_cancel_request = false;
    state.pending_run_request.reset();
    state.apply_touch(TouchInput{true, 250, 125});
    KB_EXPECT_EQ(state.pending_run_request, std::optional<RunProfile>(RunProfile::Quick));
    KB_EXPECT_EQ(state.pending_run_suite, "memory");
    state.apply_touch(TouchInput{false, 0, 0});
    state.pending_run_request.reset();
    state.apply_touch(TouchInput{true, 450, 125});
    KB_EXPECT_EQ(state.pending_run_request, std::optional<RunProfile>(RunProfile::Standard));
    KB_EXPECT_EQ(state.pending_run_suite, "memory");
}

KB_TEST(memory_detail_rows_and_chart_render_bandwidth_latency_and_skip) {
    const SystemProbeSnapshot snap = make_probe_fixture();
    BenchmarkReport rep{};
    rep.schema_version = "1.0";
    rep.run_id = "kb-mem-ui-1";
    rep.suite = "memory";
    rep.profile = RunProfile::Quick;
    rep.status = RunStatus::Partial;

    WorkloadResult copy_res{};
    copy_res.test_id = "mem.seq.copy";
    copy_res.display_name = "Sequential Copy (32 MiB)";
    copy_res.suite = "memory";
    copy_res.status = SubtestStatus::Completed;
    copy_res.metrics.unit = "MiB/s";
    copy_res.metrics.median_value = 14200.5;
    copy_res.metrics.cv_percent = 1.1;
    copy_res.memory_meta = MemoryWorkloadMeta{
        64ULL * 1024ULL * 1024ULL,
        64U,
        "sequential_copy",
        "stream_dram",
        64ULL * 1024ULL * 1024ULL,
        128ULL * 1024ULL * 1024ULL,
        0ULL,
        std::nullopt,
        std::nullopt,
        std::nullopt,
        std::nullopt,
    };
    rep.results.push_back(copy_res);

    WorkloadResult lat_l1{};
    lat_l1.test_id = "mem.latency.16k";
    lat_l1.display_name = "Pointer Chase 16 KiB";
    lat_l1.suite = "memory";
    lat_l1.status = SubtestStatus::Completed;
    lat_l1.metrics.unit = "ns";
    lat_l1.metrics.median_value = 1.25;
    lat_l1.metrics.cv_percent = 0.5;
    lat_l1.memory_meta = MemoryWorkloadMeta{
        16ULL * 1024ULL, 64U, "dependent_random_chase", "sweep_point", 0ULL, 0ULL, 1310800ULL,
        25000ULL, 1663500ULL, 1638500ULL, 32ULL,
    };
    rep.results.push_back(lat_l1);

    WorkloadResult lat_dram{};
    lat_dram.test_id = "mem.latency.16m";
    lat_dram.display_name = "Pointer Chase 16 MiB";
    lat_dram.suite = "memory";
    lat_dram.status = SubtestStatus::Completed;
    lat_dram.metrics.unit = "ns";
    lat_dram.metrics.median_value = 72.4;
    lat_dram.metrics.cv_percent = 1.4;
    lat_dram.memory_meta = MemoryWorkloadMeta{
        16ULL * 1024ULL * 1024ULL, 64U, "dependent_random_chase", "sweep_point", 0ULL, 0ULL, 262160ULL,
        15000ULL, 18995384ULL, 18980384ULL, 32ULL,
    };
    rep.results.push_back(lat_dram);

    WorkloadResult lat_skip{};
    lat_skip.test_id = "mem.latency.64m";
    lat_skip.display_name = "Pointer Chase 64 MiB";
    lat_skip.suite = "memory";
    lat_skip.status = SubtestStatus::SkippedInsufficientMemory;
    lat_skip.required_bytes = 68ULL * 1024ULL * 1024ULL;
    lat_skip.available_bytes = 50ULL * 1024ULL * 1024ULL;
    lat_skip.metrics.unit = "ns";
    lat_skip.memory_meta = MemoryWorkloadMeta{
        64ULL * 1024ULL * 1024ULL, 64U, "dependent_random_chase", "sweep_point", 0ULL, 0ULL, 262160ULL,
        std::nullopt, std::nullopt, std::nullopt, std::nullopt,
    };
    rep.results.push_back(lat_skip);

    rep.inferences.push_back(CacheTransitionInference{
        "cache_regime_transition_1",
        16ULL * 1024ULL,
        16ULL * 1024ULL * 1024ULL,
        1.25,
        72.4,
        57.92,
        "Inferred transition 16 KiB (1.25 ns) -> 16 MiB (72.40 ns, 57.92x)",
    });

    const auto rows = build_memory_result_rows(snap, &rep);
    bool saw_copy_accounting = false;
    bool saw_latency_ns = false;
    bool saw_lowmem_skip = false;
    bool saw_inference = false;
    for (const auto& r : rows) {
        if (r.label == "Sequential Copy (32 MiB)" &&
            r.value.find("MiB/s") != std::string::npos &&
            r.value.find("payload") != std::string::npos &&
            r.value.find("bus") != std::string::npos) {
            saw_copy_accounting = true;
        }
        if (r.label == "Pointer Chase 16 KiB" && r.value.find("ns") != std::string::npos) {
            saw_latency_ns = true;
        }
        if (r.label == "Pointer Chase 64 MiB" &&
            r.value.find("SKIPPED_INSUFFICIENT_MEMORY") != std::string::npos) {
            saw_lowmem_skip = true;
        }
        if (r.label == "Cache Inference [1]" && r.value.find("Inferred") != std::string::npos) {
            saw_inference = true;
        }
    }
    KB_EXPECT_TRUE(saw_copy_accounting);
    KB_EXPECT_TRUE(saw_latency_ns);
    KB_EXPECT_TRUE(saw_lowmem_skip);
    KB_EXPECT_TRUE(saw_inference);

    // Render Memory page with latency chart at 1280x720 and verify chart bars appear
    constexpr int kW = 1280;
    constexpr int kH = 720;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
    Canvas canvas(pixels.data(), kW, kH, kW);
    AppState state;
    state.active_page = PageId::Memory;
    state.focus_zone = FocusZone::Content;
    render_app_frame(canvas, state, snap, nullptr, &rep);

    bool found_green_bar = false;
    bool found_warn_skip_bar = false;
    // Chart logical region x=180..610, y=155..214 -> physical x=360..1220, y=310..428
    for (int py = 310; py < 428; ++py) {
        for (int px = 360; px < 1220; ++px) {
            const std::uint32_t c = pixels[static_cast<std::size_t>(py) * kW + px];
            if (c == pal::kContextDotGreen.to_abgr8888()) found_green_bar = true;
            if (c == pal::kContextDotWarn.to_abgr8888()) found_warn_skip_bar = true;
        }
    }
    KB_EXPECT_TRUE(found_green_bar);
    KB_EXPECT_TRUE(found_warn_skip_bar);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
