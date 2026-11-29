#pragma once

#include "bench/types.hpp"

#include <functional>
#include <string_view>
#include <vector>

namespace kaibench::platform {

using MemoryQueryFn = std::function<MemoryQuerySpan(std::uint64_t address)>;

enum class PageCheck {
    Ok,
    IntegrityFailed,
    Cancelled,
};

struct AllocationBlock {
    bool ok{false};
    void* ptr{nullptr};
    std::uint32_t raw_result{0};
};

/// Injectable allocate / touch / release seam. Empty callbacks use aligned_alloc.
/// The ladder never calls svcSetHeapSize and never changes the loader heap.
struct AllocationProbeConfig {
    std::uint64_t cap_bytes{kHostAllocationDefaultCapBytes};
    std::uint64_t alignment_bytes{kHostAllocationDefaultAlignment};
    std::optional<std::uint64_t> remaining_budget_bytes{};
    /// Empty selects 16, 32, 64, 128, 256, 512, 1024 MiB, clamped by the preflight ceiling.
    std::vector<std::uint64_t> steps{};
    std::function<AllocationBlock(std::uint64_t bytes, std::uint64_t alignment)> allocate{};
    std::function<void(void* ptr, std::uint64_t bytes)> release{};
    std::function<PageCheck(void* ptr, std::uint64_t bytes)> verify{};
    std::function<bool()> cancelled{};
};

[[nodiscard]] const char* allocation_capability_status_id(AllocationCapabilityStatus status) noexcept;
[[nodiscard]] bool parse_allocation_capability_status(std::string_view text,
                                                      AllocationCapabilityStatus& out) noexcept;
[[nodiscard]] bool is_known_console_generation(std::string_view generation) noexcept;
[[nodiscard]] bool is_allowed_allocation_alignment(std::uint64_t alignment) noexcept;
[[nodiscard]] std::optional<std::string> format_program_id_hex(std::uint64_t program_id);

/// One bounded svcQueryMemory traversal. Regions are intersections of that walk.
/// A truncated or failed walk is never reported as a complete success.
[[nodiscard]] AddressSpaceMeasurement measure_address_space(const MemoryQueryFn& query,
                                                            AddressSpaceWalkConfig config = {});

/// Process-wide half of measure_address_space.
[[nodiscard]] HostAddressSpace walk_address_space(const MemoryQueryFn& query,
                                                  AddressSpaceWalkConfig config = {});

[[nodiscard]] HostSnapshot unavailable_host_snapshot(std::string_view source);
[[nodiscard]] HostObservation unavailable_host_observation(std::string_view reason);
[[nodiscard]] HostObservation observation_from_probes(const SystemProbeSnapshot& snap);
[[nodiscard]] HostGraphicsObservation graphics_from_probes(const SystemProbeSnapshot& snap);
void apply_profile_context(HostProfile& profile,
                           const SystemProbeSnapshot& snap,
                           std::string_view build_version,
                           const HostObservation& post);

[[nodiscard]] HostAllocationCapability run_bounded_allocation_probe(const AllocationProbeConfig& config);

/// One aligned_alloc, page touch, and free. Rejects sizes above the software cap.
[[nodiscard]] HostAllocationCapability host_anonymous_mapping_attempt(std::uint64_t bytes,
                                                                     std::uint64_t alignment);

[[nodiscard]] HostAllocationCapability allocation_not_tested();

#if defined(KAIBENCH_TARGET_NS2)
/// `query_title` reads control data. Startup collection passes false so it stays svc-only.
[[nodiscard]] HostObservation collect_device_host_observation(bool query_title);
#endif

}  // namespace kaibench::platform
