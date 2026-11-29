#include "test_runner.hpp"

#include "bench/runner.hpp"
#include "platform/host_profile.hpp"
#include "report/comparison.hpp"
#include "report/json_v1.hpp"

#include <cerrno>
#include <cstdint>
#include <string>

namespace {

using namespace kaibench::bench;
using namespace kaibench::platform;
using namespace kaibench::report;

SystemProbeSnapshot make_snap(std::uint64_t program_id, std::uint64_t total_mem) {
    SystemProbeSnapshot snap{};
    snap.program_id = ProbeValue<std::uint64_t>::ok(program_id, "svcGetInfo");
    snap.is_application = ProbeValue<bool>::ok(true, "svcGetInfo");
    snap.hos_version_raw = (20U << 16U);
    snap.hos_is_kaihen = true;
    snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(total_mem, "svcGetInfo");
    snap.used_memory_bytes = ProbeValue<std::uint64_t>::ok(64ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(0x3FULL, "svcGetInfo");
    snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(1U, "svcGetCurrentProcessorNumber");
    snap.tick_freq_hz = ProbeValue<std::uint64_t>::ok(31250000ULL, "armGetSystemTickFreq");
    snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Handheld, "appletGetOperationMode");
    snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apmGetPerformanceMode");
    snap.vulkan_available = false;
    snap.launch_context = classify_launch_context(snap);
    return snap;
}

PlatformHooks base_hooks() {
    PlatformHooks hooks = default_platform_hooks();
    hooks.now_ns = []() { return 1000ULL; };
    hooks.console_generation = "ns2";
    return hooks;
}

BenchmarkReport run_scan(const SystemProbeSnapshot& snap, PlatformHooks hooks, RunConfig cfg) {
    BenchmarkRunner runner;
    cfg.persist_to_disk = false;
    KB_EXPECT_TRUE(runner.start(cfg, snap, std::move(hooks)));
    runner.wait();
    return runner.latest_report();
}

HostObservation titled_observation(std::uint64_t program_id,
                                  std::string title,
                                  std::uint64_t physical,
                                  std::uint32_t threads) {
    HostObservation obs{};
    obs.program_id = format_program_id_hex(program_id);
    obs.title_name = std::move(title);
    obs.title_identity_status = "ok";
    obs.snapshot = unavailable_host_snapshot("fixture");
    obs.snapshot.physical_memory_bytes = ProbeValue<std::uint64_t>::ok(physical, "fixture");
    obs.snapshot.available_thread_count = ProbeValue<std::uint32_t>::ok(threads, "fixture");
    return obs;
}

MemoryQueryFn two_span_query() {
    return [](std::uint64_t address) {
        MemoryQuerySpan span{};
        span.ok = true;
        constexpr std::uint64_t kSpan = 4ULL * 1024ULL * 1024ULL;
        if (address >= 2ULL * kSpan) {
            span.size = 0ULL;
            return span;
        }
        span.address = address;
        span.size = kSpan;
        span.type = address == 0ULL ? 1U : 0U;
        return span;
    };
}

const SubtestComparison& find_item(const ReportComparison& cmp, const char* test_id) {
    for (const auto& item : cmp.items) {
        if (item.test_id == test_id) {
            return item;
        }
    }
    throw std::runtime_error(std::string("missing comparison item ") + test_id);
}

KB_TEST(address_space_walk_keeps_virtual_capacity_separate_from_mapping) {
    AddressSpaceWalkConfig cfg{};
    cfg.alignment_bytes = 2ULL * 1024ULL * 1024ULL;
    cfg.margin_bytes = 0ULL;
    cfg.space_limit = 8ULL * 1024ULL * 1024ULL;
    const HostAddressSpace space = walk_address_space(two_span_query(), cfg);
    KB_EXPECT_EQ(space.status, ProbeStatus::Ok);
    KB_EXPECT_EQ(*space.mapped_bytes, 4ULL * 1024ULL * 1024ULL);
    KB_EXPECT_EQ(*space.largest_contiguous_unmapped_bytes, 4ULL * 1024ULL * 1024ULL);
    KB_EXPECT_EQ(*space.aligned_free_span_bytes, 4ULL * 1024ULL * 1024ULL);

    cfg.margin_bytes = 1ULL * 1024ULL * 1024ULL;
    cfg.space_limit = 4ULL * 1024ULL * 1024ULL;
    const HostAddressSpace margined = walk_address_space(
        [](std::uint64_t address) {
            MemoryQuerySpan span{};
            span.ok = true;
            if (address != 0ULL) {
                span.size = 0ULL;
                return span;
            }
            span.address = 0ULL;
            span.size = 4ULL * 1024ULL * 1024ULL;
            span.type = 0U;
            return span;
        },
        cfg);
    KB_EXPECT_EQ(margined.status, ProbeStatus::Ok);
    KB_EXPECT_EQ(*margined.aligned_free_span_bytes, 1ULL * 1024ULL * 1024ULL);

    const HostAddressSpace gap = walk_address_space([](std::uint64_t address) {
        MemoryQuerySpan span{};
        span.ok = true;
        span.size = 4096ULL;
        span.type = 1U;
        span.address = address == 0ULL ? 0ULL : 8192ULL;
        return span;
    });
    KB_EXPECT_EQ(gap.status, ProbeStatus::Failed);
    KB_EXPECT_TRUE(gap.mapped_bytes.has_value());

    const HostAddressSpace first_fail = walk_address_space([](std::uint64_t) {
        MemoryQuerySpan span{};
        span.ok = false;
        span.raw_result = 7U;
        return span;
    });
    KB_EXPECT_EQ(first_fail.status, ProbeStatus::Failed);
    KB_EXPECT_EQ(first_fail.raw_result, 7U);
    KB_EXPECT_FALSE(first_fail.total_bytes.has_value());

    const HostAddressSpace empty = walk_address_space([](std::uint64_t) {
        MemoryQuerySpan span{};
        span.ok = true;
        span.size = 0ULL;
        return span;
    });
    KB_EXPECT_EQ(empty.status, ProbeStatus::Ok);
    KB_EXPECT_EQ(*empty.total_bytes, 0ULL);

    AddressSpaceWalkConfig capped{};
    capped.max_spans = 1U;
    const HostAddressSpace truncated = walk_address_space(
        [](std::uint64_t address) {
            MemoryQuerySpan span{};
            span.ok = true;
            span.address = address;
            span.size = 4096ULL;
            span.type = 0U;
            return span;
        },
        capped);
    KB_EXPECT_EQ(truncated.status, ProbeStatus::Failed);
    KB_EXPECT_EQ(*truncated.unmapped_bytes, 4096ULL);

    const HostAddressSpace overlap = walk_address_space([](std::uint64_t address) {
        MemoryQuerySpan span{};
        span.ok = true;
        span.type = 1U;
        if (address == 0ULL) {
            span.address = 0ULL;
            span.size = 100ULL;
            return span;
        }
        if (address == 100ULL) {
            span.address = 40ULL;
            span.size = 100ULL;
            return span;
        }
        span.size = 0ULL;
        return span;
    });
    KB_EXPECT_EQ(overlap.status, ProbeStatus::Ok);
    KB_EXPECT_EQ(*overlap.mapped_bytes, 140ULL);

    const HostAddressSpace missing = walk_address_space(MemoryQueryFn{});
    KB_EXPECT_EQ(missing.status, ProbeStatus::Unavailable);
    KB_EXPECT_FALSE(missing.total_bytes.has_value());
}

KB_TEST(mapping_attempt_is_opt_in_and_capped) {
    const HostAllocationCapability idle = allocation_not_tested();
    KB_EXPECT_FALSE(idle.tested);
    KB_EXPECT_EQ(idle.status, AllocationCapabilityStatus::NotTested);
    KB_EXPECT_FALSE(idle.requested_bytes.has_value());

    const HostAllocationCapability too_big =
        host_anonymous_mapping_attempt(kHostAllocationProbeMaxBytes + 1ULL, 4096ULL);
    KB_EXPECT_TRUE(too_big.tested);
    KB_EXPECT_EQ(too_big.status, AllocationCapabilityStatus::Failed);
    KB_EXPECT_EQ(too_big.raw_result, static_cast<std::uint32_t>(EINVAL));
    KB_EXPECT_FALSE(too_big.mapped_bytes.has_value());

    const HostAllocationCapability mapped = host_anonymous_mapping_attempt(4096ULL, 4096ULL);
    KB_EXPECT_EQ(mapped.status, AllocationCapabilityStatus::Ok);
    KB_EXPECT_EQ(*mapped.mapped_bytes, 4096ULL);
}

KB_TEST(read_only_host_profile_scan_completes_without_calling_the_mapper) {
    bool mapper_called = false;
    PlatformHooks hooks = base_hooks();
    hooks.allocation_attempt = [&](std::uint64_t, std::uint64_t) {
        mapper_called = true;
        return allocation_not_tested();
    };
    hooks.memory_query = two_span_query();
    RunConfig cfg{};
    cfg.suite = "host_profile";
    cfg.run_id_override = "kb-host-profile-readonly";
    const BenchmarkReport report = run_scan(make_snap(0x0400000000010000ULL, 4ULL << 30U), std::move(hooks), cfg);
    KB_EXPECT_EQ(report.status, RunStatus::Completed);
    KB_EXPECT_TRUE(report.results.empty());
    KB_EXPECT_TRUE(report.errors.empty());
    KB_EXPECT_FALSE(mapper_called);
    KB_EXPECT_TRUE(report.host_profile.has_value());
    KB_EXPECT_EQ(report.host_profile->console_generation, std::string("ns2"));
    KB_EXPECT_FALSE(report.host_profile->is_real_hardware);
    KB_EXPECT_TRUE(report.host_profile->allocation_capability.has_value());
    KB_EXPECT_EQ(report.host_profile->allocation_capability->status, AllocationCapabilityStatus::NotTested);
    KB_EXPECT_EQ(report.host_profile->post_init.address_space.status, ProbeStatus::Ok);
    KB_EXPECT_EQ(report.build_info.workload_catalog_version, std::string("host-profile-v1"));

    std::string err;
    KB_EXPECT_TRUE(validate_report_semantics(report, err));
    const std::string json = serialize_report_json_v1(report);
    KB_EXPECT_TRUE(json.find("spans_visited") == std::string::npos);
    KB_EXPECT_TRUE(json.find("\"host_profile\"") != std::string::npos);
    BenchmarkReport round{};
    KB_EXPECT_TRUE(deserialize_report_json_v1(json, round, err));
    KB_EXPECT_TRUE(round.host_profile.has_value());
    KB_EXPECT_EQ(round.host_profile->program_id.value_or(""), std::string("0x0400000000010000"));
    KB_EXPECT_EQ(round.status, RunStatus::Completed);
    KB_EXPECT_TRUE(validate_report_semantics(round, err));
}

KB_TEST(legacy_host_profile_with_application_evaluation_still_parses) {
    PlatformHooks hooks = base_hooks();
    hooks.memory_query = two_span_query();
    RunConfig cfg{};
    cfg.suite = "host_profile";
    cfg.run_id_override = "kb-host-profile-legacy";
    const BenchmarkReport report = run_scan(make_snap(0x0400000000010000ULL, 4ULL << 30U), std::move(hooks), cfg);
    std::string json = serialize_report_json_v1(report);
    const auto marker = json.find("\"allocation_capability\":");
    KB_EXPECT_TRUE(marker != std::string::npos);
    json.insert(marker,
                "\"chromium_nx\":{\"profile_version\":\"1\",\"overall_compatibility\":\"not_claimed\"},");
    BenchmarkReport round{};
    std::string err;
    if (!deserialize_report_json_v1(json, round, err)) {
        throw std::runtime_error(err.empty() ? "legacy host profile did not parse" : err);
    }
    KB_EXPECT_TRUE(round.host_profile.has_value());
    KB_EXPECT_EQ(round.host_profile->program_id.value_or(""), std::string("0x0400000000010000"));
    KB_EXPECT_TRUE(serialize_report_json_v1(round).find("\"chromium_nx\"") == std::string::npos);
}

KB_TEST(opt_in_allocation_failure_stays_on_the_capability_record) {
    PlatformHooks hooks = base_hooks();
    RunConfig cfg{};
    cfg.suite = "host_profile";
    cfg.run_id_override = "kb-host-profile-map";
    cfg.host_allocation_bytes = kHostAllocationProbeMaxBytes + 1ULL;
    cfg.host_allocation_alignment = 4096ULL;
    const BenchmarkReport report = run_scan(make_snap(0x0400000000010000ULL, 4ULL << 30U), std::move(hooks), cfg);
    KB_EXPECT_EQ(report.status, RunStatus::Completed);
    KB_EXPECT_TRUE(report.errors.empty());
    KB_EXPECT_EQ(report.host_profile->allocation_capability->status, AllocationCapabilityStatus::Failed);
    KB_EXPECT_TRUE(report.host_profile->allocation_capability->tested);
}

KB_TEST(host_profile_cancel_persists_without_a_fake_workload) {
    {
        BenchmarkRunner runner;
        PlatformHooks hooks = base_hooks();
        hooks.now_ns = [&runner]() {
            runner.request_cancel();
            return 1000ULL;
        };
        RunConfig cfg{};
        cfg.suite = "host_profile";
        cfg.run_id_override = "kb-host-profile-cancel";
        cfg.persist_to_disk = false;
        KB_EXPECT_TRUE(runner.start(cfg, make_snap(0x0400000000010000ULL, 4ULL << 30U), std::move(hooks)));
        runner.wait();
        const BenchmarkReport report = runner.latest_report();
        KB_EXPECT_EQ(report.status, RunStatus::Cancelled);
        KB_EXPECT_TRUE(report.results.empty());
        KB_EXPECT_FALSE(report.errors.empty());
        KB_EXPECT_EQ(report.errors.front().code, std::string("CANCELLED"));
    }
    {
        BenchmarkRunner runner;
        int calls = 0;
        PlatformHooks hooks = base_hooks();
        hooks.now_ns = [&runner, &calls]() {
            ++calls;
            if (calls >= 2) {
                runner.request_cancel();
            }
            return static_cast<std::uint64_t>(calls) * 1000ULL;
        };
        RunConfig cfg{};
        cfg.suite = "host_profile";
        cfg.run_id_override = "kb-host-profile-cancel-late";
        cfg.persist_to_disk = false;
        KB_EXPECT_TRUE(runner.start(cfg, make_snap(0x0400000000010000ULL, 4ULL << 30U), std::move(hooks)));
        runner.wait();
        const BenchmarkReport report = runner.latest_report();
        KB_EXPECT_EQ(report.status, RunStatus::Cancelled);
        KB_EXPECT_TRUE(report.host_profile.has_value());
        KB_EXPECT_EQ(report.errors.front().code, std::string("CANCELLED"));
    }
}

KB_TEST(same_generation_profiles_compare_without_a_compatibility_score) {
    const auto scan_titled = [](std::uint64_t program_id, const char* title, std::uint64_t physical,
                                const char* generation) {
        PlatformHooks hooks = base_hooks();
        hooks.console_generation = generation;
        hooks.memory_query = two_span_query();
        hooks.collect_post_init_host_observation = [=]() {
            return titled_observation(program_id, title, physical, 12U);
        };
        RunConfig cfg{};
        cfg.suite = "host_profile";
        cfg.run_id_override = std::string("kb-host-") + generation + "-" +
                              std::to_string(program_id & 0xFFULL);
        return run_scan(make_snap(program_id, physical), std::move(hooks), cfg);
    };

    const BenchmarkReport brotato =
        scan_titled(0x0400000000010000ULL, "Brotato", 4ULL << 30U, "ns2");
    const BenchmarkReport takes_two =
        scan_titled(0x0400000000010001ULL, "It Takes Two", 5ULL << 30U, "ns2");
    const ReportComparison cross = compare_reports(brotato, takes_two);
    KB_EXPECT_FALSE(cross.publishes_category_score);
    KB_EXPECT_EQ(cross.context.experiment_class, ComparisonExperimentClass::IntentionalCrossContext);
    KB_EXPECT_EQ(find_item(cross, "host_profile.physical_total").status, ComparisonStatus::Comparable);
    KB_EXPECT_EQ(find_item(cross, "host_profile.title_name").status, ComparisonStatus::Comparable);
    KB_EXPECT_EQ(find_item(cross, "host_profile.generation").status, ComparisonStatus::Comparable);
    KB_EXPECT_EQ(find_item(cross, "host_profile.largest_unmapped").status, ComparisonStatus::Comparable);

    const BenchmarkReport other_gen =
        scan_titled(0x0400000000010000ULL, "Brotato", 4ULL << 30U, "ns1");
    const ReportComparison mismatch = compare_reports(brotato, other_gen);
    KB_EXPECT_EQ(find_item(mismatch, "host_profile.generation").status, ComparisonStatus::Incomparable);
    KB_EXPECT_EQ(find_item(mismatch, "host_profile.physical_total").status, ComparisonStatus::Incomparable);
    KB_EXPECT_EQ(find_item(mismatch, "host_profile.program_id").status, ComparisonStatus::Comparable);

    PlatformHooks hooks = base_hooks();
    hooks.collect_post_init_host_observation = []() {
        return unavailable_host_observation("probe unavailable");
    };
    RunConfig cfg{};
    cfg.suite = "host_profile";
    cfg.run_id_override = "kb-host-unknown-probe";
    const BenchmarkReport unknown =
        run_scan(make_snap(0x0400000000010000ULL, 4ULL << 30U), std::move(hooks), cfg);
    const ReportComparison unknown_cmp = compare_reports(brotato, unknown);
    KB_EXPECT_EQ(find_item(unknown_cmp, "host_profile.physical_total").status,
                 ComparisonStatus::Incomparable);
    KB_EXPECT_EQ(find_item(unknown_cmp, "host_profile.title_name").status, ComparisonStatus::Incomparable);

    BenchmarkReport missing = brotato;
    missing.host_profile.reset();
    missing.status = RunStatus::Failed;
    missing.errors.push_back({"runner", "FAILED", "Host profile was not collected", "host_profile"});
    const ReportComparison gone = compare_reports(brotato, missing);
    KB_EXPECT_EQ(gone.items.size(), 1U);
    KB_EXPECT_EQ(gone.items.front().test_id, std::string("host_profile"));
    KB_EXPECT_EQ(gone.items.front().status, ComparisonStatus::MissingInB);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
