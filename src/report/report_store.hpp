#pragma once

#include "bench/types.hpp"

#include <string>

namespace kaibench::report {

/// Default directory for persistent reports ("sdmc:/config/KaiBench" on NS2, "./kaibench-reports" on host).
[[nodiscard]] std::string default_report_directory();

struct WriteReportResult {
    bool ok{false};
    std::string final_path{};
    bench::StructuredError error{};
};

/// Atomically writes report JSON v1 via `<dir>/<run_id>.json.tmp` then rename to `<dir>/<run_id>.json`.
[[nodiscard]] WriteReportResult write_report_atomic(const std::string& directory,
                                                    const bench::BenchmarkReport& report);

/// Reads and deserializes a JSON v1 report from disk.
[[nodiscard]] bool read_report_file(const std::string& path,
                                    bench::BenchmarkReport& out,
                                    std::string& error_out);

}  // namespace kaibench::report
