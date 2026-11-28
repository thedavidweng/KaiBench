#pragma once

#include "bench/types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace kaibench::bench {

/// Computes canonical throughput value from work_count, elapsed duration_ns, and unit
/// ("GFLOP/s", "GOPS", "MTris/s", "MPix/s", "MTex/s", "KDraws/s", "FPS", "MiB/s", "ns").
/// Returns std::nullopt if duration_ns == 0 or result is non-finite.
[[nodiscard]] std::optional<double> compute_metric_value(std::uint64_t work_count,
                                                         std::uint64_t duration_ns,
                                                         const std::string& unit) noexcept;

/// Computes nearest-rank / median percentile (0..100) over nanosecond values; nullopt if empty.
[[nodiscard]] std::optional<std::uint64_t> compute_percentile_u64(std::vector<std::uint64_t> values,
                                                                  double percentile) noexcept;

/// Aggregates raw samples into median, mean, sample stddev, CV%, min, max, and duration summaries.
/// Invalid/non-finite sample values are ignored; if no valid values exist, metric fields remain std::nullopt.
[[nodiscard]] AggregatedMetrics aggregate_samples(const std::vector<SampleRecord>& samples,
                                                  std::uint64_t work_count,
                                                  const std::string& work_unit,
                                                  const std::string& metric_unit,
                                                  std::uint32_t warmup_count);

/// Formats a 64-bit value as 16 lowercase hexadecimal digits without a 0x prefix.
[[nodiscard]] std::string format_u64_hex_lower(std::uint64_t value);

}  // namespace kaibench::bench
