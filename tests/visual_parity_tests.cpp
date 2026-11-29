#include "test_runner.hpp"
#include "compiled_shaders.hpp"
#include "i18n/strings.hpp"
#include "platform/system_probes.hpp"
#include "report/comparison.hpp"
#include "report/report_store.hpp"
#include "ui/app_state.hpp"
#include "ui/canvas.hpp"
#include "ui/font.hpp"
#include "ui/renderer.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace kaibench::bench;
using namespace kaibench::gpu;
using namespace kaibench::platform;
using namespace kaibench::report;
using namespace kaibench::ui;

namespace pal = kaibench::ui::palette;

void maybe_dump_ppm(const std::string& name,
                    int width,
                    int height,
                    const std::vector<std::uint32_t>& pixels) {
    const char* dir = std::getenv("KAIBENCH_DUMP_SCREENSHOTS_DIR");
    if (dir == nullptr || dir[0] == '\0') {
        return;
    }
    const std::filesystem::path out_dir(dir);
    std::filesystem::create_directories(out_dir);
    const std::filesystem::path path = out_dir / (name + ".ppm");
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) throw std::runtime_error("Cannot open screenshot " + path.string());
    ofs << "P6\n" << width << " " << height << "\n255\n";
    for (const std::uint32_t abgr : pixels) {
        const char rgb[3] = {
            static_cast<char>(abgr & 0xFFU),
            static_cast<char>((abgr >> 8U) & 0xFFU),
            static_cast<char>((abgr >> 16U) & 0xFFU),
        };
        ofs.write(rgb, 3);
    }
    ofs.close();
    if (!ofs) throw std::runtime_error("Cannot write screenshot " + path.string());
}

SystemProbeSnapshot make_ns2_probe_snapshot(OperationMode op_mode, bool vk_ok) {
    SystemProbeSnapshot snap{};
    snap.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000010000ULL, "svcGetInfo");
    snap.is_application = ProbeValue<bool>::ok(true, "svcGetInfo");
    snap.hos_version_raw = (20U << 16U);
    snap.hos_is_kaihen = true;
    snap.firmware_version = ProbeValue<std::string>::ok("20.0.0", "setsysGetFirmwareVersion");
    snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(4ULL * 1024ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.used_memory_bytes = ProbeValue<std::uint64_t>::ok(256ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.heap_override_size_bytes = ProbeValue<std::uint64_t>::ok(2ULL * 1024ULL * 1024ULL * 1024ULL, "env");
    snap.allocator_total_bytes = ProbeValue<std::uint64_t>::ok(512ULL * 1024ULL * 1024ULL, "mallinfo");
    snap.allocator_free_bytes = ProbeValue<std::uint64_t>::ok(440ULL * 1024ULL * 1024ULL, "mallinfo");
    snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(0x3FULL, "svcGetInfo");
    snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(0U, "svcGetCurrentProcessorNumber");
    snap.tick_freq_hz = ProbeValue<std::uint64_t>::ok(31250000ULL, "armGetSystemTickFreq");
    snap.operation_mode = ProbeValue<OperationMode>::ok(op_mode, "appletGetOperationMode");
    snap.performance_mode = ProbeValue<PerformanceMode>::ok(
        op_mode == OperationMode::Docked ? PerformanceMode::Boost : PerformanceMode::Normal,
        "apmGetPerformanceMode");
    snap.cpu_clock_hz = ProbeValue<std::uint32_t>::ok(1020000000U, "clkrst");
    snap.gpu_clock_hz = ProbeValue<std::uint32_t>::ok(561000000U, "clkrst");
    snap.emc_clock_hz = ProbeValue<std::uint32_t>::ok(2133000000U, "clkrst");
    snap.soc_temp_mc = ProbeValue<std::int32_t>::ok(42500, "tsSessionGetTemperature");
    snap.pcb_temp_mc = ProbeValue<std::int32_t>::ok(36000, "tsSessionGetTemperature");

    VulkanCapabilityReport caps{};
    caps.available = vk_ok;
    caps.init_result = vk_ok ? 0 : -3;
    if (vk_ok) {
        caps.device_count = 1U;
        caps.device_api_version = (1U << 22U) | (3U << 12U);
        caps.device_type = VulkanDeviceType::IntegratedGpu;
        caps.device_name = "NVIDIA Tegra T239 (OunceVK)";
        caps.driver_name = "OunceVK";
        caps.driver_info = "26.2.2";
        caps.conformance_version = "1.3.0.0";
        caps.is_unified_memory = true;
        caps.memory_budget_ext_supported = true;
        caps.features.shader_float16 = true;
        caps.features.storage_buffer_16bit_access = true;
        caps.selected_compute_queue_family = 0U;
        caps.selected_graphics_queue_family = 0U;
        caps.timestamp_valid_bits = 64U;
        caps.graphics_timestamp_valid_bits = 64U;
        caps.timestamp_period_ns = 1.0f;
        caps.timestamps_supported = true;
        caps.graphics_timestamps_supported = true;
        caps.recommended_timing_method = "vk_timestamp";
        caps.graphics_recommended_timing_method = "vk_timestamp";
        VulkanMemoryHeapInfo h0{};
        h0.heap_index = 0U;
        h0.is_device_local = true;
        h0.capacity_bytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
        h0.budget_bytes = 5ULL * 1024ULL * 1024ULL * 1024ULL;
        h0.usage_bytes = 256ULL * 1024ULL * 1024ULL;
        caps.memory_heaps.push_back(h0);
        snap.vulkan_available = true;
        snap.vk_device_count = 1U;
        snap.vk_api_version = caps.device_api_version;
        snap.vk_device_name = caps.device_name;
    } else {
        caps.fatal_error = VulkanErrorRecord{
            "vulkan", -3, format_vk_result(-3), "Vulkan service unavailable", "vkCreateInstance"};
        snap.vulkan_available = false;
        snap.vk_init_result = -3;
    }
    snap.gpu_capabilities = caps;
    snap.launch_context = classify_launch_context(snap);
    return snap;
}

BenchmarkReport make_rich_full_report() {
    BenchmarkReport rep{};
    rep.schema_version = "1.0";
    rep.run_id = "kb-parity-0001";
    rep.suite = "full";
    rep.profile = RunProfile::Standard;
    rep.status = RunStatus::Partial;
    rep.build_info.app_version = "0.1.0";
    rep.build_info.target = "ns2";
    rep.build_info.compiler = "GCC 15.2.0";
    rep.probes = make_ns2_probe_snapshot(OperationMode::Handheld, true);
    rep.environment.operation_mode = OperationMode::Handheld;
    rep.environment.performance_mode = PerformanceMode::Normal;

    auto add_cpu = [&](const char* id, const char* name, std::uint32_t threads, double val,
                       const char* unit, double cv, std::optional<double> ratio,
                       SubtestStatus st = SubtestStatus::Completed) {
        WorkloadResult r{};
        r.test_id = id;
        r.display_name = name;
        r.suite = "cpu";
        r.workload_version = "1.0";
        r.dataset_digest = "cpu-v1";
        r.precision = "fp32";
        r.backend = threads > 1U ? "pthread" : "scalar";
        r.timing_method = "arm_cntpct";
        r.profile = RunProfile::Standard;
        r.workload_mode = threads > 1U ? "max_permitted_cores" : "single_core";
        r.thread_count = threads;
        r.status = st;
        r.comparable = (st == SubtestStatus::Completed);
        r.metrics.unit = unit;
        if (st == SubtestStatus::Completed) {
            r.metrics.median_value = val;
            r.metrics.cv_percent = cv;
            r.scaling_ratio = ratio;
        } else {
            r.required_bytes = 64ULL * 1024ULL * 1024ULL;
            r.available_bytes = 28ULL * 1024ULL * 1024ULL;
        }
        rep.results.push_back(r);
    };

    add_cpu("cpu.int.single", "Integer ALU Mix (1T)", 1U, 14.85, "GOPS", 0.6, std::nullopt);
    add_cpu("cpu.neon.single", "NEON SIMD FP32 (1T)", 1U, 19.42, "GFLOP/s", 0.9, std::nullopt);
    add_cpu("cpu.sha256.single", "SHA-256 Digest (1T)", 1U, 1180.0, "MiB/s", 1.1, std::nullopt);
    add_cpu("cpu.zstd.compress.single", "Zstd Compress L3 (1T)", 1U, 0.0, "MiB/s", 0.0, std::nullopt,
            SubtestStatus::SkippedInsufficientMemory);
    add_cpu("cpu.int.mt.max", "Integer ALU Mix (6T)", 6U, 78.60, "GOPS", 1.8, 5.29);

    // Memory bandwidth & 13-point latency sweep
    WorkloadResult mem_bw{};
    mem_bw.test_id = "mem.seq.copy";
    mem_bw.display_name = "Sequential Copy (32 MiB)";
    mem_bw.suite = "memory";
    mem_bw.workload_version = "1.0";
    mem_bw.dataset_digest = "mem-copy-32m";
    mem_bw.precision = "bytes";
    mem_bw.backend = "memcpy";
    mem_bw.timing_method = "arm_cntpct";
    mem_bw.profile = RunProfile::Standard;
    mem_bw.workload_mode = "single_core";
    mem_bw.thread_count = 1U;
    mem_bw.status = SubtestStatus::Completed;
    mem_bw.comparable = true;
    mem_bw.metrics.unit = "MiB/s";
    mem_bw.metrics.median_value = 18420.0;
    mem_bw.metrics.cv_percent = 1.2;
    mem_bw.memory_meta = MemoryWorkloadMeta{
        32ULL * 1024ULL * 1024ULL, 64U, "sequential_copy", "dram",
        32ULL * 1024ULL * 1024ULL, 64ULL * 1024ULL * 1024ULL, 0ULL,
        std::nullopt, std::nullopt, std::nullopt, std::nullopt};
    rep.results.push_back(mem_bw);

    const std::pair<std::uint64_t, double> sweep_pts[] = {
        {16ULL * 1024ULL, 1.1},        {32ULL * 1024ULL, 1.2},
        {64ULL * 1024ULL, 1.4},        {128ULL * 1024ULL, 2.8},
        {256ULL * 1024ULL, 3.6},       {512ULL * 1024ULL, 4.9},
        {1ULL * 1024ULL * 1024ULL, 8.5},  {2ULL * 1024ULL * 1024ULL, 14.2},
        {4ULL * 1024ULL * 1024ULL, 22.0}, {8ULL * 1024ULL * 1024ULL, 58.0},
        {16ULL * 1024ULL * 1024ULL, 74.5},{32ULL * 1024ULL * 1024ULL, 79.1},
        {64ULL * 1024ULL * 1024ULL, 0.0},
    };
    for (std::size_t i = 0; i < std::size(sweep_pts); ++i) {
        const bool skip = (sweep_pts[i].first == 64ULL * 1024ULL * 1024ULL);
        WorkloadResult pt{};
        pt.test_id = "mem.latency." + std::to_string(i);
        pt.display_name = "Pointer Chase " + std::to_string(sweep_pts[i].first / 1024ULL) + " KiB";
        pt.suite = "memory";
        pt.workload_version = "1.0";
        pt.dataset_digest = "sattolo";
        pt.precision = "latency_ns";
        pt.backend = "pointer_chase_batched";
        pt.timing_method = "arm_cntpct";
        pt.profile = RunProfile::Standard;
        pt.workload_mode = "single_core";
        pt.thread_count = 1U;
        pt.status = skip ? SubtestStatus::SkippedInsufficientMemory : SubtestStatus::Completed;
        pt.comparable = !skip;
        pt.required_bytes = sweep_pts[i].first;
        pt.available_bytes = 48ULL * 1024ULL * 1024ULL;
        pt.metrics.unit = "ns";
        if (!skip) {
            pt.metrics.median_value = sweep_pts[i].second;
            pt.metrics.cv_percent = 1.0;
        }
        pt.memory_meta = MemoryWorkloadMeta{
            sweep_pts[i].first, 64U, "dependent_random_chase", "sweep_point",
            0ULL, 0ULL, 500000ULL, 22000ULL, 5000000ULL, 4978000ULL, 32ULL};
        rep.results.push_back(pt);
    }
    rep.inferences.push_back(CacheTransitionInference{
        "cache_regime_transition_1", 4ULL * 1024ULL * 1024ULL, 8ULL * 1024ULL * 1024ULL,
        22.0, 58.0, 2.64, "Inferred transition 4 MiB (22.0 ns) -> 8 MiB (58.0 ns, 2.64x)"});

    WorkloadResult gpu_c{};
    gpu_c.test_id = "gpu.compute.fp32.fma";
    gpu_c.display_name = "GPU Compute FP32 FMA";
    gpu_c.suite = "gpu";
    gpu_c.workload_version = "1.0";
    gpu_c.dataset_digest = "spv:65f3136a0408:s1";
    gpu_c.precision = "fp32";
    gpu_c.backend = "vulkan_ouncevk";
    gpu_c.timing_method = "vk_timestamp";
    gpu_c.profile = RunProfile::Standard;
    gpu_c.workload_mode = "offscreen_compute";
    gpu_c.comparable = true;
    gpu_c.status = SubtestStatus::Completed;
    gpu_c.metrics.unit = "GFLOP/s";
    gpu_c.metrics.median_value = 412.5;
    gpu_c.metrics.cv_percent = 1.6;
    rep.results.push_back(gpu_c);

    WorkloadResult gpu_g{};
    gpu_g.test_id = "gpu.graphics.pbr";
    gpu_g.display_name = "GPU Graphics Technical PBR";
    gpu_g.suite = "gpu";
    gpu_g.workload_version = "1.0";
    gpu_g.dataset_digest = "spv:0b220166e574+7fb33d9a3f44:1920x1080:s1";
    gpu_g.resolution = "1920x1080";
    gpu_g.precision = "rgba8_unorm_d32f";
    gpu_g.backend = "vulkan_ouncevk";
    gpu_g.timing_method = "vk_timestamp";
    gpu_g.profile = RunProfile::Standard;
    gpu_g.workload_mode = "offscreen_graphics";
    gpu_g.comparable = true;
    gpu_g.status = SubtestStatus::Completed;
    gpu_g.metrics.unit = "FPS";
    gpu_g.metrics.median_value = 94.2;
    gpu_g.metrics.cv_percent = 1.9;
    GraphicsWorkloadMeta gm{};
    gm.width = 1920U;
    gm.height = 1080U;
    gm.completed_frames = 30ULL;
    gm.median_frame_ns = 10'610'000ULL;
    gm.p95_frame_ns = 11'150'000ULL;
    gm.p99_frame_ns = 11'420'000ULL;
    gm.cpu_submit_median_ns = 410'000ULL;
    gm.gpu_exec_median_ns = 10'610'000ULL;
    gm.presentation_mode = "offscreen_only";
    gpu_g.graphics_meta = gm;
    rep.results.push_back(gpu_g);

    return rep;
}

bool region_has_non_bg_color(const std::vector<std::uint32_t>& pixels,
                              int width,
                              int x0,
                              int y0,
                              int x1,
                              int y1,
                              std::uint32_t expected_bg) {
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            if (pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                       static_cast<std::size_t>(x)] != expected_bg) {
                return true;
            }
        }
    }
    return false;
}

KB_TEST(visual_parity_captures_all_states_at_720p_and_1080p_without_overflow) {
    const auto ns2_handheld = make_ns2_probe_snapshot(OperationMode::Handheld, /*vk_ok=*/true);
    const auto ns2_docked = make_ns2_probe_snapshot(OperationMode::Docked, /*vk_ok=*/true);
    const auto rich_report = make_rich_full_report();

    // 1. 1280x720 Overview Idle (matches design/overview.png)
    {
        constexpr int W = 1280, H = 720;
        std::vector<std::uint32_t> px(static_cast<std::size_t>(W * H), 0U);
        Canvas canvas(px.data(), W, H, W);
        canvas.set_display_dimensions_px(W, H);
        AppState st;
        render_app_frame(canvas, st, ns2_handheld);
        maybe_dump_ppm("01_overview_idle_1280x720", W, H, px);

        // Sidebar fill ends at logical x=158 (px=316); content starts on the plain background
        KB_EXPECT_EQ(px[200 * W + 314], pal::kSidebar.to_abgr8888());
        KB_EXPECT_EQ(px[200 * W + 318], pal::kBackground.to_abgr8888());
        // Verify right margin beyond x=618 (px=1240..1278) stays clean canvas bg
        KB_EXPECT_FALSE(region_has_non_bg_color(
            px, W, 1242, 100, 1278, 640, pal::kBackground.to_abgr8888()));
    }

    // 2. 1920x1080 Docked Scaling Overview Idle
    {
        constexpr int W = 1920, H = 1080;
        std::vector<std::uint32_t> px(static_cast<std::size_t>(W * H), 0U);
        Canvas canvas(px.data(), W, H, W);
        canvas.set_display_dimensions_px(W, H);
        AppState st;
        render_app_frame(canvas, st, ns2_docked);
        maybe_dump_ppm("02_overview_docked_1920x1080", W, H, px);

        KB_EXPECT_EQ(px[20 * W + 20], pal::kBackground.to_abgr8888());
        KB_EXPECT_EQ(px[144 * W + 960], pal::kHeaderRule.to_abgr8888());
        KB_EXPECT_EQ(px[969 * W + 300], pal::kHeaderRule.to_abgr8888());
        KB_EXPECT_FALSE(region_has_non_bg_color(
            px, W, 1860, 160, 1916, 960, pal::kBackground.to_abgr8888()));
    }

    // 3. Overview Measured State + Sidebar Focus Distinct from Active Page
    {
        constexpr int W = 1280, H = 720;
        std::vector<std::uint32_t> px(static_cast<std::size_t>(W * H), 0U);
        Canvas canvas(px.data(), W, H, W);
        AppState st;
        st.focus_zone = FocusZone::Sidebar;
        st.focused_nav_index = 6U;  // History focused while Overview remains active
        render_app_frame(canvas, st, ns2_handheld, nullptr, &rich_report);
        maybe_dump_ppm("03_overview_measured_sidebar_focus", W, H, px);

        // Active Overview keeps its accent bar (logical x=18..20, y=66..81)
        KB_EXPECT_EQ(px[140 * W + 37], pal::kAccent.to_abgr8888());
        // Focused History row (y=228..255 -> py=456..510) has the cyan frame at logical x=11..13 (px=22..25)
        KB_EXPECT_EQ(px[480 * W + 23], pal::kHighlight.to_abgr8888());
        KB_EXPECT_EQ(px[480 * W + 260], pal::kHighlightBg.to_abgr8888());
    }

    // 4. Progress & Cancel Requested View
    {
        constexpr int W = 1280, H = 720;
        std::vector<std::uint32_t> px(static_cast<std::size_t>(W * H), 0U);
        Canvas canvas(px.data(), W, H, W);
        AppState st;
        st.benchmark_running = true;
        st.active_run_suite = "full";
        RunnerProgress prog{};
        prog.state = RunnerState::Measure;
        prog.profile = RunProfile::Standard;
        prog.current_test_name = "GPU Graphics Technical PBR";
        prog.completed_steps = 11U;
        prog.total_steps = 20U;
        prog.status_detail = "Measuring frame batch 3/5";
        render_app_frame(canvas, st, ns2_handheld, &prog, nullptr);
        maybe_dump_ppm("04_progress_running", W, H, px);

        prog.cancel_requested = true;
        render_app_frame(canvas, st, ns2_handheld, &prog, nullptr);
        maybe_dump_ppm("05_progress_cancelling", W, H, px);
        KB_EXPECT_EQ(px[258 * W + 376], pal::kWarning.to_abgr8888());
    }

    // 5. CPU, Memory (13-point chart), GPU (OunceVK + unavailable), Storage, Stress Test, System Info
    {
        constexpr int W = 1280, H = 720;
        std::vector<std::uint32_t> px(static_cast<std::size_t>(W * H), 0U);
        Canvas canvas(px.data(), W, H, W);
        canvas.set_display_dimensions_px(W, H);
        AppState st;
        st.focus_zone = FocusZone::Content;

        st.active_page = PageId::Cpu;
        render_app_frame(canvas, st, ns2_handheld, nullptr, &rich_report);
        maybe_dump_ppm("06_cpu_detail", W, H, px);

        st.active_page = PageId::Memory;
        render_app_frame(canvas, st, ns2_handheld, nullptr, &rich_report);
        maybe_dump_ppm("07_memory_detail_chart", W, H, px);

        st.active_page = PageId::Gpu;
        render_app_frame(canvas, st, ns2_handheld, nullptr, &rich_report);
        maybe_dump_ppm("08_gpu_detail_vulkan", W, H, px);

        const auto no_vk = make_ns2_probe_snapshot(OperationMode::Handheld, /*vk_ok=*/false);
        render_app_frame(canvas, st, no_vk, nullptr, nullptr);
        maybe_dump_ppm("09_gpu_detail_unavailable", W, H, px);

        st.active_page = PageId::Storage;
        render_app_frame(canvas, st, ns2_handheld);
        maybe_dump_ppm("10_storage_planned", W, H, px);

        st.active_page = PageId::StressTest;
        render_app_frame(canvas, st, ns2_handheld);
        maybe_dump_ppm("11_stress_test_planned", W, H, px);

        st.active_page = PageId::SystemInfo;
        render_app_frame(canvas, st, ns2_handheld);
        maybe_dump_ppm("12_system_info", W, H, px);

        st.active_page = PageId::HostProfile;
        st.cta_notice.clear();
        render_app_frame(canvas, st, ns2_handheld);
        maybe_dump_ppm("24_host_profile", W, H, px);

        BenchmarkReport host_report{};
        host_report.suite = "host_profile";
        host_report.status = RunStatus::Completed;
        HostProfile profile{};
        profile.program_id = "0x0400000000010000";
        profile.title_name = "Example Title";
        profile.title_identity_status = "ok";
        profile.application_version = "1.0.0";
        profile.application_version_status = "ok";
        profile.launch_context = "ns2_native";
        profile.launch_context_status = "ok";
        profile.console_generation = "ns2";
        profile.post_init.physical_memory_bytes =
            ProbeValue<std::uint64_t>::ok(4ULL * 1024ULL * 1024ULL * 1024ULL, "svcGetInfo");
        profile.post_init.physical_memory_used_bytes =
            ProbeValue<std::uint64_t>::ok(512ULL * 1024ULL * 1024ULL, "svcGetInfo");
        profile.post_init.core_count = ProbeValue<std::uint32_t>::ok(6U, "derived");
        profile.post_init.stack.status = ProbeStatus::Ok;
        profile.post_init.stack.probe_complete = true;
        profile.post_init.stack.size = 2048ULL * 1024ULL * 1024ULL;
        profile.post_init.stack.mapped_bytes = 64ULL * 1024ULL * 1024ULL;
        profile.post_init.stack.unmapped_bytes = 1984ULL * 1024ULL * 1024ULL;
        profile.post_init.stack.largest_contiguous_unmapped_bytes = 1536ULL * 1024ULL * 1024ULL;
        profile.post_init.stack.aligned_free_span_bytes = 1536ULL * 1024ULL * 1024ULL;
        host_report.host_profile = std::move(profile);
        render_app_frame(canvas, st, ns2_handheld, nullptr, &host_report);
        maybe_dump_ppm("25_host_profile_detail", W, H, px);
    }

    // 6. History List + A/B Compare View
    {
        constexpr int W = 1280, H = 720;
        std::vector<std::uint32_t> px(static_cast<std::size_t>(W * H), 0U);
        Canvas canvas(px.data(), W, H, W);

        SavedReportEntry a{};
        a.file_name = "run-a.json";
        a.display_datetime = "2026-11-27 12:00:00Z";
        a.report = rich_report;
        a.report.run_id = "kb-20261127-120000-0002";
        a.report.status = RunStatus::Completed;
        a.report.probes = ns2_handheld;
        a.report.environment.operation_mode = OperationMode::Handheld;
        a.report.environment.performance_mode = PerformanceMode::Normal;
        a.report.environment.firmware_version = "20.0.0";

        SavedReportEntry b = a;
        b.file_name = "run-b.json";
        b.display_datetime = "2026-11-27 11:30:00Z";
        b.report.run_id = "kb-20261127-113000-0001";
        b.report.status = RunStatus::Partial;
        b.report.probes.launch_context.kind = LaunchContextKind::Ns1Compat;
        b.report.results.back().timing_method = "wall_clock_fence";
        b.report.results[0].metrics.median_value = 12.10;

        std::vector<SavedReportEntry> hist = {a, b};
        AppState st;
        st.active_page = PageId::History;
        st.focus_zone = FocusZone::Content;
        st.history_focus = HistoryFocusItem::CompareBtn;
        st.set_history_run_ids({a.report.run_id, b.report.run_id});
        st.selected_run_a_id = a.report.run_id;
        st.selected_run_b_id = b.report.run_id;
        render_app_frame(canvas, st, ns2_handheld, nullptr, &rich_report, &hist);
        maybe_dump_ppm("13_history_list", W, H, px);

        st.history_view_mode = HistoryViewMode::Compare;
        render_app_frame(canvas, st, ns2_handheld, nullptr, &rich_report, &hist);
        maybe_dump_ppm("14_history_compare", W, H, px);
    }

    // 7. Edge Case: Long Title/Device Strings + Missing Telemetry Clipping Check
    {
        constexpr int W = 1280, H = 720;
        std::vector<std::uint32_t> px(static_cast<std::size_t>(W * H), 0U);
        Canvas canvas(px.data(), W, H, W);
        SystemProbeSnapshot edge{};
        edge.program_id = ProbeValue<std::uint64_t>::failed(
            ProbeStatus::Failed, 0xDEAD0001U, "svcGetInfo",
            "VeryLongServiceErrorDescriptionExceedingCardBoundsForClippingTest");
        edge.soc_temp_mc = ProbeValue<std::int32_t>::failed(
            ProbeStatus::Unsupported, 0x4A01U, "ts", "SensorUnavailable");
        edge.vulkan_available = true;
        edge.vk_device_count = 1U;
        edge.vk_device_name = "UltraLongHypotheticalGPUDeviceNameStringThatMustBeClippedWithEllipsis";
        edge.launch_context.kind = LaunchContextKind::Unknown;
        edge.launch_context.evidence = {
            "conflict: extremely long diagnostic evidence string that must clip cleanly without overflowing the right margin"
        };

        AppState st;
        st.active_page = PageId::SystemInfo;
        st.content_scroll = 9U;  // Scroll to bottom rows to exercise Vulkan & Evidence clipping
        render_app_frame(canvas, st, edge);
        maybe_dump_ppm("15_edge_long_clipping", W, H, px);

        // Assert zero pixels drawn outside right content boundary x=618 (px=1236)
        KB_EXPECT_FALSE(region_has_non_bg_color(
            px, W, 1242, 100, 1278, 640, pal::kBackground.to_abgr8888()));
    }
}

KB_TEST(every_language_renders_every_state_without_overflowing_the_right_margin) {
    namespace i18n = kaibench::i18n;
    struct RestoreEnglish {
        ~RestoreEnglish() { i18n::set_language(i18n::Language::En); }
    } restore;

    const auto snap = make_ns2_probe_snapshot(OperationMode::Handheld, /*vk_ok=*/true);
    const auto no_vk = make_ns2_probe_snapshot(OperationMode::Handheld, /*vk_ok=*/false);
    const auto rich_report = make_rich_full_report();

    SavedReportEntry a{};
    a.file_name = "run-a.json";
    a.display_datetime = "2026-11-27 12:00:00Z";
    a.report = rich_report;
    a.report.run_id = "kb-20261127-120000-0002";
    a.report.status = RunStatus::Completed;
    SavedReportEntry b = a;
    b.file_name = "run-b.json";
    b.display_datetime = "2026-11-27 11:30:00Z";
    b.report.run_id = "kb-20261127-113000-0001";
    b.report.status = RunStatus::Partial;
    b.report.probes.launch_context.kind = LaunchContextKind::Ns1Compat;
    b.report.results.back().timing_method = "wall_clock_fence";
    b.report.results[0].metrics.median_value = 12.10;
    const std::vector<SavedReportEntry> hist = {a, b};

    constexpr int W = 1280, H = 720;
    std::vector<std::uint32_t> px(static_cast<std::size_t>(W * H), 0U);
    Canvas canvas(px.data(), W, H, W);
    const std::uint32_t bg = pal::kBackground.to_abgr8888();

    for (std::size_t li = 0; li < i18n::kLanguageCount; ++li) {
        const auto lang = static_cast<i18n::Language>(li);
        i18n::set_language(lang);
        const std::string prefix = std::string("i18n_") + i18n::language_tag(lang) + "_";
        int shot = 0;
        const auto capture = [&](const char* name) {
            maybe_dump_ppm(prefix + std::to_string(++shot) + "_" + name, W, H, px);
            KB_EXPECT_FALSE(region_has_non_bg_color(px, W, 1242, 100, 1278, 640, bg));
            // Long footer hint labels must not run past the left margin.
            KB_EXPECT_FALSE(region_has_non_bg_color(px, W, 0, 650, 20, 700, bg));
        };

        AppState st;
        st.focus_zone = FocusZone::Content;
        render_app_frame(canvas, st, snap, nullptr, &rich_report, &hist);
        capture("overview");

        st.active_page = PageId::Cpu;
        render_app_frame(canvas, st, snap, nullptr, &rich_report);
        capture("cpu");
        st.active_page = PageId::Memory;
        render_app_frame(canvas, st, snap, nullptr, &rich_report);
        capture("memory");
        st.active_page = PageId::Gpu;
        render_app_frame(canvas, st, snap, nullptr, &rich_report);
        capture("gpu");
        render_app_frame(canvas, st, no_vk, nullptr, nullptr);
        capture("gpu_unavailable");
        st.active_page = PageId::Storage;
        render_app_frame(canvas, st, snap);
        capture("storage");
        st.benchmark_confirmation = BenchmarkConfirmation{"storage", RunProfile::Standard, true};
        render_app_frame(canvas, st, snap);
        capture("storage_confirm");
        st.benchmark_confirmation.reset();
        st.active_page = PageId::StressTest;
        render_app_frame(canvas, st, snap);
        capture("stress");
        render_app_frame(canvas, st, no_vk);
        capture("stress_gated");
        st.benchmark_confirmation = BenchmarkConfirmation{"stress_cpu_5m", RunProfile::Standard, true};
        SystemProbeSnapshot no_therm = snap;
        no_therm.soc_temp_mc =
            ProbeValue<std::int32_t>::failed(ProbeStatus::Unsupported, 0x4A01U, "ts", "NoSensor");
        render_app_frame(canvas, st, no_therm);
        capture("stress_confirm_cpu_unmonitored");
        st.benchmark_confirmation = BenchmarkConfirmation{"stress_gpu_10m", RunProfile::Standard, true};
        render_app_frame(canvas, st, snap);
        capture("stress_confirm_gpu");
        st.benchmark_confirmation.reset();
        st.active_page = PageId::SystemInfo;
        render_app_frame(canvas, st, snap);
        capture("system_info");

        st.active_page = PageId::History;
        st.set_history_run_ids({a.report.run_id, b.report.run_id});
        st.selected_run_a_id = a.report.run_id;
        st.selected_run_b_id = b.report.run_id;
        st.history_focus = HistoryFocusItem::CompareBtn;
        render_app_frame(canvas, st, snap, nullptr, &rich_report, &hist);
        capture("history");
        st.history_view_mode = HistoryViewMode::Compare;
        render_app_frame(canvas, st, snap, nullptr, &rich_report, &hist);
        capture("compare");
        st.history_view_mode = HistoryViewMode::List;
        st.confirm_clear_history = true;
        render_app_frame(canvas, st, snap, nullptr, &rich_report, &hist);
        capture("history_clear");

        AppState confirm;
        confirm.apply_buttons(NavButton::A);
        render_app_frame(canvas, confirm, snap);
        capture("confirm");

        AppState running;
        running.benchmark_running = true;
        running.active_run_suite = "full";
        RunnerProgress prog{};
        prog.state = RunnerState::Measure;
        prog.profile = RunProfile::Standard;
        prog.current_test_name = "GPU Graphics Technical PBR";
        prog.completed_steps = 11U;
        prog.total_steps = 20U;
        prog.status_detail = i18n::tr_fmt(i18n::Str::RunMeasuring, {"3", "5"});
        render_app_frame(canvas, running, snap, &prog, nullptr);
        capture("progress");
        prog.cancel_requested = true;
        render_app_frame(canvas, running, snap, &prog, nullptr);
        capture("progress_cancelling");

        AppState handoff_ui;
        handoff_ui.benchmark_running = true;
        handoff_ui.active_run_suite = "full";
        handoff_ui.gpu_handoff_notice = GpuHandoffNotice{1.5};
        render_app_frame(canvas, handoff_ui, snap, &prog, nullptr);
        capture("gpu_handoff");

        AppState sidebar;
        sidebar.focus_zone = FocusZone::Sidebar;
        sidebar.active_page = PageId::History;
        sidebar.focused_nav_index = 2U;
        render_app_frame(canvas, sidebar, snap);
        capture("sidebar_hints");

        AppState host_page;
        host_page.active_page = PageId::HostProfile;
        host_page.focus_zone = FocusZone::Content;
        render_app_frame(canvas, host_page, snap);
        capture("host_profile");
        host_page.apply_buttons(NavButton::Right);
        host_page.apply_buttons(NavButton::A);
        host_page.apply_buttons(NavButton::X);
        host_page.apply_buttons(NavButton::Y);
        KB_EXPECT_TRUE(host_page.benchmark_confirmation.has_value());
        KB_EXPECT_TRUE(host_page.benchmark_confirmation->host_allocation.has_value());
        render_app_frame(canvas, host_page, snap);
        const auto button_fill = pal::kButtonBg.to_abgr8888();
        KB_EXPECT_EQ(px[(2 * (kHostAllocationOptionsY + 5)) * W + 2 * 180], button_fill);
        KB_EXPECT_EQ(px[(2 * (kHostAllocationOptionsY + 5)) * W + 2 * 406], button_fill);
        capture("host_allocation_confirm");
    }
}
KB_TEST(saved_console_report_replay_when_requested) {
    const char* directory = std::getenv("KAIBENCH_REPLAY_REPORT_DIR");
    if (!directory || !directory[0]) return;
    const auto history = list_saved_reports(directory);
    KB_EXPECT_TRUE(history.entries.size() >= 2U);
    const auto& latest = history.entries.front().report;
    const auto cards = build_overview_metrics(&latest, &latest);
    KB_EXPECT_TRUE(cards[0].measured && cards[1].measured && cards[2].measured);
    const auto snap = latest.probes;
    for (const int scale : {2, 3}) {
        const int width = 640 * scale, height = 360 * scale;
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width * height));
        Canvas canvas(pixels.data(), width, height, width);
        AppState state{};
        std::vector<std::string> ids;
        for (const auto& entry : history.entries) ids.push_back(entry.report.run_id);
        state.set_history_run_ids(std::move(ids));
        render_app_frame(canvas, state, snap, nullptr, &latest, &history.entries);
        maybe_dump_ppm("19_console_overview_" + std::to_string(width), width, height, pixels);
        KB_EXPECT_EQ(find_current_host_report("cpu", snap, nullptr, nullptr, &history.entries),
                     &history.entries.front().report);
        state.apply_buttons(NavButton::Y);
        KB_EXPECT_EQ(state.active_page, PageId::History);
        render_app_frame(canvas, state, snap, nullptr, &latest, &history.entries);
        maybe_dump_ppm("20_console_history_" + std::to_string(width), width, height, pixels);
        state.apply_buttons(NavButton::A);
        state.apply_buttons(NavButton::Down);
        state.apply_buttons(NavButton::A);
        state.apply_buttons(NavButton::Up);
        state.apply_buttons(NavButton::Up);
        state.apply_buttons(NavButton::A);
        KB_EXPECT_EQ(state.history_view_mode, HistoryViewMode::Compare);
        render_app_frame(canvas, state, snap, nullptr, &latest, &history.entries);
        maybe_dump_ppm("21_console_comparison_" + std::to_string(width), width, height, pixels);
        KB_EXPECT_FALSE(region_has_non_bg_color(pixels, width, 621 * scale, 105 * scale,
                                                637 * scale, 318 * scale,
                                                pal::kBackground.to_abgr8888()));
        for (int i = 0; i < 8; ++i) state.apply_buttons(NavButton::Down);
        render_app_frame(canvas, state, snap, nullptr, &latest, &history.entries);
        maybe_dump_ppm("22_console_conditions_" + std::to_string(width), width, height, pixels);
        state.apply_buttons(NavButton::B);
        KB_EXPECT_EQ(state.history_view_mode, HistoryViewMode::List);
        state.active_page = PageId::Gpu;
        state.content_scroll = 0U;
        render_app_frame(canvas, state, snap, nullptr, &latest, &history.entries);
        maybe_dump_ppm("23_console_gpu_results_" + std::to_string(width), width, height, pixels);
    }
}

KB_TEST(black_screen_confirmation_renders_at_both_console_sizes_and_requires_start) {
    const auto snap = make_ns2_probe_snapshot(OperationMode::Handheld, true);
    for (const int scale : {2, 3}) {
        const int width = 640 * scale;
        const int height = 360 * scale;
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width * height));
        Canvas canvas(pixels.data(), width, height, width);
        AppState state;
        state.apply_buttons(NavButton::A);
        KB_EXPECT_FALSE(state.pending_run_request.has_value());
        KB_EXPECT_TRUE(state.benchmark_confirmation.has_value());
        render_app_frame(canvas, state, snap);
        maybe_dump_ppm("16_performance_warning_back_" + std::to_string(width), width, height, pixels);
        KB_EXPECT_EQ(pixels[280 * scale * width + 175 * scale], pal::kHighlight.to_abgr8888());
        KB_EXPECT_FALSE(region_has_non_bg_color(
            pixels, width, 621 * scale, 105 * scale, 637 * scale, 318 * scale,
            pal::kBackground.to_abgr8888()));
        KB_EXPECT_TRUE(measure_text_width("The screen may go black during this test.", 13) <= 443);
        KB_EXPECT_TRUE(measure_text_width("Press B to request cancellation and wait for the screen.", 11) <= 443);
        state.apply_buttons(NavButton::Right);
        render_app_frame(canvas, state, snap);
        maybe_dump_ppm("17_performance_warning_start_" + std::to_string(width), width, height, pixels);
        KB_EXPECT_EQ(pixels[280 * scale * width + 401 * scale], pal::kHighlight.to_abgr8888());
        state.apply_buttons(NavButton::B);
        render_app_frame(canvas, state, snap);
        KB_EXPECT_FALSE(state.benchmark_confirmation.has_value());
        KB_EXPECT_FALSE(state.pending_run_request.has_value());

        state.active_page = PageId::Gpu;
        state.apply_touch(TouchInput{true, 450, 125});
        KB_EXPECT_TRUE(state.benchmark_confirmation.has_value());
        KB_EXPECT_EQ(state.benchmark_confirmation->suite, "gpu");
        KB_EXPECT_EQ(state.benchmark_confirmation->profile, RunProfile::Standard);
        render_app_frame(canvas, state, snap);
        maybe_dump_ppm("18_gpu_warning_" + std::to_string(width), width, height, pixels);
        state.apply_touch(TouchInput{false, 0, 0});
        state.apply_touch(TouchInput{true, 450, 280});
        KB_EXPECT_EQ(state.pending_run_suite, "gpu");
        KB_EXPECT_EQ(state.pending_run_request, RunProfile::Standard);
    }
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
