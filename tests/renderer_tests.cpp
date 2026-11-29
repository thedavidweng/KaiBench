#include "test_runner.hpp"
#include "platform/host_profile.hpp"
#include "platform/system_probes.hpp"
#include "ui/app_state.hpp"
#include "ui/canvas.hpp"
#include "ui/font.hpp"
#include "ui/renderer.hpp"

#include <cstdlib>
#include <fstream>
#include <limits>
#include <vector>

namespace {

using kaibench::platform::LaunchContextKind;
using kaibench::platform::OperationMode;
using kaibench::platform::PerformanceMode;
using kaibench::platform::ProbeStatus;
using kaibench::platform::ProbeValue;
using kaibench::platform::SystemProbeSnapshot;
using kaibench::platform::classify_launch_context;
using kaibench::ui::AppState;
using kaibench::ui::Canvas;
using kaibench::ui::PageId;
using kaibench::ui::build_system_info_rows;
using kaibench::ui::render_app_frame;

namespace pal = kaibench::ui::palette;

SystemProbeSnapshot make_overview_fixture(bool known_ns2) {
    SystemProbeSnapshot snap{};
    if (known_ns2) {
        snap.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000010000ULL, "svcGetInfo");
        snap.hos_version_raw = (20U << 16U);
        snap.hos_is_kaihen = true;
        snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(4ULL * 1024ULL * 1024ULL * 1024ULL, "svcGetInfo");
        snap.used_memory_bytes = ProbeValue<std::uint64_t>::ok(256ULL * 1024ULL * 1024ULL, "svcGetInfo");
        snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(0x3FULL, "svcGetInfo");
        snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(0U, "svcGetCurrentProcessorNumber");
        snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Handheld, "appletGetOperationMode");
        snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apmGetPerformanceMode");
        snap.vulkan_available = true;
        snap.vk_device_name = "Switch 2 OunceVK";
        snap.vk_api_version = (1U << 22U) | (3U << 12U);
        snap.vk_device_count = 1U;
    } else {
        snap.program_id = ProbeValue<std::uint64_t>::failed(
            ProbeStatus::Failed, 0xF001U, "svcGetInfo", "ProgramId denied");
        snap.soc_temp_mc = ProbeValue<std::int32_t>::failed(
            ProbeStatus::Unsupported, 0x4A01U, "tsSessionGetTemperature", "Unsupported");
        snap.vulkan_available = false;
        snap.vk_init_result = -3;
    }
    snap.launch_context = classify_launch_context(snap);
    return snap;
}

bool rect_contains_color(const std::vector<std::uint32_t>& pixels,
                         int width,
                         int x0,
                         int y0,
                         int x1,
                         int y1,
                         std::uint32_t abgr) {
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            if (pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                       static_cast<std::size_t>(x)] == abgr) {
                return true;
            }
        }
    }
    return false;
}

KB_TEST(renders_1280x720_overview_matching_approved_layout_and_palette) {
    constexpr int kW = 1280;
    constexpr int kH = 720;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
    Canvas canvas(pixels.data(), kW, kH, kW);
    AppState state;
    const SystemProbeSnapshot snap = make_overview_fixture(/*known_ns2=*/true);

    render_app_frame(canvas, state, snap);

    // Horizon header: plain background with a white rule at logical y=48 (py=96)
    KB_EXPECT_EQ(pixels[10 * kW + 10], pal::kBackground.to_abgr8888());
    KB_EXPECT_EQ(pixels[96 * kW + 640], pal::kHeaderRule.to_abgr8888());

    // Active Overview item: accent bar (logical x=18..20, y=66..81) on the sidebar fill
    KB_EXPECT_EQ(pixels[140 * kW + 37], pal::kAccent.to_abgr8888());
    KB_EXPECT_EQ(pixels[140 * kW + 250], pal::kSidebar.to_abgr8888());

    // Accent context dot at logical (188, 129) -> physical (376, 258)
    KB_EXPECT_EQ(pixels[258 * kW + 376], pal::kAccent.to_abgr8888());

    // Three summary tiles (y=158..234 -> py=316..468) with primary text "—"
    for (int i = 0; i < 3; ++i) {
        const int px_card = (175 + i * 151) * 2;
        KB_EXPECT_EQ(pixels[340 * kW + px_card + 10], pal::kSidebar.to_abgr8888());
        KB_EXPECT_TRUE(rect_contains_color(
            pixels, kW, px_card + 20, 360, px_card + 100, 420, pal::kTextPrimary.to_abgr8888()));
    }

    // Focused CTA (logical y=246..285 -> py=492..570): Horizon cursor fill inside a cyan frame
    KB_EXPECT_EQ(pixels[530 * kW + 400], pal::kHighlightBg.to_abgr8888());
    KB_EXPECT_EQ(pixels[530 * kW + 351], pal::kHighlight.to_abgr8888());
    // Footer rule at logical y=323 -> py=646
    KB_EXPECT_EQ(pixels[646 * kW + 100], pal::kHeaderRule.to_abgr8888());

    // Optional visual inspection dump when KAIBENCH_DUMP_OVERVIEW_PPM is set
    if (const char* dump_path = std::getenv("KAIBENCH_DUMP_OVERVIEW_PPM")) {
        std::ofstream ofs(dump_path, std::ios::binary);
        if (!ofs) throw std::runtime_error("Cannot open screenshot " + std::string(dump_path));
        ofs << "P6\n" << kW << " " << kH << "\n255\n";
        for (const std::uint32_t abgr : pixels) {
            const char rgb[3] = {
                static_cast<char>(abgr & 0xFFU),
                static_cast<char>((abgr >> 8U) & 0xFFU),
                static_cast<char>((abgr >> 16U) & 0xFFU),
            };
            ofs.write(rgb, 3);
        }
        ofs.close();
        if (!ofs) throw std::runtime_error("Cannot write screenshot " + std::string(dump_path));
    }
}

KB_TEST(overview_displays_the_measured_number_instead_of_a_score_placeholder) {
    constexpr int width = 1280, height = 720;
    std::vector<std::uint32_t> actual(width * height, 0U);
    Canvas canvas(actual.data(), width, height, width);
    auto snap = make_overview_fixture(true);
    kaibench::bench::BenchmarkReport report{};
    report.suite = "full";
    report.probes = snap;
    report.environment.operation_mode = OperationMode::Handheld;
    report.environment.performance_mode = PerformanceMode::Normal;
    report.status = kaibench::bench::RunStatus::Completed;
    kaibench::bench::WorkloadResult result{};
    result.test_id = "cpu.int.single";
    result.suite = "cpu";
    result.status = kaibench::bench::SubtestStatus::Completed;
    result.metrics.median_value = 1.26820048873;
    result.metrics.unit = "GOPS";
    report.results.push_back(result);
    AppState state;
    render_app_frame(canvas, state, snap, nullptr, &report);

    auto expected = actual;
    Canvas expected_canvas(expected.data(), width, height, width);
    expected_canvas.fill_logical_rect(187, 186, 118, 20, pal::kSidebar);
    kaibench::ui::draw_text(expected_canvas, 187, 186, "1.27", 14, pal::kAccent);
    bool matches_number = true;
    for (int y = 372; y < 412; ++y) {
        for (int x = 374; x < 610; ++x) {
            const auto index = static_cast<std::size_t>(y * width + x);
            if (actual[index] != expected[index]) matches_number = false;
        }
    }
    KB_EXPECT_TRUE(matches_number);
}

KB_TEST(unknown_launch_context_renders_warning_dot_and_system_info_rows_preserve_errors) {
    constexpr int kW = 1280;
    constexpr int kH = 720;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
    Canvas canvas(pixels.data(), kW, kH, kW);
    AppState state;
    const SystemProbeSnapshot snap = make_overview_fixture(/*known_ns2=*/false);
    KB_EXPECT_EQ(snap.launch_context.kind, LaunchContextKind::Unknown);

    render_app_frame(canvas, state, snap);
    KB_EXPECT_EQ(pixels[258 * kW + 376], pal::kWarning.to_abgr8888());

    // Switch to System Info and verify error rows and scroll bounds
    state.active_page = PageId::SystemInfo;
    render_app_frame(canvas, state, snap);
    KB_EXPECT_TRUE(state.max_content_scroll > 0U);

    const auto rows = build_system_info_rows(snap);
    bool saw_program_id_rc = false;
    for (const auto& r : rows) {
        if (r.label == "Program ID" && r.value.find("0x0000F001") != std::string::npos) {
            saw_program_id_rc = true;
        }
    }
    KB_EXPECT_TRUE(saw_program_id_rc);
}

KB_TEST(overview_uses_fixed_workloads_and_preserves_partial_cancelled_and_invalid_states) {
    using namespace kaibench::bench;
    using kaibench::ui::build_overview_metrics;
    BenchmarkReport report{};
    report.status = RunStatus::Cancelled;
    WorkloadResult result{};
    result.test_id = "cpu.int.single";
    result.status = SubtestStatus::Completed;
    result.metrics.median_value = 1.2682;
    result.metrics.unit = "GOPS";
    result.suite = "cpu";
    report.results.push_back(result);
    result.test_id = "cpu.int.mt.max";
    result.workload_mode = "max_permitted_cores";
    result.thread_count = 6U;
    result.metrics.median_value = 7.39955;
    report.results.push_back(result);
    result.test_id = "gpu.compute.fp32.fma";
    result.suite = "gpu";
    result.metrics.unit = "GFLOP/s";
    result.metrics.median_value = 1513.6598;
    report.results.push_back(result);
    auto cards = build_overview_metrics(&report, &report);
    KB_EXPECT_EQ(cards[0].value, "1.27");
    KB_EXPECT_EQ(cards[0].detail, "GOPS \xC2\xB7 ALU \xC2\xB7 1T");
    KB_EXPECT_EQ(cards[1].value, "7.40");
    KB_EXPECT_TRUE(cards[1].detail.find("6T") != std::string::npos);
    KB_EXPECT_EQ(cards[2].value, "1513.66");
    KB_EXPECT_EQ(cards[2].detail, "GFLOP/s \xC2\xB7 FP32");

    // Another GPU workload is not a replacement for the named FP32 metric.
    report.results[2].test_id = "gpu.compute.fp16.fma";
    cards = build_overview_metrics(&report, &report);
    KB_EXPECT_FALSE(cards[2].measured);
    KB_EXPECT_EQ(cards[2].detail, "Cancelled");
    report.results[0].metrics.median_value = std::numeric_limits<double>::infinity();
    report.results[1].status = SubtestStatus::SkippedInsufficientMemory;
    cards = build_overview_metrics(&report, nullptr);
    KB_EXPECT_FALSE(cards[0].measured);
    KB_EXPECT_EQ(cards[0].detail, "Invalid measurement");
    KB_EXPECT_EQ(cards[1].detail, "Skipped (Low Mem)");
    KB_EXPECT_EQ(cards[2].detail, "Not tested");
}

KB_TEST(current_host_results_survive_relaunch_without_leaking_another_hosts_measurements) {
    using namespace kaibench::bench;
    using namespace kaibench::report;
    using kaibench::ui::find_current_host_report;
    auto snap = make_overview_fixture(true);
    BenchmarkReport host_a{};
    host_a.suite = "full";
    host_a.probes = snap;
    host_a.environment.operation_mode = OperationMode::Handheld;
    host_a.environment.performance_mode = PerformanceMode::Normal;
    auto host_b = host_a;
    host_b.probes.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000020000ULL, "svcGetInfo");
    std::vector<SavedReportEntry> history(2);
    history[0].report = host_b;
    history[1].report = host_a;
    KB_EXPECT_EQ(find_current_host_report("cpu", snap, &host_b, nullptr, &history), &history[1].report);
    KB_EXPECT_EQ(find_current_host_report("gpu", snap, nullptr, nullptr, &history), &history[1].report);
    history.resize(1);
    KB_EXPECT_TRUE(find_current_host_report("cpu", snap, &host_b, &host_b, &history) == nullptr);
    KB_EXPECT_EQ(find_current_host_report("cpu", snap, &host_a, nullptr, &history), &host_a);
    snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Docked, "applet");
    KB_EXPECT_TRUE(find_current_host_report("cpu", snap, &host_a, nullptr, &history) == nullptr);
    snap = make_overview_fixture(false);
    KB_EXPECT_TRUE(find_current_host_report("cpu", snap, &host_a, nullptr, &history) == nullptr);
}

KB_TEST(host_profile_rows_group_observations_and_keep_unknown_distinct_from_zero) {
    using kaibench::platform::HostProfile;
    using kaibench::ui::build_host_profile_rows;
    const auto empty = build_host_profile_rows(nullptr);
    KB_EXPECT_EQ(empty.size(), 1U);
    KB_EXPECT_TRUE(empty[0].value.find("0.0") == std::string::npos);

    HostProfile profile{};
    profile.title_name = "Example";
    profile.title_identity_status = "ok";
    profile.program_id = "0x0400000000010000";
    profile.post_init.physical_memory_bytes =
        ProbeValue<std::uint64_t>::ok(4ULL * 1024ULL * 1024ULL * 1024ULL, "svcGetInfo");
    profile.post_init.stack.status = ProbeStatus::Ok;
    profile.post_init.stack.probe_complete = true;
    profile.post_init.stack.size = 4ULL * 1024ULL * 1024ULL;
    profile.post_init.stack.mapped_bytes = 2ULL * 1024ULL * 1024ULL;
    profile.post_init.stack.unmapped_bytes = 2ULL * 1024ULL * 1024ULL;
    profile.post_init.stack.largest_contiguous_unmapped_bytes = 2ULL * 1024ULL * 1024ULL;
    profile.post_init.stack.aligned_free_span_bytes = 0ULL;
    profile.graphics.egl_gles_status = "unsupported";
    const auto rows = build_host_profile_rows(&profile);
    const auto find = [&](const std::string& label) -> const kaibench::ui::InfoRow* {
        for (const auto& row : rows) {
            if (row.label == label) {
                return &row;
            }
        }
        return nullptr;
    };
    for (const char* category : {"Host identity", "CPU & threads", "Physical memory", "Virtual memory",
                                 "Kernel resources", "Graphics & runtime", "Allocation test",
                                 "Early startup", "Later snapshots"}) {
        KB_EXPECT_TRUE(find(category) != nullptr);
    }
    const auto* budget = find("Process budget");
    KB_EXPECT_TRUE(budget != nullptr && budget->is_ok);
    KB_EXPECT_TRUE(budget->value.find("MiB") != std::string::npos);
    const auto* used = find("Used");
    KB_EXPECT_TRUE(used != nullptr && used->is_warning);
    KB_EXPECT_TRUE(used->value.find("0.0 MiB") == std::string::npos);
    const auto* stack = find("Stack region · Size");
    KB_EXPECT_TRUE(stack != nullptr);
    KB_EXPECT_EQ(stack->value, std::string("4.0 MiB"));
    const auto* aligned = find("Stack region · Aligned free span");
    KB_EXPECT_TRUE(aligned != nullptr);
    KB_EXPECT_EQ(aligned->value, std::string("0.0 MiB"));
    const auto* egl = find("EGL/OpenGL ES");
    KB_EXPECT_TRUE(egl != nullptr);
    KB_EXPECT_EQ(egl->value, std::string("unsupported"));
    KB_EXPECT_FALSE(egl->is_ok);
    KB_EXPECT_FALSE(egl->is_warning);
    bool saw_not_tested = false;
    for (const auto& row : rows) {
        if (row.value == "not_tested") {
            saw_not_tested = true;
        }
    }
    KB_EXPECT_TRUE(saw_not_tested);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
