#pragma once

#include "bench/types.hpp"

#include <string>
#include <string_view>

namespace kaibench::report {

/// Serializes a BenchmarkReport to canonical JSON Schema v1.0.
/// Non-finite doubles (NaN/Inf) are always emitted as null; missing/unavailable probes emit null + status.
[[nodiscard]] std::string serialize_report_json_v1(const bench::BenchmarkReport& report);

/// Parses and validates a JSON Schema v1.0 report back into BenchmarkReport.
[[nodiscard]] bool deserialize_report_json_v1(std::string_view json_text,
                                              bench::BenchmarkReport& out,
                                              std::string& error_out);

}  // namespace kaibench::report
