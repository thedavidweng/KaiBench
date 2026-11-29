#include "test_runner.hpp"

#include "bench/cpu_workloads.hpp"
#include "bench/runner.hpp"
#include "platform/chromium_nx_profile.hpp"
#include "report/json_v1.hpp"

#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <string>

namespace {

using namespace kaibench::bench;
using namespace kaibench::platform;
using namespace kaibench::report;

std::string read_text(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("Unable to read " + path.string());
    }
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

std::filesystem::path source_dir() {
#ifndef KAIBENCH_SOURCE_DIR
    throw std::runtime_error("KAIBENCH_SOURCE_DIR is not set");
#else
    return std::filesystem::path(KAIBENCH_SOURCE_DIR);
#endif
}

std::size_t key_pos(const std::string& text, const char* key) {
    const std::string needle = std::string("\"") + key + "\"";
    const auto pos = text.find(needle);
    if (pos == std::string::npos) {
        throw std::runtime_error(std::string("Missing JSON key ") + key);
    }
    return pos;
}

std::string json_string(const std::string& text, const char* key) {
    auto pos = text.find(':', key_pos(text, key));
    if (pos == std::string::npos) {
        throw std::runtime_error(std::string("Missing colon after ") + key);
    }
    pos = text.find('"', pos);
    if (pos == std::string::npos) {
        throw std::runtime_error(std::string("Missing string for ") + key);
    }
    const auto end = text.find('"', pos + 1U);
    if (end == std::string::npos) {
        throw std::runtime_error(std::string("Unclosed string for ") + key);
    }
    return text.substr(pos + 1U, end - pos - 1U);
}

std::uint64_t json_u64(const std::string& text, const char* key) {
    auto pos = text.find(':', key_pos(text, key));
    if (pos == std::string::npos) {
        throw std::runtime_error(std::string("Missing colon after ") + key);
    }
    ++pos;
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) {
        ++pos;
    }
    return std::stoull(text.substr(pos));
}

std::optional<std::uint64_t> json_optional_u64(const std::string& text, const char* key) {
    const std::string needle = std::string("\"") + key + "\"";
    const auto found = text.find(needle);
    if (found == std::string::npos) {
        return std::nullopt;
    }
    auto pos = text.find(':', found);
    ++pos;
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) {
        ++pos;
    }
    if (text.compare(pos, 4, "null") == 0) {
        return std::nullopt;
    }
    return std::stoull(text.substr(pos));
}

bool json_bool(const std::string& text, const char* key) {
    auto pos = text.find(':', key_pos(text, key));
    ++pos;
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) {
        ++pos;
    }
    if (text.compare(pos, 4, "true") == 0) {
        return true;
    }
    if (text.compare(pos, 5, "false") == 0) {
        return false;
    }
    throw std::runtime_error(std::string("Expected bool for ") + key);
}

ProbeValue<std::uint64_t> probe_from(const std::string& status, std::optional<std::uint64_t> value) {
    if (status == "OK" && value.has_value()) {
        return ProbeValue<std::uint64_t>::ok(*value, "fixture");
    }
    ProbeStatus parsed = ProbeStatus::Failed;
    if (status == "UNAVAILABLE") {
        parsed = ProbeStatus::Unavailable;
    } else if (status == "UNSUPPORTED") {
        parsed = ProbeStatus::Unsupported;
    }
    return ProbeValue<std::uint64_t>::failed(parsed, 0U, "fixture", "synthetic");
}

HostProfile profile_from_fixture(const std::string& text) {
    HostProfile profile{};
    profile.profile_version = "1";
    profile.program_id = json_string(text, "program_id");
    profile.title_name = json_string(text, "title_name");
    profile.title_identity_status = json_string(text, "title_identity_status");
    profile.console_generation = json_string(text, "console_generation");
    profile.is_real_hardware = json_bool(text, "is_real_hardware");
    profile.post_init.physical_memory_bytes =
        probe_from(json_string(text, "physical_total_status"), json_optional_u64(text, "physical_total_bytes"));
    profile.post_init.physical_memory_used_bytes =
        probe_from(json_string(text, "physical_used_status"), json_optional_u64(text, "physical_used_bytes"));
    profile.post_init.allocator_free_bytes =
        probe_from(json_string(text, "allocator_free_status"), json_optional_u64(text, "allocator_free_bytes"));
    const std::string space = json_string(text, "address_space_status");
    profile.post_init.address_space.status =
        space == "OK" ? ProbeStatus::Ok : ProbeStatus::Failed;
    if (space == "OK") {
        profile.post_init.address_space.largest_contiguous_unmapped_bytes =
            json_optional_u64(text, "largest_unmapped_bytes");
    }
    const std::string alloc = json_string(text, "allocation_status");
    HostAllocationCapability cap{};
    if (alloc == "not_tested") {
        cap = allocation_not_tested();
    } else if (alloc == "ok") {
        cap.tested = true;
        cap.status = AllocationCapabilityStatus::Ok;
        cap.requested_bytes = json_optional_u64(text, "allocation_requested_bytes");
        cap.mapped_bytes = json_optional_u64(text, "allocation_mapped_bytes");
    } else if (alloc == "failed") {
        cap.tested = true;
        cap.status = AllocationCapabilityStatus::Failed;
        cap.requested_bytes = json_optional_u64(text, "allocation_requested_bytes");
        cap.mapped_bytes = json_optional_u64(text, "allocation_mapped_bytes");
    } else {
        cap.tested = true;
        cap.status = AllocationCapabilityStatus::Unavailable;
    }
    profile.allocation_capability = cap;
    return profile;
}

std::vector<std::pair<std::string, std::string>> expected_statuses(const std::string& text) {
    const auto start = text.find("\"statuses\"");
    if (start == std::string::npos) {
        throw std::runtime_error("Missing expected statuses");
    }
    const auto end = text.find('}', start);
    const std::string body = text.substr(start, end - start);
    const std::regex pair_re(
        "\"([a-z0-9_]+)\"\\s*:\\s*\"(satisfied|not_satisfied|unknown|not_tested)\"");
    std::vector<std::pair<std::string, std::string>> rows;
    for (std::sregex_iterator it(body.begin(), body.end(), pair_re), last; it != last; ++it) {
        rows.emplace_back((*it)[1].str(), (*it)[2].str());
    }
    if (rows.size() != kChromiumNxPrerequisiteCount) {
        throw std::runtime_error("Expected 10 chromium-nx statuses");
    }
    return rows;
}

const ChromiumNxPrerequisite& find_row(const ChromiumNxEvaluation& eval, const char* id) {
    for (const auto& row : eval.prerequisites) {
        if (row.id == id) {
            return row;
        }
    }
    throw std::runtime_error(std::string("Missing prerequisite ") + id);
}

void expect_fixture(const char* filename) {
    const auto text = read_text(source_dir() / "docs" / "verification" / "fixtures" / "chromium_nx" / filename);
    KB_EXPECT_FALSE(json_bool(text, "is_real_hardware"));
    HostProfile profile = profile_from_fixture(text);
    const auto expected = expected_statuses(text);
    ChromiumNxManualRecord manual{};
    manual.launch_outcome = json_string(text, "launch_outcome");
    const ChromiumNxEvaluation eval = evaluate_chromium_nx_profile(profile, manual);
    KB_EXPECT_EQ(eval.overall_compatibility, std::string("not_claimed"));
    KB_EXPECT_EQ(eval.launch_outcome, manual.launch_outcome);
    KB_EXPECT_EQ(eval.prerequisites.size(), kChromiumNxPrerequisiteCount);
    KB_EXPECT_EQ(eval.upstream_commit, std::string(kChromiumNxCommit));
    for (std::size_t i = 0; i < expected.size(); ++i) {
        KB_EXPECT_EQ(eval.prerequisites[i].id, expected[i].first);
        KB_EXPECT_EQ(std::string(chromium_nx_status_id(eval.prerequisites[i].status)), expected[i].second);
        KB_EXPECT_EQ(eval.prerequisites[i].capacity, chromium_nx_capacity_at(i));
    }
    KB_EXPECT_TRUE(find_row(eval, "alias_region_contiguous_run").status != ChromiumNxStatus::Satisfied);
    KB_EXPECT_TRUE(find_row(eval, "stack_region_image_window").status != ChromiumNxStatus::Satisfied);
    KB_EXPECT_EQ(find_row(eval, "image_pool_memalign").status, ChromiumNxStatus::NotTested);
    KB_EXPECT_EQ(find_row(eval, "guest_svc_map_physical_memory").status, ChromiumNxStatus::NotTested);
    KB_EXPECT_EQ(find_row(eval, "egl_zink_window_surface").status, ChromiumNxStatus::NotTested);

    profile.is_real_hardware = true;
    const ChromiumNxEvaluation flagged = evaluate_chromium_nx_profile(profile, manual);
    for (std::size_t i = 0; i < eval.prerequisites.size(); ++i) {
        KB_EXPECT_EQ(flagged.prerequisites[i].status, eval.prerequisites[i].status);
    }
    ChromiumNxDiagnosticLog log{};
    log.sha256 = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
    log.byte_size = 0ULL;
    log.filename = "chromium-nx.log";
    manual.diagnostic_log = log;
    const ChromiumNxEvaluation attached = evaluate_chromium_nx_profile(profile, manual);
    KB_EXPECT_EQ(attached.overall_compatibility, std::string("not_claimed"));
    KB_EXPECT_TRUE(attached.diagnostic_log.has_value());
    for (std::size_t i = 0; i < eval.prerequisites.size(); ++i) {
        KB_EXPECT_EQ(attached.prerequisites[i].status, eval.prerequisites[i].status);
    }
}

HostProfile passing_ns2_profile() {
    HostProfile profile{};
    profile.console_generation = "ns2";
    profile.is_real_hardware = false;
    profile.title_name = "synthetic";
    profile.post_init.physical_memory_bytes =
        ProbeValue<std::uint64_t>::ok(5ULL << 30U, "fixture");
    profile.post_init.physical_memory_used_bytes =
        ProbeValue<std::uint64_t>::ok(512ULL << 20U, "fixture");
    profile.post_init.allocator_free_bytes =
        ProbeValue<std::uint64_t>::ok(512ULL << 20U, "fixture");
    profile.post_init.address_space.status = ProbeStatus::Ok;
    profile.post_init.address_space.largest_contiguous_unmapped_bytes = 64ULL << 20U;
    profile.allocation_capability = allocation_not_tested();
    return profile;
}

KB_TEST(requirements_json_matches_compiled_source_constants) {
    const auto text = read_text(source_dir() / "docs" / "reference" / "chromium-nx-requirements-v1.json");
    KB_EXPECT_EQ(json_string(text, "commit"), std::string(kChromiumNxCommit));
    KB_EXPECT_EQ(json_string(text, "source_sha256"), std::string(kChromiumNxSourceSha256));
    KB_EXPECT_EQ(json_string(text, "path"), std::string(kChromiumNxPath));
    KB_EXPECT_EQ(json_u64(text, "host_heap_bytes"), kChromiumNxHostHeapBytes);
    KB_EXPECT_EQ(json_u64(text, "physical_low_bytes"), kChromiumNxPhysicalLowBytes);
    KB_EXPECT_EQ(json_u64(text, "image_pool_bytes"), kChromiumNxImagePoolBytes);
    KB_EXPECT_EQ(json_u64(text, "image_pool_floor_bytes"), kChromiumNxImagePoolFloorBytes);
    KB_EXPECT_EQ(json_u64(text, "stacks_left_bytes"), kChromiumNxStacksLeftBytes);
    KB_EXPECT_EQ(json_u64(text, "image_window_bytes"), kChromiumNxImageWindowBytes);
    KB_EXPECT_EQ(json_u64(text, "alias_run_minimum_bytes"), kChromiumNxAliasRunMinimumBytes);
    KB_EXPECT_EQ(json_u64(text, "span_margin_bytes"), kChromiumNxSpanMarginBytes);
    KB_EXPECT_EQ(json_u64(text, "gx_page_bytes"), kChromiumNxGxPageBytes);
    KB_EXPECT_EQ(json_u64(text, "main_stack_bytes"), kChromiumNxMainStackBytes);
    KB_EXPECT_EQ(json_u64(text, "thread_stack_bytes"), kChromiumNxThreadStackBytes);
    KB_EXPECT_EQ(json_u64(text, "stack_image_negative_bytes"), kChromiumNxStackImageNegativeBytes);
    KB_EXPECT_EQ(json_u64(text, "kernel_blocks_max"), kChromiumNxKernelBlocksMax);
    KB_EXPECT_EQ(json_u64(text, "log_attach_max_bytes"), kChromiumNxLogAttachMaxBytes);
    KB_EXPECT_FALSE(json_bool(text, "kernel_blocks_max_evaluated"));
    KB_EXPECT_FALSE(json_bool(text, "linked_into_kaibench"));
    KB_EXPECT_EQ(kChromiumNxStackImageNegativeBytes,
                 kChromiumNxStacksLeftBytes + kChromiumNxImagePoolFloorBytes);
}

KB_TEST(synthetic_same_generation_fixtures_stay_not_claimed) {
    expect_fixture("brotato.json");
    expect_fixture("takes_two.json");
    const auto brotato = read_text(source_dir() / "docs" / "verification" / "fixtures" / "chromium_nx" / "brotato.json");
    const auto takes_two =
        read_text(source_dir() / "docs" / "verification" / "fixtures" / "chromium_nx" / "takes_two.json");
    KB_EXPECT_EQ(json_string(brotato, "title_name"), std::string("Brotato"));
    KB_EXPECT_EQ(json_string(takes_two, "title_name"), std::string("It Takes Two"));
    KB_EXPECT_EQ(json_string(brotato, "program_id"), std::string("0x0400000000010000"));
    KB_EXPECT_EQ(json_string(takes_two, "program_id"), std::string("0x0400000000010001"));

    const HostProfile brotato_profile = profile_from_fixture(brotato);
    const ChromiumNxEvaluation brotato_eval = evaluate_chromium_nx_profile(brotato_profile);
    KB_EXPECT_TRUE(find_row(brotato_eval, "alias_region_contiguous_run").detail.find("alias region") !=
                   std::string::npos);
    KB_EXPECT_TRUE(find_row(brotato_eval, "stack_region_image_window").detail.find("896 MiB") !=
                   std::string::npos);

    const HostProfile takes_profile = profile_from_fixture(takes_two);
    ChromiumNxManualRecord manual{};
    manual.launch_outcome = "failed";
    const ChromiumNxEvaluation takes_eval = evaluate_chromium_nx_profile(takes_profile, manual);
    KB_EXPECT_EQ(find_row(takes_eval, "alias_region_contiguous_run").status, ChromiumNxStatus::Unknown);
    KB_EXPECT_TRUE(find_row(takes_eval, "alias_region_contiguous_run").detail.find("not satisfied") !=
                   std::string::npos);
    KB_EXPECT_EQ(find_row(takes_eval, "stack_region_image_window").status, ChromiumNxStatus::NotTested);
    KB_EXPECT_TRUE(find_row(takes_eval, "stack_region_image_window").detail.find("largest_free") !=
                   std::string::npos);
    KB_EXPECT_EQ(find_row(takes_eval, "opt_in_allocation_api").status, ChromiumNxStatus::NotSatisfied);
    const std::string& opt_detail = find_row(takes_eval, "opt_in_allocation_api").detail;
    KB_EXPECT_TRUE(opt_detail.find("aligned_alloc") != std::string::npos);
    KB_EXPECT_TRUE(opt_detail.find("mmap") != std::string::npos);
    KB_EXPECT_TRUE(opt_detail.find("svcMapPhysicalMemory") == std::string::npos);
    KB_EXPECT_TRUE(opt_detail.find("memalign") == std::string::npos);
}

KB_TEST(switch2_constants_apply_only_to_ns2_and_never_claim_compatibility) {
    HostProfile profile = passing_ns2_profile();
    profile.startup.physical_memory_bytes = ProbeValue<std::uint64_t>::ok(100ULL << 30U, "startup");
    profile.post_init.physical_memory_bytes =
        ProbeValue<std::uint64_t>::failed(ProbeStatus::Failed, 1U, "fixture", "lost");
    profile.post_init.physical_memory_used_bytes =
        ProbeValue<std::uint64_t>::failed(ProbeStatus::Failed, 1U, "fixture", "lost");
    profile.post_init.address_space.status = ProbeStatus::Failed;
    profile.post_init.address_space.largest_contiguous_unmapped_bytes.reset();
    ChromiumNxEvaluation failed = evaluate_chromium_nx_profile(profile);
    KB_EXPECT_EQ(find_row(failed, "physical_total_exceeds_host_heap").status, ChromiumNxStatus::Unknown);
    KB_EXPECT_EQ(find_row(failed, "physical_remaining_above_physical_low").status, ChromiumNxStatus::Unknown);
    KB_EXPECT_EQ(find_row(failed, "alias_region_contiguous_run").status, ChromiumNxStatus::Unknown);

    profile = passing_ns2_profile();
    profile.post_init.physical_memory_used_bytes =
        ProbeValue<std::uint64_t>::ok((5ULL << 30U) + 1ULL, "fixture");
    failed = evaluate_chromium_nx_profile(profile);
    KB_EXPECT_EQ(find_row(failed, "physical_remaining_above_physical_low").status, ChromiumNxStatus::Unknown);

    for (const char* generation : {"ns1", "unknown"}) {
        profile = passing_ns2_profile();
        profile.console_generation = generation;
        profile.post_init.physical_memory_bytes = ProbeValue<std::uint64_t>::ok(8ULL << 30U, "fixture");
        profile.post_init.address_space.largest_contiguous_unmapped_bytes = 8ULL << 30U;
        const ChromiumNxEvaluation other = evaluate_chromium_nx_profile(profile);
        KB_EXPECT_EQ(other.prerequisites.size(), kChromiumNxPrerequisiteCount);
        for (const auto& row : other.prerequisites) {
            KB_EXPECT_EQ(row.status, ChromiumNxStatus::NotTested);
            KB_EXPECT_FALSE(row.source_bytes.has_value());
        }
        KB_EXPECT_EQ(other.overall_compatibility, std::string("not_claimed"));
    }

    profile = passing_ns2_profile();
    profile.post_init.address_space.largest_contiguous_unmapped_bytes = 5ULL << 30U;
    HostAllocationCapability cap{};
    cap.tested = true;
    cap.status = AllocationCapabilityStatus::Ok;
    cap.requested_bytes = 1ULL << 20U;
    cap.mapped_bytes = 1ULL << 20U;
    profile.allocation_capability = cap;
    ChromiumNxManualRecord manual{};
    manual.launch_outcome = "crashed";
    const ChromiumNxEvaluation opted = evaluate_chromium_nx_profile(profile, manual);
    KB_EXPECT_EQ(opted.launch_outcome, std::string("untested"));
    KB_EXPECT_EQ(opted.overall_compatibility, std::string("not_claimed"));
    KB_EXPECT_EQ(find_row(opted, "physical_total_exceeds_host_heap").status, ChromiumNxStatus::Satisfied);
    KB_EXPECT_EQ(find_row(opted, "allocator_free_covers_image_pool_minimum").status, ChromiumNxStatus::Satisfied);
    KB_EXPECT_EQ(find_row(opted, "opt_in_allocation_api").status, ChromiumNxStatus::Satisfied);
    KB_EXPECT_EQ(find_row(opted, "image_pool_memalign").status, ChromiumNxStatus::NotTested);
    KB_EXPECT_EQ(find_row(opted, "guest_svc_map_physical_memory").status, ChromiumNxStatus::NotTested);
    KB_EXPECT_EQ(find_row(opted, "egl_zink_window_surface").status, ChromiumNxStatus::NotTested);
    KB_EXPECT_EQ(find_row(opted, "thread_stack_allocation").status, ChromiumNxStatus::NotTested);
    KB_EXPECT_EQ(find_row(opted, "alias_region_contiguous_run").status, ChromiumNxStatus::Unknown);
    KB_EXPECT_EQ(find_row(opted, "stack_region_image_window").status, ChromiumNxStatus::NotTested);
    const std::string& detail = find_row(opted, "opt_in_allocation_api").detail;
    KB_EXPECT_TRUE(detail.find("aligned_alloc") != std::string::npos);
    KB_EXPECT_TRUE(detail.find("mmap") != std::string::npos);
    KB_EXPECT_TRUE(detail.find("svcMapPhysicalMemory") == std::string::npos);
    KB_EXPECT_TRUE(detail.find("memalign") == std::string::npos);
}

KB_TEST(diagnostic_log_stores_basename_and_digest_without_parsing) {
    const auto dir = std::filesystem::temp_directory_path() / "kaibench-chromium-nx-log";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto empty_path = dir / "chromium-nx.log";
    {
        std::ofstream out(empty_path, std::ios::binary | std::ios::trunc);
        KB_EXPECT_TRUE(static_cast<bool>(out));
    }
    ChromiumNxDiagnosticLog log{};
    std::string error;
    KB_EXPECT_TRUE(read_chromium_nx_diagnostic_log(empty_path.string(), log, error));
    KB_EXPECT_EQ(log.byte_size, 0ULL);
    KB_EXPECT_EQ(log.filename, std::string("chromium-nx.log"));
    KB_EXPECT_EQ(log.sha256, sha256_hex(nullptr, 0));
    KB_EXPECT_EQ(log.sha256, std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));

    const auto nested = dir / "nested" / "note.log";
    std::filesystem::create_directories(nested.parent_path());
    {
        std::ofstream out(nested, std::ios::binary | std::ios::trunc);
        out << "hello";
    }
    KB_EXPECT_TRUE(read_chromium_nx_diagnostic_log(nested.string(), log, error));
    KB_EXPECT_EQ(log.filename, std::string("note.log"));
    KB_EXPECT_EQ(log.byte_size, 5ULL);
    const std::string hello = "hello";
    KB_EXPECT_EQ(log.sha256, sha256_hex(reinterpret_cast<const std::uint8_t*>(hello.data()), hello.size()));
    KB_EXPECT_TRUE(log.sha256.find("hello") == std::string::npos);

    KB_EXPECT_FALSE(read_chromium_nx_diagnostic_log((dir / "missing.log").string(), log, error));
    KB_EXPECT_TRUE(error.find("not readable") != std::string::npos);
    KB_EXPECT_TRUE(log.sha256.empty());

    const auto huge = dir / "huge.log";
    {
        std::ofstream out(huge, std::ios::binary | std::ios::trunc);
        out.seekp(static_cast<std::streamoff>(kChromiumNxLogAttachMaxBytes));
        out.put('x');
    }
    KB_EXPECT_FALSE(read_chromium_nx_diagnostic_log(huge.string(), log, error));
    KB_EXPECT_TRUE(error.find("8 MiB") != std::string::npos);
    std::filesystem::remove_all(dir);
}

KB_TEST(host_profile_scan_round_trips_chromium_nx_without_a_compatibility_claim) {
    PlatformHooks hooks = default_platform_hooks();
    hooks.now_ns = []() { return 1000ULL; };
    hooks.console_generation = "ns2";
    RunConfig cfg{};
    cfg.suite = "host_profile";
    cfg.run_id_override = "kb-chromium-nx-profile";
    cfg.persist_to_disk = false;
    SystemProbeSnapshot snap{};
    snap.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000010000ULL, "svcGetInfo");
    snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(4ULL << 30U, "svcGetInfo");
    snap.used_memory_bytes = ProbeValue<std::uint64_t>::ok(64ULL << 20U, "svcGetInfo");
    BenchmarkRunner runner;
    KB_EXPECT_TRUE(runner.start(cfg, snap, std::move(hooks)));
    runner.wait();
    BenchmarkReport report = runner.latest_report();
    KB_EXPECT_EQ(report.status, RunStatus::Completed);
    KB_EXPECT_TRUE(report.host_profile.has_value());
    KB_EXPECT_TRUE(report.host_profile->chromium_nx.has_value());
    KB_EXPECT_EQ(report.host_profile->chromium_nx->overall_compatibility, std::string("not_claimed"));
    KB_EXPECT_EQ(report.host_profile->chromium_nx->launch_outcome, std::string("untested"));
    KB_EXPECT_FALSE(report.host_profile->chromium_nx->diagnostic_log.has_value());
    KB_EXPECT_EQ(report.host_profile->chromium_nx->prerequisites.size(), kChromiumNxPrerequisiteCount);

    std::string err;
    const std::string with_allocation = serialize_report_json_v1(report);
    BenchmarkReport with_cap{};
    KB_EXPECT_TRUE(deserialize_report_json_v1(with_allocation, with_cap, err));
    KB_EXPECT_TRUE(with_cap.host_profile->allocation_capability.has_value());
    KB_EXPECT_TRUE(with_cap.host_profile->chromium_nx.has_value());
    KB_EXPECT_EQ(with_cap.host_profile->chromium_nx->overall_compatibility, std::string("not_claimed"));

    report.host_profile->allocation_capability.reset();
    const std::string json = serialize_report_json_v1(report);
    KB_EXPECT_TRUE(json.find("\"overall_compatibility\":\"not_claimed\"") != std::string::npos);
    KB_EXPECT_TRUE(json.find("\"chromium_nx\"") != std::string::npos);
    BenchmarkReport round{};
    KB_EXPECT_TRUE(deserialize_report_json_v1(json, round, err));
    KB_EXPECT_TRUE(round.host_profile.has_value());
    KB_EXPECT_FALSE(round.host_profile->allocation_capability.has_value());
    KB_EXPECT_TRUE(round.host_profile->chromium_nx.has_value());
    KB_EXPECT_EQ(round.host_profile->chromium_nx->overall_compatibility, std::string("not_claimed"));
    KB_EXPECT_EQ(round.host_profile->chromium_nx->prerequisites.front().id,
                 std::string(kChromiumNxPrerequisiteIds[0]));
    KB_EXPECT_TRUE(validate_report_semantics(round, err));

    round.host_profile->chromium_nx.reset();
    const std::string omitted = serialize_report_json_v1(round);
    KB_EXPECT_TRUE(omitted.find("\"chromium_nx\"") == std::string::npos);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
