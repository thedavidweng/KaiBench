#pragma once

#include "bench/runner.hpp"
#include "platform/system_probes.hpp"
#include "report/comparison.hpp"
#include "report/report_store.hpp"
#include "ui/app_state.hpp"
#include "ui/canvas.hpp"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace kaibench::ui {

struct InfoRow {
    std::string label{};
    std::string value{};
    bool is_warning{false};
    bool is_ok{false};
};

struct OverviewMetric {
    std::string title{};
    std::string value{"\xE2\x80\x94"};
    std::string detail{};
    bool measured{false};
};

/// Fixed, named workloads, not composite scores or interchangeable substitutes.
[[nodiscard]] std::array<OverviewMetric, 3> build_overview_metrics(
    const bench::BenchmarkReport* cpu, const bench::BenchmarkReport* gpu);

/// Never label a saved result from another host/mode as the current host's result.
[[nodiscard]] const bench::BenchmarkReport* find_current_host_report(
    const std::string& suite, const platform::SystemProbeSnapshot& snap,
    const bench::BenchmarkReport* latest, const bench::BenchmarkReport* recent,
    const std::vector<report::SavedReportEntry>* history);

/// Builds the System Info probe rows (budget vs usage, heap vs allocator, core mask vs CPU, clocks, temps, evidence).
[[nodiscard]] std::vector<InfoRow> build_system_info_rows(
    const platform::SystemProbeSnapshot& snap);

/// Builds the CPU benchmark detail rows with canonical units and explicit skipped/failed/cancelled states.
[[nodiscard]] std::vector<InfoRow> build_cpu_result_rows(
    const platform::SystemProbeSnapshot& snap,
    const bench::BenchmarkReport* report);

/// Builds the Memory benchmark detail rows (bandwidth transfer accounting, latency, skips, inferences).
[[nodiscard]] std::vector<InfoRow> build_memory_result_rows(
    const platform::SystemProbeSnapshot& snap,
    const bench::BenchmarkReport* report);

/// Builds the GPU Vulkan capability and benchmark detail rows (heaps/budget, VkResult errors, timing badge).
[[nodiscard]] std::vector<InfoRow> build_gpu_result_rows(
    const platform::SystemProbeSnapshot& snap,
    const bench::BenchmarkReport* report);

/// Builds History list rows showing date/time, profile, launch context, mode, status, and A/B badges.
[[nodiscard]] std::vector<InfoRow> build_history_list_rows(
    const std::vector<report::SavedReportEntry>& entries,
    const std::string& selected_a_id,
    const std::string& selected_b_id);

/// Builds Comparison rows for A vs B (context/env diff, partial notice, comparable metrics, incomparable guards).
[[nodiscard]] std::vector<InfoRow> build_comparison_rows(
    const report::ReportComparison& cmp);

/// Builds non-destructive SD Storage benchmark detail rows (free capacity, cache tag, IOPS + MiB/s, skips).
[[nodiscard]] std::vector<InfoRow> build_storage_result_rows(
    const platform::SystemProbeSnapshot& snap,
    const bench::BenchmarkReport* report);

/// Builds sensor-gated bounded Stress Test rows (gate status, live sensors, sustained ratio, time series).
[[nodiscard]] std::vector<InfoRow> build_stress_result_rows(
    const platform::SystemProbeSnapshot& snap,
    const bench::BenchmarkReport* report = nullptr);

/// Host Profile categories. Values come from the saved profile; a null profile is the empty state.
[[nodiscard]] std::vector<InfoRow> build_host_profile_rows(const platform::HostProfile* profile);

struct RecentSuiteReports {
    std::shared_ptr<const bench::BenchmarkReport> cpu;
    std::shared_ptr<const bench::BenchmarkReport> gpu;
    std::shared_ptr<const bench::BenchmarkReport> memory;
    std::shared_ptr<const bench::BenchmarkReport> storage;
    std::shared_ptr<const bench::BenchmarkReport> stress;
    std::shared_ptr<const bench::BenchmarkReport> host_profile;

    void remember(const std::shared_ptr<const bench::BenchmarkReport>& report);
};

/// Renders the active KaiBench view into canvas and updates state.max_content_scroll.
void render_app_frame(Canvas& canvas,
                      AppState& state,
                      const platform::SystemProbeSnapshot& snap,
                      const bench::RunnerProgress* progress = nullptr,
                      const bench::BenchmarkReport* latest_report = nullptr,
                      const std::vector<report::SavedReportEntry>* history_entries = nullptr,
                      const RecentSuiteReports* recent = nullptr);

}  // namespace kaibench::ui
