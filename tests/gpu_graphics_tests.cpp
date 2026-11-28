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
#include <thread>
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
        KB_EXPECT_TRUE(qr.graphics_meta->gpu_exec_median_ns.has_value());
        KB_EXPECT_FALSE(qr.graphics_meta->vertex_shader_sha256.empty());
        KB_EXPECT_FALSE(qr.graphics_meta->fragment_shader_sha256.empty());
        KB_EXPECT_FALSE(are_workloads_comparable(qr, sr));
    }

    // Verify draw submission uses separate CPU submission timing method
    KB_EXPECT_EQ(quick_docked.results[4].test_id, "gpu.graphics.draw_submission");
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

}  // namespace

int main() {
    return kaibench::test::run_all();
}
