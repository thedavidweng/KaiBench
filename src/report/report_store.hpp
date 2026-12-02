#pragma once

#include "bench/types.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kaibench::report {

/// Authoritative Switch 2 runtime data root and legacy uppercase spelling.
inline constexpr std::string_view kNs2DataRoot = "sdmc:/config/kaibench";
inline constexpr std::string_view kNs2LegacyDataRoot = "sdmc:/config/KaiBench";

/// Default directory for persistent reports ("sdmc:/config/kaibench" on NS2, "./kaibench-reports" on host).
[[nodiscard]] std::string default_report_directory();

/// Legacy uppercase data root ("sdmc:/config/KaiBench" on NS2, empty on host) used read-only when distinct.
[[nodiscard]] std::string default_legacy_report_directory();

/// Returns true iff `path` is strictly inside `root` with no `..` traversal, NUL, or backslash escapes.
[[nodiscard]] bool is_path_within_directory(std::string_view path, std::string_view root) noexcept;

struct WriteReportResult {
    bool ok{false};
    std::string final_path{};
    bench::StructuredError error{};
};

struct SavedReportEntry {
    std::string file_path{};
    std::string file_name{};
    std::uint64_t sort_epoch_s{0};
    std::string display_datetime{};
    bench::BenchmarkReport report{};
};

struct HistoryLoadResult {
    std::vector<SavedReportEntry> entries{};
    std::vector<std::string> skipped_files{};
    std::vector<bench::StructuredError> errors{};
};

struct ClearHistoryResult {
    bool ok{false};
    std::size_t removed_count{0};
    std::size_t preserved_count{0};
    std::vector<bench::StructuredError> errors{};
};

/// Atomically writes report JSON v1 via `<dir>/<run_id>.json.tmp` then rename to `<dir>/<run_id>.json`.
[[nodiscard]] WriteReportResult write_report_atomic(const std::string& directory,
                                                    const bench::BenchmarkReport& report);

/// Writes `<path>.tmp`, flushes and closes it, removes any existing `<path>`, renames `.tmp -> path`,
/// and cleans up `.tmp` on failure (Switch `rename` rejects existing destinations).
[[nodiscard]] bool write_diagnostic_file_overwrite(const std::string& path,
                                                   std::string_view content);

/// Reads and deserializes a JSON v1 report from disk.
[[nodiscard]] bool read_report_file(const std::string& path,
                                    bench::BenchmarkReport& out,
                                    std::string& error_out);

/// Lists valid KaiBench JSON v1 reports in `directory` sorted deterministically (newest first).
/// When `legacy_directory` is non-empty and refers to a genuinely distinct directory (not equivalent
/// on a case-insensitive filesystem), legacy reports are merged read-only without moving, duplicating,
/// or overwriting entries from `directory`.
/// Non-KaiBench JSON files, `.tmp` leftovers, and subdirectories are safely ignored.
[[nodiscard]] HistoryLoadResult list_saved_reports(const std::string& directory,
                                                   const std::string& legacy_directory = {});

/// Explicitly deletes ONLY app-owned KaiBench JSON v1 report files in `directory`.
/// Preserves non-KaiBench JSON files, unrelated user files, and subdirectories.
[[nodiscard]] ClearHistoryResult clear_app_owned_reports(const std::string& directory);

namespace detail {

struct AtomicWriteOps {
    int (*open_excl)(const char* path){nullptr};
    long (*write_fd)(int fd, const void* buf, std::size_t count){nullptr};
    int (*fsync_fd)(int fd){nullptr};
    int (*close_fd)(int fd){nullptr};
    int (*rename_excl)(const char* from, const char* to){nullptr};
    int (*remove_path)(const char* path){nullptr};
};

[[nodiscard]] WriteReportResult write_report_atomic_with_ops(const std::string& directory,
                                                             const bench::BenchmarkReport& report,
                                                             const AtomicWriteOps& ops);

}  // namespace detail

}  // namespace kaibench::report
