#pragma once

#include "bench/cpu_workloads.hpp"
#include "bench/types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace kaibench::bench {

struct LatencySweepPoint {
    std::uint64_t working_set_bytes{0};
    double latency_ns{0.0};
    SubtestStatus status{SubtestStatus::Completed};
};

/// Generates a deterministic single-cycle Hamiltonian permutation of [0, count) using Sattolo's algorithm.
[[nodiscard]] std::vector<std::uint32_t> build_sattolo_cycle_indices(std::size_t count,
                                                                     std::uint64_t seed);

/// Computes net pointer-chase latency per dependent step (ns) after subtracting calibrated control-loop overhead.
/// Returns std::nullopt if total_steps == 0, raw_batch_ns == 0, raw_batch_ns <= control_loop_ns, or result is nonpositive/non-finite.
[[nodiscard]] std::optional<double> compute_latency_ns_per_step(std::uint64_t raw_batch_ns,
                                                                std::uint64_t control_loop_ns,
                                                                std::uint64_t total_steps) noexcept;

/// Infers working-set cache/DRAM regime transitions from completed latency sweep observations.
/// Emits separate inference records without claiming exact hardware cache sizes.
[[nodiscard]] std::vector<CacheTransitionInference> infer_cache_transitions(
    const std::vector<LatencySweepPoint>& points);

/// Builds the P0 Memory benchmark suite (Sequential Read/Write/Copy + dependent pointer-chase sweep).
[[nodiscard]] std::vector<CpuWorkloadOps> build_p0_memory_suite(
    RunProfile profile,
    const std::vector<std::int32_t>& permitted_cores);

}  // namespace kaibench::bench
