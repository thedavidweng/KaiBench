#include "test_runner.hpp"
#include "bench/gpu_workloads.hpp"
#include "bench/runner.hpp"
#include "gpu/vulkan_backend.hpp"
#include "report/report_store.hpp"
#include "ui/display_coexistence.hpp"

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <thread>
#include <vector>
#include <unistd.h>

namespace {

using namespace kaibench::bench;
using namespace kaibench::gpu;
using namespace kaibench::platform;
using namespace kaibench::report;

void wire_persist_hook(PlatformHooks& hooks) {
    hooks.persist_report = [](const std::string& dir, const BenchmarkReport& rep) {
        const std::string target = dir.empty() ? default_report_directory() : dir;
        const WriteReportResult wr = write_report_atomic(target, rep);
        return PersistReportResult{wr.ok, wr.final_path, wr.error};
    };
}

SystemProbeSnapshot make_full_probe_snapshot(LaunchContextKind kind,
                                             std::uint64_t total_mem,
                                             std::uint64_t used_mem,
                                             bool vk_available) {
    SystemProbeSnapshot snap{};
    snap.program_id = ProbeValue<std::uint64_t>::ok(
        kind == LaunchContextKind::Ns1Compat ? 0x0100000000010000ULL : 0x0400000000010000ULL,
        "svcGetInfo");
    snap.is_application = ProbeValue<bool>::ok(true, "svcGetInfo");
    snap.hos_version_raw = (20U << 16U);
    snap.hos_is_kaihen = true;
    snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(total_mem, "svcGetInfo");
    snap.used_memory_bytes = ProbeValue<std::uint64_t>::ok(used_mem, "svcGetInfo");
    snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(
        kind == LaunchContextKind::Ns1Compat ? 0x07ULL : 0x0FULL, "svcGetInfo");
    snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(0U, "svcGetCurrentProcessorNumber");
    snap.tick_freq_hz = ProbeValue<std::uint64_t>::ok(31250000ULL, "armGetSystemTickFreq");
    snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Handheld, "appletGetOperationMode");
    snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apmGetPerformanceMode");
    snap.vulkan_available = vk_available;
    snap.vk_init_result = vk_available ? 0 : -3;
    snap.vk_device_count = vk_available ? 1U : 0U;
    snap.vk_device_name = vk_available ? "Fake Tegra T239 (OunceVK)" : "";
    snap.launch_context = classify_launch_context(snap);
    return snap;
}

VulkanCapabilityReport make_caps(bool available, bool timestamps) {
    VulkanCapabilityReport caps{};
    caps.available = available;
    caps.init_result = available ? 0 : -3;
    if (!available) {
        caps.fatal_error = VulkanErrorRecord{
            "vulkan", -3, format_vk_result(-3), "Vulkan unavailable in test", "vkCreateInstance"};
        return caps;
    }
    caps.device_count = 1U;
    caps.device_api_version = (1U << 22U) | (3U << 12U);
    caps.device_name = "Fake Tegra T239 (OunceVK)";
    caps.device_type = VulkanDeviceType::IntegratedGpu;
    caps.is_unified_memory = true;
    caps.features.shader_float16 = true;
    caps.features.storage_buffer_16bit_access = true;
    caps.selected_compute_queue_family = 0U;
    caps.selected_graphics_queue_family = 0U;
    caps.timestamp_valid_bits = timestamps ? 64U : 0U;
    caps.graphics_timestamp_valid_bits = timestamps ? 64U : 0U;
    caps.timestamp_period_ns = timestamps ? 1.0f : 0.0f;
    caps.timestamps_supported = timestamps;
    caps.graphics_timestamps_supported = timestamps;
    caps.recommended_timing_method = timestamps ? "vk_timestamp" : "wall_clock_fence";
    caps.graphics_recommended_timing_method = timestamps ? "vk_timestamp" : "wall_clock_fence";
    VulkanMemoryHeapInfo h{};
    h.heap_index = 0U;
    h.is_device_local = true;
    h.capacity_bytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
    h.budget_bytes = 5ULL * 1024ULL * 1024ULL * 1024ULL;
    caps.memory_heaps.push_back(h);
    return caps;
}

class FakeFullGpuBackend final : public IGpuBackend {
public:
    explicit FakeFullGpuBackend(VulkanCapabilityReport caps) : caps_(std::move(caps)) {}

    int sleep_ms_per_exec{0};
    std::atomic<bool> compute_entered{false};

    const VulkanCapabilityReport& capabilities() const noexcept override { return caps_; }
    bool is_device_lost() const noexcept override { return false; }

    GpuDispatchResult dispatch_compute(const GpuDispatchParams& params,
                                       const std::vector<std::uint8_t>& input_bytes,
                                       std::vector<std::uint8_t>& output_bytes,
                                       const std::atomic<bool>& cancel_flag) override {
        if (!caps_.available) {
            return GpuDispatchResult{false, caps_.init_result, false, false, true, "wall_clock_fence", 0ULL, caps_.fatal_error};
        }
        compute_entered.store(true, std::memory_order_release);
        if (sleep_ms_per_exec > 0) {
            for (int ms = 0; ms < sleep_ms_per_exec; ms += 10) {
                if (cancel_flag.load(std::memory_order_relaxed)) {
                    return GpuDispatchResult{false, -1, false, false, false, "wall_clock_fence", 0ULL, std::nullopt};
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
        const std::string key = std::to_string(static_cast<int>(params.kernel)) + ":" +
                                std::to_string(params.element_count) + ":" +
                                std::to_string(params.iterations) + ":" +
                                std::to_string(params.passes);
        auto it = compute_cache_.find(key);
        if (it != compute_cache_.end()) {
            output_bytes = it->second;
        } else {
            if (params.kernel == GpuKernelKind::Fp32Fma) {
                output_bytes.resize(static_cast<std::size_t>(params.element_count) * sizeof(float));
                const auto* in_f = reinterpret_cast<const float*>(input_bytes.data());
                auto* out_f = reinterpret_cast<float*>(output_bytes.data());
                for (std::uint32_t i = 0U; i < params.element_count; ++i) {
                    out_f[i] = reference_fma_fp32_element(in_f[i], params.iterations, params.scale, params.bias);
                }
            } else if (params.kernel == GpuKernelKind::Fp16Fma) {
                output_bytes.resize(static_cast<std::size_t>(params.element_count) * sizeof(std::uint16_t));
                const auto* in_h = reinterpret_cast<const std::uint16_t*>(input_bytes.data());
                auto* out_h = reinterpret_cast<std::uint16_t*>(output_bytes.data());
                for (std::uint32_t i = 0U; i < params.element_count; ++i) {
                    out_h[i] = float32_to_fp16_bits(reference_fma_fp16_element(
                        fp16_bits_to_float32(in_h[i]), params.iterations, params.scale, params.bias));
                }
            } else {
                output_bytes.resize(input_bytes.size());
                const auto* in_f = reinterpret_cast<const float*>(input_bytes.data());
                auto* out_f = reinterpret_cast<float*>(output_bytes.data());
                const std::size_t count = input_bytes.size() / sizeof(float);
                const float delta = params.bias * static_cast<float>(params.passes);
                for (std::size_t i = 0U; i < count; ++i) {
                    out_f[i] = in_f[i] + delta;
                }
            }
            compute_cache_.emplace(key, output_bytes);
        }
        return GpuDispatchResult{
            true,
            0,
            false,
            false,
            false,
            caps_.timestamps_supported ? "vk_timestamp" : "wall_clock_fence",
            5'000'000ULL,
            std::nullopt,
        };
    }

    GpuGraphicsResult execute_graphics(const GpuGraphicsParams& params,
                                       std::vector<std::uint8_t>& out_rgba_bytes,
                                       const std::atomic<bool>&) override {
        if (!caps_.available) {
            return GpuGraphicsResult{false, caps_.init_result, false, false, true};
        }
        const std::string key = std::to_string(static_cast<int>(params.kind)) + ":" +
                                std::to_string(params.width) + "x" +
                                std::to_string(params.height) + ":" +
                                std::to_string(params.batch_count);
        auto it = frame_cache_.find(key);
        if (it == frame_cache_.end()) {
            std::vector<std::uint8_t> rendered;
            render_reference_graphics_frame(
                params.kind, params.width, params.height, params.batch_count, rendered);
            it = frame_cache_.emplace(key, std::move(rendered)).first;
        }
        out_rgba_bytes = it->second;
        GpuGraphicsResult res{};
        res.ok = true;
        res.timing_method = caps_.graphics_recommended_timing_method;
        res.frame_gpu_ns.assign(params.frames_per_slice, 10'000'000ULL);
        res.frame_cpu_submit_ns.assign(params.frames_per_slice, 400'000ULL);
        res.total_gpu_ns = static_cast<std::uint64_t>(params.frames_per_slice) * 10'000'000ULL;
        res.total_cpu_submit_ns = static_cast<std::uint64_t>(params.frames_per_slice) * 400'000ULL;
        return res;
    }

private:
    VulkanCapabilityReport caps_{};
    std::map<std::string, std::vector<std::uint8_t>> compute_cache_{};
    std::map<std::string, std::vector<std::uint8_t>> frame_cache_{};
};

std::filesystem::path create_report_directory() {
    auto pattern = (std::filesystem::temp_directory_path() / "kaibench-full-XXXXXX").string();
    if (::mkdtemp(pattern.data()) == nullptr) {
        throw std::runtime_error("Failed to create a full benchmark report directory");
    }
    return pattern;
}

KB_TEST(full_benchmark_executes_cpu_memory_and_gpu_and_persists_distinct_reports) {
    const auto temp_dir = create_report_directory();

    auto backend = std::make_shared<FakeFullGpuBackend>(make_caps(true, true));
    auto snap = make_full_probe_snapshot(
        LaunchContextKind::Ns2Native, 4ULL * 1024ULL * 1024ULL * 1024ULL, 256ULL * 1024ULL * 1024ULL, true);

    PlatformHooks hooks = default_platform_hooks();
    hooks.gpu_backend = backend;
    wire_persist_hook(hooks);

    BenchmarkRunner runner;
    RunConfig cfg{RunProfile::Quick, "full", temp_dir.string(), "", true};
    KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));
    runner.wait();

    const BenchmarkReport rep1 = runner.latest_report();
    KB_EXPECT_EQ(rep1.suite, "full");
    KB_EXPECT_EQ(rep1.profile, RunProfile::Quick);
    KB_EXPECT_EQ(rep1.status, RunStatus::Completed);
    KB_EXPECT_FALSE(rep1.created_at_utc.empty());

    bool saw_cpu = false;
    bool saw_mem = false;
    bool saw_gpu = false;
    for (const auto& r : rep1.results) {
        KB_EXPECT_TRUE(r.suite == "cpu" || r.suite == "memory" || r.suite == "gpu");
        KB_EXPECT_EQ(r.status, SubtestStatus::Completed);
        KB_EXPECT_TRUE(r.comparable);
        KB_EXPECT_TRUE(r.metrics.warmup_count >= 1U);
        KB_EXPECT_TRUE(r.metrics.sample_count >= 3U);
        if (r.suite == "cpu") saw_cpu = true;
        if (r.suite == "memory") saw_mem = true;
        if (r.suite == "gpu") saw_gpu = true;
    }
    KB_EXPECT_TRUE(saw_cpu);
    KB_EXPECT_TRUE(saw_mem);
    KB_EXPECT_TRUE(saw_gpu);

    // Second back-to-back run without run_id_override must NOT overwrite rep1
    BenchmarkRunner runner2;
    KB_EXPECT_TRUE(runner2.start(cfg, snap, hooks));
    runner2.wait();
    const BenchmarkReport rep2 = runner2.latest_report();
    KB_EXPECT_TRUE(rep1.run_id != rep2.run_id);

    const HistoryLoadResult hist = list_saved_reports(temp_dir.string());
    KB_EXPECT_EQ(hist.entries.size(), 2U);

    std::filesystem::remove_all(temp_dir);
}

KB_TEST(full_benchmark_persists_partial_when_vulkan_unavailable_or_low_memory) {
    const auto temp_dir = create_report_directory();

    // 1. Unavailable Vulkan: CPU + Memory complete, GPU marked UNSUPPORTED, report is partial
    {
        auto unavail_backend = std::make_shared<FakeFullGpuBackend>(make_caps(false, false));
        auto snap = make_full_probe_snapshot(
            LaunchContextKind::Ns1Compat, 4ULL * 1024ULL * 1024ULL * 1024ULL, 256ULL * 1024ULL * 1024ULL, false);
        PlatformHooks hooks = default_platform_hooks();
        hooks.gpu_backend = unavail_backend;
        wire_persist_hook(hooks);

        BenchmarkRunner runner;
        RunConfig cfg{RunProfile::Quick, "full", temp_dir.string(), "full-no-vk", true};
        KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));
        runner.wait();

        const BenchmarkReport rep = runner.latest_report();
        KB_EXPECT_EQ(rep.status, RunStatus::Partial);

        std::size_t cpu_ok = 0U, mem_ok = 0U, gpu_unavail = 0U;
        for (const auto& r : rep.results) {
            if (r.suite == "cpu" && r.status == SubtestStatus::Completed) {
                ++cpu_ok;
                KB_EXPECT_TRUE(r.comparable);
            } else if (r.suite == "memory" && r.status == SubtestStatus::Completed) {
                ++mem_ok;
                KB_EXPECT_TRUE(r.comparable);
            } else if (r.suite == "gpu") {
                KB_EXPECT_EQ(r.status, SubtestStatus::Unsupported);
                KB_EXPECT_FALSE(r.comparable);
                ++gpu_unavail;
            }
        }
        KB_EXPECT_TRUE(cpu_ok > 0U);
        KB_EXPECT_TRUE(mem_ok > 0U);
        KB_EXPECT_TRUE(gpu_unavail > 0U);

        BenchmarkReport disk{};
        std::string err;
        KB_EXPECT_TRUE(read_report_file((temp_dir / "full-no-vk.json").string(), disk, err));
        KB_EXPECT_EQ(disk.status, RunStatus::Partial);
    }

    // 2. Low memory: oversized memory/gpu subtests skip with SKIPPED_INSUFFICIENT_MEMORY
    {
        auto backend = std::make_shared<FakeFullGpuBackend>(make_caps(true, true));
        auto snap = make_full_probe_snapshot(
            LaunchContextKind::Ns1Compat, 100ULL * 1024ULL * 1024ULL, 50ULL * 1024ULL * 1024ULL, true);
        PlatformHooks hooks = default_platform_hooks();
        hooks.gpu_backend = backend;
        hooks.safety_margin_bytes = 32ULL * 1024ULL * 1024ULL;
        wire_persist_hook(hooks);

        BenchmarkRunner runner;
        RunConfig cfg{RunProfile::Quick, "full", temp_dir.string(), "full-lowmem", true};
        KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));
        runner.wait();

        const BenchmarkReport rep = runner.latest_report();
        KB_EXPECT_EQ(rep.status, RunStatus::Partial);

        bool saw_mem_skip = false;
        bool saw_gpu_skip = false;
        for (const auto& r : rep.results) {
            if (r.status == SubtestStatus::SkippedInsufficientMemory) {
                KB_EXPECT_FALSE(r.comparable);
                KB_EXPECT_TRUE(r.available_bytes.has_value());
                if (r.suite == "memory") saw_mem_skip = true;
                if (r.suite == "gpu") saw_gpu_skip = true;
            }
        }
        KB_EXPECT_TRUE(saw_mem_skip);
        KB_EXPECT_TRUE(saw_gpu_skip);
        BenchmarkReport saved{};
        std::string error;
        KB_EXPECT_TRUE(read_report_file((temp_dir / "full-lowmem.json").string(), saved, error));
        KB_EXPECT_EQ(saved.status, RunStatus::Partial);
        KB_EXPECT_EQ(saved.results.size(), rep.results.size());
        for (std::size_t index = 0; index < rep.results.size(); ++index) {
            KB_EXPECT_EQ(saved.results[index].status, rep.results[index].status);
            KB_EXPECT_EQ(saved.results[index].required_bytes, rep.results[index].required_bytes);
        }
    }

    std::filesystem::remove_all(temp_dir);
}

KB_TEST(full_benchmark_cancel_completes_under_one_second_and_persists_cancelled_report) {
    const auto temp_dir = create_report_directory();

    auto backend = std::make_shared<FakeFullGpuBackend>(make_caps(true, true));
    backend->sleep_ms_per_exec = 120;
    auto snap = make_full_probe_snapshot(
        LaunchContextKind::Ns2Native, 4ULL * 1024ULL * 1024ULL * 1024ULL, 256ULL * 1024ULL * 1024ULL, true);

    PlatformHooks hooks = default_platform_hooks();
    hooks.gpu_backend = backend;
    wire_persist_hook(hooks);

    BenchmarkRunner runner;
    RunConfig cfg{RunProfile::Quick, "full", temp_dir.string(), "full-cancel", true};
    KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));

    KB_EXPECT_TRUE(kaibench::test::wait_until([&] {
        return backend->compute_entered.load(std::memory_order_acquire);
    }, std::chrono::seconds(90)));
    const auto t0 = std::chrono::steady_clock::now();
    runner.request_cancel();
    runner.wait();
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();

    KB_EXPECT_TRUE(elapsed_ms <= 1000);
    const BenchmarkReport rep = runner.latest_report();
    KB_EXPECT_EQ(rep.status, RunStatus::Cancelled);
    BenchmarkReport saved{};
    std::string error;
    KB_EXPECT_TRUE(read_report_file((temp_dir / "full-cancel.json").string(), saved, error));
    KB_EXPECT_EQ(saved.status, RunStatus::Cancelled);
    KB_EXPECT_EQ(saved.results.size(), rep.results.size());

    bool saw_completed = false;
    bool saw_cancelled = false;
    for (const auto& r : rep.results) {
        if (r.status == SubtestStatus::Completed) {
            saw_completed = true;
            KB_EXPECT_TRUE(r.comparable);
        } else if (r.status == SubtestStatus::Cancelled) {
            saw_cancelled = true;
            KB_EXPECT_FALSE(r.comparable);
        }
    }
    KB_EXPECT_TRUE(saw_completed);
    KB_EXPECT_TRUE(saw_cancelled);

    std::filesystem::remove_all(temp_dir);
}

KB_TEST(deferred_gpu_handoff_stays_idle_for_cpu_memory_and_defers_until_after_memory_in_full) {
    using kaibench::ui::AppState;
    using kaibench::ui::CoexistenceCoordinator;
    using kaibench::ui::CoexistenceStatus;
    using kaibench::ui::GpuHandoffAction;
    using kaibench::ui::GpuHandoffController;
    namespace NavButton = kaibench::ui::NavButton;

    const auto temp_dir = create_report_directory();
    auto snap = make_full_probe_snapshot(
        LaunchContextKind::Ns2Native, 4ULL * 1024ULL * 1024ULL * 1024ULL, 256ULL * 1024ULL * 1024ULL, true);

    // 1. Standalone CPU and Memory runs never invoke prepare_gpu_phase
    for (const char* suite_id : {"cpu", "memory"}) {
        std::atomic<int> prepare_calls{0};
        PlatformHooks hooks = default_platform_hooks();
        hooks.prepare_gpu_phase = [&](const std::atomic<bool>&) -> std::shared_ptr<IGpuBackend> {
            prepare_calls.fetch_add(1);
            return std::make_shared<FakeFullGpuBackend>(make_caps(true, true));
        };
        wire_persist_hook(hooks);

        BenchmarkRunner runner;
        RunConfig cfg{RunProfile::Quick, suite_id, temp_dir.string(), "", false};
        KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));
        runner.wait();
        KB_EXPECT_EQ(runner.latest_report().status, RunStatus::Completed);
        KB_EXPECT_EQ(prepare_calls.load(), 0);
    }

    // 2. Full run: cancelling during 1500 ms GPU handoff notice keeps Framebuffer open and persists
    //    completed CPU + Memory results as a Cancelled partial report.
    {
        CoexistenceCoordinator coord;
        KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);
        bool fb_open = true;
        bool gpu_session_active = false;
        std::atomic<std::uint64_t> steps_at_handoff{0ULL};

        std::atomic<std::uint64_t> fake_clock_ns{10'000'000'000ULL};
        GpuHandoffController handoff(GpuHandoffController::kDefaultCountdownNs,
                                     [&] { return fake_clock_ns.load(); });
        AppState state;
        BenchmarkRunner runner;

        PlatformHooks hooks = default_platform_hooks();
        hooks.prepare_gpu_phase = [&](const std::atomic<bool>& cancel_flag) {
            steps_at_handoff.store(runner.snapshot_progress().completed_steps);
            return handoff.wait_for_gpu_phase(cancel_flag);
        };
        wire_persist_hook(hooks);

        RunConfig cfg{RunProfile::Quick, "full", temp_dir.string(), "full-handoff-cancel", true};
        KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));
        state.benchmark_running = true;

        KB_EXPECT_TRUE(kaibench::test::wait_until(
            [&] { return handoff.is_waiting_in_countdown(); }, std::chrono::seconds(90)));

        // Verify CPU + Memory already completed while Framebuffer remained open!
        KB_EXPECT_TRUE(fb_open);
        KB_EXPECT_TRUE(coord.can_present_ui());
        KB_EXPECT_TRUE(steps_at_handoff.load() > 0ULL);

        auto suspend_fn = [&](std::shared_ptr<IGpuBackend>& out) {
            fb_open = false;
            gpu_session_active = true;
            out = std::make_shared<FakeFullGpuBackend>(make_caps(true, true));
            return true;
        };

        KB_EXPECT_EQ(handoff.step_main_thread(state, runner, suspend_fn), GpuHandoffAction::Countdown);
        KB_EXPECT_TRUE(state.gpu_handoff_notice.has_value());

        // User presses (B) Cancel during the 1500 ms countdown
        state.apply_buttons(NavButton::B);
        KB_EXPECT_EQ(handoff.step_main_thread(state, runner, suspend_fn), GpuHandoffAction::Cancelled);
        runner.wait();

        KB_EXPECT_TRUE(fb_open);
        KB_EXPECT_FALSE(gpu_session_active);
        KB_EXPECT_TRUE(coord.can_present_ui());

        BenchmarkReport saved{};
        std::string err;
        KB_EXPECT_TRUE(read_report_file((temp_dir / "full-handoff-cancel.json").string(), saved, err));
        KB_EXPECT_EQ(saved.status, RunStatus::Cancelled);

        std::size_t cpu_done = 0U, mem_done = 0U, gpu_done = 0U, gpu_cancelled = 0U;
        for (const auto& r : saved.results) {
            if (r.suite == "cpu" && r.status == SubtestStatus::Completed) ++cpu_done;
            if (r.suite == "memory" && r.status == SubtestStatus::Completed) ++mem_done;
            if (r.suite == "gpu" && r.status == SubtestStatus::Completed) ++gpu_done;
            if (r.suite == "gpu" && r.status == SubtestStatus::Cancelled) ++gpu_cancelled;
        }
        KB_EXPECT_TRUE(cpu_done > 0U);
        KB_EXPECT_TRUE(mem_done > 0U);
        KB_EXPECT_EQ(gpu_done, 0U);
        KB_EXPECT_EQ(gpu_cancelled, 1U);
    }

    // 3. Full run: early (A) advance hands off on main thread and restore_ui destroys GPU before UI reopen
    {
        CoexistenceCoordinator coord;
        KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);
        bool fb_open = true;
        bool gpu_session_active = false;
        std::shared_ptr<IGpuBackend> main_gpu_backend;
        std::weak_ptr<IGpuBackend> gpu_weak;

        std::atomic<std::uint64_t> fake_clock_ns{20'000'000'000ULL};
        GpuHandoffController handoff(GpuHandoffController::kDefaultCountdownNs,
                                     [&] { return fake_clock_ns.load(); });
        AppState state;
        BenchmarkRunner runner;

        PlatformHooks hooks = default_platform_hooks();
        hooks.prepare_gpu_phase = [&](const std::atomic<bool>& cancel_flag) {
            return handoff.wait_for_gpu_phase(cancel_flag);
        };
        wire_persist_hook(hooks);

        RunConfig cfg{RunProfile::Quick, "full", temp_dir.string(), "full-handoff-advance", true};
        KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));
        state.benchmark_running = true;

        KB_EXPECT_TRUE(kaibench::test::wait_until(
            [&] { return handoff.is_waiting_in_countdown(); }, std::chrono::seconds(90)));

        auto suspend_fn = [&](std::shared_ptr<IGpuBackend>& out) {
            const auto st = coord.suspend_ui_for_gpu(
                [&] { fb_open = false; return true; },
                [] { return true; },
                [&] {
                    main_gpu_backend = std::make_shared<FakeFullGpuBackend>(make_caps(true, true));
                    gpu_weak = main_gpu_backend;
                    return 0;
                });
            if (st == CoexistenceStatus::Ok) {
                gpu_session_active = true;
                out = main_gpu_backend;
                return true;
            }
            return false;
        };

        KB_EXPECT_EQ(handoff.step_main_thread(state, runner, suspend_fn), GpuHandoffAction::Countdown);
        state.apply_buttons(NavButton::A);
        KB_EXPECT_EQ(handoff.step_main_thread(state, runner, suspend_fn), GpuHandoffAction::HandedOff);
        KB_EXPECT_FALSE(fb_open);
        KB_EXPECT_TRUE(gpu_session_active);

        runner.wait();
        KB_EXPECT_EQ(runner.latest_report().status, RunStatus::Completed);

        bool backend_expired_before_fb_open = false;
        KB_EXPECT_EQ(coord.resume_ui_after_gpu(
            [&] {
                handoff.reset();
                main_gpu_backend.reset();
            },
            [] { return true; },
            [&] {
                backend_expired_before_fb_open = gpu_weak.expired();
                fb_open = true;
                return true;
            }), CoexistenceStatus::Ok);
        gpu_session_active = false;
        KB_EXPECT_TRUE(backend_expired_before_fb_open);
        KB_EXPECT_TRUE(fb_open);
        KB_EXPECT_TRUE(coord.can_present_ui());
    }

    std::filesystem::remove_all(temp_dir);
}


KB_TEST(full_benchmark_populates_sdk_build_info_separated_launch_policy_and_save_error_state) {
    auto backend = std::make_shared<FakeFullGpuBackend>(make_caps(true, true));
    auto snap = make_full_probe_snapshot(
        LaunchContextKind::Ns2Native, 4ULL * 1024ULL * 1024ULL * 1024ULL, 256ULL * 1024ULL * 1024ULL, true);

    PlatformHooks hooks = default_platform_hooks();
    hooks.gpu_backend = backend;
    hooks.persist_report = [](const std::string& dir, const BenchmarkReport&) {
        return PersistReportResult{
            false,
            "",
            StructuredError{"storage", "ENOSPC", "No space left on SD card", dir},
        };
    };

    BenchmarkRunner runner;
    RunConfig cfg{RunProfile::Quick, "full", "/virtual/full", "full-save-fail", true};
    KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));
    runner.wait();

    const RunnerProgress prog = runner.snapshot_progress();
    KB_EXPECT_TRUE(prog.persist_attempted);
    KB_EXPECT_TRUE(prog.persist_failed);
    KB_EXPECT_FALSE(prog.persist_succeeded);
    KB_EXPECT_EQ(prog.persist_error_reason, "No space left on SD card");

    const BenchmarkReport rep = runner.latest_report();
    KB_EXPECT_EQ(rep.status, RunStatus::Completed);
    KB_EXPECT_FALSE(rep.build_info.app_version.empty());
    KB_EXPECT_FALSE(rep.build_info.libounce_version.empty());
    KB_EXPECT_FALSE(rep.build_info.ouncevk_version.empty());
    KB_EXPECT_EQ(rep.probes.launch_context.program_id_classification, "ns2_app_range");
    KB_EXPECT_FALSE(rep.probes.launch_context.hardware_limits_inferred_from_program_id);
    KB_EXPECT_EQ(rep.probes.launch_context.runtime_policy.permitted_core_count, 4U);
}


}  // namespace

int main() {
    return kaibench::test::run_all();
}
