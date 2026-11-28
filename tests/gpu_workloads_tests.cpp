#include "test_runner.hpp"
#include "bench/gpu_workloads.hpp"
#include "bench/runner.hpp"
#include "gpu/vulkan_backend.hpp"
#include "gpu/vulkan_probe.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <unordered_map>
#include <vector>

namespace {

using namespace kaibench::bench;
using namespace kaibench::gpu;
using namespace kaibench::platform;

VulkanCapabilityReport make_gpu_caps(bool available,
                                     bool timestamps_supported,
                                     bool fp16_supported,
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
    caps.features.shader_float16 = fp16_supported;
    caps.features.storage_buffer_16bit_access = fp16_supported;
    caps.selected_compute_queue_family = 0U;
    caps.timestamp_valid_bits = timestamps_supported ? 64U : 0U;
    caps.timestamp_period_ns = timestamps_supported ? 1.0f : 0.0f;
    caps.timestamps_supported = timestamps_supported;
    caps.recommended_timing_method = timestamps_supported ? "vk_timestamp" : "wall_clock_fence";

    VulkanMemoryHeapInfo heap{};
    heap.heap_index = 0U;
    heap.is_device_local = true;
    heap.capacity_bytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
    heap.budget_bytes = 5ULL * 1024ULL * 1024ULL * 1024ULL;
    heap.usage_bytes = 256ULL * 1024ULL * 1024ULL;
    caps.memory_heaps.push_back(heap);
    return caps;
}

class FakeGpuComputeBackend final : public IGpuComputeBackend {
public:
    explicit FakeGpuComputeBackend(VulkanCapabilityReport caps) : caps_(std::move(caps)) {}

    bool inject_device_lost{false};
    int device_lost_on_call{1};
    bool inject_oom_device_memory{false};
    int oom_on_call{1};
    bool corrupt_output{false};
    int dispatch_count{0};

    const VulkanCapabilityReport& capabilities() const noexcept override { return caps_; }
    bool is_device_lost() const noexcept override { return device_lost_; }

    GpuDispatchResult dispatch_compute(const GpuDispatchParams& params,
                                       const std::vector<std::uint8_t>& input_bytes,
                                       std::vector<std::uint8_t>& output_bytes,
                                       const std::atomic<bool>&) override {
        ++dispatch_count;
        if (!caps_.available) {
            return GpuDispatchResult{
                false,
                caps_.init_result,
                false,
                false,
                true,
                "wall_clock_fence",
                0ULL,
                caps_.fatal_error,
            };
        }
        if (device_lost_ || (inject_device_lost && dispatch_count >= device_lost_on_call)) {
            device_lost_ = true;
            return GpuDispatchResult{
                false,
                -4,
                true,
                false,
                false,
                caps_.timestamps_supported ? "vk_timestamp" : "wall_clock_fence",
                0ULL,
                VulkanErrorRecord{"vulkan", -4, format_vk_result(-4), "Device lost during submission", "vkQueueSubmit"},
            };
        }

        if (inject_oom_device_memory && params.test_id == "gpu.compute.fp32.fma" &&
            dispatch_count >= oom_on_call) {
            std::uint64_t avail = 0ULL;
            (void)check_vulkan_device_memory_budget(caps_, params.required_bytes, avail);
            return GpuDispatchResult{
                false,
                -2,  // VK_ERROR_OUT_OF_DEVICE_MEMORY
                false,
                false,
                false,
                caps_.timestamps_supported ? "vk_timestamp" : "wall_clock_fence",
                0ULL,
                VulkanErrorRecord{
                    "vulkan",
                    -2,
                    format_vk_result(-2),
                    "Vulkan device heap budget exhausted",
                    "vkAllocateMemory",
                },
                true,
                params.required_bytes,
                avail,
            };
        }

        if (params.kernel == GpuKernelKind::Fp16Fma &&
            !(caps_.features.shader_float16 && caps_.features.storage_buffer_16bit_access)) {
            return GpuDispatchResult{
                false,
                -8,
                false,
                false,
                true,
                caps_.timestamps_supported ? "vk_timestamp" : "wall_clock_fence",
                0ULL,
                VulkanErrorRecord{"vulkan", -8, format_vk_result(-8), "FP16 feature not supported", params.test_id},
            };
        }

        output_bytes.resize(input_bytes.size());
        if (params.kernel == GpuKernelKind::Fp32Fma) {
            const std::size_t n = input_bytes.size() / sizeof(float);
            const auto* in_f = reinterpret_cast<const float*>(input_bytes.data());
            auto* out_f = reinterpret_cast<float*>(output_bytes.data());
            std::unordered_map<std::uint32_t, float> cache;
            for (std::size_t i = 0; i < n; ++i) {
                std::uint32_t bits = 0U;
                std::memcpy(&bits, &in_f[i], sizeof(bits));
                auto [it, inserted] = cache.emplace(bits, 0.0f);
                if (inserted) {
                    it->second = reference_fma_fp32_element(in_f[i], params.iterations, params.scale, params.bias);
                }
                out_f[i] = it->second;
            }
            if (corrupt_output && n > 0U) {
                out_f[0] += 99.0f;
            }
        } else if (params.kernel == GpuKernelKind::Fp16Fma) {
            const std::size_t n = input_bytes.size() / sizeof(std::uint16_t);
            const auto* in_h = reinterpret_cast<const std::uint16_t*>(input_bytes.data());
            auto* out_h = reinterpret_cast<std::uint16_t*>(output_bytes.data());
            std::unordered_map<std::uint16_t, std::uint16_t> cache;
            for (std::size_t i = 0; i < n; ++i) {
                auto [it, inserted] = cache.emplace(in_h[i], std::uint16_t{0});
                if (inserted) {
                    const float a = fp16_bits_to_float32(in_h[i]);
                    const float r = reference_fma_fp16_element(a, params.iterations, params.scale, params.bias);
                    it->second = float32_to_fp16_bits(r);
                }
                out_h[i] = it->second;
            }
            if (corrupt_output && n > 0U) {
                out_h[0] ^= 0x3C00U;
            }
        } else {
            const std::size_t n = input_bytes.size() / sizeof(float);
            const auto* in_f = reinterpret_cast<const float*>(input_bytes.data());
            auto* out_f = reinterpret_cast<float*>(output_bytes.data());
            const float total_bias = params.bias * static_cast<float>(params.passes);
            for (std::size_t i = 0; i < n; ++i) {
                out_f[i] = in_f[i] + total_bias;
            }
            if (corrupt_output && n > 0U) {
                out_f[0] = -12345.0f;
            }
        }

        return GpuDispatchResult{
            true,
            0,
            false,
            false,
            false,
            caps_.timestamps_supported ? "vk_timestamp" : "wall_clock_fence",
            25'000'000ULL,
            std::nullopt,
        };
    }

private:
    VulkanCapabilityReport caps_;
    bool device_lost_{false};
};

SystemProbeSnapshot make_probe_snap(std::uint64_t total_mem = 4ULL * 1024ULL * 1024ULL * 1024ULL,
                                    std::uint64_t used_mem = 256ULL * 1024ULL * 1024ULL) {
    SystemProbeSnapshot snap{};
    snap.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000010000ULL, "svcGetInfo");
    snap.hos_version_raw = (20U << 16U);
    snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(total_mem, "svcGetInfo");
    snap.used_memory_bytes = ProbeValue<std::uint64_t>::ok(used_mem, "svcGetInfo");
    snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(0x3FULL, "svcGetInfo");
    snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(0U, "svcGetCurrentProcessorNumber");
    snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Handheld, "appletGetOperationMode");
    snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apmGetPerformanceMode");
    snap.vulkan_available = true;
    snap.launch_context = classify_launch_context(snap);
    return snap;
}

BenchmarkReport run_gpu_with_backend(std::shared_ptr<IGpuComputeBackend> backend,
                                     const SystemProbeSnapshot& snap,
                                     RunProfile profile = RunProfile::Quick) {
    BenchmarkRunner runner;
    PlatformHooks hooks = default_platform_hooks();
    hooks.build_suite = [backend](RunProfile p, const std::vector<std::int32_t>&) {
        return build_p0_gpu_suite(p, backend);
    };
    RunConfig cfg{profile, "gpu", "", "gpu-test-run", false};
    KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));
    runner.wait();
    return runner.latest_report();
}

KB_TEST(missing_timestamps_fall_back_to_wall_clock_fence_and_separate_comparability_group) {
    const auto snap = make_probe_snap();
    auto ts_backend = std::make_shared<FakeGpuComputeBackend>(make_gpu_caps(true, true, true));
    auto wall_backend = std::make_shared<FakeGpuComputeBackend>(make_gpu_caps(true, false, true));

    const BenchmarkReport ts_rep = run_gpu_with_backend(ts_backend, snap);
    const BenchmarkReport wall_rep = run_gpu_with_backend(wall_backend, snap);

    KB_EXPECT_EQ(ts_rep.status, RunStatus::Completed);
    KB_EXPECT_EQ(wall_rep.status, RunStatus::Completed);
    KB_EXPECT_EQ(ts_rep.results.size(), 3U);
    KB_EXPECT_EQ(wall_rep.results.size(), 3U);

    for (std::size_t i = 0; i < 3U; ++i) {
        KB_EXPECT_EQ(ts_rep.results[i].timing_method, "vk_timestamp");
        KB_EXPECT_EQ(wall_rep.results[i].timing_method, "wall_clock_fence");
        KB_EXPECT_TRUE(ts_rep.results[i].comparable);
        KB_EXPECT_TRUE(wall_rep.results[i].comparable);
        KB_EXPECT_TRUE(ts_rep.results[i].validation.passed);
        KB_EXPECT_TRUE(wall_rep.results[i].validation.passed);
        KB_EXPECT_FALSE(are_workloads_comparable(ts_rep.results[i], wall_rep.results[i]));
        KB_EXPECT_TRUE(are_workloads_comparable(ts_rep.results[i], ts_rep.results[i]));
        KB_EXPECT_TRUE(comparability_group_key(ts_rep.results[i]) !=
                       comparability_group_key(wall_rep.results[i]));
    }
}

KB_TEST(fp16_feature_gating_reports_unsupported_when_unavailable_without_blocking_fp32) {
    const auto snap = make_probe_snap();
    auto no_fp16 = std::make_shared<FakeGpuComputeBackend>(make_gpu_caps(true, true, false));
    const BenchmarkReport rep = run_gpu_with_backend(no_fp16, snap);

    KB_EXPECT_EQ(rep.status, RunStatus::Partial);
    KB_EXPECT_EQ(rep.results.size(), 3U);
    KB_EXPECT_EQ(rep.results[0].test_id, "gpu.compute.fp32.fma");
    KB_EXPECT_EQ(rep.results[0].status, SubtestStatus::Completed);
    KB_EXPECT_EQ(rep.results[1].test_id, "gpu.compute.fp16.fma");
    KB_EXPECT_EQ(rep.results[1].status, SubtestStatus::Unsupported);
    KB_EXPECT_FALSE(rep.results[1].comparable);
    KB_EXPECT_EQ(rep.results[2].test_id, "gpu.bandwidth.buffer");
    KB_EXPECT_EQ(rep.results[2].status, SubtestStatus::Completed);
}

KB_TEST(device_lost_stops_further_gpu_tests_cleanly_and_preserves_vk_result) {
    const auto snap = make_probe_snap();
    auto backend = std::make_shared<FakeGpuComputeBackend>(make_gpu_caps(true, true, true));
    backend->inject_device_lost = true;
    backend->device_lost_on_call = 2;  // fail during first workload warmup/sample

    const BenchmarkReport rep = run_gpu_with_backend(backend, snap);
    KB_EXPECT_EQ(rep.status, RunStatus::Failed);
    KB_EXPECT_EQ(rep.results.size(), 3U);
    KB_EXPECT_TRUE(backend->is_device_lost());
    // Must not keep dispatching workloads 2 and 3 after device loss
    KB_EXPECT_EQ(backend->dispatch_count, 2);
    for (const auto& r : rep.results) {
        KB_EXPECT_EQ(r.status, SubtestStatus::Failed);
        KB_EXPECT_FALSE(r.comparable);
        KB_EXPECT_TRUE(r.error.has_value());
        KB_EXPECT_EQ(r.error->domain, "vulkan");
        KB_EXPECT_TRUE(r.error->code.find("VK_ERROR_DEVICE_LOST") != std::string::npos);
    }
}

KB_TEST(unavailable_vulkan_reports_explicit_unsupported_and_never_runs_cpu_fallback) {
    const auto snap = make_probe_snap();
    auto backend = std::make_shared<FakeGpuComputeBackend>(make_gpu_caps(false, false, false, -3));
    const BenchmarkReport rep = run_gpu_with_backend(backend, snap);

    KB_EXPECT_EQ(rep.status, RunStatus::Failed);
    KB_EXPECT_EQ(rep.results.size(), 3U);
    KB_EXPECT_EQ(backend->dispatch_count, 0);
    for (const auto& r : rep.results) {
        KB_EXPECT_EQ(r.status, SubtestStatus::Unsupported);
        KB_EXPECT_FALSE(r.comparable);
        KB_EXPECT_FALSE(r.metrics.median_value.has_value());
        KB_EXPECT_TRUE(r.error.has_value());
        KB_EXPECT_EQ(r.error->domain, "vulkan");
        KB_EXPECT_TRUE(r.error->code.find("VK_ERROR_INITIALIZATION_FAILED") != std::string::npos);
    }
}

KB_TEST(corrupt_gpu_output_fails_validation_and_low_memory_skips_subtest) {
    // 1. Corrupt output fails validation
    {
        const auto snap = make_probe_snap();
        auto backend = std::make_shared<FakeGpuComputeBackend>(make_gpu_caps(true, true, true));
        backend->corrupt_output = true;
        const BenchmarkReport rep = run_gpu_with_backend(backend, snap);
        KB_EXPECT_EQ(rep.status, RunStatus::Failed);
        KB_EXPECT_EQ(rep.results.size(), 3U);
        for (const auto& r : rep.results) {
            KB_EXPECT_EQ(r.status, SubtestStatus::Failed);
            KB_EXPECT_FALSE(r.validation.passed);
            KB_EXPECT_FALSE(r.comparable);
        }
    }
    // 2. Low-memory ceiling skips oversized GPU buffer-bandwidth subtest
    {
        // Available = 48 MiB, safety margin = 32 MiB -> safe ceiling = 16 MiB
        // FP32/FP16 Quick require < 16 MiB, Buffer Bandwidth Quick requires > 16 MiB
        const auto snap = make_probe_snap(100ULL * 1024ULL * 1024ULL, 52ULL * 1024ULL * 1024ULL);
        auto backend = std::make_shared<FakeGpuComputeBackend>(make_gpu_caps(true, true, true));
        const BenchmarkReport rep = run_gpu_with_backend(backend, snap);
        KB_EXPECT_EQ(rep.status, RunStatus::Partial);
        KB_EXPECT_EQ(rep.results.size(), 3U);
        KB_EXPECT_EQ(rep.results[2].test_id, "gpu.bandwidth.buffer");
        KB_EXPECT_EQ(rep.results[2].status, SubtestStatus::SkippedInsufficientMemory);
        KB_EXPECT_FALSE(rep.results[2].comparable);
    }
}

KB_TEST(comparability_group_key_includes_thread_count_and_mode_distinction) {
    WorkloadResult fixed_2t{};
    fixed_2t.test_id = "cpu.neon.mt";
    fixed_2t.workload_version = "1.0";
    fixed_2t.dataset_digest = "d1";
    fixed_2t.precision = "fp32";
    fixed_2t.backend = "neon";
    fixed_2t.timing_method = "arm_cntpct";
    fixed_2t.profile = RunProfile::Standard;
    fixed_2t.workload_mode = "fixed_per_worker";
    fixed_2t.thread_count = 2U;
    fixed_2t.status = SubtestStatus::Completed;
    fixed_2t.comparable = true;

    WorkloadResult fixed_4t = fixed_2t;
    fixed_4t.thread_count = 4U;

    WorkloadResult max_4t = fixed_4t;
    max_4t.workload_mode = "max_permitted_cores";

    WorkloadResult max_6t = max_4t;
    max_6t.thread_count = 6U;

    KB_EXPECT_TRUE(comparability_group_key(fixed_2t) != comparability_group_key(fixed_4t));
    KB_EXPECT_FALSE(are_workloads_comparable(fixed_2t, fixed_4t));
    KB_EXPECT_TRUE(comparability_group_key(fixed_4t) != comparability_group_key(max_4t));
    KB_EXPECT_FALSE(are_workloads_comparable(fixed_4t, max_4t));
    KB_EXPECT_TRUE(comparability_group_key(max_4t) == comparability_group_key(max_6t));
    KB_EXPECT_TRUE(are_workloads_comparable(max_4t, max_6t));
}

KB_TEST(device_memory_budget_sums_all_reported_local_heaps) {
    VulkanCapabilityReport caps{};
    caps.memory_heaps.resize(4);
    auto& first = caps.memory_heaps[0];
    first.is_device_local = true;
    first.budget_bytes = 100ULL;
    first.usage_bytes = 25ULL;
    auto& second = caps.memory_heaps[1];
    second.is_device_local = true;
    second.budget_bytes = 200ULL;
    second.usage_bytes = 50ULL;
    auto& over_budget = caps.memory_heaps[2];
    over_budget.is_device_local = true;
    over_budget.budget_bytes = 10ULL;
    over_budget.usage_bytes = 15ULL;
    caps.memory_heaps[3].budget_bytes = 1000ULL;  // Non-device-local

    std::uint64_t avail = 0ULL;
    KB_EXPECT_TRUE(check_vulkan_device_memory_budget(caps, 225ULL, avail));
    KB_EXPECT_EQ(avail, 225ULL);
    KB_EXPECT_FALSE(check_vulkan_device_memory_budget(caps, 226ULL, avail));
    KB_EXPECT_EQ(avail, 225ULL);

    constexpr auto max_bytes = std::numeric_limits<std::uint64_t>::max();
    second.budget_bytes = max_bytes;
    KB_EXPECT_TRUE(check_vulkan_device_memory_budget(caps, max_bytes, avail));
    KB_EXPECT_EQ(avail, max_bytes);

    caps.memory_heaps.clear();
    KB_EXPECT_TRUE(check_vulkan_device_memory_budget(caps, 226ULL, avail));
    KB_EXPECT_EQ(avail, 0ULL);
}

KB_TEST(compute_oom_maps_to_skipped_insufficient_memory_with_vk_result) {
    const auto snap = make_probe_snap();
    auto caps = make_gpu_caps(true, true, true);
    caps.memory_heaps[0].budget_bytes = 600ULL * 1024ULL * 1024ULL;
    caps.memory_heaps[0].usage_bytes = 500ULL * 1024ULL * 1024ULL;  // 100 MiB available

    // Direct VK_EXT_memory_budget preflight helper check
    std::uint64_t avail = 0ULL;
    KB_EXPECT_TRUE(check_vulkan_device_memory_budget(caps, 64ULL * 1024ULL * 1024ULL, avail));
    KB_EXPECT_EQ(avail, 100ULL * 1024ULL * 1024ULL);
    KB_EXPECT_FALSE(check_vulkan_device_memory_budget(caps, 128ULL * 1024ULL * 1024ULL, avail));
    KB_EXPECT_EQ(avail, 100ULL * 1024ULL * 1024ULL);
    KB_EXPECT_TRUE(is_vulkan_oom_result(-2));
    KB_EXPECT_TRUE(is_vulkan_oom_result(-1));
    KB_EXPECT_FALSE(is_vulkan_oom_result(-4));

    auto backend = std::make_shared<FakeGpuComputeBackend>(caps);
    backend->inject_oom_device_memory = true;
    backend->oom_on_call = 2;

    const BenchmarkReport rep = run_gpu_with_backend(backend, snap);
    KB_EXPECT_EQ(rep.status, RunStatus::Partial);
    KB_EXPECT_EQ(rep.results.size(), 3U);
    KB_EXPECT_EQ(rep.results[0].status, SubtestStatus::SkippedInsufficientMemory);
    KB_EXPECT_FALSE(rep.results[0].comparable);
    KB_EXPECT_TRUE(rep.results[0].required_bytes > 0ULL);
    KB_EXPECT_EQ(rep.results[0].available_bytes, std::optional<std::uint64_t>(100ULL * 1024ULL * 1024ULL));
    KB_EXPECT_TRUE(rep.results[0].error.has_value());
    KB_EXPECT_EQ(rep.results[0].error->domain, "vulkan");
    KB_EXPECT_TRUE(rep.results[0].error->code.find("VK_ERROR_OUT_OF_DEVICE_MEMORY") != std::string::npos);
    KB_EXPECT_EQ(rep.results[1].status, SubtestStatus::Completed);
    KB_EXPECT_EQ(rep.results[2].status, SubtestStatus::Completed);
}

KB_TEST(validation_catches_single_element_corruption_in_middle_workgroups) {
    class MiddleCorruptBackend final : public IGpuComputeBackend {
    public:
        explicit MiddleCorruptBackend(VulkanCapabilityReport caps) : caps_(std::move(caps)) {}
        const VulkanCapabilityReport& capabilities() const noexcept override { return caps_; }
        bool is_device_lost() const noexcept override { return false; }

        GpuDispatchResult dispatch_compute(const GpuDispatchParams& params,
                                           const std::vector<std::uint8_t>& input_bytes,
                                           std::vector<std::uint8_t>& output_bytes,
                                           const std::atomic<bool>&) override {
            output_bytes.resize(input_bytes.size());
            if (params.kernel == GpuKernelKind::Fp32Fma) {
                const std::size_t n = input_bytes.size() / sizeof(float);
                const auto* in_f = reinterpret_cast<const float*>(input_bytes.data());
                auto* out_f = reinterpret_cast<float*>(output_bytes.data());
                std::unordered_map<std::uint32_t, float> cache;
                for (std::size_t i = 0; i < n; ++i) {
                    std::uint32_t bits = 0U;
                    std::memcpy(&bits, &in_f[i], sizeof(bits));
                    auto [it, inserted] = cache.emplace(bits, 0.0f);
                    if (inserted) {
                        it->second = reference_fma_fp32_element(
                            in_f[i], params.iterations, params.scale, params.bias);
                    }
                    out_f[i] = it->second;
                }
                // Corrupt element 65 (workgroup 1, missed by old 256-stride spot check)
                if (n > 65U) {
                    out_f[65] += 0.25f;
                }
            } else if (params.kernel == GpuKernelKind::Fp16Fma) {
                const std::size_t n = input_bytes.size() / sizeof(std::uint16_t);
                const auto* in_h = reinterpret_cast<const std::uint16_t*>(input_bytes.data());
                auto* out_h = reinterpret_cast<std::uint16_t*>(output_bytes.data());
                std::unordered_map<std::uint16_t, std::uint16_t> cache;
                for (std::size_t i = 0; i < n; ++i) {
                    auto [it, inserted] = cache.emplace(in_h[i], std::uint16_t{0});
                    if (inserted) {
                        it->second = float32_to_fp16_bits(reference_fma_fp16_element(
                            fp16_bits_to_float32(in_h[i]), params.iterations, params.scale, params.bias));
                    }
                    out_h[i] = it->second;
                }
                if (n > 65U) {
                    out_h[65] = float32_to_fp16_bits(fp16_bits_to_float32(out_h[65]) + 0.02f);
                }
            } else {
                const std::size_t n = input_bytes.size() / sizeof(float);
                const auto* in_f = reinterpret_cast<const float*>(input_bytes.data());
                auto* out_f = reinterpret_cast<float*>(output_bytes.data());
                const float total_bias = params.bias * static_cast<float>(params.passes);
                for (std::size_t i = 0; i < n; ++i) {
                    out_f[i] = in_f[i] + total_bias;
                }
            }
            return GpuDispatchResult{true, 0, false, false, false, "vk_timestamp", 20'000'000ULL, std::nullopt};
        }

    private:
        VulkanCapabilityReport caps_;
    };

    const auto snap = make_probe_snap();
    auto backend = std::make_shared<MiddleCorruptBackend>(make_gpu_caps(true, true, true));
    const BenchmarkReport rep = run_gpu_with_backend(backend, snap);
    KB_EXPECT_EQ(rep.status, RunStatus::Partial);
    KB_EXPECT_EQ(rep.results.size(), 3U);
    KB_EXPECT_EQ(rep.results[0].test_id, "gpu.compute.fp32.fma");
    KB_EXPECT_EQ(rep.results[0].status, SubtestStatus::Failed);
    KB_EXPECT_FALSE(rep.results[0].validation.passed);
    KB_EXPECT_EQ(rep.results[1].test_id, "gpu.compute.fp16.fma");
    KB_EXPECT_EQ(rep.results[1].status, SubtestStatus::Failed);
    KB_EXPECT_FALSE(rep.results[1].validation.passed);
    KB_EXPECT_EQ(rep.results[2].test_id, "gpu.bandwidth.buffer");
    KB_EXPECT_EQ(rep.results[2].status, SubtestStatus::Completed);
}

KB_TEST(comparability_group_key_isolates_graphics_formats_msaa_dimensions_and_shader_digests) {
    WorkloadResult base{};
    base.test_id = "gpu.graphics.pbr";
    base.workload_version = "1.0";
    base.dataset_digest = "spv:aaa+bbb:1920x1080:s1";
    base.resolution = "1920x1080";
    base.precision = "rgba8_unorm_d32f";
    base.backend = "vulkan_ouncevk";
    base.timing_method = "vk_timestamp";
    base.profile = RunProfile::Standard;
    base.workload_mode = "offscreen_graphics";
    base.thread_count = 1U;
    base.comparable = true;
    base.status = SubtestStatus::Completed;
    base.metrics.unit = "FPS";
    base.metrics.work_unit = "frames";
    GraphicsWorkloadMeta gm{};
    gm.width = 1920U;
    gm.height = 1080U;
    gm.sample_count_msaa = 1U;
    gm.color_format = "R8G8B8A8_UNORM";
    gm.depth_format = "D32_SFLOAT";
    gm.presentation_mode = "offscreen_only";
    gm.vertex_shader_sha256 = "vert_sha_1";
    gm.fragment_shader_sha256 = "frag_sha_1";
    base.graphics_meta = gm;

    KB_EXPECT_TRUE(are_workloads_comparable(base, base));

    auto diff_depth = base;
    diff_depth.graphics_meta->depth_format = "D16_UNORM";
    KB_EXPECT_FALSE(are_workloads_comparable(base, diff_depth));

    auto diff_color = base;
    diff_color.graphics_meta->color_format = "B8G8R8A8_UNORM";
    KB_EXPECT_FALSE(are_workloads_comparable(base, diff_color));

    auto diff_msaa = base;
    diff_msaa.graphics_meta->sample_count_msaa = 4U;
    KB_EXPECT_FALSE(are_workloads_comparable(base, diff_msaa));

    auto diff_dims = base;
    diff_dims.graphics_meta->width = 1280U;
    diff_dims.graphics_meta->height = 720U;
    KB_EXPECT_FALSE(are_workloads_comparable(base, diff_dims));

    auto diff_vsha = base;
    diff_vsha.graphics_meta->vertex_shader_sha256 = "vert_sha_2";
    KB_EXPECT_FALSE(are_workloads_comparable(base, diff_vsha));

    auto diff_fsha = base;
    diff_fsha.graphics_meta->fragment_shader_sha256 = "frag_sha_2";
    KB_EXPECT_FALSE(are_workloads_comparable(base, diff_fsha));

    auto diff_pres = base;
    diff_pres.graphics_meta->presentation_mode = "onscreen_swapchain";
    KB_EXPECT_FALSE(are_workloads_comparable(base, diff_pres));
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
