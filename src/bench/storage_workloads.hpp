#pragma once

#include "bench/cpu_workloads.hpp"
#include "bench/types.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kaibench::bench {

inline constexpr std::uint64_t kStorageSafetyReserveBytes = 512ULL * 1024ULL * 1024ULL;

struct StorageVolumeInfo {
    bool ok{false};
    std::uint64_t total_bytes{0};
    std::uint64_t free_bytes{0};
    std::uint32_t raw_errno{0};
    std::string error_reason{};
};

/// RAII cleanup guard ensuring all temporary benchmark files under temp_dir are unlinked
/// on completion, error, exception, or cooperative cancellation.
class StorageTempGuard {
public:
    explicit StorageTempGuard(std::string temp_dir);
    ~StorageTempGuard();

    StorageTempGuard(const StorageTempGuard&) = delete;
    StorageTempGuard& operator=(const StorageTempGuard&) = delete;

    void track_file(std::string file_path);
    void track_small_files(std::uint32_t count);
    void set_run_id(std::string run_id);
    /// Writes `.kaibench-owned` listing only the names this run tracks.
    [[nodiscard]] bool write_marker(std::string& error_out);
    /// Unlinks tracked names, known small-file names, and the ownership marker, then removes
    /// the directory. Does not delete any other file. Returns CLEANUP_FAILED when a tracked
    /// unlink or the final directory removal fails.
    [[nodiscard]] std::optional<StructuredError> cleanup_now();

    [[nodiscard]] const std::string& temp_dir() const noexcept { return temp_dir_; }

private:
    std::string temp_dir_{};
    std::string run_id_{};
    std::vector<std::string> tracked_files_{};
    std::uint32_t small_file_count_{0U};
};

inline constexpr std::string_view kStorageOwnershipMagic = "kaibench-storage-v1";
inline constexpr const char* kStorageOwnershipMarkerName = ".kaibench-owned";

struct StorageCleanupReport {
    std::uint32_t removed_run_dirs{0};
    std::vector<StructuredError> errors{};
};

struct StorageSuiteOptions {
    std::string temp_dir{};
    /// Validated owner id recorded in the run marker. Empty skips a validated run id.
    std::string run_id{};
    /// Optional replacement for measured `fsync` calls. Empty uses `::fsync`.
    std::function<int(int fd)> fsync_fn{};
    std::function<std::uint64_t()> now_ns{};
    std::optional<std::uint64_t> seq_dataset_bytes_override{};
    std::optional<std::uint64_t> sweep_dataset_bytes_override{};
    std::optional<std::uint32_t> rand_read_ops_override{};
    std::optional<std::uint32_t> rand_write_ops_override{};
    std::optional<std::uint32_t> small_file_count_override{};
    bool inject_readback_corruption{false};
};

/// Keeps letters, digits, `_`, and `-`, at most 80 characters. Empty input becomes `kb-run`.
[[nodiscard]] std::string sanitize_storage_run_id(std::string_view raw);

/// Removes only child directories named `run-<id>` whose ownership marker matches `id`.
/// Listed safe relative names and the marker are unlinked. Other files, including loose
/// `.tmp` and `.bin` files, are left in place. A directory that still contains strangers
/// is reported as `CLEANUP_FAILED` and is not force-deleted.
[[nodiscard]] StorageCleanupReport cleanup_stale_storage_runs(const std::string& tmp_root);

/// Resolves `<report_dir>/tmp` ("sdmc:/config/kaibench/tmp" on NS2).
[[nodiscard]] std::string default_storage_temp_directory(const std::string& report_dir = {});

/// Returns true iff `dir` is strictly inside `allowed_root` without path-traversal escapes.
[[nodiscard]] bool is_allowed_storage_temp_dir_for_root(std::string_view dir,
                                                        std::string_view allowed_root) noexcept;

/// Canonical io_path identifier for storage comparability ("hos_fs_cached_possible" on NS2).
[[nodiscard]] const char* default_storage_io_path() noexcept;

/// Queries volume total/free capacity via statvfs without modifying any files.
[[nodiscard]] StorageVolumeInfo query_storage_volume_space(const std::string& path);

/// Deterministic incompressible byte generator matching sdbench-nx2: (i * 2654435761u) >> 24.
[[nodiscard]] constexpr std::uint8_t storage_pattern_byte(std::size_t index) noexcept {
    return static_cast<std::uint8_t>((static_cast<std::uint32_t>(index) * 2654435761U) >> 24U);
}

/// Estimates cumulative bytes written across warmups + samples for on-screen confirmation.
[[nodiscard]] std::uint64_t estimate_storage_write_bytes(const std::string& suite_id,
                                                         RunProfile profile) noexcept;

/// Builds the opt-in non-destructive SD Storage suite (Seq R/W, Random 4K R/W, Small Files).
[[nodiscard]] std::vector<CpuWorkloadOps> build_p1_storage_suite(
    RunProfile profile,
    const StorageSuiteOptions& options = {});

/// Builds the opt-in SD Write Sweep diagnostic suite (64K..16M fsync, 4M no-fsync, 4M pre-sized).
[[nodiscard]] std::vector<CpuWorkloadOps> build_p1_storage_write_sweep_suite(
    RunProfile profile,
    const StorageSuiteOptions& options = {});

}  // namespace kaibench::bench
