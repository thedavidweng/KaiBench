#pragma once

#include "i18n/strings.hpp"
#include "platform/system_probes.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kaibench::bench {

enum class RunProfile {
    Quick,
    Standard,
};

enum class RunnerState {
    Idle,
    Preflight,
    Warmup,
    Measure,
    Validate,
    Persist,
    Completed,
    Cancelled,
    Error,
};

enum class RunStatus {
    Completed,
    Partial,
    Cancelled,
    Failed,
};

enum class SubtestStatus {
    Completed,
    SkippedInsufficientMemory,
    SkippedInsufficientStorage,
    SkippedThermalSensorUnavailable,
    Unsupported,
    Failed,
    Cancelled,
    /// Sustained stress stopped because a required thermal sensor crossed the
    /// conservative software threshold or became invalid. Not an official hardware limit.
    ThermalAbort,
    /// Long GPU stress is not started: OunceVK suspends the UI framebuffer.
    DisabledPendingLiveDisplayLifecycle,
};

struct StructuredError {
    std::string domain{};
    std::string code{};
    std::string reason{};
    std::string context{};
};

}  // namespace kaibench::bench

#include "platform/host_profile_types.hpp"

namespace kaibench::bench {

struct WorkerAffinityObservation {
    std::uint32_t worker_index{0};
    std::optional<std::int32_t> target_core{};
    std::optional<std::uint32_t> observed_core_before{};
    std::optional<std::uint32_t> observed_core_after{};
    bool pin_requested{false};
    bool pin_attempted{false};
    bool pin_succeeded{false};
    bool migrated{false};
    std::optional<StructuredError> error{};
};

struct SampleRecord {
    std::uint64_t duration_ns{0};
    std::optional<double> value{};
    std::optional<std::uint32_t> observed_core_before{};
    std::optional<std::uint32_t> observed_core_after{};
    std::optional<std::uint64_t> raw_duration_ns{};
    std::optional<std::uint64_t> control_loop_ns{};
    std::optional<std::uint64_t> cpu_submit_ns{};
    std::vector<std::uint64_t> frame_durations_ns{};
    std::vector<WorkerAffinityObservation> worker_observations{};
    std::optional<std::uint64_t> cpu_record_ns{};
    std::optional<std::uint64_t> cpu_queue_submit_ns{};
};

struct GraphicsWorkloadMeta {
    std::uint32_t width{0};
    std::uint32_t height{0};
    std::uint32_t sample_count_msaa{1};
    std::string color_format{"R8G8B8A8_UNORM"};
    std::string depth_format{"D32_SFLOAT"};
    std::uint64_t triangles_per_frame{0};
    std::uint64_t draw_calls_per_frame{0};
    std::uint64_t completed_frames{0};
    std::optional<double> mean_fps{};
    std::optional<double> median_frame_ms{};
    std::optional<std::uint64_t> median_frame_ns{};
    std::optional<std::uint64_t> p95_frame_ns{};
    std::optional<std::uint64_t> p99_frame_ns{};
    std::optional<std::uint64_t> cpu_submit_median_ns{};
    std::optional<std::uint64_t> gpu_exec_median_ns{};
    std::string presentation_mode{"offscreen_only"};
    std::string vertex_shader_sha256{};
    std::string fragment_shader_sha256{};
    std::string fps_basis{"offscreen_gpu_execution"};
    std::optional<double> presented_fps{};
    std::optional<std::uint64_t> cpu_record_median_ns{};
    std::optional<std::uint64_t> cpu_queue_submit_median_ns{};
};

struct MemoryWorkloadMeta {
    std::uint64_t working_set_bytes{0};
    std::uint32_t alignment_bytes{64};
    std::string access_pattern{};
    std::string regime_hint{};
    std::uint64_t payload_bytes_per_sample{0};
    std::uint64_t bus_traffic_bytes_per_sample{0};
    std::uint64_t steps_per_sample{0};
    std::optional<std::uint64_t> control_loop_ns{};
    std::optional<std::uint64_t> raw_median_batch_ns{};
    std::optional<std::uint64_t> net_median_batch_ns{};
    std::optional<std::uint64_t> min_timer_resolution_ns{};
    std::optional<std::uint64_t> logical_rw_bytes_per_sample{};
    std::string traffic_accounting_model{};
};

struct StorageWorkloadMeta {
    std::string io_path{};
    bool fsync{false};
    bool presized{false};
    std::uint64_t block_size_bytes{0};
    std::uint64_t dataset_bytes{0};
    std::uint64_t required_storage_bytes{0};
    std::optional<std::uint64_t> available_storage_bytes{};
    std::optional<double> throughput_mib_s{};
};

struct StressTelemetryPoint {
    std::uint64_t elapsed_ms{0};
    double throughput_value{0.0};
    std::optional<std::int32_t> soc_temp_mc{};
    std::optional<std::int32_t> pcb_temp_mc{};
    std::optional<std::uint32_t> cpu_clock_hz{};
    std::optional<std::uint32_t> gpu_clock_hz{};
    std::optional<std::uint32_t> emc_clock_hz{};
};

struct StressWorkloadMeta {
    std::uint32_t preset_seconds{300};
    std::uint32_t sample_interval_ms{10000};
    bool thermal_sensor_monitored{false};
    std::optional<double> initial_throughput{};
    std::optional<double> final_throughput{};
    std::optional<double> sustained_ratio{};
    std::optional<std::int32_t> peak_soc_temp_mc{};
    std::optional<std::int32_t> peak_pcb_temp_mc{};
    std::optional<std::uint32_t> min_cpu_clock_hz{};
    std::optional<std::uint32_t> max_cpu_clock_hz{};
    std::optional<std::uint32_t> min_gpu_clock_hz{};
    std::optional<std::uint32_t> max_gpu_clock_hz{};
    std::vector<StressTelemetryPoint> time_series{};
};

struct CacheTransitionInference {
    std::string label{};
    std::uint64_t from_working_set_bytes{0};
    std::uint64_t to_working_set_bytes{0};
    double from_latency_ns{0.0};
    double to_latency_ns{0.0};
    double jump_ratio{0.0};
    std::string summary{};
};

struct AggregatedMetrics {
    std::string unit{};
    std::optional<double> median_value{};
    std::optional<double> mean_value{};
    std::optional<double> stddev_value{};
    std::optional<double> cv_percent{};
    std::optional<double> min_value{};
    std::optional<double> max_value{};
    std::optional<std::uint64_t> median_duration_ns{};
    std::optional<std::uint64_t> total_duration_ns{};
    std::optional<std::uint64_t> work_count{};
    std::string work_unit{};
    std::uint32_t warmup_count{0};
    std::uint32_t sample_count{0};
};

struct AffinityReport {
    bool pin_requested{false};
    bool pin_succeeded{false};
    std::vector<std::int32_t> target_cores{};
    std::vector<std::uint32_t> observed_cores{};
    bool migrated{false};
    std::optional<StructuredError> error{};
    bool pin_supported{false};
    bool verified{false};
    std::vector<WorkerAffinityObservation> worker_observations{};
};

struct ValidationReport {
    bool checked{false};
    bool passed{false};
    std::string expected_digest{};
    std::string actual_digest{};
    std::string detail{};
};

struct WorkloadResult {
    std::string test_id{};
    std::string display_name{};
    std::string suite{"cpu"};
    std::string workload_version{"1.0"};
    std::string dataset_digest{};
    std::optional<std::string> resolution{};
    std::string precision{};
    std::string backend{};
    std::string timing_method{};
    RunProfile profile{RunProfile::Quick};
    std::string workload_mode{"single_core"};
    std::uint32_t thread_count{1};
    std::optional<std::int32_t> target_core{};
    bool comparable{false};
    SubtestStatus status{SubtestStatus::Failed};
    std::uint64_t required_bytes{0};
    std::optional<std::uint64_t> available_bytes{};
    std::optional<double> scaling_ratio{};
    AggregatedMetrics metrics{};
    std::vector<SampleRecord> raw_samples{};
    ValidationReport validation{};
    AffinityReport affinity{};
    std::optional<StructuredError> error{};
    std::optional<MemoryWorkloadMeta> memory_meta{};
    std::optional<GraphicsWorkloadMeta> graphics_meta{};
    std::optional<StorageWorkloadMeta> storage_meta{};
    std::optional<StressWorkloadMeta> stress_meta{};
};

struct BuildInfo {
    std::string app_name{"KaiBench"};
    std::string app_version{"0.1.0"};
    std::string target{};
    std::string compiler{};
    std::string cxx_standard{"C++20"};
    std::string isa_flags{};
    std::string optimization_flags{};
    std::string workload_catalog_version{"cpu-v1.0"};
    std::string zstd_version{};
    std::string shader_compiler{};
    std::string shader_flags{};
    std::string shader_catalog_digest{};
    std::string libounce_version{};
    std::string ouncevk_version{};

    bool operator==(const BuildInfo&) const = default;
};

struct EnvironmentInfo {
    platform::OperationMode operation_mode{platform::OperationMode::Unknown};
    platform::PerformanceMode performance_mode{platform::PerformanceMode::Unknown};
    std::optional<std::string> hos_version{};
    std::optional<std::string> firmware_version{};
    std::optional<std::string> allowed_core_mask{};
    std::vector<std::int32_t> permitted_cores{};
    bool environment_changed{false};
    std::vector<std::string> environment_change_notes{};
    std::optional<std::uint32_t> performance_config{};
};

struct BenchmarkReport {
    std::string schema_version{"1.0"};
    std::string run_id{};
    std::string suite{"cpu"};
    RunProfile profile{RunProfile::Quick};
    RunStatus status{RunStatus::Failed};
    std::string created_at_utc{};
    std::uint64_t created_at_epoch_s{0};
    std::uint64_t started_at_ns{0};
    std::uint64_t finished_at_ns{0};
    BuildInfo build_info{};
    EnvironmentInfo environment{};
    platform::SystemProbeSnapshot probes{};
    std::vector<WorkloadResult> results{};
    std::vector<StructuredError> errors{};
    std::vector<CacheTransitionInference> inferences{};
    /// Omitted on benchmark-only reports. Present host profiles are not compatibility claims.
    std::optional<platform::HostProfile> host_profile{};
};

[[nodiscard]] constexpr const char* run_profile_id(RunProfile p) noexcept {
    switch (p) {
        case RunProfile::Quick:
            return "quick";
        case RunProfile::Standard:
            return "standard";
    }
    return "quick";
}

[[nodiscard]] inline const char* runner_state_label(RunnerState s) noexcept {
    using i18n::Str;
    switch (s) {
        case RunnerState::Idle:
            return i18n::tr(Str::StateIdle);
        case RunnerState::Preflight:
            return i18n::tr(Str::StatePreflight);
        case RunnerState::Warmup:
            return i18n::tr(Str::StateWarmup);
        case RunnerState::Measure:
            return i18n::tr(Str::StateMeasure);
        case RunnerState::Validate:
            return i18n::tr(Str::StateValidate);
        case RunnerState::Persist:
            return i18n::tr(Str::StatePersist);
        case RunnerState::Completed:
            return i18n::tr(Str::StateCompleted);
        case RunnerState::Cancelled:
            return i18n::tr(Str::StateCancelled);
        case RunnerState::Error:
            return i18n::tr(Str::StateError);
    }
    return i18n::tr(Str::StateIdle);
}

[[nodiscard]] constexpr const char* run_status_id(RunStatus s) noexcept {
    switch (s) {
        case RunStatus::Completed:
            return "completed";
        case RunStatus::Partial:
            return "partial";
        case RunStatus::Cancelled:
            return "cancelled";
        case RunStatus::Failed:
            return "failed";
    }
    return "failed";
}

[[nodiscard]] constexpr const char* subtest_status_id(SubtestStatus s) noexcept {
    switch (s) {
        case SubtestStatus::Completed:
            return "COMPLETED";
        case SubtestStatus::SkippedInsufficientMemory:
            return "SKIPPED_INSUFFICIENT_MEMORY";
        case SubtestStatus::SkippedInsufficientStorage:
            return "SKIPPED_INSUFFICIENT_STORAGE";
        case SubtestStatus::SkippedThermalSensorUnavailable:
            return "SKIPPED_THERMAL_SENSOR_UNAVAILABLE";
        case SubtestStatus::Unsupported:
            return "UNSUPPORTED";
        case SubtestStatus::Failed:
            return "FAILED";
        case SubtestStatus::Cancelled:
            return "CANCELLED";
        case SubtestStatus::ThermalAbort:
            return "THERMAL_ABORT";
        case SubtestStatus::DisabledPendingLiveDisplayLifecycle:
            return "disabled_pending_live_display_lifecycle";
    }
    return "FAILED";
}

}  // namespace kaibench::bench
