#pragma once

#include "bench/types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kaibench::report {

enum class MetricDirection {
    HigherIsBetter,
    LowerIsBetter,
    Neutral,
};

enum class ComparisonStatus {
    Comparable,
    Incomparable,
    MissingInA,
    MissingInB,
};

enum class ComparisonExperimentClass {
    Controlled,
    IntentionalCrossContext,
    CrossContextWithUncontrolledDiffs,
    UncontrolledDifferences,
};

struct EnvironmentDiffItem {
    std::string label{};
    std::string value_a{};
    std::string value_b{};
    bool differs{false};
    bool intentional_axis{false};
    bool uncontrolled_diff{false};
};

struct ComparisonContextSummary {
    ComparisonExperimentClass experiment_class{ComparisonExperimentClass::Controlled};
    std::string classification_label{};
    std::string attribution_note{};
    bool has_partial_or_cancelled_run{false};
    std::string partial_notice{};
    std::vector<EnvironmentDiffItem> env_items{};
    std::vector<std::string> intentional_axes{};
    std::vector<std::string> uncontrolled_diffs{};
    std::string title_scope_note{};
};

struct SubtestComparison {
    std::string test_id{};
    std::string display_name{};
    std::string suite{};
    std::string unit{};
    MetricDirection direction{MetricDirection::HigherIsBetter};
    ComparisonStatus status{ComparisonStatus::Incomparable};

    std::optional<double> value_a{};
    std::optional<double> value_b{};
    std::optional<double> cv_percent_a{};
    std::optional<double> cv_percent_b{};
    std::optional<double> signed_delta{};
    std::optional<double> b_normalized_ratio{};
    std::optional<double> raw_percent_delta{};
    std::optional<double> normalized_gain_percent{};

    std::uint32_t thread_count_a{0};
    std::uint32_t thread_count_b{0};
    std::string workload_mode_a{};
    std::string workload_mode_b{};
    std::string timing_method_a{};
    std::string timing_method_b{};

    // Host resource observations preserve exact display values, including 64-bit masks.
    std::string observed_a{};
    std::string observed_b{};
    std::string observation_status_a{};
    std::string observation_status_b{};
    std::optional<bool> observation_differs{};
    std::string observation_note{};

    std::vector<std::string> mismatch_reasons{};
    std::string summary_line{};
};

struct ReportComparison {
    std::string run_id_a{};
    std::string run_id_b{};
    ComparisonContextSummary context{};
    std::vector<SubtestComparison> items{};
    std::size_t comparable_count{0};
    std::size_t incomparable_count{0};
    std::size_t missing_count{0};
    bool publishes_category_score{false};
};

[[nodiscard]] MetricDirection metric_direction_for_unit(const std::string& unit) noexcept;
[[nodiscard]] const char* experiment_class_label(ComparisonExperimentClass c) noexcept;

/// Compares Run A against Run B (B is the reference run) under strict comparability rules.
[[nodiscard]] ReportComparison compare_reports(const bench::BenchmarkReport& report_a,
                                               const bench::BenchmarkReport& report_b);

}  // namespace kaibench::report
