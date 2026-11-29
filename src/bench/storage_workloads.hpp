#pragma once

#include "bench/cpu_workloads.hpp"
#include "bench/types.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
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
    void cleanup_now() noexcept;

    [[nodiscard]] const std::string& temp_dir() const noexcept { return temp_dir_; }

private:
    std::string temp_dir_{};
    std::vector<std::string> tracked_files_{};
    std::uint32_t small_file_count_{0U};
};

struct StorageSuiteOptions {
    std::string temp_dir{};
    std::function<std::uint64_t()> now_ns{};
    std::optional<std::uint64_t> seq_dataset_bytes_override{};
    std::optional<std::uint64_t> sweep_dataset_bytes_override{};
    std::optional<std::uint32_t> rand_read_ops_override{};
    std::optional<std::uint32_t> rand_write_ops_override{};
    std::optional<std::uint32_t> small_file_count_override{};
    bool inject_readback_corruption{false};
};

/// Resolves `<report_dir>/tmp` ("sdmc:/config/KaiBench/tmp" on NS2).
[[nodiscard]] std::string default_storage_temp_directory(const std::string& report_dir = {});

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
