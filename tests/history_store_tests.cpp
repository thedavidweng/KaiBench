#include "test_runner.hpp"
#include "report/json_v1.hpp"
#include "report/report_store.hpp"

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

using namespace kaibench::bench;
using namespace kaibench::platform;
using namespace kaibench::report;

BenchmarkReport make_history_report(const std::string& run_id,
                                    const std::string& created_utc,
                                    std::uint64_t epoch_s,
                                    RunProfile profile,
                                    RunStatus status,
                                    LaunchContextKind ctx,
                                    OperationMode op_mode) {
    BenchmarkReport rep{};
    rep.schema_version = "1.0";
    rep.run_id = run_id;
    rep.suite = "full";
    rep.profile = profile;
    rep.status = status;
    rep.created_at_utc = created_utc;
    rep.created_at_epoch_s = epoch_s;
    rep.environment.operation_mode = op_mode;
    rep.environment.performance_mode = PerformanceMode::Normal;
    rep.probes.operation_mode = ProbeValue<OperationMode>::ok(op_mode, "applet");
    rep.probes.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apm");
    rep.probes.launch_context.kind = ctx;
    return rep;
}

KB_TEST(report_store_lists_saved_reports_sorted_and_ignores_non_kaibench_files) {
    const auto temp_dir = std::filesystem::temp_directory_path() / "kaibench_history_store_test";
    std::filesystem::remove_all(temp_dir);
    std::filesystem::create_directories(temp_dir);

    const auto r_old = make_history_report("kb-20261127-100000-0001",
                                           "2026-11-27T10:00:00Z",
                                           1795773600ULL,
                                           RunProfile::Quick,
                                           RunStatus::Partial,
                                           LaunchContextKind::Ns1Compat,
                                           OperationMode::Handheld);
    const auto r_new = make_history_report("kb-20261127-120000-0002",
                                           "2026-11-27T12:00:00Z",
                                           1795780800ULL,
                                           RunProfile::Standard,
                                           RunStatus::Completed,
                                           LaunchContextKind::Ns2Native,
                                           OperationMode::Docked);
    const auto r_mid = make_history_report("kb-20261127-110000-0003",
                                           "2026-11-27T11:00:00Z",
                                           1795777200ULL,
                                           RunProfile::Standard,
                                           RunStatus::Cancelled,
                                           LaunchContextKind::Unknown,
                                           OperationMode::Handheld);

    KB_EXPECT_TRUE(write_report_atomic(temp_dir.string(), r_old).ok);
    KB_EXPECT_TRUE(write_report_atomic(temp_dir.string(), r_new).ok);
    KB_EXPECT_TRUE(write_report_atomic(temp_dir.string(), r_mid).ok);

    // Non-KaiBench JSON, temp file, and unrelated text file must be ignored safely
    {
        std::ofstream ofs(temp_dir / "other_app_config.json");
        ofs << "{\"app\":\"other\",\"version\":2}\n";
    }
    {
        std::ofstream ofs(temp_dir / "stale.json.tmp");
        ofs << "partial";
    }
    {
        std::ofstream ofs(temp_dir / "notes.txt");
        ofs << "user note\n";
    }
    std::filesystem::create_directories(temp_dir / "subdir");

    const HistoryLoadResult loaded = list_saved_reports(temp_dir.string());
    KB_EXPECT_EQ(loaded.entries.size(), 3U);
    KB_EXPECT_EQ(loaded.entries[0].report.run_id, "kb-20261127-120000-0002");
    KB_EXPECT_EQ(loaded.entries[1].report.run_id, "kb-20261127-110000-0003");
    KB_EXPECT_EQ(loaded.entries[2].report.run_id, "kb-20261127-100000-0001");
    KB_EXPECT_EQ(loaded.entries[0].report.created_at_utc, "2026-11-27T12:00:00Z");
    KB_EXPECT_EQ(loaded.skipped_files.size(), 1U);  // other_app_config.json

    // Scoped clear removes ONLY app-owned KaiBench JSON v1 reports
    const ClearHistoryResult cleared = clear_app_owned_reports(temp_dir.string());
    KB_EXPECT_TRUE(cleared.ok);
    KB_EXPECT_EQ(cleared.removed_count, 3U);
    KB_EXPECT_TRUE(cleared.preserved_count >= 2U);

    KB_EXPECT_FALSE(std::filesystem::exists(temp_dir / "kb-20261127-120000-0002.json"));
    KB_EXPECT_FALSE(std::filesystem::exists(temp_dir / "kb-20261127-110000-0003.json"));
    KB_EXPECT_FALSE(std::filesystem::exists(temp_dir / "kb-20261127-100000-0001.json"));
    KB_EXPECT_TRUE(std::filesystem::exists(temp_dir / "other_app_config.json"));
    KB_EXPECT_TRUE(std::filesystem::exists(temp_dir / "notes.txt"));
    KB_EXPECT_TRUE(std::filesystem::exists(temp_dir / "subdir"));

    const HistoryLoadResult after_clear = list_saved_reports(temp_dir.string());
    KB_EXPECT_EQ(after_clear.entries.size(), 0U);

    std::filesystem::remove_all(temp_dir);
}

KB_TEST(report_store_handles_missing_directory_cleanly) {
    const auto missing = std::filesystem::temp_directory_path() / "kaibench_nonexistent_dir_12345";
    std::filesystem::remove_all(missing);

    const HistoryLoadResult loaded = list_saved_reports(missing.string());
    KB_EXPECT_EQ(loaded.entries.size(), 0U);
    KB_EXPECT_EQ(loaded.skipped_files.size(), 0U);

    const ClearHistoryResult cleared = clear_app_owned_reports(missing.string());
    KB_EXPECT_TRUE(cleared.ok);
    KB_EXPECT_EQ(cleared.removed_count, 0U);
}

KB_TEST(report_store_preserves_existing_entries_and_encodes_distinct_ids) {
    const auto dir = std::filesystem::temp_directory_path() / "kaibench-report-commit-test";
    std::filesystem::remove_all(dir);
    BenchmarkReport first{};
    first.run_id = "fixture-a.b";
    first.status = RunStatus::Completed;
    const auto original = write_report_atomic(dir.string(), first);
    KB_EXPECT_TRUE(original.ok);

    BenchmarkReport other = first;
    other.run_id = "fixture-a_b";
    const auto second = write_report_atomic(dir.string(), other);
    KB_EXPECT_TRUE(second.ok);
    KB_EXPECT_TRUE(second.final_path != original.final_path);

    first.status = RunStatus::Cancelled;
    const auto dup_wr = write_report_atomic(dir.string(), first);
    KB_EXPECT_FALSE(dup_wr.ok);
    KB_EXPECT_EQ(dup_wr.error.domain, "storage");
    KB_EXPECT_FALSE(dup_wr.error.code.empty());
    KB_EXPECT_FALSE(dup_wr.error.reason.empty());
    KB_EXPECT_FALSE(std::filesystem::exists(original.final_path + ".tmp"));

    BenchmarkReport saved{};
    std::string error;
    KB_EXPECT_TRUE(read_report_file(original.final_path, saved, error));
    KB_EXPECT_EQ(saved.status, RunStatus::Completed);
    std::filesystem::remove_all(dir);
}

KB_TEST(report_store_handles_truncated_malformed_and_duplicate_run_ids_on_disk) {
    const auto dir = std::filesystem::temp_directory_path() / "kaibench_dup_trunc_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    const auto r1 = make_history_report("kb-20261127-100000-0001",
                                        "2026-11-27T10:00:00Z",
                                        1795773600ULL,
                                        RunProfile::Quick,
                                        RunStatus::Completed,
                                        LaunchContextKind::Ns2Native,
                                        OperationMode::Handheld);
    const auto wr1 = write_report_atomic(dir.string(), r1);
    KB_EXPECT_TRUE(wr1.ok);

    // Copy the same run_id into another filename -> list_saved_reports must deduplicate deterministically
    {
        std::ifstream ifs(wr1.final_path, std::ios::binary);
        std::ofstream ofs(dir / "aa-duplicate-copy.json", std::ios::binary);
        ofs << ifs.rdbuf();
    }
    // Write a truncated report and a malformed JSON file
    {
        std::ofstream ofs(dir / "truncated.json", std::ios::binary);
        ofs << "{\"schema_version\":\"1.0\",\"run_id\":\"kb-trunc";
    }
    {
        std::ofstream ofs(dir / "malformed.json", std::ios::binary);
        ofs << "{bad json";
    }

    const HistoryLoadResult loaded = list_saved_reports(dir.string());
    KB_EXPECT_EQ(loaded.entries.size(), 1U);
    KB_EXPECT_EQ(loaded.entries[0].file_name, "kb-20261127-100000-0001.json");
    KB_EXPECT_EQ(loaded.skipped_files.size(), 3U);  // aa-duplicate-copy.json, malformed.json, truncated.json
    KB_EXPECT_FALSE(loaded.errors.empty());
    KB_EXPECT_EQ(loaded.errors[0].code, "DUPLICATE_RUN_ID");

    // Pre-existing .tmp file blocks O_EXCL temp creation without touching existing reports
    {
        std::ofstream ofs(dir / "kb-20261127-120000-0002.json.tmp", std::ios::binary);
        ofs << "leftover";
    }
    const auto r2 = make_history_report("kb-20261127-120000-0002",
                                        "2026-11-27T12:00:00Z",
                                        1795780800ULL,
                                        RunProfile::Quick,
                                        RunStatus::Completed,
                                        LaunchContextKind::Ns2Native,
                                        OperationMode::Handheld);
    const auto excl_fail = write_report_atomic(dir.string(), r2);
    KB_EXPECT_FALSE(excl_fail.ok);
    KB_EXPECT_EQ(excl_fail.error.domain, "storage");
    KB_EXPECT_FALSE(std::filesystem::exists(dir / "kb-20261127-120000-0002.json"));
    KB_EXPECT_TRUE(std::filesystem::exists(dir / "kb-20261127-120000-0002.json.tmp"));

    std::filesystem::remove_all(dir);
}

namespace {

struct FaultInjectState {
    int open_count{0};
    int write_calls{0};
    int fail_write_after_calls{-1};
    int fail_write_errno{EIO};
    bool inject_eintr_once{false};
    int fsync_errno{0};
    int close_calls{0};
    int rename_errno{0};
    int remove_calls{0};
    bool closed{false};
    std::string written_bytes{};
    std::string removed_path{};
};

FaultInjectState* g_fault_state = nullptr;

int fault_open_excl(const char*) {
    ++g_fault_state->open_count;
    return 42;
}

long fault_write_fd(int, const void* buf, std::size_t count) {
    ++g_fault_state->write_calls;
    if (g_fault_state->inject_eintr_once) {
        g_fault_state->inject_eintr_once = false;
        errno = EINTR;
        return -1;
    }
    if (g_fault_state->fail_write_after_calls >= 0 &&
        g_fault_state->write_calls > g_fault_state->fail_write_after_calls) {
        errno = g_fault_state->fail_write_errno;
        return -1;
    }
    const std::size_t chunk = (count > 128U) ? 128U : count;
    g_fault_state->written_bytes.append(static_cast<const char*>(buf), chunk);
    return static_cast<long>(chunk);
}

int fault_fsync_fd(int) {
    if (g_fault_state->fsync_errno != 0) {
        errno = g_fault_state->fsync_errno;
        return -1;
    }
    return 0;
}

int fault_close_fd(int) {
    ++g_fault_state->close_calls;
    g_fault_state->closed = true;
    return 0;
}

int fault_rename_excl(const char*, const char*) {
    if (g_fault_state->rename_errno != 0) {
        errno = g_fault_state->rename_errno;
        return -1;
    }
    return 0;
}

int fault_remove_path(const char* path) {
    ++g_fault_state->remove_calls;
    g_fault_state->removed_path = path ? path : "";
    return 0;
}

}  // namespace

KB_TEST(report_store_propagates_interrupted_write_fsync_rename_and_path_errors) {
    const auto dir = std::filesystem::temp_directory_path() / "kaibench_fault_inject_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    const auto existing = make_history_report("kb-existing-0001",
                                              "2026-11-27T10:00:00Z",
                                              1795773600ULL,
                                              RunProfile::Quick,
                                              RunStatus::Completed,
                                              LaunchContextKind::Ns2Native,
                                              OperationMode::Handheld);
    KB_EXPECT_TRUE(write_report_atomic(dir.string(), existing).ok);

    const auto candidate = make_history_report("kb-candidate-0002",
                                               "2026-11-27T11:00:00Z",
                                               1795777200ULL,
                                               RunProfile::Quick,
                                               RunStatus::Completed,
                                               LaunchContextKind::Ns2Native,
                                               OperationMode::Handheld);

    const kaibench::report::detail::AtomicWriteOps ops{
        &fault_open_excl,
        &fault_write_fd,
        &fault_fsync_fd,
        &fault_close_fd,
        &fault_rename_excl,
        &fault_remove_path,
    };

    // 1. Interrupted partial write (fails with EIO after 1 chunk) -> closes fd, removes tmp, returns explicit error
    {
        FaultInjectState st{};
        st.fail_write_after_calls = 1;
        st.fail_write_errno = EIO;
        g_fault_state = &st;

        const auto res = kaibench::report::detail::write_report_atomic_with_ops(dir.string(), candidate, ops);
        KB_EXPECT_FALSE(res.ok);
        KB_EXPECT_EQ(res.error.domain, "storage");
        KB_EXPECT_EQ(res.error.code, std::to_string(EIO));
        KB_EXPECT_TRUE(res.error.reason.find("write") != std::string::npos);
        KB_EXPECT_TRUE(st.closed);
        KB_EXPECT_EQ(st.remove_calls, 1);
    }

    // 2. fsync failure (ENOSPC) -> closes fd, removes tmp, returns explicit error
    {
        FaultInjectState st{};
        st.fsync_errno = ENOSPC;
        g_fault_state = &st;

        const auto res = kaibench::report::detail::write_report_atomic_with_ops(dir.string(), candidate, ops);
        KB_EXPECT_FALSE(res.ok);
        KB_EXPECT_EQ(res.error.code, std::to_string(ENOSPC));
        KB_EXPECT_TRUE(res.error.reason.find("fsync") != std::string::npos);
        KB_EXPECT_TRUE(st.closed);
        KB_EXPECT_EQ(st.remove_calls, 1);
    }

    // 3. rename failure (EACCES) -> removes tmp, returns explicit error
    {
        FaultInjectState st{};
        st.rename_errno = EACCES;
        g_fault_state = &st;

        const auto res = kaibench::report::detail::write_report_atomic_with_ops(dir.string(), candidate, ops);
        KB_EXPECT_FALSE(res.ok);
        KB_EXPECT_EQ(res.error.code, std::to_string(EACCES));
        KB_EXPECT_TRUE(res.error.reason.find("rename") != std::string::npos);
        KB_EXPECT_EQ(st.remove_calls, 1);
    }

    // 4. EINTR during write retries cleanly and succeeds
    {
        FaultInjectState st{};
        st.inject_eintr_once = true;
        g_fault_state = &st;

        const auto res = kaibench::report::detail::write_report_atomic_with_ops(dir.string(), candidate, ops);
        KB_EXPECT_TRUE(res.ok);
        KB_EXPECT_EQ(st.remove_calls, 0);
        KB_EXPECT_TRUE(st.closed);
        KB_EXPECT_EQ(st.written_bytes, serialize_report_json_v1(candidate));
    }

    // 5. Overlong run_id and non-directory path fail cleanly
    {
        auto long_rep = candidate;
        long_rep.run_id = std::string(260, 'a');
        const auto res = write_report_atomic(dir.string(), long_rep);
        KB_EXPECT_FALSE(res.ok);
        KB_EXPECT_EQ(res.error.code, "RUN_ID_TOO_LONG");

        const auto bad_dir_res = write_report_atomic((dir / "kb-existing-0001.json").string(), candidate);
        KB_EXPECT_FALSE(bad_dir_res.ok);
        KB_EXPECT_EQ(bad_dir_res.error.domain, "storage");
    }

    // Verify existing report is completely intact
    const auto loaded = list_saved_reports(dir.string());
    KB_EXPECT_EQ(loaded.entries.size(), 1U);
    KB_EXPECT_EQ(loaded.entries[0].report.run_id, "kb-existing-0001");
    std::filesystem::remove_all(dir);
}

KB_TEST(diagnostic_file_overwrite_replaces_existing_file_with_zero_leftover_tmp) {
    const auto dir = std::filesystem::temp_directory_path() / "kaibench-lifecycle-overwrite-test";
    std::filesystem::remove_all(dir);

    const std::string log_path = (dir / "lifecycle.log").string();
    std::string accumulated;
    const char* stages[] = {"startup", "language_detect", "fonts_loaded", "capability_probe", "ui_ready"};
    for (int i = 0; i < 5; ++i) {
        accumulated += std::string(stages[i]) + ": " + std::to_string(i) + "\n";
        KB_EXPECT_TRUE(write_diagnostic_file_overwrite(log_path, accumulated));
        KB_EXPECT_FALSE(std::filesystem::exists(log_path + ".tmp"));
    }

    {
        std::ifstream ifs(log_path, std::ios::binary);
        KB_EXPECT_TRUE(ifs.is_open());
        std::ostringstream oss;
        oss << ifs.rdbuf();
        KB_EXPECT_EQ(oss.str(), accumulated);
    }

    // Failure case: destination path is an existing non-empty directory so remove/rename fails;
    // must return false and clean up .tmp.
    const auto blocked_dir = dir / "blocked_dir";
    std::filesystem::create_directories(blocked_dir / "nested");
    KB_EXPECT_FALSE(write_diagnostic_file_overwrite(blocked_dir.string(), "should fail\n"));
    KB_EXPECT_FALSE(std::filesystem::exists(blocked_dir.string() + ".tmp"));

    for (const auto& ent : std::filesystem::directory_iterator(dir)) {
        KB_EXPECT_TRUE(ent.path().extension() != ".tmp");
    }

    std::filesystem::remove_all(dir);
}

KB_TEST(report_store_path_confinement_enforces_authoritative_data_root) {
    KB_EXPECT_EQ(kNs2DataRoot, std::string_view("sdmc:/config/kaibench"));
    KB_EXPECT_EQ(kNs2LegacyDataRoot, std::string_view("sdmc:/config/KaiBench"));

    KB_EXPECT_TRUE(is_path_within_directory("sdmc:/config/kaibench/tmp", kNs2DataRoot));
    KB_EXPECT_TRUE(is_path_within_directory("sdmc:/config/kaibench/tmp/run-1", kNs2DataRoot));
    KB_EXPECT_TRUE(is_path_within_directory("sdmc:/config/kaibench/tmp/run-1/", "sdmc:/config/kaibench/"));

    KB_EXPECT_FALSE(is_path_within_directory("", kNs2DataRoot));
    KB_EXPECT_FALSE(is_path_within_directory("sdmc:/config/kaibench", kNs2DataRoot));
    KB_EXPECT_FALSE(is_path_within_directory("sdmc:/config/kaibench/", kNs2DataRoot));
    KB_EXPECT_FALSE(is_path_within_directory("sdmc:/config/kaibench/.", kNs2DataRoot));
    KB_EXPECT_FALSE(is_path_within_directory("sdmc:/config/kaibench_other/tmp", kNs2DataRoot));
    KB_EXPECT_FALSE(is_path_within_directory("sdmc:/config/KaiBench/tmp", kNs2DataRoot));
    KB_EXPECT_FALSE(is_path_within_directory("sdmc:/config/kaibench/tmp/../..", kNs2DataRoot));
    KB_EXPECT_FALSE(is_path_within_directory("sdmc:/config/kaibench/tmp/../../switch", kNs2DataRoot));
    KB_EXPECT_FALSE(is_path_within_directory("sdmc:/config/kaibench\\tmp", kNs2DataRoot));
}

KB_TEST(report_store_reads_legacy_directory_conservatively_without_duplicates_or_migration) {
    const auto base = std::filesystem::temp_directory_path() / "kaibench_legacy_layout_test";
    std::filesystem::remove_all(base);

    // 1. Equivalent directory (same path, and case-alias on case-insensitive FS): zero duplicates, zero migration.
    const auto primary = base / "kaibench";
    std::filesystem::create_directories(primary);
    const auto r_primary = make_history_report("kb-20261129-100000-0001",
                                               "2026-11-29T10:00:00Z",
                                               1795946400ULL,
                                               RunProfile::Standard,
                                               RunStatus::Completed,
                                               LaunchContextKind::Ns2Native,
                                               OperationMode::Docked);
    KB_EXPECT_TRUE(write_report_atomic(primary.string(), r_primary).ok);

    const auto same_dir_loaded = list_saved_reports(primary.string(), primary.string());
    KB_EXPECT_EQ(same_dir_loaded.entries.size(), 1U);
    KB_EXPECT_EQ(same_dir_loaded.errors.size(), 0U);

    // On case-insensitive filesystems (like FAT32/exFAT/APFS), uppercase spelling resolves to the same directory.
    const auto uppercase_alias = base / "KaiBench";
    std::error_code eq_ec;
    if (std::filesystem::exists(uppercase_alias, eq_ec) &&
        std::filesystem::equivalent(primary, uppercase_alias, eq_ec) && !eq_ec) {
        const auto alias_loaded = list_saved_reports(primary.string(), uppercase_alias.string());
        KB_EXPECT_EQ(alias_loaded.entries.size(), 1U);
        KB_EXPECT_EQ(alias_loaded.errors.size(), 0U);
        KB_EXPECT_EQ(alias_loaded.skipped_files.size(), 0U);
    }

    // 2. Genuinely distinct legacy directory (models case-sensitive host or separate legacy folder):
    //    readable when primary is absent, merged read-only when both exist, primary wins on same run_id,
    //    and neither write nor clear mutates legacy files.
    const auto distinct_primary = base / "primary_root";
    const auto distinct_legacy = base / "legacy_root";
    std::filesystem::create_directories(distinct_legacy);

    const auto r_legacy_only = make_history_report("kb-20261128-090000-0001",
                                                   "2026-11-28T09:00:00Z",
                                                   1795856400ULL,
                                                   RunProfile::Standard,
                                                   RunStatus::Completed,
                                                   LaunchContextKind::Ns2Native,
                                                   OperationMode::Docked);
    const auto r_shared_legacy = make_history_report("kb-20261129-110000-0002",
                                                     "2026-11-29T11:00:00Z",
                                                     1795950000ULL,
                                                     RunProfile::Quick,
                                                     RunStatus::Partial,
                                                     LaunchContextKind::Ns2Native,
                                                     OperationMode::Handheld);
    const auto wr_leg1 = write_report_atomic(distinct_legacy.string(), r_legacy_only);
    const auto wr_leg2 = write_report_atomic(distinct_legacy.string(), r_shared_legacy);
    KB_EXPECT_TRUE(wr_leg1.ok);
    KB_EXPECT_TRUE(wr_leg2.ok);

    // Primary does not exist yet -> legacy reports are still readable.
    const auto legacy_only_loaded =
        list_saved_reports(distinct_primary.string(), distinct_legacy.string());
    KB_EXPECT_EQ(legacy_only_loaded.entries.size(), 2U);
    KB_EXPECT_EQ(legacy_only_loaded.entries[0].report.run_id, "kb-20261129-110000-0002");
    KB_EXPECT_EQ(legacy_only_loaded.entries[1].report.run_id, "kb-20261128-090000-0001");
    KB_EXPECT_FALSE(std::filesystem::exists(distinct_primary));

    // Write a primary report with the same run_id (different status) + a brand new primary report.
    auto r_shared_primary = r_shared_legacy;
    r_shared_primary.status = RunStatus::Completed;
    const auto r_primary_new = make_history_report("kb-20261129-120000-0003",
                                                   "2026-11-29T12:00:00Z",
                                                   1795953600ULL,
                                                   RunProfile::Standard,
                                                   RunStatus::Completed,
                                                   LaunchContextKind::Ns2Native,
                                                   OperationMode::Docked);
    KB_EXPECT_TRUE(write_report_atomic(distinct_primary.string(), r_shared_primary).ok);
    KB_EXPECT_TRUE(write_report_atomic(distinct_primary.string(), r_primary_new).ok);

    const auto merged = list_saved_reports(distinct_primary.string(), distinct_legacy.string());
    KB_EXPECT_EQ(merged.entries.size(), 3U);
    KB_EXPECT_EQ(merged.entries[0].report.run_id, "kb-20261129-120000-0003");
    KB_EXPECT_EQ(merged.entries[1].report.run_id, "kb-20261129-110000-0002");
    KB_EXPECT_EQ(merged.entries[1].report.status, RunStatus::Completed);  // primary preserved
    KB_EXPECT_EQ(merged.entries[2].report.run_id, "kb-20261128-090000-0001");
    KB_EXPECT_EQ(merged.errors.size(), 0U);

    // Clearing primary removes only primary reports; legacy files remain untouched on disk.
    const auto cleared = clear_app_owned_reports(distinct_primary.string());
    KB_EXPECT_TRUE(cleared.ok);
    KB_EXPECT_EQ(cleared.removed_count, 2U);
    KB_EXPECT_TRUE(std::filesystem::exists(wr_leg1.final_path));
    KB_EXPECT_TRUE(std::filesystem::exists(wr_leg2.final_path));

    // Legacy file content was never overwritten.
    BenchmarkReport legacy_reloaded{};
    std::string err;
    KB_EXPECT_TRUE(read_report_file(wr_leg2.final_path, legacy_reloaded, err));
    KB_EXPECT_EQ(legacy_reloaded.status, RunStatus::Partial);

    std::filesystem::remove_all(base);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
