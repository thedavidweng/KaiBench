#include "test_runner.hpp"
#include "bench/gpu_workloads.hpp"
#include "bench/runner.hpp"
#include "bench/storage_workloads.hpp"
#include "report/comparison.hpp"
#include "report/json_v1.hpp"
#include "ui/app_state.hpp"
#include "ui/canvas.hpp"
#include "ui/renderer.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>
#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#endif

namespace {

std::filesystem::path make_test_dir(const char* label) {
#if defined(__unix__) || defined(__APPLE__)
    const std::string suffix = std::to_string(static_cast<unsigned long>(::getpid()));
#else
    const std::string suffix = "host";
#endif
    return std::filesystem::temp_directory_path() /
           (std::string(label) + "_" + suffix);
}

using namespace kaibench::bench;
using namespace kaibench::platform;
using namespace kaibench::report;
using namespace kaibench::ui;

SystemProbeSnapshot make_host_probe_snapshot() {
    SystemProbeSnapshot snap{};
    snap.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000010000ULL, "svcGetInfo");
    snap.is_application = ProbeValue<bool>::ok(true, "svcGetInfo");
    snap.hos_version_raw = (20U << 16U);
    snap.hos_is_kaihen = true;
    snap.total_memory_bytes =
        ProbeValue<std::uint64_t>::ok(4ULL * 1024ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.used_memory_bytes =
        ProbeValue<std::uint64_t>::ok(256ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(0x0FULL, "svcGetInfo");
    snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(0U, "svcGetCurrentProcessorNumber");
    snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Handheld, "applet");
    snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apm");
    snap.sd_total_bytes =
        ProbeValue<std::uint64_t>::ok(256ULL * 1024ULL * 1024ULL * 1024ULL, "statvfs");
    snap.sd_free_bytes =
        ProbeValue<std::uint64_t>::ok(64ULL * 1024ULL * 1024ULL * 1024ULL, "statvfs");
    snap.vulkan_available = true;
    snap.launch_context = classify_launch_context(snap);
    return snap;
}

std::size_t count_leftover_temp_files(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec)) {
        return 0U;
    }
    std::size_t count = 0U;
    for (const auto& ent : std::filesystem::recursive_directory_iterator(dir, ec)) {
        if (ec) break;
        if (ent.is_regular_file(ec)) {
            ++count;
        }
    }
    return count;
}

KB_TEST(storage_preflight_skips_when_free_space_below_dataset_plus_512m_reserve) {
    const auto base_dir =
        make_test_dir("kaibench_storage_preflight_test");
    std::filesystem::remove_all(base_dir);
    const auto tmp_dir = base_dir / "tmp";

    BenchmarkRunner runner;
    PlatformHooks hooks = default_platform_hooks();
    // Quick storage seq dataset is 128 MiB -> requires 128 MiB + 512 MiB = 640 MiB.
    // Small files Quick is 128 * 4 KiB = 512 KiB -> requires ~512.5 MiB.
    // Supplying 500 MiB must skip ALL subtests without shrinking any dataset or creating files.
    hooks.override_available_storage_bytes = 500ULL * 1024ULL * 1024ULL;
    hooks.storage_temp_dir = tmp_dir.string();

    RunConfig cfg{};
    cfg.suite = "storage";
    cfg.profile = RunProfile::Quick;
    cfg.report_dir = base_dir.string();
    cfg.persist_to_disk = false;

    KB_EXPECT_TRUE(runner.start(cfg, make_host_probe_snapshot(), std::move(hooks)));
    runner.wait();

    const BenchmarkReport rep = runner.latest_report();
    KB_EXPECT_EQ(rep.status, RunStatus::Failed);
    KB_EXPECT_EQ(rep.results.size(), 6U);
    for (const auto& r : rep.results) {
        KB_EXPECT_EQ(r.status, SubtestStatus::SkippedInsufficientStorage);
        KB_EXPECT_FALSE(r.comparable);
        KB_EXPECT_TRUE(r.storage_meta.has_value());
        KB_EXPECT_EQ(r.required_bytes, r.storage_meta->dataset_bytes + kStorageSafetyReserveBytes);
        KB_EXPECT_TRUE(r.available_bytes.has_value());
        KB_EXPECT_EQ(*r.available_bytes, 500ULL * 1024ULL * 1024ULL);
        KB_EXPECT_FALSE(r.metrics.median_value.has_value());
    }
    KB_EXPECT_EQ(count_leftover_temp_files(tmp_dir), 0U);
    std::filesystem::remove_all(base_dir);
}

KB_TEST(storage_suite_and_write_sweep_execute_validate_and_cleanup_temp_files) {
    const auto base_dir = make_test_dir("kaibench_storage_exec_test");
    std::filesystem::remove_all(base_dir);
    const auto tmp_dir = base_dir / "tmp";

    // 1. Standard 6-subtest Storage suite with compact host dataset overrides
    {
        BenchmarkRunner runner;
        PlatformHooks hooks = default_platform_hooks();
        hooks.storage_temp_dir = tmp_dir.string();
        hooks.build_suite = [tmp_dir](RunProfile profile, const std::vector<std::int32_t>&) {
            StorageSuiteOptions opts{};
            opts.temp_dir = tmp_dir.string();
            opts.seq_dataset_bytes_override = 2ULL * 1024ULL * 1024ULL;
            opts.rand_read_ops_override = 128U;
            opts.rand_write_ops_override = 64U;
            opts.small_file_count_override = 24U;
            return build_p1_storage_suite(profile, opts);
        };

        RunConfig cfg{};
        cfg.suite = "storage";
        cfg.profile = RunProfile::Quick;
        cfg.report_dir = base_dir.string();
        cfg.persist_to_disk = false;

        KB_EXPECT_TRUE(runner.start(cfg, make_host_probe_snapshot(), std::move(hooks)));
        runner.wait();

        const BenchmarkReport rep = runner.latest_report();
        KB_EXPECT_EQ(rep.status, RunStatus::Completed);
        KB_EXPECT_EQ(rep.results.size(), 6U);
        for (const auto& r : rep.results) {
            KB_EXPECT_EQ(r.status, SubtestStatus::Completed);
            KB_EXPECT_TRUE(r.comparable);
            KB_EXPECT_TRUE(r.validation.passed);
            KB_EXPECT_TRUE(r.metrics.median_value.has_value());
            KB_EXPECT_TRUE(*r.metrics.median_value > 0.0);
            KB_EXPECT_TRUE(r.storage_meta.has_value());
            if (r.metrics.unit == "IOPS") {
                KB_EXPECT_TRUE(r.storage_meta->throughput_mib_s.has_value());
                KB_EXPECT_TRUE(*r.storage_meta->throughput_mib_s > 0.0);
            }
        }
        KB_EXPECT_EQ(count_leftover_temp_files(tmp_dir), 0U);
    }

    // 2. Write Sweep 7-subtest suite
    {
        BenchmarkRunner runner;
        PlatformHooks hooks = default_platform_hooks();
        hooks.storage_temp_dir = tmp_dir.string();
        hooks.build_suite = [tmp_dir](RunProfile profile, const std::vector<std::int32_t>&) {
            StorageSuiteOptions opts{};
            opts.temp_dir = tmp_dir.string();
            opts.sweep_dataset_bytes_override = 1ULL * 1024ULL * 1024ULL;
            return build_p1_storage_write_sweep_suite(profile, opts);
        };

        RunConfig cfg{};
        cfg.suite = "storage_sweep";
        cfg.profile = RunProfile::Quick;
        cfg.report_dir = base_dir.string();
        cfg.persist_to_disk = false;

        KB_EXPECT_TRUE(runner.start(cfg, make_host_probe_snapshot(), std::move(hooks)));
        runner.wait();

        const BenchmarkReport rep = runner.latest_report();
        KB_EXPECT_EQ(rep.status, RunStatus::Completed);
        KB_EXPECT_EQ(rep.results.size(), 7U);
        KB_EXPECT_FALSE(rep.results[5].storage_meta->fsync);
        KB_EXPECT_TRUE(rep.results[6].storage_meta->presized);
        KB_EXPECT_EQ(count_leftover_temp_files(tmp_dir), 0U);
    }

    std::filesystem::remove_all(base_dir);
}

KB_TEST(storage_readback_corruption_fault_injection_fails_validation_and_cleans_up) {
    const auto base_dir = make_test_dir("kaibench_storage_corrupt_test");
    std::filesystem::remove_all(base_dir);
    const auto tmp_dir = base_dir / "tmp";

    BenchmarkRunner runner;
    PlatformHooks hooks = default_platform_hooks();
    hooks.storage_temp_dir = tmp_dir.string();
    hooks.build_suite = [tmp_dir](RunProfile profile, const std::vector<std::int32_t>&) {
        StorageSuiteOptions opts{};
        opts.temp_dir = tmp_dir.string();
        opts.seq_dataset_bytes_override = 512ULL * 1024ULL;
        opts.rand_read_ops_override = 32U;
        opts.rand_write_ops_override = 32U;
        opts.small_file_count_override = 8U;
        opts.inject_readback_corruption = true;
        return build_p1_storage_suite(profile, opts);
    };

    RunConfig cfg{};
    cfg.suite = "storage";
    cfg.profile = RunProfile::Quick;
    cfg.report_dir = base_dir.string();
    cfg.persist_to_disk = false;

    KB_EXPECT_TRUE(runner.start(cfg, make_host_probe_snapshot(), std::move(hooks)));
    runner.wait();

    const BenchmarkReport rep = runner.latest_report();
    // Seq write, seq read, rand read, rand write all fail read-back digest validation
    for (std::size_t i = 0U; i < 4U; ++i) {
        KB_EXPECT_EQ(rep.results[i].status, SubtestStatus::Failed);
        KB_EXPECT_FALSE(rep.results[i].comparable);
        KB_EXPECT_TRUE(rep.results[i].error.has_value());
        KB_EXPECT_EQ(rep.results[i].error->code, "VALIDATION_MISMATCH");
    }
    KB_EXPECT_EQ(count_leftover_temp_files(tmp_dir), 0U);
    std::filesystem::remove_all(base_dir);
}

KB_TEST(storage_cancellation_unwinds_quickly_and_removes_all_temp_files) {
    const auto base_dir = make_test_dir("kaibench_storage_cancel_test");
    std::filesystem::remove_all(base_dir);
    const auto tmp_dir = base_dir / "tmp";

    BenchmarkRunner runner;
    PlatformHooks hooks = default_platform_hooks();
    hooks.storage_temp_dir = tmp_dir.string();
    hooks.build_suite = [tmp_dir](RunProfile profile, const std::vector<std::int32_t>&) {
        StorageSuiteOptions opts{};
        opts.temp_dir = tmp_dir.string();
        opts.seq_dataset_bytes_override = 16ULL * 1024ULL * 1024ULL;
        opts.rand_read_ops_override = 512U;
        opts.rand_write_ops_override = 512U;
        opts.small_file_count_override = 128U;
        return build_p1_storage_suite(profile, opts);
    };

    RunConfig cfg{};
    cfg.suite = "storage";
    cfg.profile = RunProfile::Standard;
    cfg.report_dir = base_dir.string();
    cfg.persist_to_disk = false;

    KB_EXPECT_TRUE(runner.start(cfg, make_host_probe_snapshot(), std::move(hooks)));
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    const auto t0 = std::chrono::steady_clock::now();
    runner.request_cancel();
    runner.wait();
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - t0)
                                .count();

    KB_EXPECT_TRUE(elapsed_ms <= 1000);
    const BenchmarkReport rep = runner.latest_report();
    KB_EXPECT_EQ(rep.status, RunStatus::Cancelled);
    KB_EXPECT_EQ(count_leftover_temp_files(tmp_dir), 0U);
    std::filesystem::remove_all(base_dir);
}

KB_TEST(storage_json_v1_round_trip_and_comparability_guards) {
    BenchmarkReport rep_a{};
    rep_a.schema_version = "1.0";
    rep_a.run_id = "kb-storage-a";
    rep_a.suite = "storage";
    rep_a.profile = RunProfile::Standard;
    rep_a.status = RunStatus::Partial;
    rep_a.probes = make_host_probe_snapshot();
    rep_a.environment.operation_mode = OperationMode::Handheld;
    rep_a.environment.performance_mode = PerformanceMode::Normal;

    WorkloadResult rand_r{};
    rand_r.test_id = "storage.rand.read_4k";
    rand_r.display_name = "Random Read 4 KiB";
    rand_r.suite = "storage";
    rand_r.workload_version = "1.0";
    rand_r.dataset_digest = "xorshift64:4k:ops=4000:ds=536870912";
    rand_r.precision = "bytes";
    rand_r.backend = "posix_fd";
    rand_r.timing_method = "arm_cntpct";
    rand_r.profile = RunProfile::Standard;
    rand_r.workload_mode = "random_4k_io";
    rand_r.thread_count = 1U;
    rand_r.comparable = true;
    rand_r.status = SubtestStatus::Completed;
    rand_r.metrics.unit = "IOPS";
    rand_r.metrics.work_unit = "ops";
    rand_r.metrics.median_value = 3200.0;
    rand_r.storage_meta = StorageWorkloadMeta{
        "hos_fs_cached_possible",
        false,
        true,
        4096ULL,
        512ULL * 1024ULL * 1024ULL,
        1024ULL * 1024ULL * 1024ULL,
        64ULL * 1024ULL * 1024ULL * 1024ULL,
        12.5,
    };
    rep_a.results.push_back(rand_r);

    WorkloadResult skipped{};
    skipped.test_id = "storage.seq.write";
    skipped.display_name = "Sequential Write";
    skipped.suite = "storage";
    skipped.status = SubtestStatus::SkippedInsufficientStorage;
    skipped.comparable = false;
    skipped.required_bytes = 1024ULL * 1024ULL * 1024ULL;
    skipped.available_bytes = 600ULL * 1024ULL * 1024ULL;
    skipped.metrics.unit = "MiB/s";
    skipped.metrics.work_unit = "bytes";
    skipped.storage_meta = StorageWorkloadMeta{
        "hos_fs_cached_possible",
        true,
        false,
        4ULL * 1024ULL * 1024ULL,
        512ULL * 1024ULL * 1024ULL,
        1024ULL * 1024ULL * 1024ULL,
        600ULL * 1024ULL * 1024ULL,
        std::nullopt,
    };
    rep_a.results.push_back(skipped);

    const std::string json = serialize_report_json_v1(rep_a);
    BenchmarkReport parsed{};
    std::string err;
    KB_EXPECT_TRUE(deserialize_report_json_v1(json, parsed, err));
    KB_EXPECT_TRUE(parsed.probes.sd_free_bytes.ok());
    KB_EXPECT_EQ(*parsed.probes.sd_free_bytes.value, 64ULL * 1024ULL * 1024ULL * 1024ULL);
    KB_EXPECT_EQ(parsed.results.size(), 2U);
    KB_EXPECT_TRUE(parsed.results[0].storage_meta.has_value());
    KB_EXPECT_EQ(parsed.results[0].storage_meta->io_path, "hos_fs_cached_possible");
    KB_EXPECT_TRUE(std::abs(*parsed.results[0].storage_meta->throughput_mib_s - 12.5) < 1e-6);
    KB_EXPECT_EQ(parsed.results[1].status, SubtestStatus::SkippedInsufficientStorage);

    // Comparability: matching storage_meta is comparable; mismatched io_path / fsync / block_size is not
    BenchmarkReport rep_b = parsed;
    rep_b.run_id = "kb-storage-b";
    rep_b.results[0].metrics.median_value = 1600.0;
    KB_EXPECT_EQ(compare_reports(parsed, rep_b).comparable_count, 1U);

    rep_b.results[0].storage_meta->io_path = "posix_fs_cached_possible";
    KB_EXPECT_FALSE(are_workloads_comparable(parsed.results[0], rep_b.results[0]));
    KB_EXPECT_EQ(compare_reports(parsed, rep_b).comparable_count, 0U);

    rep_b.results[0].storage_meta->io_path = "hos_fs_cached_possible";
    rep_b.results[0].storage_meta->fsync = true;
    KB_EXPECT_FALSE(are_workloads_comparable(parsed.results[0], rep_b.results[0]));
    KB_EXPECT_EQ(compare_reports(parsed, rep_b).comparable_count, 0U);
}

KB_TEST(storage_ui_requires_explicit_write_opt_in_and_never_runs_in_full_suite) {
    AppState st{};
    st.active_page = PageId::Storage;
    st.focus_zone = FocusZone::Content;
    st.storage_focus = StorageFocusItem::RunQuick;

    // Pressing A opens opt-in write confirmation instead of starting immediately
    st.apply_buttons(NavButton::A);
    KB_EXPECT_TRUE(st.benchmark_confirmation.has_value());
    KB_EXPECT_EQ(st.benchmark_confirmation->suite, "storage");
    KB_EXPECT_EQ(st.benchmark_confirmation->profile, RunProfile::Quick);
    KB_EXPECT_FALSE(st.pending_run_request.has_value());

    // Pressing B cancels without starting
    st.apply_buttons(NavButton::B);
    KB_EXPECT_FALSE(st.benchmark_confirmation.has_value());
    KB_EXPECT_FALSE(st.pending_run_request.has_value());

    // Navigate Right -> Right to Write Sweep and confirm start
    st.apply_buttons(NavButton::Right);
    KB_EXPECT_EQ(st.storage_focus, StorageFocusItem::RunStandard);
    st.apply_buttons(NavButton::Right);
    KB_EXPECT_EQ(st.storage_focus, StorageFocusItem::RunSweep);
    st.apply_buttons(NavButton::A);
    KB_EXPECT_TRUE(st.benchmark_confirmation.has_value());
    KB_EXPECT_EQ(st.benchmark_confirmation->suite, "storage_sweep");
    st.apply_buttons(NavButton::Right);
    st.apply_buttons(NavButton::A);
    KB_EXPECT_FALSE(st.benchmark_confirmation.has_value());
    KB_EXPECT_TRUE(st.pending_run_request.has_value());
    KB_EXPECT_EQ(st.pending_run_suite, "storage_sweep");
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
