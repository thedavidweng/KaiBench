#include "test_runner.hpp"
#include "report/comparison.hpp"

#include <cmath>
#include <string>

namespace {

using namespace kaibench::bench;
using namespace kaibench::platform;
using namespace kaibench::report;

BenchmarkReport make_base_report(const std::string& run_id,
                                 LaunchContextKind ctx,
                                 OperationMode op_mode,
                                 PerformanceMode perf_mode,
                                 RunStatus status) {
    BenchmarkReport rep{};
    rep.schema_version = "1.0";
    rep.run_id = run_id;
    rep.suite = "full";
    rep.profile = RunProfile::Standard;
    rep.status = status;
    rep.build_info.app_version = "0.1.0";
    rep.build_info.compiler = "GCC 15.2.0";
    rep.build_info.workload_catalog_version = "cpu-v1.0+mem-v1.0+gpu-v1.0";
    rep.build_info.shader_catalog_digest = "cat-sha256-v1";
    rep.environment.operation_mode = op_mode;
    rep.environment.performance_mode = perf_mode;
    rep.environment.hos_version = "20.0.0";
    rep.environment.firmware_version = "20.0.0";
    rep.probes.operation_mode = ProbeValue<OperationMode>::ok(op_mode, "applet");
    rep.probes.performance_mode = ProbeValue<PerformanceMode>::ok(perf_mode, "apm");
    rep.probes.firmware_version = ProbeValue<std::string>::ok("20.0.0", "setsys");
    rep.probes.cpu_clock_hz = ProbeValue<std::uint32_t>::ok(1020000000U, "clkrst");
    rep.probes.gpu_clock_hz = ProbeValue<std::uint32_t>::ok(307200000U, "clkrst");
    rep.probes.emc_clock_hz = ProbeValue<std::uint32_t>::ok(1600000000U, "clkrst");
    rep.probes.launch_context.kind = ctx;
    rep.probes.vulkan_available = true;
    rep.probes.vk_device_name = "Tegra T239 (OunceVK)";
    return rep;
}

WorkloadResult make_subtest(const std::string& id,
                            const std::string& suite,
                            const std::string& unit,
                            const std::string& work_unit,
                            double median_val,
                            const std::string& timing_method = "arm_cntpct",
                            const std::string& workload_mode = "single_core",
                            std::uint32_t threads = 1U) {
    WorkloadResult r{};
    r.test_id = id;
    r.display_name = id;
    r.suite = suite;
    r.workload_version = "1.0";
    r.dataset_digest = "digest-v1";
    r.precision = "fp32";
    r.backend = "scalar";
    r.timing_method = timing_method;
    r.profile = RunProfile::Standard;
    r.workload_mode = workload_mode;
    r.thread_count = threads;
    r.comparable = true;
    r.status = SubtestStatus::Completed;
    r.metrics.unit = unit;
    r.metrics.work_unit = work_unit;
    r.metrics.median_value = median_val;
    return r;
}

const SubtestComparison* find_item(const ReportComparison& cmp, const std::string& id) {
    for (const auto& item : cmp.items) {
        if (item.test_id == id) {
            return &item;
        }
    }
    return nullptr;
}

KB_TEST(different_donor_program_ids_are_visible_as_an_intentional_comparison_axis) {
    auto a = make_base_report("a", LaunchContextKind::Ns2Native, OperationMode::Docked,
                              PerformanceMode::Boost, RunStatus::Completed);
    auto b = a;
    b.run_id = "b";
    a.probes.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000010000ULL, "svcGetInfo");
    b.probes.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000020000ULL, "svcGetInfo");
    a.results.push_back(make_subtest("cpu.int.single", "cpu", "GOPS", "iops", 12.0));
    b.results.push_back(make_subtest("cpu.int.single", "cpu", "GOPS", "iops", 10.0));
    const auto cmp = compare_reports(a, b);
    KB_EXPECT_EQ(cmp.context.experiment_class, ComparisonExperimentClass::IntentionalCrossContext);
    bool saw_host = false;
    for (const auto& env : cmp.context.env_items) {
        if (env.label == "Host Program ID") {
            saw_host = env.intentional_axis &&
                       env.value_a == "0x0400000000010000" &&
                       env.value_b == "0x0400000000020000";
        }
    }
    KB_EXPECT_TRUE(saw_host);
    KB_EXPECT_EQ(cmp.comparable_count, 1U);
    KB_EXPECT_TRUE(std::abs(*cmp.items[0].normalized_gain_percent - 20.0) < 1e-8);
}

KB_TEST(cross_context_comparison_computes_throughput_and_reversed_latency_ratios) {
    // Run A: ns2_native; Run B: ns1_compat (reference)
    auto rep_a = make_base_report(
        "run-ns2", LaunchContextKind::Ns2Native, OperationMode::Handheld, PerformanceMode::Normal, RunStatus::Completed);
    auto rep_b = make_base_report(
        "run-ns1", LaunchContextKind::Ns1Compat, OperationMode::Handheld, PerformanceMode::Normal, RunStatus::Completed);

    // Higher-is-better throughput: A=20.0, B=10.0 => delta=+10.0, ratio=2.0x (+100%)
    rep_a.results.push_back(make_subtest("cpu.fp32.single", "cpu", "GFLOP/s", "flops", 20.0));
    rep_b.results.push_back(make_subtest("cpu.fp32.single", "cpu", "GFLOP/s", "flops", 10.0));

    // Lower-is-better latency (ns): A=50.0 ns, B=100.0 ns => delta=-50.0 ns, B/A ratio=2.0x faster
    auto lat_a = make_subtest("mem.latency.16m", "memory", "ns", "steps", 50.0);
    lat_a.precision = "latency_ns";
    lat_a.backend = "pointer_chase_batched";
    lat_a.memory_meta = MemoryWorkloadMeta{16ULL * 1024ULL * 1024ULL, 64U, "dependent_random_chase"};
    auto lat_b = make_subtest("mem.latency.16m", "memory", "ns", "steps", 100.0);
    lat_b.precision = "latency_ns";
    lat_b.backend = "pointer_chase_batched";
    lat_b.memory_meta = MemoryWorkloadMeta{16ULL * 1024ULL * 1024ULL, 64U, "dependent_random_chase"};
    rep_a.results.push_back(lat_a);
    rep_b.results.push_back(lat_b);

    // Max-permitted-core comparison: 6T (ns2_native) vs 3T (ns1_compat) with workload_mode="max_permitted_cores"
    rep_a.results.push_back(
        make_subtest("cpu.int.mt.max", "cpu", "GOPS", "iops", 180.0, "arm_cntpct", "max_permitted_cores", 6U));
    rep_b.results.push_back(
        make_subtest("cpu.int.mt.max", "cpu", "GOPS", "iops", 90.0, "arm_cntpct", "max_permitted_cores", 3U));

    const ReportComparison cmp = compare_reports(rep_a, rep_b);
    KB_EXPECT_FALSE(cmp.publishes_category_score);
    KB_EXPECT_EQ(cmp.context.experiment_class, ComparisonExperimentClass::IntentionalCrossContext);
    KB_EXPECT_EQ(cmp.comparable_count, 3U);
    KB_EXPECT_EQ(cmp.incomparable_count, 0U);

    const auto* fp32 = find_item(cmp, "cpu.fp32.single");
    KB_EXPECT_TRUE(fp32 != nullptr);
    KB_EXPECT_EQ(fp32->status, ComparisonStatus::Comparable);
    KB_EXPECT_EQ(fp32->direction, MetricDirection::HigherIsBetter);
    KB_EXPECT_TRUE(fp32->signed_delta.has_value());
    KB_EXPECT_TRUE(std::abs(*fp32->signed_delta - 10.0) < 1e-6);
    KB_EXPECT_TRUE(fp32->b_normalized_ratio.has_value());
    KB_EXPECT_TRUE(std::abs(*fp32->b_normalized_ratio - 2.0) < 1e-6);
    KB_EXPECT_TRUE(fp32->normalized_gain_percent.has_value());
    KB_EXPECT_TRUE(std::abs(*fp32->normalized_gain_percent - 100.0) < 1e-6);

    const auto* lat = find_item(cmp, "mem.latency.16m");
    KB_EXPECT_TRUE(lat != nullptr);
    KB_EXPECT_EQ(lat->status, ComparisonStatus::Comparable);
    KB_EXPECT_EQ(lat->direction, MetricDirection::LowerIsBetter);
    KB_EXPECT_TRUE(lat->signed_delta.has_value());
    KB_EXPECT_TRUE(std::abs(*lat->signed_delta - (-50.0)) < 1e-6);
    KB_EXPECT_TRUE(lat->b_normalized_ratio.has_value());
    KB_EXPECT_TRUE(std::abs(*lat->b_normalized_ratio - 2.0) < 1e-6);
    KB_EXPECT_TRUE(lat->summary_line.find("lower is better") != std::string::npos);

    const auto* max_mc = find_item(cmp, "cpu.int.mt.max");
    KB_EXPECT_TRUE(max_mc != nullptr);
    KB_EXPECT_EQ(max_mc->status, ComparisonStatus::Comparable);
    KB_EXPECT_EQ(max_mc->thread_count_a, 6U);
    KB_EXPECT_EQ(max_mc->thread_count_b, 3U);
}

KB_TEST(comparability_guards_flag_every_key_mismatch_and_invalid_denominator) {
    auto rep_a = make_base_report(
        "run-a", LaunchContextKind::Ns2Native, OperationMode::Handheld, PerformanceMode::Normal, RunStatus::Completed);
    auto rep_b = make_base_report(
        "run-b", LaunchContextKind::Ns2Native, OperationMode::Handheld, PerformanceMode::Normal, RunStatus::Completed);

    // 1. workload_version mismatch
    auto a_ver = make_subtest("t.ver", "cpu", "GFLOP/s", "flops", 12.0);
    auto b_ver = make_subtest("t.ver", "cpu", "GFLOP/s", "flops", 10.0);
    b_ver.workload_version = "2.0";
    rep_a.results.push_back(a_ver);
    rep_b.results.push_back(b_ver);

    // 2. dataset_digest mismatch
    auto a_dig = make_subtest("t.dig", "cpu", "GFLOP/s", "flops", 12.0);
    auto b_dig = make_subtest("t.dig", "cpu", "GFLOP/s", "flops", 10.0);
    b_dig.dataset_digest = "other-digest";
    rep_a.results.push_back(a_dig);
    rep_b.results.push_back(b_dig);

    // 3. resolution mismatch
    auto a_res = make_subtest("t.res", "gpu", "FPS", "frames", 60.0, "vk_timestamp", "offscreen_graphics");
    auto b_res = make_subtest("t.res", "gpu", "FPS", "frames", 90.0, "vk_timestamp", "offscreen_graphics");
    a_res.resolution = "1920x1080";
    b_res.resolution = "1280x720";
    rep_a.results.push_back(a_res);
    rep_b.results.push_back(b_res);

    // 4. precision mismatch
    auto a_prec = make_subtest("t.prec", "gpu", "GFLOP/s", "flops", 400.0, "vk_timestamp", "offscreen_compute");
    auto b_prec = make_subtest("t.prec", "gpu", "GFLOP/s", "flops", 800.0, "vk_timestamp", "offscreen_compute");
    a_prec.precision = "fp32";
    b_prec.precision = "fp16";
    rep_a.results.push_back(a_prec);
    rep_b.results.push_back(b_prec);

    // 5. backend mismatch
    auto a_back = make_subtest("t.back", "cpu", "GFLOP/s", "flops", 20.0);
    auto b_back = make_subtest("t.back", "cpu", "GFLOP/s", "flops", 10.0);
    b_back.backend = "aarch64_neon";
    rep_a.results.push_back(a_back);
    rep_b.results.push_back(b_back);

    // 6. timing_method mismatch (vk_timestamp vs wall_clock_fence)
    auto a_tm = make_subtest("t.tm", "gpu", "GFLOP/s", "flops", 300.0, "vk_timestamp", "offscreen_compute");
    auto b_tm = make_subtest("t.tm", "gpu", "GFLOP/s", "flops", 280.0, "wall_clock_fence", "offscreen_compute");
    rep_a.results.push_back(a_tm);
    rep_b.results.push_back(b_tm);

    // 7. profile mismatch (Standard vs Quick)
    auto a_prof = make_subtest("t.prof", "cpu", "GFLOP/s", "flops", 20.0);
    auto b_prof = make_subtest("t.prof", "cpu", "GFLOP/s", "flops", 20.0);
    b_prof.profile = RunProfile::Quick;
    rep_a.results.push_back(a_prof);
    rep_b.results.push_back(b_prof);

    // 8. fixed-thread vs max_permitted_cores mismatch
    auto a_mode = make_subtest("t.mode", "cpu", "GOPS", "iops", 90.0, "arm_cntpct", "fixed_per_worker", 4U);
    auto b_mode = make_subtest("t.mode", "cpu", "GOPS", "iops", 90.0, "arm_cntpct", "max_permitted_cores", 4U);
    rep_a.results.push_back(a_mode);
    rep_b.results.push_back(b_mode);

    // 9. fixed-thread thread_count mismatch
    auto a_tc = make_subtest("t.tc", "cpu", "GFLOP/s", "flops", 40.0, "arm_cntpct", "fixed_per_worker", 2U);
    auto b_tc = make_subtest("t.tc", "cpu", "GFLOP/s", "flops", 80.0, "arm_cntpct", "fixed_per_worker", 4U);
    rep_a.results.push_back(a_tc);
    rep_b.results.push_back(b_tc);

    // 10. measurement definition mismatch (unit)
    auto a_unit = make_subtest("t.unit", "memory", "MiB/s", "bytes", 12000.0);
    auto b_unit = make_subtest("t.unit", "memory", "ns", "steps", 40.0);
    rep_a.results.push_back(a_unit);
    rep_b.results.push_back(b_unit);

    // 11. zero / invalid denominator
    auto a_zero = make_subtest("t.zero", "cpu", "GFLOP/s", "flops", 10.0);
    auto b_zero = make_subtest("t.zero", "cpu", "GFLOP/s", "flops", 0.0);
    rep_a.results.push_back(a_zero);
    rep_b.results.push_back(b_zero);

    const ReportComparison cmp = compare_reports(rep_a, rep_b);
    KB_EXPECT_EQ(cmp.comparable_count, 0U);
    KB_EXPECT_EQ(cmp.incomparable_count, 11U);

    for (const auto& item : cmp.items) {
        KB_EXPECT_EQ(item.status, ComparisonStatus::Incomparable);
        KB_EXPECT_FALSE(item.b_normalized_ratio.has_value());
        KB_EXPECT_FALSE(item.normalized_gain_percent.has_value());
        KB_EXPECT_FALSE(item.mismatch_reasons.empty());
    }
}

KB_TEST(partial_runs_and_uncontrolled_environment_differences_are_handled_honestly) {
    auto rep_a = make_base_report(
        "run-partial-a", LaunchContextKind::Ns2Native, OperationMode::Handheld, PerformanceMode::Normal, RunStatus::Partial);
    auto rep_b = make_base_report(
        "run-cancelled-b", LaunchContextKind::Ns1Compat, OperationMode::Handheld, PerformanceMode::Normal, RunStatus::Cancelled);

    // Uncontrolled diff: firmware & clock differ on top of launch_context
    rep_a.environment.firmware_version = "20.1.0";
    rep_a.probes.firmware_version = ProbeValue<std::string>::ok("20.1.0", "setsys");
    rep_a.probes.cpu_clock_hz = ProbeValue<std::uint32_t>::ok(1326000000U, "clkrst");

    // Completed subtest in both partial/cancelled runs IS comparable
    rep_a.results.push_back(make_subtest("cpu.int.single", "cpu", "GOPS", "iops", 30.0));
    rep_b.results.push_back(make_subtest("cpu.int.single", "cpu", "GOPS", "iops", 20.0));

    // GPU unsupported in ns1_compat (B) -> incomparable
    auto gpu_a = make_subtest("gpu.compute.fp32.fma", "gpu", "GFLOP/s", "flops", 400.0, "vk_timestamp", "offscreen_compute");
    auto gpu_b = gpu_a;
    gpu_b.status = SubtestStatus::Unsupported;
    gpu_b.comparable = false;
    gpu_b.metrics.median_value.reset();
    rep_a.results.push_back(gpu_a);
    rep_b.results.push_back(gpu_b);

    // Missing in B (cancelled before reaching mem.seq.read)
    rep_a.results.push_back(make_subtest("mem.seq.read", "memory", "MiB/s", "bytes", 20000.0));

    const ReportComparison cmp = compare_reports(rep_a, rep_b);
    KB_EXPECT_FALSE(cmp.publishes_category_score);
    KB_EXPECT_TRUE(cmp.context.has_partial_or_cancelled_run);
    KB_EXPECT_EQ(cmp.context.experiment_class, ComparisonExperimentClass::CrossContextWithUncontrolledDiffs);
    KB_EXPECT_FALSE(cmp.context.uncontrolled_diffs.empty());
    KB_EXPECT_EQ(cmp.comparable_count, 1U);
    KB_EXPECT_EQ(cmp.incomparable_count, 1U);
    KB_EXPECT_EQ(cmp.missing_count, 1U);

    // Invalidating mid-run environment_changed invalidates comparability even when keys match
    rep_a.environment.environment_changed = true;
    rep_a.environment.environment_change_notes.push_back("Operation mode switched");
    const ReportComparison cmp_env = compare_reports(rep_a, rep_b);
    KB_EXPECT_EQ(cmp_env.comparable_count, 0U);
    const auto* cpu_item = find_item(cmp_env, "cpu.int.single");
    KB_EXPECT_TRUE(cpu_item != nullptr);
    KB_EXPECT_EQ(cpu_item->status, ComparisonStatus::Incomparable);
    KB_EXPECT_FALSE(cpu_item->b_normalized_ratio.has_value());
}

KB_TEST(comparison_classifies_build_flag_differences_as_uncontrolled) {
    const auto make = [](const char* id) {
        return make_base_report(id, LaunchContextKind::Ns2Native, OperationMode::Docked,
                                PerformanceMode::Normal, RunStatus::Completed);
    };
    auto a = make("a");
    auto b = make("b");
    KB_EXPECT_EQ(compare_reports(a, b).context.experiment_class, ComparisonExperimentClass::Controlled);
    a.build_info.optimization_flags = "-O0";
    b.build_info.optimization_flags = "-O2";
    const auto comparison = compare_reports(a, b);
    KB_EXPECT_EQ(comparison.context.experiment_class, ComparisonExperimentClass::UncontrolledDifferences);
    bool build_diff = false;
    for (const auto& row : comparison.context.env_items) {
        if (row.label == "SDK / Build") build_diff = row.uncontrolled_diff && row.differs;
    }
    KB_EXPECT_TRUE(build_diff);
}

KB_TEST(ns1_comparisons_are_title_specific_and_shader_or_fps_basis_mismatches_are_incomparable) {
    // Two distinct NS1 titles must NOT be classified as a Controlled comparison
    auto ns1_title_a = make_base_report(
        "run-ns1-a", LaunchContextKind::Ns1Compat, OperationMode::Handheld, PerformanceMode::Normal, RunStatus::Completed);
    ns1_title_a.probes.program_id = ProbeValue<std::uint64_t>::ok(0x0100000000010000ULL, "svcGetInfo");
    ns1_title_a.probes.launch_context.program_id_classification = "ns1_app_range";

    auto ns1_title_b = make_base_report(
        "run-ns1-b", LaunchContextKind::Ns1Compat, OperationMode::Handheld, PerformanceMode::Normal, RunStatus::Completed);
    ns1_title_b.probes.program_id = ProbeValue<std::uint64_t>::ok(0x0100000000020000ULL, "svcGetInfo");
    ns1_title_b.probes.launch_context.program_id_classification = "ns1_app_range";

    auto gfx_a = make_subtest("gpu.graphics.pbr", "gpu", "FPS", "frames", 60.0, "vk_timestamp", "offscreen_graphics");
    gfx_a.resolution = "1920x1080";
    gfx_a.graphics_meta = GraphicsWorkloadMeta{};
    gfx_a.graphics_meta->width = 1920U;
    gfx_a.graphics_meta->height = 1080U;
    gfx_a.graphics_meta->vertex_shader_sha256 = "vert_sha_1";
    gfx_a.graphics_meta->fragment_shader_sha256 = "frag_sha_1";
    gfx_a.graphics_meta->fps_basis = "offscreen_gpu_execution";

    auto gfx_b = gfx_a;
    gfx_b.graphics_meta->fragment_shader_sha256 = "frag_sha_2";  // shader digest mismatch

    auto draw_a = make_subtest("gpu.graphics.draw", "gpu", "KDraws/s", "draws", 120.0, "cpu_submission", "offscreen_graphics");
    draw_a.graphics_meta = GraphicsWorkloadMeta{};
    draw_a.graphics_meta->fps_basis = "not_applicable";
    auto draw_b = draw_a;
    draw_b.graphics_meta->fps_basis = "offscreen_gpu_execution";  // fps_basis mismatch

    ns1_title_a.results.push_back(gfx_a);
    ns1_title_b.results.push_back(gfx_b);
    ns1_title_a.results.push_back(draw_a);
    ns1_title_b.results.push_back(draw_b);

    const ReportComparison cmp = compare_reports(ns1_title_a, ns1_title_b);
    KB_EXPECT_EQ(cmp.context.experiment_class, ComparisonExperimentClass::IntentionalCrossContext);
    KB_EXPECT_FALSE(cmp.context.title_scope_note.empty());
    bool saw_pid_diff = false;
    for (const auto& item : cmp.context.env_items) {
        if (item.label == "Title / Program ID") {
            saw_pid_diff = item.differs && item.intentional_axis;
        }
    }
    KB_EXPECT_TRUE(saw_pid_diff);
    KB_EXPECT_EQ(cmp.comparable_count, 0U);
    KB_EXPECT_EQ(cmp.incomparable_count, 2U);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
