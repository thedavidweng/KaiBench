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

}  // namespace

int main() {
    return kaibench::test::run_all();
}
