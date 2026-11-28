#include "test_runner.hpp"
#include "bench/stats.hpp"

#include <cmath>
#include <limits>
#include <vector>

namespace {

using kaibench::bench::AggregatedMetrics;
using kaibench::bench::SampleRecord;
using kaibench::bench::aggregate_samples;
using kaibench::bench::compute_metric_value;

bool near(double a, double b, double tol = 1e-9) {
    return std::abs(a - b) <= tol;
}

KB_TEST(compute_metric_value_handles_canonical_units_and_zero_duration) {
    // 2.0e9 flops in 1.0e9 ns == 2.0 GFLOP/s
    const auto gflops = compute_metric_value(2000000000ULL, 1000000000ULL, "GFLOP/s");
    KB_EXPECT_TRUE(gflops.has_value());
    KB_EXPECT_TRUE(near(*gflops, 2.0));

    // 100 MiB in 0.5 s (5e8 ns) == 200.0 MiB/s
    const auto mibs = compute_metric_value(100ULL * 1024ULL * 1024ULL, 500000000ULL, "MiB/s");
    KB_EXPECT_TRUE(mibs.has_value());
    KB_EXPECT_TRUE(near(*mibs, 200.0));

    // 5.0e8 ops in 2.5e8 ns == 2.0 GOPS
    const auto gops = compute_metric_value(500000000ULL, 250000000ULL, "GOPS");
    KB_EXPECT_TRUE(gops.has_value());
    KB_EXPECT_TRUE(near(*gops, 2.0));

    // Zero duration never divides by zero or produces Inf/NaN
    KB_EXPECT_FALSE(compute_metric_value(1000ULL, 0ULL, "GFLOP/s").has_value());

    // Graphics throughput units
    const auto mtris = compute_metric_value(2000000ULL, 500000000ULL, "MTris/s");
    KB_EXPECT_TRUE(mtris.has_value());
    KB_EXPECT_TRUE(near(*mtris, 4.0));

    const auto mpix = compute_metric_value(1280ULL * 720ULL * 10ULL, 100000000ULL, "MPix/s");
    KB_EXPECT_TRUE(mpix.has_value());
    KB_EXPECT_TRUE(near(*mpix, 92.16));

    const auto mtex = compute_metric_value(10000000ULL, 250000000ULL, "MTex/s");
    KB_EXPECT_TRUE(mtex.has_value());
    KB_EXPECT_TRUE(near(*mtex, 40.0));

    const auto kdraws = compute_metric_value(2000ULL, 1000000ULL, "KDraws/s");
    KB_EXPECT_TRUE(kdraws.has_value());
    KB_EXPECT_TRUE(near(*kdraws, 2000.0));

    const auto fps = compute_metric_value(6ULL, 100000000ULL, "FPS");
    KB_EXPECT_TRUE(fps.has_value());
    KB_EXPECT_TRUE(near(*fps, 60.0));
}

KB_TEST(compute_percentile_u64_computes_median_p95_p99) {
    std::vector<std::uint64_t> vals;
    for (std::uint64_t i = 1ULL; i <= 100ULL; ++i) {
        vals.push_back(i * 1000ULL);
    }
    const auto p50 = kaibench::bench::compute_percentile_u64(vals, 50.0);
    const auto p95 = kaibench::bench::compute_percentile_u64(vals, 95.0);
    const auto p99 = kaibench::bench::compute_percentile_u64(vals, 99.0);
    KB_EXPECT_EQ(p50, std::optional<std::uint64_t>(50500ULL));
    KB_EXPECT_EQ(p95, std::optional<std::uint64_t>(95000ULL));
    KB_EXPECT_EQ(p99, std::optional<std::uint64_t>(99000ULL));
    KB_EXPECT_FALSE(kaibench::bench::compute_percentile_u64({}, 95.0).has_value());
}

KB_TEST(aggregate_samples_odd_and_even_median_and_cv) {
    // Odd count: values [10, 30, 20, 50, 40] -> sorted [10,20,30,40,50]
    // median = 30, mean = 30, sample variance = (400+100+0+100+400)/4 = 250, stddev = sqrt(250) ~ 15.8113883
    // cv = (sqrt(250)/30)*100 ~ 52.704627669
    std::vector<SampleRecord> odd = {
        {100, 10.0, 0, 0},
        {300, 30.0, 0, 0},
        {200, 20.0, 0, 0},
        {500, 50.0, 0, 0},
        {400, 40.0, 0, 0},
    };
    const AggregatedMetrics agg_odd = aggregate_samples(odd, 1000ULL, "flops", "GFLOP/s", 2U);
    KB_EXPECT_EQ(agg_odd.sample_count, 5U);
    KB_EXPECT_EQ(agg_odd.warmup_count, 2U);
    KB_EXPECT_TRUE(agg_odd.median_value.has_value());
    KB_EXPECT_TRUE(near(*agg_odd.median_value, 30.0));
    KB_EXPECT_TRUE(near(*agg_odd.mean_value, 30.0));
    KB_EXPECT_TRUE(near(*agg_odd.stddev_value, std::sqrt(250.0), 1e-6));
    KB_EXPECT_TRUE(near(*agg_odd.cv_percent, (std::sqrt(250.0) / 30.0) * 100.0, 1e-6));
    KB_EXPECT_TRUE(near(*agg_odd.min_value, 10.0));
    KB_EXPECT_TRUE(near(*agg_odd.max_value, 50.0));
    KB_EXPECT_EQ(*agg_odd.median_duration_ns, 300ULL);
    KB_EXPECT_EQ(*agg_odd.total_duration_ns, 1500ULL);

    // Even count: [10, 40, 20, 30] -> median = 25.0, median duration = (200+300)/2 = 250
    std::vector<SampleRecord> even = {
        {100, 10.0, 0, 0},
        {400, 40.0, 0, 0},
        {200, 20.0, 0, 0},
        {300, 30.0, 0, 0},
    };
    const AggregatedMetrics agg_even = aggregate_samples(even, 500ULL, "flops", "GFLOP/s", 1U);
    KB_EXPECT_TRUE(near(*agg_even.median_value, 25.0));
    KB_EXPECT_EQ(*agg_even.median_duration_ns, 250ULL);
}

KB_TEST(aggregate_samples_ignores_non_finite_nonpositive_and_invalid_calibrated) {
    const std::vector<SampleRecord> bad = {
        {100, std::numeric_limits<double>::quiet_NaN(), 0, 0},
        {100, std::numeric_limits<double>::infinity(), 0, 0},
        {100, 0.0, 0, 0},
        {100, -1.5, 0, 0},
        {0, 12.0, 0, 0, 10000ULL, 10000ULL},
        {500, 5.0, 0, 0, 10000ULL, 12000ULL},
        {0, std::nullopt, 0, 0},
    };
    const AggregatedMetrics empty_agg = aggregate_samples(bad, 100ULL, "flops", "GFLOP/s", 1U);
    KB_EXPECT_FALSE(empty_agg.median_value.has_value());
    KB_EXPECT_FALSE(empty_agg.mean_value.has_value());
    KB_EXPECT_FALSE(empty_agg.cv_percent.has_value());
    KB_EXPECT_EQ(empty_agg.sample_count, 0U);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
