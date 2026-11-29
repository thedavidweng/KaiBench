#pragma once

// Include only after kaibench::bench::StructuredError is complete.

#include "platform/system_probes.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kaibench::platform {

/// Software measurement parameters for the address-space walk. Not hardware limits.
inline constexpr std::uint64_t kHostAddressAlignmentBytes = 2ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kHostAddressMarginBytes = 0ULL;
inline constexpr std::uint32_t kHostAddressMaxSpans = 4096U;

/// Software cap for the opt-in allocation attempt. Not a hardware limit.
inline constexpr std::uint64_t kHostAllocationProbeMaxBytes = 16ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kHostProfileMapTestBytes = 1ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kHostProfileMapTestAlignment = 4096ULL;

struct HostVirtualRegion {
    ProbeStatus status{ProbeStatus::Unavailable};
    std::uint32_t raw_result{0};
    std::optional<std::uint64_t> base{};
    std::optional<std::uint64_t> size{};
};

struct HostAddressSpace {
    ProbeStatus status{ProbeStatus::Unavailable};
    std::uint32_t raw_result{0};
    std::optional<std::uint64_t> total_bytes{};
    std::optional<std::uint64_t> mapped_bytes{};
    std::optional<std::uint64_t> unmapped_bytes{};
    std::optional<std::uint64_t> largest_contiguous_unmapped_bytes{};
    std::optional<std::uint64_t> aligned_free_span_bytes{};
    std::uint64_t alignment_bytes{kHostAddressAlignmentBytes};
    std::uint64_t margin_bytes{kHostAddressMarginBytes};
    std::uint32_t spans_visited{0};
};

struct HostSnapshot {
    ProbeValue<std::uint64_t> physical_memory_bytes{};
    ProbeValue<std::uint64_t> physical_memory_used_bytes{};
    ProbeValue<std::uint64_t> allocator_free_bytes{};
    ProbeValue<std::uint64_t> allocator_largest_free_block_bytes{};
    HostVirtualRegion stack{};
    HostVirtualRegion alias{};
    HostVirtualRegion heap{};
    HostVirtualRegion aslr{};
    HostAddressSpace address_space{};
    ProbeValue<std::uint64_t> kernel_resource_limit{};
    ProbeValue<std::uint64_t> kernel_resource_used{};
    ProbeValue<std::uint32_t> available_thread_count{};
    ProbeValue<std::uint64_t> core_mask{};
    ProbeValue<std::uint64_t> priority_mask{};
};

/// Outcome of the opt-in attempt. `not_tested` means the read-only scan did not call it.
enum class AllocationCapabilityStatus {
    NotTested,
    Ok,
    Failed,
    Unavailable,
};

struct HostAllocationCapability {
    bool tested{false};
    AllocationCapabilityStatus status{AllocationCapabilityStatus::NotTested};
    std::optional<std::uint64_t> requested_bytes{};
    std::optional<std::uint64_t> mapped_bytes{};
    std::uint32_t raw_result{0};
};

/// Read-only host resource profile. A populated profile is not an application compatibility claim.
struct HostProfile {
    std::string profile_version{"1"};
    std::optional<std::string> program_id{};
    std::string title_name{"unknown"};
    std::string title_identity_status{"unknown"};
    /// `ns2` or `ns1` is the KaiBench build target or an explicitly recorded label.
    /// It is never inferred from Program ID. `unknown` is not evidence of a generation.
    std::string console_generation{"unknown"};
    /// True only when the on-device process collected the snapshot. Not a hardware qualification.
    bool is_real_hardware{false};
    HostSnapshot startup{};
    HostSnapshot post_init{};
    std::vector<kaibench::bench::StructuredError> syscall_observations{};
    std::vector<kaibench::bench::StructuredError> service_observations{};
    std::optional<HostAllocationCapability> allocation_capability{};
};

struct HostObservation {
    HostSnapshot snapshot{};
    std::optional<std::string> program_id{};
    std::string title_name{"unknown"};
    std::string title_identity_status{"unknown"};
    std::vector<kaibench::bench::StructuredError> syscall_observations{};
    std::vector<kaibench::bench::StructuredError> service_observations{};
};

struct MemoryQuerySpan {
    bool ok{false};
    std::uint64_t address{0};
    std::uint64_t size{0};
    std::uint32_t type{0};
    std::uint32_t perm{0};
    std::uint32_t raw_result{0};
};

struct AddressSpaceWalkConfig {
    std::uint64_t space_limit{0};
    std::uint64_t alignment_bytes{kHostAddressAlignmentBytes};
    std::uint64_t margin_bytes{kHostAddressMarginBytes};
    std::uint32_t max_spans{kHostAddressMaxSpans};
};

}  // namespace kaibench::platform
