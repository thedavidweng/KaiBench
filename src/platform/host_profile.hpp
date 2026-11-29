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

struct AllocationBudget {
    std::optional<std::uint64_t> allocator_free_bytes{};
    /// Free non-arena pages when the selected alignment requires the libounce page pool.
    std::optional<std::uint64_t> alignment_pool_free_bytes{};
};

/// Injectable allocate / touch / release seam. Empty callbacks use aligned_alloc.
/// The ladder never calls svcSetHeapSize and never changes the loader heap.
struct AllocationProbeConfig {
    std::uint64_t cap_bytes{kHostAllocationDefaultCapBytes};
    std::uint64_t alignment_bytes{kHostAllocationDefaultAlignment};
    std::function<AllocationBudget()> observe_budget{};
    /// Empty selects powers of two from 2 MiB through the configured ceiling.
    std::vector<std::uint64_t> steps{};
    std::function<AllocationBlock(std::uint64_t bytes, std::uint64_t alignment)> allocate{};
    std::function<void(void* ptr, std::uint64_t bytes)> release{};
    std::function<PageCheck(void* ptr, std::uint64_t bytes)> verify{};
    std::function<bool()> cancelled{};
};

// The two resource queries have separate loader hints and Results.
template <typename Query>
[[nodiscard]] HostKernelLimit observe_host_kernel_limit(
    bool limit_hinted, bool current_hinted, const ProbeValue<std::uint64_t>& handle, Query query) {
    const auto observe = [&](bool hinted, bool current, const char* hint_name, const char* svc_name) {
        using Probe = ProbeValue<std::uint64_t>;
        if (!hinted) {
            return Probe::failed(ProbeStatus::Unsupported, 0U, hint_name, "SVC not hinted");
        }
        if (!handle.ok()) {
            return handle;
        }
        const auto [result, value] = query(current, *handle.value);
        if (result != 0U || value < 0) {
            return Probe::failed(ProbeStatus::Failed, result, svc_name,
                                 result != 0U ? "Resource query failed" : "Negative resource value");
        }
        return Probe::ok(static_cast<std::uint64_t>(value), svc_name);
    };
    return {
        observe(limit_hinted, false, "envIsSyscallHinted(0x30)", "svcGetResourceLimitLimitValue"),
        observe(current_hinted, true, "envIsSyscallHinted(0x31)", "svcGetResourceLimitCurrentValue"),
    };
}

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

[[nodiscard]] HostAllocationCapability allocation_not_tested();

#if defined(KAIBENCH_TARGET_NS2)
[[nodiscard]] AllocationBudget observe_device_allocation_budget(std::uint64_t alignment);
/// `query_title` reads control data. Startup collection passes false so it stays svc-only.
[[nodiscard]] HostObservation collect_device_host_observation(bool query_title);
#endif

}  // namespace kaibench::platform
