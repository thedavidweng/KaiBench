#pragma once

#include "bench/runner.hpp"
#include "platform/system_probes.hpp"
#include "ui/app_state.hpp"
#include "ui/canvas.hpp"

#include <string>
#include <utility>
#include <vector>

namespace kaibench::ui {

struct InfoRow {
    std::string label{};
    std::string value{};
    bool is_warning{false};
    bool is_ok{false};
};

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

/// Renders the active KaiBench view into canvas and updates state.max_content_scroll.
void render_app_frame(Canvas& canvas,
                      AppState& state,
                      const platform::SystemProbeSnapshot& snap,
                      const bench::RunnerProgress* progress = nullptr,
                      const bench::BenchmarkReport* latest_report = nullptr);

}  // namespace kaibench::ui
