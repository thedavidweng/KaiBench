#include "test_runner.hpp"
#include "platform/system_probes.hpp"
#include "report/comparison.hpp"
#include "report/report_store.hpp"
#include "ui/app_state.hpp"
#include "ui/canvas.hpp"
#include "ui/renderer.hpp"

#include <string>
#include <vector>

namespace {

using namespace kaibench::bench;
using namespace kaibench::platform;
using namespace kaibench::report;
using namespace kaibench::ui;

SystemProbeSnapshot make_ui_snap(bool vk_ok) {
    SystemProbeSnapshot snap{};
    snap.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000010000ULL, "svcGetInfo");
    snap.hos_version_raw = (20U << 16U);
    snap.hos_is_kaihen = true;
    snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(4ULL * 1024ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.used_memory_bytes = ProbeValue<std::uint64_t>::ok(256ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(0x3FULL, "svcGetInfo");
    snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(0U, "svcGetCurrentProcessorNumber");
    snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Handheld, "appletGetOperationMode");
    snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apmGetPerformanceMode");
    snap.vulkan_available = vk_ok;
    snap.vk_init_result = vk_ok ? 0 : -3;
    snap.launch_context = classify_launch_context(snap);
    return snap;
}

SavedReportEntry make_saved_entry(const std::string& run_id,
                                  const std::string& utc,
                                  std::uint64_t epoch_s,
                                  RunProfile profile,
                                  RunStatus status,
                                  LaunchContextKind ctx,
                                  OperationMode op_mode,
                                  double fp32_val,
                                  double lat_ns,
                                  const std::string& timing_method) {
    SavedReportEntry ent{};
    ent.file_name = run_id + ".json";
    ent.file_path = "/tmp/" + ent.file_name;
    ent.sort_epoch_s = epoch_s;
    ent.display_datetime = utc;

    BenchmarkReport& rep = ent.report;
    rep.schema_version = "1.0";
    rep.run_id = run_id;
    rep.suite = "full";
    rep.profile = profile;
    rep.status = status;
    rep.created_at_utc = utc;
    rep.created_at_epoch_s = epoch_s;
    rep.environment.operation_mode = op_mode;
    rep.environment.performance_mode = PerformanceMode::Normal;
    rep.environment.firmware_version = "20.0.0";
    rep.probes.operation_mode = ProbeValue<OperationMode>::ok(op_mode, "applet");
    rep.probes.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apm");
    rep.probes.firmware_version = ProbeValue<std::string>::ok("20.0.0", "setsys");
    rep.probes.launch_context.kind = ctx;
    rep.probes.program_id = ProbeValue<std::uint64_t>::ok(
        ctx == LaunchContextKind::Ns2Native ? 0x0400000000010000ULL : 0x0100000000010000ULL,
        "svcGetInfo");

    WorkloadResult cpu{};
    cpu.test_id = "cpu.fp32.single";
    cpu.display_name = "Scalar FP32 (1T)";
    cpu.suite = "cpu";
    cpu.workload_version = "1.0";
    cpu.dataset_digest = "fp32-v1";
    cpu.precision = "fp32";
    cpu.backend = "scalar";
    cpu.timing_method = "arm_cntpct";
    cpu.profile = profile;
    cpu.workload_mode = "single_core";
    cpu.thread_count = 1U;
    cpu.comparable = true;
    cpu.status = SubtestStatus::Completed;
    cpu.metrics.unit = "GFLOP/s";
    cpu.metrics.work_unit = "flops";
    cpu.metrics.median_value = fp32_val;
    rep.results.push_back(cpu);

    WorkloadResult lat{};
    lat.test_id = "mem.latency.16m";
    lat.display_name = "Pointer Chase 16 MiB";
    lat.suite = "memory";
    lat.workload_version = "1.0";
    lat.dataset_digest = "sattolo-16m";
    lat.precision = "latency_ns";
    lat.backend = "pointer_chase_batched";
    lat.timing_method = "arm_cntpct";
    lat.profile = profile;
    lat.workload_mode = "single_core";
    lat.thread_count = 1U;
    lat.comparable = true;
    lat.status = SubtestStatus::Completed;
    lat.metrics.unit = "ns";
    lat.metrics.work_unit = "steps";
    lat.metrics.median_value = lat_ns;
    rep.results.push_back(lat);

    WorkloadResult gpu{};
    gpu.test_id = "gpu.compute.fp32.fma";
    gpu.display_name = "GPU Compute FP32 FMA";
    gpu.suite = "gpu";
    gpu.workload_version = "1.0";
    gpu.dataset_digest = "spv:fp32";
    gpu.precision = "fp32";
    gpu.backend = "vulkan_ouncevk";
    gpu.timing_method = timing_method;
    gpu.profile = profile;
    gpu.workload_mode = "offscreen_compute";
    gpu.thread_count = 1U;
    gpu.comparable = true;
    gpu.status = SubtestStatus::Completed;
    gpu.metrics.unit = "GFLOP/s";
    gpu.metrics.work_unit = "flops";
    gpu.metrics.median_value = 350.0;
    rep.results.push_back(gpu);

    return ent;
}

KB_TEST(overview_supports_quick_and_standard_full_benchmark_and_honest_partial_cards) {
    AppState state;
    KB_EXPECT_EQ(state.overview_profile, RunProfile::Standard);

    // Default A opens the warning; explicit Start queues the performance suite.
    state.apply_buttons(NavButton::A);
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
    state.apply_buttons(NavButton::Right);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.pending_run_suite, "full");
    KB_EXPECT_EQ(state.pending_run_request, std::optional<RunProfile>(RunProfile::Standard));
    state.pending_run_request.reset();

    // Pressing X toggles Overview profile to Quick
    state.apply_buttons(NavButton::X);
    KB_EXPECT_EQ(state.overview_profile, RunProfile::Quick);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
    state.apply_buttons(NavButton::Right);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.pending_run_suite, "full");
    KB_EXPECT_EQ(state.pending_run_request, std::optional<RunProfile>(RunProfile::Quick));
    state.pending_run_request.reset();

    // Render Overview with a partial full report (CPU ok, GPU Unsupported)
    BenchmarkReport partial{};
    partial.suite = "full";
    partial.profile = RunProfile::Quick;
    partial.status = RunStatus::Partial;

    WorkloadResult sc{};
    sc.test_id = "cpu.int.single";
    sc.suite = "cpu";
    sc.thread_count = 1U;
    sc.workload_mode = "single_core";
    sc.status = SubtestStatus::Completed;
    sc.metrics.median_value = 12.0;
    partial.results.push_back(sc);

    WorkloadResult mc{};
    mc.test_id = "cpu.int.mt.max";
    mc.suite = "cpu";
    mc.thread_count = 3U;
    mc.workload_mode = "max_permitted_cores";
    mc.status = SubtestStatus::Completed;
    mc.metrics.median_value = 33.0;
    partial.results.push_back(mc);

    WorkloadResult gpu{};
    gpu.test_id = "gpu.compute.fp32.fma";
    gpu.suite = "gpu";
    gpu.status = SubtestStatus::Unsupported;
    partial.results.push_back(gpu);

    constexpr int kW = 1280;
    constexpr int kH = 720;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
    Canvas canvas(pixels.data(), kW, kH, kW);
    const auto snap = make_ui_snap(/*vk_ok=*/false);
    partial.probes = snap;
    partial.environment.operation_mode = OperationMode::Handheld;
    partial.environment.performance_mode = PerformanceMode::Normal;
    render_app_frame(canvas, state, snap, nullptr, &partial);

    // Single-Core shows the numeric result; unsupported GPU never shows a valid number.
    bool card0_green = false;
    bool card2_green = false;
    for (int py = 370; py < 430; ++py) {
        for (int px = 360; px < 600; ++px) {
            if (pixels[static_cast<std::size_t>(py) * kW + px] == palette::kAccent.to_abgr8888()) {
                card0_green = true;
            }
        }
        for (int px = 960; px < 1200; ++px) {
            if (pixels[static_cast<std::size_t>(py) * kW + px] == palette::kAccent.to_abgr8888()) {
                card2_green = true;
            }
        }
    }
    KB_EXPECT_TRUE(card0_green);
    KB_EXPECT_FALSE(card2_green);
}

KB_TEST(history_list_selection_comparison_navigation_and_scoped_clear_confirm_work) {
    std::vector<SavedReportEntry> entries = {
        make_saved_entry("kb-20261127-120000-0002",
                         "2026-11-27 12:00:00Z",
                         1795780800ULL,
                         RunProfile::Standard,
                         RunStatus::Completed,
                         LaunchContextKind::Ns2Native,
                         OperationMode::Handheld,
                         20.0,
                         50.0,
                         "vk_timestamp"),
        make_saved_entry("kb-20261127-110000-0001",
                         "2026-11-27 11:00:00Z",
                         1795777200ULL,
                         RunProfile::Standard,
                         RunStatus::Partial,
                         LaunchContextKind::Ns1Compat,
                         OperationMode::Handheld,
                         10.0,
                         100.0,
                         "wall_clock_fence"),
    };

    const auto rows = build_history_list_rows(entries, "kb-20261127-120000-0002", "kb-20261127-110000-0001");
    KB_EXPECT_EQ(rows.size(), 2U);
    KB_EXPECT_TRUE(rows[0].label.find("[A]") != std::string::npos);
    KB_EXPECT_TRUE(rows[0].label.find("0x0400000000010000") != std::string::npos);
    KB_EXPECT_TRUE(rows[1].label.find("0x0100000000010000") != std::string::npos);
    KB_EXPECT_TRUE(rows[0].value.find("standard") != std::string::npos);
    KB_EXPECT_TRUE(rows[0].value.find("ns2_native") != std::string::npos);
    KB_EXPECT_TRUE(rows[0].value.find("completed") != std::string::npos);
    KB_EXPECT_TRUE(rows[1].label.find("[B]") != std::string::npos);
    KB_EXPECT_TRUE(rows[1].value.find("ns1_compat") != std::string::npos);
    KB_EXPECT_TRUE(rows[1].value.find("partial") != std::string::npos);

    const ReportComparison cmp = compare_reports(entries[0].report, entries[1].report);
    const auto cmp_rows = build_comparison_rows(cmp);
    bool saw_lower_is_better = false;
    bool saw_incomparable_gpu = false;
    bool saw_partial_note = false;
    for (const auto& r : cmp_rows) {
        if (r.label == "Pointer Chase 16 MiB" &&
            r.value.find("lower is better") != std::string::npos &&
            r.value.find("2.00x") != std::string::npos) {
            saw_lower_is_better = true;
        }
        if (r.label == "GPU Compute FP32 FMA" &&
            r.value.find("INCOMPARABLE") != std::string::npos &&
            r.value.find("timing_method") != std::string::npos) {
            saw_incomparable_gpu = true;
        }
        if (r.value.find("Partial/cancelled") != std::string::npos) {
            saw_partial_note = true;
        }
    }
    KB_EXPECT_TRUE(saw_lower_is_better);
    KB_EXPECT_TRUE(saw_incomparable_gpu);
    KB_EXPECT_TRUE(saw_partial_note);

    // Controller navigation into History -> select A & B -> open Compare -> Back -> Clear Confirm
    AppState state;
    state.set_history_run_ids({"kb-20261127-120000-0002", "kb-20261127-110000-0001"});

    // Sidebar -> History (index 6)
    state.apply_buttons(NavButton::Left);
    for (int i = 0; i < 6; ++i) state.apply_buttons(NavButton::Down);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.active_page, PageId::History);

    // Enter History content -> RunsList cursor 0
    state.apply_buttons(NavButton::Right);
    KB_EXPECT_EQ(state.focus_zone, FocusZone::Content);
    KB_EXPECT_EQ(state.history_focus, HistoryFocusItem::RunsList);

    // Select run 0 as A, down to run 1, select as B
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.selected_run_a_id, "kb-20261127-120000-0002");
    state.apply_buttons(NavButton::Down);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.selected_run_b_id, "kb-20261127-110000-0001");

    // Up twice to Compare button and press A to enter Compare mode
    state.apply_buttons(NavButton::Up);
    state.apply_buttons(NavButton::Up);
    KB_EXPECT_EQ(state.history_focus, HistoryFocusItem::CompareBtn);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.history_view_mode, HistoryViewMode::Compare);

    // Render Compare view at 1280x720
    constexpr int kW = 1280;
    constexpr int kH = 720;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
    Canvas canvas(pixels.data(), kW, kH, kW);
    const auto snap = make_ui_snap(true);
    render_app_frame(canvas, state, snap, nullptr, &entries[0].report, &entries);
    KB_EXPECT_EQ(pixels[10 * kW + 10], palette::kBackground.to_abgr8888());

    // B exits Compare view back to History list
    state.apply_buttons(NavButton::B);
    KB_EXPECT_EQ(state.history_view_mode, HistoryViewMode::List);

    // Move Right to Clear button -> A opens explicit confirmation -> B cancels -> A confirms
    state.apply_buttons(NavButton::Right);
    KB_EXPECT_EQ(state.history_focus, HistoryFocusItem::ClearBtn);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_TRUE(state.confirm_clear_history);
    KB_EXPECT_FALSE(state.pending_clear_history);

    state.apply_buttons(NavButton::B);
    KB_EXPECT_FALSE(state.confirm_clear_history);
    KB_EXPECT_FALSE(state.pending_clear_history);

    state.apply_buttons(NavButton::A);
    KB_EXPECT_TRUE(state.confirm_clear_history);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_FALSE(state.confirm_clear_history);
    KB_EXPECT_TRUE(state.pending_clear_history);
}

KB_TEST(history_touch_selects_runs_opens_comparison_and_toggles_overview_profile) {
    AppState state;
    // Touch Overview profile subtitle strip (y=300) -> toggles to Quick
    state.apply_touch(TouchInput{true, 300, 300});
    KB_EXPECT_EQ(state.overview_profile, RunProfile::Quick);
    state.apply_touch(TouchInput{false, 0, 0});

    // Touch History sidebar row (index 6 -> y = 60 + 6*28 + 10 = 238)
    state.set_history_run_ids({"run-a", "run-b"});
    state.apply_touch(TouchInput{true, 60, 238});
    KB_EXPECT_EQ(state.active_page, PageId::History);
    state.apply_touch(TouchInput{false, 0, 0});

    // Tap row 0 (y=185) and row 1 (y=209)
    state.apply_touch(TouchInput{true, 300, 185});
    state.apply_touch(TouchInput{false, 0, 0});
    state.apply_touch(TouchInput{true, 300, 209});
    state.apply_touch(TouchInput{false, 0, 0});
    KB_EXPECT_EQ(state.selected_run_a_id, "run-a");
    KB_EXPECT_EQ(state.selected_run_b_id, "run-b");

    // Tap Compare A vs B button (x=250, y=125)
    state.apply_touch(TouchInput{true, 250, 125});
    KB_EXPECT_EQ(state.history_view_mode, HistoryViewMode::Compare);
    state.apply_touch(TouchInput{false, 0, 0});

    // Tap Back (B) pill (x=560, y=72)
    state.apply_touch(TouchInput{true, 560, 72});
    KB_EXPECT_EQ(state.history_view_mode, HistoryViewMode::List);
}

KB_TEST(storage_and_stress_test_pages_show_honest_p1_planned_states_with_zero_fake_metrics) {
    const auto snap = make_ui_snap(true);

    const auto storage_rows = build_storage_placeholder_rows();
    KB_EXPECT_TRUE(storage_rows.size() >= 2U);
    KB_EXPECT_TRUE(storage_rows[0].value.find("Not implemented") != std::string::npos);
    KB_EXPECT_TRUE(storage_rows[1].value.find("Not implemented") != std::string::npos);
    for (const auto& r : storage_rows) {
        KB_EXPECT_TRUE(r.value.find("MiB/s") == std::string::npos);
        KB_EXPECT_TRUE(r.value.find("IOPS") == std::string::npos);
    }

    const auto stress_rows = build_stress_test_placeholder_rows(snap);
    KB_EXPECT_TRUE(stress_rows.size() >= 2U);
    bool saw_unimplemented_load = false;
    bool saw_real_temp_status = false;
    for (const auto& r : stress_rows) {
        if (r.label == "Sustained Load" && r.value.find("Not implemented in P0") != std::string::npos) {
            saw_unimplemented_load = true;
        }
        if (r.label == "SoC Temp" &&
            (r.value.find("Unavailable") != std::string::npos ||
             r.value.find("Unsupported") != std::string::npos)) {
            saw_real_temp_status = true;
        }
    }
    KB_EXPECT_TRUE(saw_unimplemented_load);
    KB_EXPECT_TRUE(saw_real_temp_status);

    // Verify rendering Storage and Stress Test pages works cleanly without errors
    constexpr int kW = 1280;
    constexpr int kH = 720;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
    Canvas canvas(pixels.data(), kW, kH, kW);
    AppState state;
    state.active_page = PageId::Storage;
    render_app_frame(canvas, state, snap);
    KB_EXPECT_EQ(pixels[10 * kW + 10], palette::kBackground.to_abgr8888());

    state.active_page = PageId::StressTest;
    render_app_frame(canvas, state, snap);
    KB_EXPECT_EQ(pixels[10 * kW + 10], palette::kBackground.to_abgr8888());
}

KB_TEST(render_history_page_does_not_mutate_history_ids_or_view_mode) {
    constexpr int kW = 1280;
    constexpr int kH = 720;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
    Canvas canvas(pixels.data(), kW, kH, kW);
    const auto snap = make_ui_snap(true);

    std::vector<SavedReportEntry> entries = {
        make_saved_entry("run-1", "2026-11-27 12:00:00Z", 1795780800ULL,
                         RunProfile::Standard, RunStatus::Completed,
                         LaunchContextKind::Ns2Native, OperationMode::Handheld,
                         20.0, 50.0, "vk_timestamp"),
    };

    AppState state;
    state.active_page = PageId::History;
    state.history_view_mode = HistoryViewMode::Compare;
    state.selected_run_a_id = "run-1";
    state.selected_run_b_id = "missing-run";
    state.history_run_ids = {"stale-id"};

    render_app_frame(canvas, state, snap, nullptr, nullptr, &entries);
    KB_EXPECT_EQ(state.history_run_ids.size(), 1U);
    KB_EXPECT_EQ(state.history_run_ids[0], "stale-id");
    KB_EXPECT_EQ(state.history_view_mode, HistoryViewMode::Compare);

    // State transitions are owned by AppState::set_history_run_ids
    state.set_history_run_ids({"run-1"});
    KB_EXPECT_EQ(state.history_run_ids[0], "run-1");
    KB_EXPECT_EQ(state.selected_run_b_id, "");
    KB_EXPECT_EQ(state.history_view_mode, HistoryViewMode::List);
}

KB_TEST(recent_unsaved_run_stays_visible_after_another_suite_finishes) {
    RecentSuiteReports recent;
    auto cpu = std::make_shared<BenchmarkReport>();
    cpu->suite = "cpu";
    auto gpu = std::make_shared<BenchmarkReport>();
    gpu->suite = "gpu";
    gpu->status = RunStatus::Cancelled;
    recent.remember(cpu);
    recent.remember(gpu);
    KB_EXPECT_EQ(recent.cpu.get(), cpu.get());
    KB_EXPECT_EQ(recent.gpu.get(), gpu.get());
    KB_EXPECT_TRUE(recent.memory == nullptr);
}

KB_TEST(overview_compare_entry_supports_controller_and_touch_without_starting_a_run) {
    AppState state{};
    state.apply_buttons(NavButton::Right);
    KB_EXPECT_EQ(state.overview_focus, OverviewFocusItem::Compare);
    state.apply_buttons(NavButton::Left);
    KB_EXPECT_EQ(state.overview_focus, OverviewFocusItem::BenchmarkCta);
    state.apply_buttons(NavButton::Right);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.active_page, PageId::History);
    KB_EXPECT_EQ(state.focus_zone, FocusZone::Content);
    KB_EXPECT_FALSE(state.benchmark_confirmation.has_value());
    KB_EXPECT_FALSE(state.pending_run_request.has_value());

    state = AppState{};
    state.apply_buttons(NavButton::Y);
    KB_EXPECT_EQ(state.active_page, PageId::History);
    state = AppState{};
    state.apply_touch({true, 550, 265});
    KB_EXPECT_EQ(state.active_page, PageId::History);
    KB_EXPECT_FALSE(state.benchmark_confirmation.has_value());
}

KB_TEST(comparison_starts_with_headline_metrics_and_keeps_actual_gpu_values_ahead_of_caps) {
    auto a = make_saved_entry("a", "2026-01-01", 1, RunProfile::Standard, RunStatus::Completed,
                             LaunchContextKind::Ns2Native, OperationMode::Handheld, 20, 50, "vk_timestamp");
    auto b = a;
    b.report.run_id = "b";
    const auto rows = build_comparison_rows(compare_reports(a.report, b.report));
    KB_EXPECT_EQ(rows.front().label, "GPU Compute FP32 FMA");
    KB_EXPECT_TRUE(rows.front().value.find("A 350.00 vs B 350.00 GFLOP/s") != std::string::npos);
    const auto gpu_rows = build_gpu_result_rows(make_ui_snap(true), &a.report);
    KB_EXPECT_EQ(gpu_rows[0].label, "Last GPU Run");
    KB_EXPECT_EQ(gpu_rows[1].label, "GPU Compute FP32 FMA");
}

KB_TEST(reactivating_history_keeps_the_selected_row_visible) {
    AppState state{};
    state.active_page = PageId::History;
    std::vector<std::string> reports;
    for (int index = 0; index < 10; ++index) reports.push_back("run-" + std::to_string(index));
    state.set_history_run_ids(std::move(reports));
    for (int index = 0; index < 8; ++index) state.apply_buttons(NavButton::Down);
    KB_EXPECT_EQ(state.history_cursor, 8U);

    state.apply_buttons(NavButton::B);
    state.apply_buttons(NavButton::A);
    state.apply_buttons(NavButton::Right);
    KB_EXPECT_TRUE(state.history_cursor >= state.content_scroll);
    KB_EXPECT_TRUE(state.history_cursor < state.content_scroll + 6U);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.selected_run_a_id, "run-8");
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
