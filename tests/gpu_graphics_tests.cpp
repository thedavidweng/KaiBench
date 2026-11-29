#include "test_runner.hpp"
#include "bench/gpu_workloads.hpp"
#include "bench/runner.hpp"
#include "compiled_shaders.hpp"
#include "gpu/vulkan_backend.hpp"
#include "gpu/vulkan_probe.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

using namespace kaibench::bench;
using namespace kaibench::gpu;
using namespace kaibench::platform;

VulkanCapabilityReport make_gfx_caps(bool available,
                                     bool timestamps_supported,
                                     std::int32_t init_rc = 0) {
    VulkanCapabilityReport caps{};
    caps.available = available;
    caps.init_result = init_rc;
    if (!available) {
        caps.fatal_error = VulkanErrorRecord{
            "vulkan",
            init_rc,
            format_vk_result(init_rc),
            "Vulkan instance unavailable",
            "vkCreateInstance",
        };
        return caps;
    }
    caps.device_count = 1U;
    caps.device_api_version = (1U << 22U) | (3U << 12U);
    caps.device_name = "Fake Switch 2 OunceVK";
    caps.device_type = VulkanDeviceType::IntegratedGpu;
    caps.is_unified_memory = true;
    caps.memory_budget_ext_supported = true;
    caps.selected_compute_queue_family = 0U;
    caps.selected_graphics_queue_family = 0U;
    caps.timestamp_valid_bits = timestamps_supported ? 64U : 0U;
    caps.graphics_timestamp_valid_bits = timestamps_supported ? 64U : 0U;
    caps.timestamp_period_ns = timestamps_supported ? 1.0f : 0.0f;
    caps.timestamps_supported = timestamps_supported;
    caps.graphics_timestamps_supported = timestamps_supported;
    caps.recommended_timing_method = timestamps_supported ? "vk_timestamp" : "wall_clock_fence";
    caps.graphics_recommended_timing_method =
        timestamps_supported ? "vk_timestamp" : "wall_clock_fence";

    VulkanMemoryHeapInfo heap{};
    heap.heap_index = 0U;
    heap.is_device_local = true;
    heap.capacity_bytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
    heap.budget_bytes = 5ULL * 1024ULL * 1024ULL * 1024ULL;
    heap.usage_bytes = 256ULL * 1024ULL * 1024ULL;
    caps.memory_heaps.push_back(heap);
    return caps;
}

class FakeGpuGraphicsBackend final : public IGpuGraphicsBackend {
public:
    explicit FakeGpuGraphicsBackend(VulkanCapabilityReport caps) : caps_(std::move(caps)) {}

    bool inject_device_lost{false};
    int device_lost_on_call{1};
    bool corrupt_output{false};
    bool alternate_fallback_timing{false};
    int sleep_ms_per_frame{0};
    std::atomic<int> execute_count{0};
    std::vector<std::pair<std::uint32_t, std::uint32_t>> observed_resolutions{};

    const VulkanCapabilityReport& capabilities() const noexcept override { return caps_; }
    bool is_device_lost() const noexcept override { return device_lost_; }

    GpuGraphicsResult execute_graphics(const GpuGraphicsParams& params,
                                       std::vector<std::uint8_t>& out_rgba_bytes,
                                       const std::atomic<bool>& cancel_flag) override {
        ++execute_count;
        observed_resolutions.emplace_back(params.width, params.height);

        const std::string method =
            caps_.graphics_timestamps_supported ? "vk_timestamp" : "wall_clock_fence";

        if (!caps_.available) {
            return GpuGraphicsResult{
                false,
                caps_.init_result,
                false,
                false,
                true,
                false,
                params.required_bytes,
                std::nullopt,
                "wall_clock_fence",
                "R8G8B8A8_UNORM",
                "D32_SFLOAT",
                {},
                {},
                0ULL,
                0ULL,
                caps_.fatal_error,
            };
        }

        if (device_lost_ || (inject_device_lost && execute_count >= device_lost_on_call)) {
            device_lost_ = true;
            return GpuGraphicsResult{
                false,
                -4,
                true,
                false,
                false,
                false,
                params.required_bytes,
                std::nullopt,
                method,
                "R8G8B8A8_UNORM",
                "D32_SFLOAT",
                {},
                {},
                0ULL,
                0ULL,
                VulkanErrorRecord{"vulkan", -4, format_vk_result(-4), "Vulkan device lost", "vkQueueSubmit"},
            };
        }

        GpuGraphicsResult res{};
        res.color_format = "R8G8B8A8_UNORM";
        res.depth_format = "D32_SFLOAT";
        res.timing_method = method;

        const std::uint32_t frames = (params.frames_per_slice == 0U) ? 1U : params.frames_per_slice;
        for (std::uint32_t f = 0U; f < frames; ++f) {
            if (cancel_flag.load(std::memory_order_acquire)) {
                res.ok = false;
                res.vk_result = 2;  // VK_TIMEOUT
                res.timed_out = true;
                return res;
            }
            if (sleep_ms_per_frame > 0) {
                for (int ms = 0; ms < sleep_ms_per_frame; ms += 10) {
                    if (cancel_flag.load(std::memory_order_acquire)) {
                        res.ok = false;
                        res.vk_result = 2;
                        res.timed_out = true;
                        return res;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            }
            const std::uint64_t gpu_ns = 8'000'000ULL + static_cast<std::uint64_t>(f) * 500'000ULL;
            const std::uint64_t cpu_ns = 350'000ULL + static_cast<std::uint64_t>(f) * 10'000ULL;
            res.frame_gpu_ns.push_back(gpu_ns);
            res.frame_cpu_submit_ns.push_back(cpu_ns);
            res.total_gpu_ns += gpu_ns;
            res.total_cpu_submit_ns += cpu_ns;
        }

        if (cached_kind_ != params.kind || cached_w_ != params.width ||
            cached_h_ != params.height || cached_batch_ != params.batch_count ||
            cached_rgba_.empty()) {
            render_reference_graphics_frame(
                params.kind, params.width, params.height, params.batch_count, cached_rgba_);
            cached_kind_ = params.kind;
            cached_w_ = params.width;
            cached_h_ = params.height;
            cached_batch_ = params.batch_count;
        }
        out_rgba_bytes = cached_rgba_;
        if (corrupt_output && out_rgba_bytes.size() >= 4U) {
            std::fill(out_rgba_bytes.begin(), out_rgba_bytes.end(), std::uint8_t{0});
        }

        res.ok = true;
        res.vk_result = 0;
        if (alternate_fallback_timing) {
            // Simulate first slice falling back to wall_clock_fence while later slices return vk_timestamp
            res.timing_method = ((execute_count % 2) == 1) ? "wall_clock_fence" : "vk_timestamp";
        }
        return res;
    }

private:
    VulkanCapabilityReport caps_;
    bool device_lost_{false};
    GpuGraphicsWorkloadKind cached_kind_{GpuGraphicsWorkloadKind::GeometryThroughput};
    std::uint32_t cached_w_{0};
    std::uint32_t cached_h_{0};
    std::uint32_t cached_batch_{0};
    std::vector<std::uint8_t> cached_rgba_{};
};

SystemProbeSnapshot make_probe_snap(OperationMode op_mode = OperationMode::Handheld,
                                    std::uint64_t total_mem = 4ULL * 1024ULL * 1024ULL * 1024ULL,
                                    std::uint64_t used_mem = 256ULL * 1024ULL * 1024ULL) {
    SystemProbeSnapshot snap{};
    snap.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000010000ULL, "svcGetInfo");
    snap.hos_version_raw = (20U << 16U);
    snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(total_mem, "svcGetInfo");
    snap.used_memory_bytes = ProbeValue<std::uint64_t>::ok(used_mem, "svcGetInfo");
    snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(0x3FULL, "svcGetInfo");
    snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(0U, "svcGetCurrentProcessorNumber");
    snap.operation_mode = ProbeValue<OperationMode>::ok(op_mode, "appletGetOperationMode");
    snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apmGetPerformanceMode");
    snap.vulkan_available = true;
    snap.launch_context = classify_launch_context(snap);
    return snap;
}

BenchmarkReport run_gfx(std::shared_ptr<IGpuGraphicsBackend> backend,
                        const SystemProbeSnapshot& snap,
                        RunProfile profile) {
    BenchmarkRunner runner;
    PlatformHooks hooks = default_platform_hooks();
    hooks.build_suite = [backend](RunProfile p, const std::vector<std::int32_t>&) {
        return build_p0_gpu_graphics_suite(p, backend);
    };
    RunConfig cfg{profile, "gpu", "", "gfx-test-run", false};
    KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));
    runner.wait();
    return runner.latest_report();
}

KB_TEST(fixed_resolution_decoupled_from_display_mode_and_isolates_quick_vs_standard) {
    auto backend_q = std::make_shared<FakeGpuGraphicsBackend>(make_gfx_caps(true, true));
    auto backend_s = std::make_shared<FakeGpuGraphicsBackend>(make_gfx_caps(true, true));

    // Docked mode with Quick MUST still render 1280x720 offscreen.
    const BenchmarkReport quick_docked =
        run_gfx(backend_q, make_probe_snap(OperationMode::Docked), RunProfile::Quick);
    // Handheld mode with Standard MUST still render 1920x1080 offscreen.
    const BenchmarkReport std_handheld =
        run_gfx(backend_s, make_probe_snap(OperationMode::Handheld), RunProfile::Standard);

    KB_EXPECT_EQ(quick_docked.status, RunStatus::Completed);
    KB_EXPECT_EQ(std_handheld.status, RunStatus::Completed);
    KB_EXPECT_EQ(quick_docked.results.size(), 5U);
    KB_EXPECT_EQ(quick_docked.results.size(), std_handheld.results.size());

    for (const auto& [w, h] : backend_q->observed_resolutions) {
        KB_EXPECT_EQ(w, 1280U);
        KB_EXPECT_EQ(h, 720U);
    }
    for (const auto& [w, h] : backend_s->observed_resolutions) {
        KB_EXPECT_EQ(w, 1920U);
        KB_EXPECT_EQ(h, 1080U);
    }

    for (std::size_t i = 0; i < 5U; ++i) {
        const auto& qr = quick_docked.results[i];
        const auto& sr = std_handheld.results[i];
        KB_EXPECT_EQ(qr.resolution, std::optional<std::string>("1280x720"));
        KB_EXPECT_EQ(sr.resolution, std::optional<std::string>("1920x1080"));
        KB_EXPECT_TRUE(qr.comparable);
        KB_EXPECT_TRUE(sr.comparable);
        KB_EXPECT_TRUE(qr.validation.passed);
        KB_EXPECT_TRUE(sr.validation.passed);
        KB_EXPECT_TRUE(qr.graphics_meta.has_value());
        KB_EXPECT_TRUE(sr.graphics_meta.has_value());
        KB_EXPECT_EQ(qr.graphics_meta->presentation_mode, "offscreen_only");
        KB_EXPECT_TRUE(qr.graphics_meta->completed_frames >= 12U);
        KB_EXPECT_TRUE(sr.graphics_meta->completed_frames >= 30U);
        KB_EXPECT_TRUE(qr.graphics_meta->median_frame_ns.has_value());
        KB_EXPECT_TRUE(qr.graphics_meta->p95_frame_ns.has_value());
        KB_EXPECT_TRUE(qr.graphics_meta->p99_frame_ns.has_value());
        KB_EXPECT_TRUE(qr.graphics_meta->cpu_submit_median_ns.has_value());
        if (qr.timing_method != "cpu_submission") {
            KB_EXPECT_TRUE(qr.graphics_meta->gpu_exec_median_ns.has_value());
        } else {
            KB_EXPECT_FALSE(qr.graphics_meta->gpu_exec_median_ns.has_value());
        }
        KB_EXPECT_FALSE(qr.graphics_meta->vertex_shader_sha256.empty());
        KB_EXPECT_FALSE(qr.graphics_meta->fragment_shader_sha256.empty());
        KB_EXPECT_FALSE(are_workloads_comparable(qr, sr));
    }

    // Verify draw submission uses separate CPU submission timing method and precise recording+submission label
    KB_EXPECT_EQ(quick_docked.results[4].test_id, "gpu.graphics.draw_submission");
    KB_EXPECT_EQ(quick_docked.results[4].display_name, "CPU Draw Record & Submit");
    KB_EXPECT_EQ(quick_docked.results[4].timing_method, "cpu_submission");
    KB_EXPECT_EQ(quick_docked.results[4].metrics.unit, "KDraws/s");
}

KB_TEST(graphics_vk_timestamp_vs_wall_clock_fence_are_not_comparable) {
    const auto snap = make_probe_snap();
    auto ts_backend = std::make_shared<FakeGpuGraphicsBackend>(make_gfx_caps(true, true));
    auto wall_backend = std::make_shared<FakeGpuGraphicsBackend>(make_gfx_caps(true, false));

    const BenchmarkReport ts_rep = run_gfx(ts_backend, snap, RunProfile::Quick);
    const BenchmarkReport wall_rep = run_gfx(wall_backend, snap, RunProfile::Quick);

    KB_EXPECT_EQ(ts_rep.status, RunStatus::Completed);
    KB_EXPECT_EQ(wall_rep.status, RunStatus::Completed);
    for (std::size_t i = 0; i < 4U; ++i) {
        KB_EXPECT_EQ(ts_rep.results[i].timing_method, "vk_timestamp");
        KB_EXPECT_EQ(wall_rep.results[i].timing_method, "wall_clock_fence");
        KB_EXPECT_FALSE(are_workloads_comparable(ts_rep.results[i], wall_rep.results[i]));
        KB_EXPECT_TRUE(are_workloads_comparable(ts_rep.results[i], ts_rep.results[i]));
    }

    // Every frame in a slice uses the same method, and mixed slices cannot aggregate.
    KB_EXPECT_EQ(merge_gpu_timing_methods("vk_timestamp", "wall_clock_fence"), "wall_clock_fence");
    KB_EXPECT_EQ(merge_gpu_timing_methods("wall_clock_fence", "vk_timestamp"), "wall_clock_fence");
    KB_EXPECT_EQ(merge_gpu_timing_methods("vk_timestamp", "vk_timestamp"), "vk_timestamp");

    auto mixed_backend = std::make_shared<FakeGpuGraphicsBackend>(make_gfx_caps(true, true));
    mixed_backend->alternate_fallback_timing = true;
    const BenchmarkReport mixed_rep = run_gfx(mixed_backend, snap, RunProfile::Quick);
    KB_EXPECT_EQ(mixed_rep.status, RunStatus::Partial);
    KB_EXPECT_EQ(mixed_rep.results.size(), 5U);
    for (std::size_t i = 0; i < 4U; ++i) {
        KB_EXPECT_FALSE(mixed_rep.results[i].comparable);
        KB_EXPECT_TRUE(mixed_rep.results[i].error.has_value());
        KB_EXPECT_EQ(mixed_rep.results[i].error->code, "TIMING_METHOD_CHANGED");
        KB_EXPECT_FALSE(are_workloads_comparable(ts_rep.results[i], mixed_rep.results[i]));
    }
}

KB_TEST(graphics_device_lost_aborts_suite_and_preserves_vk_error) {
    const auto snap = make_probe_snap();
    auto backend = std::make_shared<FakeGpuGraphicsBackend>(make_gfx_caps(true, true));
    backend->inject_device_lost = true;
    backend->device_lost_on_call = 2;

    const BenchmarkReport rep = run_gfx(backend, snap, RunProfile::Quick);
    KB_EXPECT_EQ(rep.status, RunStatus::Failed);
    KB_EXPECT_EQ(rep.results.size(), 5U);
    KB_EXPECT_TRUE(backend->is_device_lost());
    KB_EXPECT_EQ(backend->execute_count, 2);
    for (const auto& r : rep.results) {
        KB_EXPECT_EQ(r.status, SubtestStatus::Failed);
        KB_EXPECT_FALSE(r.comparable);
        KB_EXPECT_TRUE(r.error.has_value());
        KB_EXPECT_TRUE(r.error->code.find("VK_ERROR_DEVICE_LOST") != std::string::npos);
    }
}

KB_TEST(graphics_low_memory_skips_1080p_without_downsizing_resolution) {
    // Available = 52 MiB, safety margin = 32 MiB -> safe ceiling = 20 MiB.
    // 1280x720 (~15 MiB) fits; 1920x1080 (~28 MiB) MUST skip with SKIPPED_INSUFFICIENT_MEMORY
    // without silently downsizing to 720p.
    const auto snap = make_probe_snap(
        OperationMode::Docked, 100ULL * 1024ULL * 1024ULL, 48ULL * 1024ULL * 1024ULL);

    auto backend_std = std::make_shared<FakeGpuGraphicsBackend>(make_gfx_caps(true, true));
    const BenchmarkReport std_rep = run_gfx(backend_std, snap, RunProfile::Standard);
    KB_EXPECT_EQ(std_rep.status, RunStatus::Failed);
    KB_EXPECT_EQ(backend_std->execute_count, 0);
    KB_EXPECT_EQ(std_rep.results.size(), 5U);
    for (const auto& r : std_rep.results) {
        KB_EXPECT_EQ(r.status, SubtestStatus::SkippedInsufficientMemory);
        KB_EXPECT_EQ(r.resolution, std::optional<std::string>("1920x1080"));
        KB_EXPECT_TRUE(r.required_bytes > 20ULL * 1024ULL * 1024ULL);
        KB_EXPECT_EQ(r.available_bytes, std::optional<std::uint64_t>(52ULL * 1024ULL * 1024ULL));
        KB_EXPECT_FALSE(r.comparable);
    }

    auto backend_q = std::make_shared<FakeGpuGraphicsBackend>(make_gfx_caps(true, true));
    const BenchmarkReport q_rep = run_gfx(backend_q, snap, RunProfile::Quick);
    KB_EXPECT_EQ(q_rep.status, RunStatus::Completed);
    KB_EXPECT_TRUE(backend_q->execute_count > 0);
}

KB_TEST(graphics_cancel_responds_within_one_second_and_corrupt_readback_fails_validation) {
    // 1. Cancellation latency <= 1 second
    {
        BenchmarkRunner runner;
        auto backend = std::make_shared<FakeGpuGraphicsBackend>(make_gfx_caps(true, true));
        backend->sleep_ms_per_frame = 60;
        PlatformHooks hooks = default_platform_hooks();
        hooks.build_suite = [backend](RunProfile p, const std::vector<std::int32_t>&) {
            return build_p0_gpu_graphics_suite(p, backend);
        };

        RunConfig cfg{RunProfile::Quick, "gpu", "", "gfx-cancel", false};
        KB_EXPECT_TRUE(runner.start(cfg, make_probe_snap(), hooks));
        KB_EXPECT_TRUE(kaibench::test::wait_until([&] {
            return backend->execute_count.load(std::memory_order_acquire) > 0;
        }, std::chrono::seconds(5)));

        const auto t0 = std::chrono::steady_clock::now();
        runner.request_cancel();
        runner.wait();
        const auto elapsed_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0)
                .count();
        KB_EXPECT_TRUE(elapsed_ms <= 1000);
        KB_EXPECT_EQ(runner.latest_report().status, RunStatus::Cancelled);
    }

    // 2. Readback validation failure
    {
        auto backend = std::make_shared<FakeGpuGraphicsBackend>(make_gfx_caps(true, true));
        backend->corrupt_output = true;
        const BenchmarkReport rep = run_gfx(backend, make_probe_snap(), RunProfile::Quick);
        KB_EXPECT_EQ(rep.status, RunStatus::Failed);
        KB_EXPECT_EQ(rep.results.size(), 5U);
        for (const auto& r : rep.results) {
            KB_EXPECT_EQ(r.status, SubtestStatus::Failed);
            KB_EXPECT_FALSE(r.validation.passed);
            KB_EXPECT_FALSE(r.comparable);
        }
    }

    // 3. Unavailable Vulkan never falls back to CPU
    {
        auto backend = std::make_shared<FakeGpuGraphicsBackend>(make_gfx_caps(false, false, -3));
        const BenchmarkReport rep = run_gfx(backend, make_probe_snap(), RunProfile::Quick);
        KB_EXPECT_EQ(rep.status, RunStatus::Failed);
        KB_EXPECT_EQ(rep.results.size(), 5U);
        KB_EXPECT_EQ(backend->execute_count, 0);
        for (const auto& r : rep.results) {
            KB_EXPECT_EQ(r.status, SubtestStatus::Unsupported);
            KB_EXPECT_FALSE(r.comparable);
        }
    }
}

class FakeVulkanDeviceOps final : public IVulkanDeviceOps {
public:
    struct FaultSpec {
        std::string op{};
        int trigger_on_call{1};
        std::int32_t rc{-4};
    };

    std::uint64_t fake_clock_ns{1'000'000ULL};
    bool use_real_clock{false};
    std::uint64_t clock_step_ns{250'000ULL};
    std::vector<FaultSpec> faults{};
    std::unordered_map<std::string, int> call_counts{};

    bool fence_returns_not_ready{false};
    int fence_not_ready_after_submits{0};  // if > 0, returns VK_NOT_READY once queue_submit count >= N
    std::int32_t fence_status_override{0};  // 0 = use fence_returns_not_ready
    std::int32_t wait_fence_override{0};    // 0 = normal, 2 = VK_TIMEOUT, -4 = VK_ERROR_DEVICE_LOST
    int wait_fence_timeout_after_calls{0};  // if > 0, return VK_TIMEOUT once call count >= N
    std::uint64_t ts_start_raw{1000ULL};
    std::uint64_t ts_end_raw{1001000ULL};
    bool device_lost_seen{false};
    bool device_wait_idle_called_after_loss{false};
    bool queue_wait_idle_called_after_loss{false};
    int double_destroy_count{0};
    int submit_while_pending_count{0};
    int submit_after_device_lost_count{0};
    std::set<VkHandle> destroyed_in_flight_buffers{};
    std::vector<VulkanMemoryHeapInfo> live_heaps{};

    std::set<VkHandle> live_handles{};
    std::unordered_map<VkHandle, std::vector<std::uint8_t>> mem_contents{};
    std::unordered_map<VkHandle, VkHandle> buf_to_mem{};
    std::unordered_map<VkHandle, VkHandle> pending_fence_buffers{};
    VkHandle last_compute_ab_buf_a{kNullVkHandle};
    VkHandle last_compute_ab_buf_b{kNullVkHandle};
    VkHandle active_compute_buf_a{kNullVkHandle};
    VkHandle active_compute_buf_b{kNullVkHandle};
    std::vector<std::uint8_t> rendered_rgba{};
    GpuGraphicsParams last_gfx_params{};
    bool pending_compute_work{false};
    bool pending_gfx_work{false};
    VkHandle active_compute_fence{kNullVkHandle};
    VkHandle active_gfx_fence{kNullVkHandle};
    VkHandle last_upload_staging_buf{kNullVkHandle};
    VkHandle last_upload_staging_mem{kNullVkHandle};

    std::size_t live_handle_count() const noexcept { return live_handles.size(); }
    int calls(const std::string& op) const {
        const auto it = call_counts.find(op);
        return (it == call_counts.end()) ? 0 : it->second;
    }

    void add_fault(std::string op, int on_call, std::int32_t rc) {
        faults.push_back(FaultSpec{std::move(op), on_call, rc});
    }

    std::uint64_t monotonic_now_ns() noexcept override {
        if (use_real_clock) {
            const auto tp = std::chrono::steady_clock::now().time_since_epoch();
            return static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(tp).count());
        }
        fake_clock_ns += clock_step_ns;
        return fake_clock_ns;
    }

    std::int32_t create_instance(std::uint32_t& out_api_version, VkHandle& out_instance) override {
        if (const auto rc = check_fault("create_instance")) return rc;
        out_api_version = (1U << 22U) | (3U << 12U);
        out_instance = alloc_handle();
        return 0;
    }
    void destroy_instance(VkHandle instance) override { free_handle(instance); }

    std::int32_t enumerate_first_physical_device(VkHandle, VkHandle& out_phys_device) override {
        if (const auto rc = check_fault("enumerate_first_physical_device")) return rc;
        out_phys_device = 0x9001ULL;
        return 0;
    }

    std::int32_t create_device(VkHandle,
                               const std::vector<std::uint32_t>&,
                               bool,
                               std::uint32_t,
                               VkHandle& out_device) override {
        if (const auto rc = check_fault("create_device")) return rc;
        out_device = alloc_handle();
        return 0;
    }
    void destroy_device(VkHandle device) override { free_handle(device); }

    void get_device_queue(VkHandle, std::uint32_t qf, VkHandle& out_queue) override {
        out_queue = 0xA000ULL + qf;
    }

    std::int32_t device_wait_idle(VkHandle) override {
        if (device_lost_seen) device_wait_idle_called_after_loss = true;
        if (const auto rc = check_fault("device_wait_idle")) return rc;
        return 0;
    }

    std::int32_t queue_wait_idle(VkHandle) override {
        if (device_lost_seen) queue_wait_idle_called_after_loss = true;
        if (const auto rc = check_fault("queue_wait_idle")) return rc;
        return 0;
    }

    bool track_live_budget_usage{false};
    std::uint64_t tracked_budget_base_usage{0ULL};
    std::unordered_map<VkHandle, std::uint64_t> handle_sizes{};

    std::int32_t query_device_memory_budget(VkHandle,
                                            bool,
                                            std::vector<VulkanMemoryHeapInfo>& out_heaps) override {
        ++call_counts["query_device_memory_budget"];
        out_heaps = live_heaps;
        if (track_live_budget_usage && !out_heaps.empty()) {
            std::uint64_t sum = tracked_budget_base_usage;
            for (const auto& [h, sz] : handle_sizes) {
                (void)h;
                sum += sz;
            }
            out_heaps[0].usage_bytes = sum;
        }
        return 0;
    }

    VulkanDepthFormat select_depth_format(VkHandle) override { return VulkanDepthFormat::D32Sfloat; }

    std::int32_t create_command_pool(VkHandle, std::uint32_t, VkHandle& out_pool) override {
        if (const auto rc = check_fault("create_command_pool")) return rc;
        out_pool = alloc_handle();
        return 0;
    }
    void destroy_command_pool(VkHandle, VkHandle pool) override { free_handle(pool); }

    std::int32_t allocate_command_buffer(VkHandle, VkHandle, VkHandle& out_cmd) override {
        if (const auto rc = check_fault("allocate_command_buffer")) return rc;
        out_cmd = 0xB000ULL + static_cast<std::uint64_t>(++call_counts["alloc_cb_seq"]);
        return 0;
    }

    std::int32_t reset_command_buffer(VkHandle) override {
        if (const auto rc = check_fault("reset_command_buffer")) return rc;
        return 0;
    }

    std::int32_t create_fence(VkHandle, VkHandle& out_fence) override {
        if (const auto rc = check_fault("create_fence")) return rc;
        out_fence = alloc_handle();
        return 0;
    }
    void destroy_fence(VkHandle, VkHandle fence) override { free_handle(fence); }

    std::int32_t reset_fence(VkHandle, VkHandle fence) override {
        if (const auto rc = check_fault("reset_fence")) return rc;
        if ((fence == active_compute_fence && pending_compute_work) ||
            (fence == active_gfx_fence && pending_gfx_work)) {
            ++submit_while_pending_count;
        }
        return 0;
    }

    bool is_fence_not_ready() const {
        if (fence_not_ready_after_submits > 0) {
            return calls("queue_submit") >= fence_not_ready_after_submits;
        }
        return fence_returns_not_ready;
    }

    std::int32_t get_fence_status(VkHandle, VkHandle) override {
        if (const auto rc = check_fault("get_fence_status")) return rc;
        if (fence_status_override != 0) return fence_status_override;
        if (is_fence_not_ready()) return 1;  // VK_NOT_READY
        pending_compute_work = false;
        pending_gfx_work = false;
        pending_fence_buffers.clear();
        return 0;
    }

    std::int32_t wait_for_fence(VkHandle, VkHandle fence, std::uint64_t timeout_ns) override {
        if (const auto rc = check_fault("wait_for_fence")) return rc;
        if (wait_fence_override != 0) {
            if (wait_fence_override == -4) device_lost_seen = true;
            return wait_fence_override;
        }
        if (wait_fence_timeout_after_calls > 0 &&
            call_counts["wait_for_fence"] >= wait_fence_timeout_after_calls) {
            return 2;  // VK_TIMEOUT
        }
        if (is_fence_not_ready() && timeout_ns == 0ULL) {
            return 2;  // VK_TIMEOUT when polling during cancel
        }
        if (is_fence_not_ready()) {
            if (!use_real_clock) {
                fake_clock_ns += std::min<std::uint64_t>(timeout_ns, 50'000'000ULL);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return 2;
        }
        if (fence == active_compute_fence) pending_compute_work = false;
        if (fence == active_gfx_fence) pending_gfx_work = false;
        pending_fence_buffers.erase(fence);
        return 0;
    }

    std::int32_t create_timestamp_query_pool(VkHandle, std::uint32_t, VkHandle& out_pool) override {
        if (const auto rc = check_fault("create_timestamp_query_pool")) return rc;
        out_pool = alloc_handle();
        return 0;
    }
    void destroy_query_pool(VkHandle, VkHandle pool) override { free_handle(pool); }

    std::int32_t get_timestamp_query_results(VkHandle,
                                             VkHandle,
                                             std::uint64_t& out_start,
                                             std::uint64_t& out_end) override {
        if (const auto rc = check_fault("get_timestamp_query_results")) return rc;
        out_start = ts_start_raw;
        out_end = ts_end_raw;
        return 0;
    }

    std::int32_t create_allocated_buffer(VkHandle,
                                         VkHandle,
                                         std::uint64_t size,
                                         VulkanBufferKind kind,
                                         VkHandle& out_buf,
                                         VkHandle& out_mem,
                                         std::uint64_t& out_alloc_size,
                                         std::string& out_failed_op) override {
        if (const auto rc = check_fault("create_allocated_buffer")) {
            out_failed_op = "vkAllocateMemory";
            return rc;
        }
        out_buf = alloc_handle();
        out_mem = alloc_handle();
        out_alloc_size = size;
        buf_to_mem[out_buf] = out_mem;
        handle_sizes[out_mem] = size;
        mem_contents[out_mem].assign(static_cast<std::size_t>(size), 0U);
        if (kind == VulkanBufferKind::UploadStaging) {
            last_upload_staging_buf = out_buf;
            last_upload_staging_mem = out_mem;
        }
        return 0;
    }
    void destroy_buffer(VkHandle, VkHandle buf) override {
        for (const auto& [f, b] : pending_fence_buffers) {
            (void)f;
            if (b == buf) destroyed_in_flight_buffers.insert(buf);
        }
        free_handle(buf);
    }
    void free_memory(VkHandle, VkHandle mem) override {
        mem_contents.erase(mem);
        handle_sizes.erase(mem);
        free_handle(mem);
    }

    std::int32_t write_mapped_memory(VkHandle,
                                     VkHandle mem,
                                     const void* data,
                                     std::size_t size) override {
        if (const auto rc = check_fault("write_mapped_memory")) return rc;
        auto it = mem_contents.find(mem);
        if (it == mem_contents.end()) return -5;
        if (it->second.size() < size) it->second.resize(size);
        std::memcpy(it->second.data(), data, size);
        return 0;
    }
    std::int32_t read_mapped_memory(VkHandle,
                                    VkHandle mem,
                                    void* out_data,
                                    std::size_t size) override {
        if (const auto rc = check_fault("read_mapped_memory")) return rc;
        auto it = mem_contents.find(mem);
        if (it == mem_contents.end() || it->second.size() < size) return -5;
        std::memcpy(out_data, it->second.data(), size);
        return 0;
    }

    std::int32_t create_compute_descriptor_set_layout(VkHandle, VkHandle& out_layout) override {
        if (const auto rc = check_fault("create_compute_descriptor_set_layout")) return rc;
        out_layout = alloc_handle();
        return 0;
    }
    void destroy_descriptor_set_layout(VkHandle, VkHandle layout) override { free_handle(layout); }

    std::int32_t create_compute_pipeline_layout(VkHandle,
                                                VkHandle,
                                                std::uint32_t,
                                                VkHandle& out_layout) override {
        if (const auto rc = check_fault("create_compute_pipeline_layout")) return rc;
        out_layout = alloc_handle();
        return 0;
    }
    void destroy_pipeline_layout(VkHandle, VkHandle layout) override { free_handle(layout); }

    std::int32_t create_compute_descriptor_pool_and_sets(VkHandle,
                                                         VkHandle,
                                                         VkHandle& out_pool,
                                                         VkHandle& out_set_ab,
                                                         VkHandle& out_set_ba) override {
        if (const auto rc = check_fault("create_compute_descriptor_pool_and_sets")) return rc;
        out_pool = alloc_handle();
        out_set_ab = 0xC001ULL;
        out_set_ba = 0xC002ULL;
        return 0;
    }
    void destroy_descriptor_pool(VkHandle, VkHandle pool) override { free_handle(pool); }

    void update_compute_descriptor_sets(VkHandle,
                                        VkHandle,
                                        VkHandle,
                                        VkHandle buf_a,
                                        VkHandle buf_b,
                                        std::uint64_t) override {
        active_compute_buf_a = buf_a;
        active_compute_buf_b = buf_b;
    }

    std::int32_t create_shader_module(VkHandle,
                                      const std::uint32_t*,
                                      std::size_t,
                                      VkHandle& out_mod) override {
        if (const auto rc = check_fault("create_shader_module")) return rc;
        out_mod = alloc_handle();
        return 0;
    }
    void destroy_shader_module(VkHandle, VkHandle mod) override { free_handle(mod); }

    std::int32_t create_compute_pipeline(VkHandle,
                                         VkHandle,
                                         VkHandle,
                                         VkHandle& out_pipe) override {
        if (const auto rc = check_fault("create_compute_pipeline")) return rc;
        out_pipe = alloc_handle();
        return 0;
    }
    void destroy_pipeline(VkHandle, VkHandle pipe) override { free_handle(pipe); }

    std::int32_t record_buffer_copy(VkHandle,
                                    VkHandle src,
                                    VkHandle dst,
                                    std::uint64_t size,
                                    bool) override {
        if (const auto rc = check_fault("record_buffer_copy")) return rc;
        if (src == last_upload_staging_buf) {
            pending_upload_staging_ = src;
        }
        auto it_src = buf_to_mem.find(src);
        auto it_dst = buf_to_mem.find(dst);
        if (it_src != buf_to_mem.end() && it_dst != buf_to_mem.end()) {
            auto& m_src = mem_contents[it_src->second];
            auto& m_dst = mem_contents[it_dst->second];
            if (m_src.size() >= size && m_dst.size() >= size) {
                std::memcpy(m_dst.data(), m_src.data(), static_cast<std::size_t>(size));
            }
        }
        return 0;
    }

    std::int32_t record_compute_dispatch(VkHandle,
                                         VkHandle,
                                         bool,
                                         VkHandle,
                                         VkHandle,
                                         VkHandle,
                                         VkHandle,
                                         const GpuDispatchParams& params) override {
        if (const auto rc = check_fault("record_compute_dispatch")) return rc;
        auto it_a = buf_to_mem.find(active_compute_buf_a);
        auto it_b = buf_to_mem.find(active_compute_buf_b);
        if (it_a != buf_to_mem.end() && it_b != buf_to_mem.end()) {
            const auto& in_bytes = mem_contents[it_a->second];
            auto& out_bytes = mem_contents[it_b->second];
            out_bytes.resize(in_bytes.size());
            if (params.kernel == GpuKernelKind::Fp32Fma) {
                const auto* in_f = reinterpret_cast<const float*>(in_bytes.data());
                auto* out_f = reinterpret_cast<float*>(out_bytes.data());
                const std::size_t n = in_bytes.size() / sizeof(float);
                std::unordered_map<std::uint32_t, float> cache;
                for (std::size_t i = 0; i < n; ++i) {
                    std::uint32_t bits = 0U;
                    std::memcpy(&bits, &in_f[i], sizeof(bits));
                    auto [it, ins] = cache.emplace(bits, 0.0f);
                    if (ins) {
                        it->second = reference_fma_fp32_element(
                            in_f[i], params.iterations, params.scale, params.bias);
                    }
                    out_f[i] = it->second;
                }
            } else if (params.kernel == GpuKernelKind::Fp16Fma) {
                const auto* in_h = reinterpret_cast<const std::uint16_t*>(in_bytes.data());
                auto* out_h = reinterpret_cast<std::uint16_t*>(out_bytes.data());
                const std::size_t n = in_bytes.size() / sizeof(std::uint16_t);
                std::unordered_map<std::uint16_t, std::uint16_t> cache;
                for (std::size_t i = 0; i < n; ++i) {
                    auto [it, ins] = cache.emplace(in_h[i], std::uint16_t{0});
                    if (ins) {
                        it->second = float32_to_fp16_bits(reference_fma_fp16_element(
                            fp16_bits_to_float32(in_h[i]), params.iterations, params.scale, params.bias));
                    }
                    out_h[i] = it->second;
                }
            } else {
                const auto* in_f = reinterpret_cast<const float*>(in_bytes.data());
                const std::size_t n = in_bytes.size() / sizeof(float);
                const float total_bias = params.bias * static_cast<float>(params.passes);
                auto* target_f = ((params.passes % 2U) == 1U)
                                     ? reinterpret_cast<float*>(out_bytes.data())
                                     : reinterpret_cast<float*>(mem_contents[it_a->second].data());
                for (std::size_t i = 0; i < n; ++i) {
                    target_f[i] = in_f[i] + total_bias;
                }
            }
        }
        return 0;
    }

    std::int32_t queue_submit(VkHandle, VkHandle, VkHandle fence) override {
        if (device_lost_seen) ++submit_after_device_lost_count;
        if (const auto rc = check_fault("queue_submit")) return rc;
        if (pending_compute_work && fence == active_compute_fence) ++submit_while_pending_count;
        if (pending_gfx_work && fence == active_gfx_fence) ++submit_while_pending_count;
        if (pending_upload_staging_ != kNullVkHandle) {
            pending_fence_buffers[fence] = pending_upload_staging_;
            pending_upload_staging_ = kNullVkHandle;
        }
        return 0;
    }

    std::int32_t create_texture_descriptor_set_layout(VkHandle, VkHandle& out_layout) override {
        if (const auto rc = check_fault("create_texture_descriptor_set_layout")) return rc;
        out_layout = alloc_handle();
        return 0;
    }
    std::int32_t create_graphics_pipeline_layout(VkHandle,
                                                 VkHandle,
                                                 std::uint32_t,
                                                 VkHandle& out_layout) override {
        if (const auto rc = check_fault("create_graphics_pipeline_layout")) return rc;
        out_layout = alloc_handle();
        return 0;
    }
    std::int32_t create_texture_descriptor_pool_and_set(VkHandle,
                                                        VkHandle,
                                                        VkHandle& out_pool,
                                                        VkHandle& out_set) override {
        if (const auto rc = check_fault("create_texture_descriptor_pool_and_set")) return rc;
        out_pool = alloc_handle();
        out_set = 0xD001ULL;
        return 0;
    }
    std::int32_t create_render_pass(VkHandle, VulkanDepthFormat, VkHandle& out_render_pass) override {
        if (const auto rc = check_fault("create_render_pass")) return rc;
        out_render_pass = alloc_handle();
        return 0;
    }
    void destroy_render_pass(VkHandle, VkHandle render_pass) override { free_handle(render_pass); }

    std::int32_t create_allocated_image_2d(VkHandle,
                                           VkHandle,
                                           std::uint32_t,
                                           std::uint32_t,
                                           VulkanImageKind,
                                           VulkanDepthFormat,
                                           VkHandle& out_img,
                                           VkHandle& out_mem,
                                           VkHandle& out_view,
                                           std::uint64_t& out_alloc_size,
                                           std::string& out_failed_op) override {
        if (const auto rc = check_fault("create_allocated_image_2d")) {
            out_failed_op = "vkCreateImage";
            return rc;
        }
        out_img = alloc_handle();
        out_mem = alloc_handle();
        out_view = alloc_handle();
        out_alloc_size = 4096ULL;
        return 0;
    }
    void destroy_image_view(VkHandle, VkHandle view) override { free_handle(view); }
    void destroy_image(VkHandle, VkHandle img) override { free_handle(img); }

    std::int32_t create_framebuffer(VkHandle,
                                    VkHandle,
                                    VkHandle,
                                    VkHandle,
                                    std::uint32_t,
                                    std::uint32_t,
                                    VkHandle& out_fb) override {
        if (const auto rc = check_fault("create_framebuffer")) return rc;
        out_fb = alloc_handle();
        return 0;
    }
    void destroy_framebuffer(VkHandle, VkHandle fb) override { free_handle(fb); }

    std::int32_t create_sampler(VkHandle, VkHandle& out_sampler) override {
        if (const auto rc = check_fault("create_sampler")) return rc;
        out_sampler = alloc_handle();
        return 0;
    }
    void destroy_sampler(VkHandle, VkHandle sampler) override { free_handle(sampler); }
    void update_texture_descriptor_set(VkHandle, VkHandle, VkHandle, VkHandle) override {}

    std::int32_t record_texture_upload(VkHandle, VkHandle, VkHandle, std::uint32_t, std::uint32_t) override {
        if (const auto rc = check_fault("record_texture_upload")) return rc;
        return 0;
    }
    std::int32_t record_color_readback(VkHandle,
                                       VkHandle,
                                       VkHandle staging_buf,
                                       std::uint32_t width,
                                       std::uint32_t height) override {
        if (const auto rc = check_fault("record_color_readback")) return rc;
        auto it = buf_to_mem.find(staging_buf);
        if (it != buf_to_mem.end()) {
            if (rendered_rgba.size() != static_cast<std::size_t>(width) * height * 4U) {
                render_reference_graphics_frame(
                    last_gfx_params.kind, width, height, last_gfx_params.batch_count, rendered_rgba);
            }
            mem_contents[it->second] = rendered_rgba;
        }
        return 0;
    }
    std::int32_t create_graphics_pipeline(VkHandle,
                                          VkHandle,
                                          VkHandle,
                                          VkHandle,
                                          VkHandle,
                                          GpuGraphicsWorkloadKind,
                                          VkHandle& out_pipe) override {
        if (const auto rc = check_fault("create_graphics_pipeline")) return rc;
        out_pipe = alloc_handle();
        return 0;
    }
    std::int32_t record_graphics_frame(VkHandle,
                                       VkHandle,
                                       bool,
                                       VkHandle,
                                       VkHandle,
                                       VkHandle,
                                       VkHandle,
                                       VkHandle,
                                       VkHandle,
                                       VkHandle,
                                       VkHandle,
                                       std::uint32_t,
                                       const GpuGraphicsParams& params,
                                       std::uint32_t) override {
        if (const auto rc = check_fault("record_graphics_frame")) return rc;
        last_gfx_params = params;
        return 0;
    }

private:
    VkHandle next_handle_{1000ULL};
    VkHandle pending_upload_staging_{kNullVkHandle};

    VkHandle alloc_handle() {
        const VkHandle h = next_handle_++;
        live_handles.insert(h);
        return h;
    }
    void free_handle(VkHandle h) {
        if (h == kNullVkHandle) return;
        if (live_handles.erase(h) == 0U) {
            ++double_destroy_count;
        }
    }
    std::int32_t check_fault(const std::string& op) {
        const int c = ++call_counts[op];
        for (const auto& f : faults) {
            if (f.op == op && c == f.trigger_on_call) {
                if (f.rc == -4) device_lost_seen = true;
                return f.rc;
            }
        }
        return 0;
    }
};

GpuDispatchParams make_small_compute_params() {
    GpuDispatchParams p{};
    p.kernel = GpuKernelKind::Fp32Fma;
    p.test_id = "gpu.compute.fp32.fma";
    p.spirv_words = shaders::kFmaFp32SpvWords.data();
    p.spirv_word_count = shaders::kFmaFp32SpvWords.size();
    p.spirv_sha256 = std::string(shaders::kFmaFp32SpvSha256);
    p.workgroup_size_x = 64U;
    p.element_count = 128U;
    p.iterations = 8U;
    p.scale = 0.9990234375f;
    p.bias = 0.0009765625f;
    p.passes = 1U;
    p.fence_timeout_ns = 500'000'000ULL;
    p.required_bytes = 128ULL * 4ULL * 3ULL;
    return p;
}

std::vector<std::uint8_t> make_small_compute_input(std::uint32_t elements = 128U) {
    std::vector<std::uint8_t> in(elements * sizeof(float));
    auto* f = reinterpret_cast<float*>(in.data());
    for (std::uint32_t i = 0U; i < elements; ++i) {
        f[i] = static_cast<float>(i % 64U) * 0.03125f;
    }
    return in;
}

GpuGraphicsParams make_small_gfx_params(GpuGraphicsWorkloadKind kind = GpuGraphicsWorkloadKind::FillRate,
                                        std::uint32_t w = 64U,
                                        std::uint32_t h = 64U) {
    GpuGraphicsParams p{};
    p.kind = kind;
    p.test_id = (kind == GpuGraphicsWorkloadKind::DrawSubmission) ? "gpu.graphics.draw_submission"
                                                                : "gpu.graphics.fill_rate";
    p.width = w;
    p.height = h;
    p.vert_spirv_words = shaders::kGfxQuadVertSpvWords.data();
    p.vert_spirv_word_count = shaders::kGfxQuadVertSpvWords.size();
    p.frag_spirv_words = shaders::kGfxFillFragSpvWords.data();
    p.frag_spirv_word_count = shaders::kGfxFillFragSpvWords.size();
    p.vert_sha256 = std::string(shaders::kGfxQuadVertSpvSha256);
    p.frag_sha256 = std::string(shaders::kGfxFillFragSpvSha256);
    p.frames_per_slice = 2U;
    p.batch_count = 4U;
    p.required_bytes = static_cast<std::uint64_t>(w) * h * 12ULL;
    p.fence_timeout_ns = 500'000'000ULL;
    return p;
}

KB_TEST(vulkan_backend_partial_init_failure_leaks_zero_handles) {
    const std::vector<std::pair<std::string, int>> init_faults = {
        {"create_instance", 1},
        {"enumerate_first_physical_device", 1},
        {"create_device", 1},
        {"create_command_pool", 1},
        {"allocate_command_buffer", 1},
        {"create_fence", 1},
        {"create_compute_descriptor_set_layout", 1},
        {"create_compute_pipeline_layout", 1},
        {"create_compute_descriptor_pool_and_sets", 1},
        {"create_compute_pipeline", 1},
    };
    const std::atomic<bool> no_cancel{false};
    for (const auto& [op, nth] : init_faults) {
        auto ops = std::make_shared<FakeVulkanDeviceOps>();
        ops->add_fault(op, nth, -3);
        auto backend = create_vulkan_backend_with_ops(make_gfx_caps(true, true), ops);
        std::vector<std::uint8_t> out;
        const GpuDispatchResult r =
            backend->dispatch_compute(make_small_compute_params(), make_small_compute_input(), out, no_cancel);
        KB_EXPECT_FALSE(r.ok);
        KB_EXPECT_EQ(r.vk_result, -3);
        backend.reset();
        KB_EXPECT_EQ(ops->live_handle_count(), 0U);
        KB_EXPECT_EQ(ops->double_destroy_count, 0);
    }

    const std::vector<std::pair<std::string, int>> gfx_faults = {
        {"create_command_pool", 2},
        {"create_fence", 2},
        {"create_texture_descriptor_pool_and_set", 1},
        {"create_render_pass", 1},
        {"create_allocated_image_2d", 2},
        {"create_framebuffer", 1},
        {"create_allocated_buffer", 4},
        {"create_sampler", 1},
        {"create_graphics_pipeline", 1},
    };
    for (const auto& [op, nth] : gfx_faults) {
        auto ops = std::make_shared<FakeVulkanDeviceOps>();
        ops->add_fault(op, nth, -2);
        auto backend = create_vulkan_backend_with_ops(make_gfx_caps(true, true), ops);
        std::vector<std::uint8_t> rgba;
        const GpuGraphicsResult r =
            backend->execute_graphics(make_small_gfx_params(), rgba, no_cancel);
        KB_EXPECT_FALSE(r.ok);
        KB_EXPECT_EQ(r.vk_result, -2);
        backend.reset();
        KB_EXPECT_EQ(ops->live_handle_count(), 0U);
        KB_EXPECT_EQ(ops->double_destroy_count, 0);
    }
}

KB_TEST(vulkan_backend_fence_timeout_and_pending_submission_recovery) {
    auto ops = std::make_shared<FakeVulkanDeviceOps>();
    ops->fence_returns_not_ready = true;
    auto backend = create_vulkan_backend_with_ops(make_gfx_caps(true, true), ops);
    const std::atomic<bool> no_cancel{false};

    // 1. Compute submission times out cleanly without destroying live buffers/pools/fences
    std::vector<std::uint8_t> out;
    const GpuDispatchResult r1 =
        backend->dispatch_compute(make_small_compute_params(), make_small_compute_input(), out, no_cancel);
    KB_EXPECT_FALSE(r1.ok);
    KB_EXPECT_TRUE(r1.timed_out);
    KB_EXPECT_FALSE(r1.cancelled);
    KB_EXPECT_EQ(r1.vk_result, 2);
    const std::size_t live_while_pending = ops->live_handle_count();
    KB_EXPECT_TRUE(live_while_pending > 0U);

    // 2. Subsequent call while fence is still VK_NOT_READY must reject without submitting
    const int submits_before = ops->calls("queue_submit");
    const GpuDispatchResult r2 =
        backend->dispatch_compute(make_small_compute_params(), make_small_compute_input(), out, no_cancel);
    KB_EXPECT_FALSE(r2.ok);
    KB_EXPECT_EQ(r2.vk_result, 2);
    KB_EXPECT_EQ(ops->calls("queue_submit"), submits_before);
    KB_EXPECT_EQ(ops->submit_while_pending_count, 0);

    // 3. Once the GPU fence completes, next submission reuses command pool/fence cleanly
    ops->fence_returns_not_ready = false;
    const GpuDispatchResult r3 =
        backend->dispatch_compute(make_small_compute_params(), make_small_compute_input(), out, no_cancel);
    KB_EXPECT_TRUE(r3.ok);
    KB_EXPECT_EQ(out.size(), 128U * sizeof(float));

    backend.reset();
    KB_EXPECT_EQ(ops->live_handle_count(), 0U);
    KB_EXPECT_EQ(ops->double_destroy_count, 0);
}

KB_TEST(vulkan_backend_bounded_cancel_and_deferred_staging_cleanup) {
    // 1. Bounded cancel <= 1s during active fence wait without destroying in-flight resources
    {
        auto ops = std::make_shared<FakeVulkanDeviceOps>();
        ops->use_real_clock = true;
        // Submit #1 is upload_input copy; submit #2 is the compute kernel dispatch we cancel mid-wait.
        ops->fence_not_ready_after_submits = 2;
        auto backend = create_vulkan_backend_with_ops(make_gfx_caps(true, true), ops);

        std::atomic<bool> cancel{false};
        std::thread canceller([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
            cancel.store(true, std::memory_order_release);
        });

        const auto t0 = std::chrono::steady_clock::now();
        std::vector<std::uint8_t> out;
        const GpuDispatchResult r = backend->dispatch_compute(
            make_small_compute_params(), make_small_compute_input(), out, cancel);
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - t0)
                                    .count();
        canceller.join();

        KB_EXPECT_FALSE(r.ok);
        KB_EXPECT_TRUE(r.cancelled);
        KB_EXPECT_FALSE(r.timed_out);
        KB_EXPECT_TRUE(elapsed_ms <= 1000);
        KB_EXPECT_TRUE(ops->live_handle_count() > 0U);

        ops->fence_not_ready_after_submits = 0;
        backend.reset();
        KB_EXPECT_EQ(ops->live_handle_count(), 0U);
    }

    // 2. Deferred staging during graphics asset upload timeout is NOT destroyed while pending,
    //    and IS drained once the fence signals.
    {
        auto ops = std::make_shared<FakeVulkanDeviceOps>();
        ops->wait_fence_timeout_after_calls = 3;  // timeout on 3rd upload copy inside ensure_graphics_assets
        ops->fence_status_override = 1;           // VK_NOT_READY
        auto backend = create_vulkan_backend_with_ops(make_gfx_caps(true, true), ops);
        const std::atomic<bool> no_cancel{false};

        std::vector<std::uint8_t> rgba;
        const GpuGraphicsResult r1 =
            backend->execute_graphics(make_small_gfx_params(), rgba, no_cancel);
        KB_EXPECT_FALSE(r1.ok);
        KB_EXPECT_EQ(r1.vk_result, 2);
        // Upload staging buffer must NOT have been destroyed while fence was pending!
        KB_EXPECT_TRUE(ops->destroyed_in_flight_buffers.empty());
        KB_EXPECT_TRUE(ops->live_handles.count(ops->last_upload_staging_buf) == 1U);

        // Next call while still VK_NOT_READY keeps staging deferred
        const GpuGraphicsResult r2 =
            backend->execute_graphics(make_small_gfx_params(), rgba, no_cancel);
        KB_EXPECT_FALSE(r2.ok);
        KB_EXPECT_TRUE(ops->live_handles.count(ops->last_upload_staging_buf) == 1U);

        // Flip fence to signaled -> deferred staging & partial assets drain and new run succeeds
        const VkHandle deferred_buf = ops->last_upload_staging_buf;
        ops->wait_fence_timeout_after_calls = 0;
        ops->fence_status_override = 0;
        const GpuGraphicsResult r3 =
            backend->execute_graphics(make_small_gfx_params(), rgba, no_cancel);
        KB_EXPECT_TRUE(r3.ok);
        KB_EXPECT_EQ(ops->live_handles.count(deferred_buf), 0U);

        backend.reset();
        KB_EXPECT_EQ(ops->live_handle_count(), 0U);
        KB_EXPECT_EQ(ops->double_destroy_count, 0);
    }
}

KB_TEST(vulkan_backend_device_loss_quarantine_skips_wait_idle_and_blocks_submissions) {
    auto ops = std::make_shared<FakeVulkanDeviceOps>();
    ops->add_fault("get_timestamp_query_results", 1, -4);  // VK_ERROR_DEVICE_LOST during graphics
    auto backend = create_vulkan_backend_with_ops(make_gfx_caps(true, true), ops);
    const std::atomic<bool> no_cancel{false};

    std::vector<std::uint8_t> rgba;
    const GpuGraphicsResult r1 =
        backend->execute_graphics(make_small_gfx_params(), rgba, no_cancel);
    KB_EXPECT_FALSE(r1.ok);
    KB_EXPECT_TRUE(r1.device_lost);
    KB_EXPECT_EQ(r1.vk_result, -4);
    KB_EXPECT_TRUE(backend->is_device_lost());

    const int submits_before = ops->calls("queue_submit");
    std::vector<std::uint8_t> out;
    const GpuDispatchResult r2 =
        backend->dispatch_compute(make_small_compute_params(), make_small_compute_input(), out, no_cancel);
    KB_EXPECT_FALSE(r2.ok);
    KB_EXPECT_TRUE(r2.device_lost);
    KB_EXPECT_EQ(ops->calls("queue_submit"), submits_before);
    KB_EXPECT_EQ(ops->submit_after_device_lost_count, 0);

    backend.reset();
    KB_EXPECT_FALSE(ops->device_wait_idle_called_after_loss);
    KB_EXPECT_FALSE(ops->queue_wait_idle_called_after_loss);
    KB_EXPECT_EQ(ops->live_handle_count(), 0U);
    KB_EXPECT_EQ(ops->double_destroy_count, 0);
}

KB_TEST(vulkan_backend_target_replacement_and_repeated_runs_reuse_resources_cleanly) {
    auto ops = std::make_shared<FakeVulkanDeviceOps>();
    auto backend = create_vulkan_backend_with_ops(make_gfx_caps(true, true), ops);
    const std::atomic<bool> no_cancel{false};

    std::vector<std::uint8_t> out;
    std::vector<std::uint8_t> rgba;
    KB_EXPECT_TRUE(
        backend->dispatch_compute(make_small_compute_params(), make_small_compute_input(), out, no_cancel).ok);
    KB_EXPECT_TRUE(
        backend->execute_graphics(make_small_gfx_params(GpuGraphicsWorkloadKind::FillRate, 64U, 64U), rgba, no_cancel).ok);
    // Target replacement: 64x64 -> 96x48 -> 64x64
    KB_EXPECT_TRUE(
        backend->execute_graphics(make_small_gfx_params(GpuGraphicsWorkloadKind::FillRate, 96U, 48U), rgba, no_cancel).ok);
    KB_EXPECT_TRUE(
        backend->execute_graphics(make_small_gfx_params(GpuGraphicsWorkloadKind::FillRate, 64U, 64U), rgba, no_cancel).ok);
    KB_EXPECT_TRUE(
        backend->dispatch_compute(make_small_compute_params(), make_small_compute_input(), out, no_cancel).ok);

    // Logical device and render pass are created ONCE across repeated runs and target replacements
    KB_EXPECT_EQ(ops->calls("create_device"), 1);
    KB_EXPECT_EQ(ops->calls("create_render_pass"), 1);
    KB_EXPECT_EQ(ops->calls("create_graphics_pipeline"), 1);
    KB_EXPECT_TRUE(ops->calls("queue_wait_idle") >= 2);

    backend.reset();
    KB_EXPECT_EQ(ops->live_handle_count(), 0U);
    KB_EXPECT_EQ(ops->double_destroy_count, 0);
}

KB_TEST(vulkan_backend_timestamp_masking_wrapping_period_and_cpu_record_vs_submit_split) {
    auto caps = make_gfx_caps(true, true);
    caps.timestamp_valid_bits = 36U;
    caps.graphics_timestamp_valid_bits = 32U;
    caps.timestamp_period_ns = 10.0f;

    auto ops = std::make_shared<FakeVulkanDeviceOps>();
    // Compute: 36-bit wraparound with upper garbage bits -> delta 32 ticks * 10 ns = 320 ns
    ops->ts_start_raw = 0xABCD000FFFFFFFF0ULL;
    ops->ts_end_raw = 0x1234000000000010ULL;
    auto backend = create_vulkan_backend_with_ops(caps, ops);
    const std::atomic<bool> no_cancel{false};

    std::vector<std::uint8_t> out;
    const GpuDispatchResult dres =
        backend->dispatch_compute(make_small_compute_params(), make_small_compute_input(), out, no_cancel);
    KB_EXPECT_TRUE(dres.ok);
    KB_EXPECT_EQ(dres.timing_method, "vk_timestamp");
    KB_EXPECT_EQ(dres.duration_ns, 320ULL);

    // Graphics: 32-bit wraparound with upper garbage bits -> delta 32 ticks * 10 ns = 320 ns
    // + separated cpu_record_ns vs cpu_queue_submit_ns
    std::vector<std::uint8_t> rgba;
    const GpuGraphicsResult gres =
        backend->execute_graphics(make_small_gfx_params(), rgba, no_cancel);
    KB_EXPECT_TRUE(gres.ok);
    KB_EXPECT_EQ(gres.timing_method, "vk_timestamp");
    KB_EXPECT_EQ(gres.frame_gpu_ns.size(), 2U);
    KB_EXPECT_EQ(gres.frame_gpu_ns[0], 320ULL);
    KB_EXPECT_EQ(gres.frame_cpu_record_ns.size(), 2U);
    KB_EXPECT_EQ(gres.frame_cpu_queue_submit_ns.size(), 2U);
    KB_EXPECT_TRUE(gres.total_cpu_record_ns > 0ULL);
    KB_EXPECT_TRUE(gres.total_cpu_queue_submit_ns > 0ULL);
    KB_EXPECT_EQ(gres.total_cpu_submit_ns, gres.total_cpu_record_ns + gres.total_cpu_queue_submit_ns);

    // DrawSubmission reports cpu_submission directly from backend
    const GpuGraphicsResult draw_res = backend->execute_graphics(
        make_small_gfx_params(GpuGraphicsWorkloadKind::DrawSubmission), rgba, no_cancel);
    KB_EXPECT_TRUE(draw_res.ok);
    KB_EXPECT_EQ(draw_res.timing_method, "cpu_submission");
    KB_EXPECT_EQ(draw_res.depth_format, "NONE");
}

KB_TEST(vulkan_backend_cross_suite_eviction_and_oom_skip) {
    auto caps = make_gfx_caps(true, true);
    auto ops = std::make_shared<FakeVulkanDeviceOps>();
    VulkanMemoryHeapInfo heap{};
    heap.heap_index = 0U;
    heap.is_device_local = true;
    heap.capacity_bytes = 64ULL * 1024ULL * 1024ULL;
    heap.budget_bytes = 4ULL * 1024ULL * 1024ULL;
    heap.usage_bytes = 0ULL;
    ops->live_heaps.push_back(heap);
    // Initial caps allow 4 MiB; compute uses 3 * 512 B = 1536 B, gfx needs 3 MiB.
    caps.memory_heaps = ops->live_heaps;

    auto backend = create_vulkan_backend_with_ops(caps, ops);
    const std::atomic<bool> no_cancel{false};

    // Request oversized graphics target (> 4 MiB) -> SKIPPED_INSUFFICIENT_MEMORY
    auto big_gfx = make_small_gfx_params(GpuGraphicsWorkloadKind::FillRate, 64U, 64U);
    big_gfx.required_bytes = 10ULL * 1024ULL * 1024ULL;
    std::vector<std::uint8_t> rgba;
    const GpuGraphicsResult oom_res = backend->execute_graphics(big_gfx, rgba, no_cancel);
    KB_EXPECT_FALSE(oom_res.ok);
    KB_EXPECT_TRUE(oom_res.insufficient_memory);
    KB_EXPECT_EQ(oom_res.vk_result, -2);
    KB_EXPECT_EQ(oom_res.available_bytes, std::optional<std::uint64_t>(4ULL * 1024ULL * 1024ULL));

    // Now test cross-suite eviction: compute allocates buffers (tracked in live budget), leaving < 3 MiB free;
    // graphics needs 3 MiB -> backend evicts idle compute buffers, live budget increases, and graphics succeeds!
    ops->track_live_budget_usage = true;
    ops->tracked_budget_base_usage = 1ULL * 1024ULL * 1024ULL;
    auto comp_p = make_small_compute_params();
    comp_p.element_count = 131072U;  // 512 KiB per buffer -> 1.5 MiB total (3 buffers)
    comp_p.required_bytes = 131072ULL * 4ULL * 3ULL;
    std::vector<std::uint8_t> out;
    KB_EXPECT_TRUE(
        backend->dispatch_compute(comp_p, make_small_compute_input(131072U), out, no_cancel).ok);
    // Remaining budget = 4 MiB - (1 MiB base + 1.5 MiB compute) = 1.5 MiB < 3 MiB needed for graphics.
    auto small_gfx = make_small_gfx_params(GpuGraphicsWorkloadKind::FillRate, 64U, 64U);
    small_gfx.required_bytes = 2ULL * 1024ULL * 1024ULL;
    KB_EXPECT_TRUE(backend->execute_graphics(small_gfx, rgba, no_cancel).ok);
    // Compute buffers were evicted to make room for graphics:
    KB_EXPECT_EQ(ops->live_handles.count(ops->active_compute_buf_a), 0U);

    backend.reset();
    KB_EXPECT_EQ(ops->live_handle_count(), 0U);
    KB_EXPECT_EQ(ops->double_destroy_count, 0);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
