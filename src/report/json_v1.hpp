#pragma once

#include "bench/types.hpp"

#include <string>
#include <string_view>

namespace kaibench::report {

struct ReportValidationOptions {
    bool require_real_run_provenance{false};
    bool require_profile_sample_floors{true};
    bool require_nonempty_results{true};
    bool allow_abbreviated_fixture_samples{false};
};

/// Serializes a BenchmarkReport to canonical JSON Schema v1.0.
/// Non-finite doubles (NaN/Inf) are always emitted as null; missing/unavailable probes emit null + status.
[[nodiscard]] std::string serialize_report_json_v1(const bench::BenchmarkReport& report);

/// Parses and structurally validates a JSON Schema v1.0 report back into BenchmarkReport.
[[nodiscard]] bool deserialize_report_json_v1(std::string_view json_text,
                                              bench::BenchmarkReport& out,
                                              std::string& error_out);

/// Validates semantic invariants on a BenchmarkReport (required fields, status-dependent fields,
/// probes/errors, units/timing methods, raw sample counts, comparability invariants, unknown
/// semantics, and synthetic vs real provenance).
[[nodiscard]] bool validate_report_semantics(const bench::BenchmarkReport& report,
                                             std::string& error_out,
                                             const ReportValidationOptions& options = {});

}  // namespace kaibench::report
