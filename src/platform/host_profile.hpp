#pragma once

#include "bench/types.hpp"

#include <functional>
#include <string_view>

namespace kaibench::platform {

using MemoryQueryFn = std::function<MemoryQuerySpan(std::uint64_t address)>;

[[nodiscard]] const char* allocation_capability_status_id(AllocationCapabilityStatus status) noexcept;
[[nodiscard]] bool parse_allocation_capability_status(std::string_view text,
                                                      AllocationCapabilityStatus& out) noexcept;
[[nodiscard]] bool is_known_console_generation(std::string_view generation) noexcept;
[[nodiscard]] std::optional<std::string> format_program_id_hex(std::uint64_t program_id);

/// Pure address-space walk. `type == 0` is unmapped. Does not map or allocate.
[[nodiscard]] HostAddressSpace walk_address_space(const MemoryQueryFn& query,
                                                  AddressSpaceWalkConfig config = {});

[[nodiscard]] HostSnapshot unavailable_host_snapshot(std::string_view source);
[[nodiscard]] HostObservation unavailable_host_observation(std::string_view reason);
[[nodiscard]] HostObservation observation_from_probes(const SystemProbeSnapshot& snap);

/// POSIX anonymous mmap then munmap. Not called by the read-only scan.
/// On the console target this returns `unavailable` so a missing hook cannot pretend to map.
[[nodiscard]] HostAllocationCapability host_anonymous_mapping_attempt(std::uint64_t bytes,
                                                                     std::uint64_t alignment);

[[nodiscard]] HostAllocationCapability allocation_not_tested();

#if defined(KAIBENCH_TARGET_NS2)
/// `query_title` reads control data. Startup collection passes false so it stays svc-only.
[[nodiscard]] HostObservation collect_device_host_observation(bool query_title);

/// Opt-in `aligned_alloc` then `free`. Allocator capacity, not `svcMapPhysicalMemory`.
[[nodiscard]] HostAllocationCapability device_allocation_attempt(std::uint64_t bytes,
                                                                std::uint64_t alignment);
#endif

}  // namespace kaibench::platform
