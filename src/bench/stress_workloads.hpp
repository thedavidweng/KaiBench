#pragma once

#include "bench/cpu_workloads.hpp"
#include "gpu/vulkan_backend.hpp"
#include "platform/system_probes.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace kaibench::bench {

enum class StressTarget {
    Cpu = 0,
    Gpu = 1,
};

enum class StressPreset {
    Min5 = 0,
    Min10 = 1,
    Min20 = 2,
};

struct StressSuiteOptions {
    std::optional<std::uint32_t> cpu_elements_override{};
    std::optional<std::uint32_t> cpu_iterations_override{};
    std::optional<std::uint32_t> gpu_elements_override{};
    std::optional<std::uint32_t> gpu_iterations_override{};
    bool inject_validation_corruption{false};
};

/// Default interval between read-only thermal/clock telemetry samples outside timed slices.
inline constexpr std::uint32_t kDefaultStressSampleIntervalMs = 10000U;

/// Sane millidegree-Celsius window for a live temperature reading.
/// Readings outside this window are treated as a lost sensor, not as a threshold crossing.
inline constexpr std::int32_t kThermalSaneMinMc = -20000;
inline constexpr std::int32_t kThermalSaneMaxMc = 150000;

/// Conservative software protection defaults for sustained CPU stress.
/// These are not official hardware limits, SoC ratings, or system thermal limits.
/// KaiBench never changes clocks, voltages, fan curves, or system thermal limits.
inline constexpr std::int32_t kSoftwareSocAbortTempMc = 80000;  // 80 °C
inline constexpr std::int32_t kSoftwarePcbAbortTempMc = 65000;  // 65 °C

enum class ThermalAbortKind {
    None = 0,
    ThresholdExceeded,
    SensorLost,
};

struct ThermalAbortDecision {
    ThermalAbortKind kind{ThermalAbortKind::None};
    StructuredError error{};
};

/// Both SoC and PCB must be Ok and inside the sane window.
[[nodiscard]] bool is_thermal_sensor_valid(const platform::SystemProbeSnapshot& snap) noexcept;

/// Required-sensor decision used at each stress telemetry interval.
/// Sensor loss (missing, failed, or outside the sane window) is reported before a threshold crossing.
[[nodiscard]] ThermalAbortDecision evaluate_stress_thermal_abort(
    const platform::SystemProbeSnapshot& snap);

/// Returns preset duration in seconds (300, 600, or 1200).
[[nodiscard]] constexpr std::uint32_t stress_preset_seconds(StressPreset preset) noexcept {
    switch (preset) {
        case StressPreset::Min5:
            return 300U;
        case StressPreset::Min10:
            return 600U;
        case StressPreset::Min20:
            return 1200U;
    }
    return 300U;
}

/// Cycles 5 min -> 10 min -> 20 min -> 5 min.
[[nodiscard]] constexpr StressPreset next_stress_preset(StressPreset preset) noexcept {
    switch (preset) {
        case StressPreset::Min5:
            return StressPreset::Min10;
        case StressPreset::Min10:
            return StressPreset::Min20;
        case StressPreset::Min20:
            return StressPreset::Min5;
    }
    return StressPreset::Min5;
}

/// Canonical suite request ID for a target + preset (e.g. "stress_cpu_5m", "stress_gpu_10m").
[[nodiscard]] const char* make_stress_suite_id(StressTarget target, StressPreset preset) noexcept;

[[nodiscard]] bool is_stress_suite_id(std::string_view suite_id) noexcept;
[[nodiscard]] bool is_gpu_stress_suite_id(std::string_view suite_id) noexcept;
[[nodiscard]] std::uint32_t stress_suite_preset_seconds(std::string_view suite_id) noexcept;

/// Builds the bounded P1 sustained stress workload for the requested stress suite ID.
[[nodiscard]] std::vector<CpuWorkloadOps> build_p1_stress_suite(
    std::string_view suite_id,
    RunProfile profile,
    const std::vector<std::int32_t>& permitted_cores,
    std::shared_ptr<gpu::IGpuComputeBackend> gpu_backend,
    const StressSuiteOptions& opts = {});

}  // namespace kaibench::bench
