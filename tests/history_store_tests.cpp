#include "test_runner.hpp"
#include "report/json_v1.hpp"
#include "report/report_store.hpp"

#include <filesystem>
#include <fstream>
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
    KB_EXPECT_FALSE(write_report_atomic(dir.string(), first).ok);
    BenchmarkReport saved{};
    std::string error;
    KB_EXPECT_TRUE(read_report_file(original.final_path, saved, error));
    KB_EXPECT_EQ(saved.status, RunStatus::Completed);
    std::filesystem::remove_all(dir);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
