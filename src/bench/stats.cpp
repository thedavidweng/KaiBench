#include "bench/stats.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <vector>

namespace kaibench::bench {

std::optional<double> compute_metric_value(std::uint64_t work_count,
                                           std::uint64_t duration_ns,
                                           const std::string& unit) noexcept {
    if (duration_ns == 0ULL) {
        return std::nullopt;
    }

    const double work = static_cast<double>(work_count);
    const double ns = static_cast<double>(duration_ns);
    double val = 0.0;

    if (unit == "GFLOP/s" || unit == "GOPS") {
        // ops / (ns * 1e-9) / 1e9 == ops / ns
        val = work / ns;
    } else if (unit == "MTris/s" || unit == "MPix/s" || unit == "MTex/s") {
        // count / (ns * 1e-9) / 1e6 == count / (ns * 1e-3)
        val = (work * 1e3) / ns;
    } else if (unit == "KDraws/s") {
        // count / (ns * 1e-9) / 1e3 == count / (ns * 1e-6)
        val = (work * 1e6) / ns;
    } else if (unit == "FPS" || unit == "IOPS" || unit == "files/s") {
        val = work / (ns * 1e-9);
    } else if (unit == "MiB/s") {
        constexpr double kMiB = 1024.0 * 1024.0;
        const double sec = ns * 1e-9;
        val = (work / kMiB) / sec;
    } else if (unit == "ns") {
        if (work_count == 0ULL) {
            return std::nullopt;
        }
        val = ns / work;
    } else {
        return std::nullopt;
    }

    if (!std::isfinite(val)) {
        return std::nullopt;
    }
    return val;
}

std::optional<std::uint64_t> compute_percentile_u64(std::vector<std::uint64_t> values,
                                                  double percentile) noexcept {
    if (values.empty() || !std::isfinite(percentile)) {
        return std::nullopt;
    }
    std::sort(values.begin(), values.end());
    const std::size_t n = values.size();
    if (percentile <= 0.0) {
        return values.front();
    }
    if (percentile >= 100.0) {
        return values.back();
    }
    if (std::abs(percentile - 50.0) < 1e-9) {
        if ((n % 2U) == 1U) {
            return values[n / 2U];
        }
        return std::midpoint(values[n / 2U - 1U], values[n / 2U]);
    }
    const double rank = std::ceil((percentile / 100.0) * static_cast<double>(n));
    const std::size_t idx =
        std::min<std::size_t>(n - 1U, static_cast<std::size_t>(std::max(1.0, rank)) - 1U);
    return values[idx];
}

AggregatedMetrics aggregate_samples(const std::vector<SampleRecord>& samples,
                                    std::uint64_t work_count,
                                    const std::string& work_unit,
                                    const std::string& metric_unit,
                                    std::uint32_t warmup_count) {
    AggregatedMetrics out{};
    out.unit = metric_unit;
    out.work_count = work_count;
    out.work_unit = work_unit;
    out.warmup_count = warmup_count;

    std::vector<double> vals;
    std::vector<std::uint64_t> durs;
    vals.reserve(samples.size());
    durs.reserve(samples.size());

    std::uint64_t total_ns = 0ULL;
    for (const auto& s : samples) {
        const bool invalid_calibrated_sample =
            s.raw_duration_ns.has_value() && s.control_loop_ns.has_value() &&
            *s.raw_duration_ns <= *s.control_loop_ns;
        if (!invalid_calibrated_sample && s.value.has_value() && std::isfinite(*s.value) &&
            *s.value > 0.0 && s.duration_ns > 0ULL) {
            vals.push_back(*s.value);
            durs.push_back(s.duration_ns);
            total_ns += s.duration_ns;
        }
    }

    if (vals.empty()) {
        out.sample_count = 0U;
        return out;
    }

    std::sort(vals.begin(), vals.end());
    std::sort(durs.begin(), durs.end());

    const std::size_t n = vals.size();
    out.sample_count = static_cast<std::uint32_t>(n);
    out.min_value = vals.front();
    out.max_value = vals.back();
    out.total_duration_ns = total_ns;

    if ((n % 2U) == 1U) {
        out.median_value = vals[n / 2U];
        out.median_duration_ns = durs[n / 2U];
    } else {
        out.median_value = std::midpoint(vals[n / 2U - 1U], vals[n / 2U]);
        out.median_duration_ns = std::midpoint(durs[n / 2U - 1U], durs[n / 2U]);
    }

    double sum = 0.0;
    for (double v : vals) {
        sum += v;
    }
    const double mean = sum / static_cast<double>(n);
    out.mean_value = std::isfinite(mean) ? std::optional<double>(mean) : std::nullopt;

    if (n >= 2U) {
        double sq_diff_sum = 0.0;
        for (double v : vals) {
            const double d = v - mean;
            sq_diff_sum += d * d;
        }
        const double stddev = std::sqrt(sq_diff_sum / static_cast<double>(n - 1U));
        out.stddev_value = std::isfinite(stddev) ? std::optional<double>(stddev) : std::nullopt;
        if (mean > 0.0 && std::isfinite(stddev)) {
            const double cv = (stddev / mean) * 100.0;
            out.cv_percent = std::isfinite(cv) ? std::optional<double>(cv) : std::nullopt;
        } else {
            out.cv_percent = 0.0;
        }
    } else {
        out.stddev_value = 0.0;
        out.cv_percent = 0.0;
    }

    return out;
}

std::string format_u64_hex_lower(std::uint64_t value) {
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(value));
    return std::string(buf);
}

}  // namespace kaibench::bench
