#include "test_runner.hpp"
#include "bench/runner.hpp"
#include "report/report_store.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <thread>
#include <vector>

namespace {

using namespace kaibench::bench;
using namespace kaibench::platform;
using namespace kaibench::report;

SystemProbeSnapshot make_ns2_probe_snapshot(std::uint64_t core_mask,
                                            std::uint64_t total_mem,
                                            std::uint64_t used_mem) {
    SystemProbeSnapshot snap{};
    snap.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000010000ULL, "svcGetInfo");
    snap.is_application = ProbeValue<bool>::ok(true, "svcGetInfo");
    snap.hos_version_raw = (20U << 16U);
    snap.hos_is_kaihen = true;
    snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(total_mem, "svcGetInfo");
    snap.used_memory_bytes = ProbeValue<std::uint64_t>::ok(used_mem, "svcGetInfo");
    snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(core_mask, "svcGetInfo");
    snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(0U, "svcGetCurrentProcessorNumber");
    snap.tick_freq_hz = ProbeValue<std::uint64_t>::ok(31250000ULL, "armGetSystemTickFreq");
    snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Handheld, "appletGetOperationMode");
    snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apmGetPerformanceMode");
    snap.vulkan_available = true;
    snap.launch_context = classify_launch_context(snap);
    return snap;
}

struct FakePrepared : PreparedWorkload {
    bool corrupt_output{false};
};

std::vector<CpuWorkloadOps> make_fake_suite(std::uint64_t mem_req_1,
                                            std::uint64_t mem_req_2,
                                            bool corrupt_second,
                                            int sleep_ms_per_slice) {
    std::vector<CpuWorkloadOps> suite;

    // Workload 1
    {
        CpuWorkloadOps w{};
        w.spec = WorkloadSpec{
            "cpu.fake.one", "Fake Workload 1", "1.0", "d1", "fp32", "scalar",
            "single_core", "GFLOP/s", "flops", 1U, 1U, 3U, mem_req_1, 1000000000ULL, "",
        };
        w.prepare = [](std::string&) { return std::make_unique<FakePrepared>(); };
        w.run_slice = [sleep_ms_per_slice](PreparedWorkload&,
                                           const std::vector<std::int32_t>&,
                                           const std::function<void(std::int32_t, std::uint32_t&, std::uint32_t&, bool&, StructuredError&)>&,
                                           const std::atomic<bool>& cancel) {
            if (sleep_ms_per_slice > 0) {
                for (int i = 0; i < sleep_ms_per_slice; i += 10) {
                    if (cancel.load(std::memory_order_relaxed)) {
                        return SliceExecution{false, 0ULL, "", "Cancelled"};
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            }
            return SliceExecution{true, 1000000000ULL, "expected_ok", ""};
        };
        w.validate = [](const PreparedWorkload&, const SliceExecution& ex) {
            return validate_digest_match("expected_ok", ex.actual_digest, "fake1");
        };
        suite.push_back(std::move(w));
    }

    // Workload 2
    {
        CpuWorkloadOps w{};
        w.spec = WorkloadSpec{
            "cpu.fake.two", "Fake Workload 2", "1.0", "d2", "fp32", "scalar",
            "single_core", "GFLOP/s", "flops", 1U, 1U, 3U, mem_req_2, 2000000000ULL, "",
        };
        w.prepare = [corrupt_second](std::string&) {
            auto p = std::make_unique<FakePrepared>();
            p->corrupt_output = corrupt_second;
            return p;
        };
        w.run_slice = [sleep_ms_per_slice](PreparedWorkload& base,
                                           const std::vector<std::int32_t>&,
                                           const std::function<void(std::int32_t, std::uint32_t&, std::uint32_t&, bool&, StructuredError&)>&,
                                           const std::atomic<bool>& cancel) {
            auto& p = static_cast<FakePrepared&>(base);
            if (sleep_ms_per_slice > 0) {
                for (int i = 0; i < sleep_ms_per_slice; i += 10) {
                    if (cancel.load(std::memory_order_relaxed)) {
                        return SliceExecution{false, 0ULL, "", "Cancelled"};
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            }
            return SliceExecution{true, 2000000000ULL, p.corrupt_output ? "bad_digest" : "expected_ok", ""};
        };
        w.validate = [](const PreparedWorkload&, const SliceExecution& ex) {
            return validate_digest_match("expected_ok", ex.actual_digest, "fake2");
        };
        suite.push_back(std::move(w));
    }

    return suite;
}

KB_TEST(runner_skips_oversized_subtest_with_explicit_bytes_and_handles_validation_failure) {
    const auto temp_dir = std::filesystem::temp_directory_path() / "kaibench_runner_test_1";
    std::filesystem::remove_all(temp_dir);

    // 1. Low-memory skip test: total 100 MiB, used 60 MiB -> available 40 MiB, safety margin 32 MiB -> safe 8 MiB.
    // Workload 1 requires 1 MiB (passes), Workload 2 requires 16 MiB (SKIPPED_INSUFFICIENT_MEMORY).
    {
        BenchmarkRunner runner;
        auto snap = make_ns2_probe_snapshot(0x2AULL, 100ULL * 1024ULL * 1024ULL, 60ULL * 1024ULL * 1024ULL);
        PlatformHooks hooks = default_platform_hooks();
        std::atomic<std::uint64_t> fake_ns{1000000ULL};
        hooks.now_ns = [&]() { return fake_ns.fetch_add(10000000ULL); };
        hooks.pin_current_thread = [](std::int32_t) { return PinResult{true, true, 0U, ""}; };
        hooks.current_processor_id = []() { return 1U; };
        hooks.safety_margin_bytes = 32ULL * 1024ULL * 1024ULL;
        hooks.build_suite = [](RunProfile, const std::vector<std::int32_t>&) {
            return make_fake_suite(1ULL * 1024ULL * 1024ULL, 16ULL * 1024ULL * 1024ULL, false, 0);
        };

        RunConfig cfg{RunProfile::Quick, "cpu", temp_dir.string(), "run-lowmem", true};
        KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));
        runner.wait();

        const BenchmarkReport rep = runner.latest_report();
        KB_EXPECT_EQ(rep.status, RunStatus::Partial);
        KB_EXPECT_EQ(rep.environment.permitted_cores.size(), 3U);  // 0x2A = bits 1, 3, 5
        KB_EXPECT_EQ(rep.environment.permitted_cores[0], 1);
        KB_EXPECT_EQ(rep.results.size(), 2U);
        KB_EXPECT_EQ(rep.results[0].status, SubtestStatus::Completed);
        KB_EXPECT_EQ(rep.results[0].target_core, std::optional<std::int32_t>(1));
        KB_EXPECT_EQ(rep.results[1].status, SubtestStatus::SkippedInsufficientMemory);
        KB_EXPECT_EQ(rep.results[1].required_bytes, 16ULL * 1024ULL * 1024ULL);
        KB_EXPECT_EQ(*rep.results[1].available_bytes, 40ULL * 1024ULL * 1024ULL);
        KB_EXPECT_FALSE(rep.results[1].comparable);
        KB_EXPECT_TRUE(std::filesystem::exists(temp_dir / "run-lowmem.json"));
    }

    // 2. Validation failure test: Workload 2 returns corrupted digest -> status FAILED & comparable=false
    {
        BenchmarkRunner runner;
        auto snap = make_ns2_probe_snapshot(0x3FULL, 4ULL * 1024ULL * 1024ULL * 1024ULL, 256ULL * 1024ULL * 1024ULL);
        PlatformHooks hooks = default_platform_hooks();
        std::atomic<std::uint64_t> fake_ns{1000000ULL};
        hooks.now_ns = [&]() { return fake_ns.fetch_add(10000000ULL); };
        hooks.pin_current_thread = [](std::int32_t) { return PinResult{true, true, 0U, ""}; };
        hooks.current_processor_id = []() { return 0U; };
        hooks.build_suite = [](RunProfile, const std::vector<std::int32_t>&) {
            return make_fake_suite(4096ULL, 4096ULL, /*corrupt_second=*/true, 0);
        };

        RunConfig cfg{RunProfile::Quick, "cpu", temp_dir.string(), "run-badval", false};
        KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));
        runner.wait();

        const BenchmarkReport rep = runner.latest_report();
        KB_EXPECT_EQ(rep.status, RunStatus::Partial);
        KB_EXPECT_EQ(rep.results[0].status, SubtestStatus::Completed);
        KB_EXPECT_EQ(rep.results[1].status, SubtestStatus::Failed);
        KB_EXPECT_FALSE(rep.results[1].validation.passed);
        KB_EXPECT_FALSE(rep.results[1].comparable);
        KB_EXPECT_EQ(rep.results[1].error->domain, "validation");
    }

    std::filesystem::remove_all(temp_dir);
}

KB_TEST(runner_records_affinity_pin_failure_and_core_migration) {
    BenchmarkRunner runner;
    auto snap = make_ns2_probe_snapshot(0x07ULL, 4ULL * 1024ULL * 1024ULL * 1024ULL, 256ULL * 1024ULL * 1024ULL);
    PlatformHooks hooks = default_platform_hooks();
    std::atomic<std::uint64_t> fake_ns{1000000ULL};
    std::atomic<std::uint32_t> fake_cpu{0U};
    hooks.now_ns = [&]() { return fake_ns.fetch_add(10000000ULL); };
    hooks.pin_current_thread = [](std::int32_t) {
        return PinResult{true, false, 0xF001U, "svcSetThreadCoreMask denied"};
    };
    hooks.current_processor_id = [&]() {
        return fake_cpu.fetch_add(1U) % 3U;  // migrates across cores 0, 1, 2
    };
    hooks.build_suite = [](RunProfile, const std::vector<std::int32_t>&) {
        return make_fake_suite(4096ULL, 4096ULL, false, 0);
    };

    RunConfig cfg{RunProfile::Quick, "cpu", "", "run-aff", false};
    KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));
    runner.wait();

    const BenchmarkReport rep = runner.latest_report();
    KB_EXPECT_EQ(rep.results.size(), 2U);
    KB_EXPECT_TRUE(rep.results[0].affinity.pin_requested);
    KB_EXPECT_FALSE(rep.results[0].affinity.pin_succeeded);
    KB_EXPECT_TRUE(rep.results[0].affinity.migrated);
    KB_EXPECT_TRUE(rep.results[0].affinity.error.has_value());
    KB_EXPECT_EQ(rep.results[0].affinity.error->domain, "horizon_svc");
    KB_EXPECT_EQ(rep.results[0].affinity.error->code, "0x0000F001");
}

KB_TEST(runner_cancels_within_one_second_and_persists_partial_results) {
    const auto temp_dir = std::filesystem::temp_directory_path() / "kaibench_runner_cancel_test";
    std::filesystem::remove_all(temp_dir);

    BenchmarkRunner runner;
    auto snap = make_ns2_probe_snapshot(0x3FULL, 4ULL * 1024ULL * 1024ULL * 1024ULL, 256ULL * 1024ULL * 1024ULL);
    PlatformHooks hooks = default_platform_hooks();
    hooks.pin_current_thread = [](std::int32_t) { return PinResult{true, true, 0U, ""}; };
    hooks.current_processor_id = []() { return 0U; };
    hooks.build_suite = [](RunProfile, const std::vector<std::int32_t>&) {
        // 150ms slices so workload 1 completes or cancel triggers quickly
        return make_fake_suite(4096ULL, 4096ULL, false, 80);
    };

    RunConfig cfg{RunProfile::Quick, "cpu", temp_dir.string(), "run-cancel", true};
    KB_EXPECT_TRUE(runner.start(cfg, snap, hooks));

    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const auto t_cancel = std::chrono::steady_clock::now();
    runner.request_cancel();
    runner.wait();
    const auto cancel_latency_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t_cancel)
            .count();

    KB_EXPECT_TRUE(cancel_latency_ms <= 1000);

    const BenchmarkReport rep = runner.latest_report();
    KB_EXPECT_EQ(rep.status, RunStatus::Cancelled);
    KB_EXPECT_EQ(runner.snapshot_progress().state, RunnerState::Cancelled);
    KB_EXPECT_TRUE(std::filesystem::exists(temp_dir / "run-cancel.json"));

    BenchmarkReport disk{};
    std::string err;
    KB_EXPECT_TRUE(read_report_file((temp_dir / "run-cancel.json").string(), disk, err));
    KB_EXPECT_EQ(disk.status, RunStatus::Cancelled);

    std::filesystem::remove_all(temp_dir);
}

KB_TEST(end_to_end_real_quick_cpu_suite_runs_validates_and_persists_json_v1) {
    const auto temp_dir = std::filesystem::temp_directory_path() / "kaibench_e2e_quick_cpu";
    std::filesystem::remove_all(temp_dir);

    BenchmarkRunner runner;
    auto snap = make_ns2_probe_snapshot(0x0FULL, 4ULL * 1024ULL * 1024ULL * 1024ULL, 256ULL * 1024ULL * 1024ULL);
    RunConfig cfg{RunProfile::Quick, "cpu", temp_dir.string(), "e2e-quick-cpu", true};
    KB_EXPECT_TRUE(runner.start(cfg, snap, default_platform_hooks()));
    runner.wait();

    const BenchmarkReport rep = runner.latest_report();
    KB_EXPECT_EQ(rep.status, RunStatus::Completed);
    KB_EXPECT_TRUE(rep.results.size() >= 10U);
    for (const auto& r : rep.results) {
        KB_EXPECT_EQ(r.status, SubtestStatus::Completed);
        KB_EXPECT_TRUE(r.validation.passed);
        KB_EXPECT_TRUE(r.comparable);
        KB_EXPECT_TRUE(r.metrics.median_value.has_value());
        KB_EXPECT_TRUE(*r.metrics.median_value > 0.0);
        KB_EXPECT_TRUE(r.metrics.cv_percent.has_value());
    }

    BenchmarkReport parsed{};
    std::string err;
    KB_EXPECT_TRUE(read_report_file((temp_dir / "e2e-quick-cpu.json").string(), parsed, err));
    KB_EXPECT_EQ(parsed.schema_version, "1.0");
    KB_EXPECT_EQ(parsed.results.size(), rep.results.size());

    std::filesystem::remove_all(temp_dir);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
