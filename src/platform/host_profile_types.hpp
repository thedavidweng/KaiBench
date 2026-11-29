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

/// Prerequisite vocabulary for the Chromium-NX profile. Distinct from AllocationCapabilityStatus.
enum class ChromiumNxStatus {
    Satisfied,
    NotSatisfied,
    Unknown,
    NotTested,
};

enum class ChromiumNxCapacity {
    PhysicalMemory,
    Allocator,
    VirtualAddressSpace,
    ApiMapping,
};

struct ChromiumNxPrerequisite {
    std::string id{};
    ChromiumNxCapacity capacity{ChromiumNxCapacity::PhysicalMemory};
    ChromiumNxStatus status{ChromiumNxStatus::NotTested};
    std::optional<std::string> source_symbol{};
    std::optional<std::uint64_t> source_bytes{};
    std::optional<std::uint64_t> observed_bytes{};
    std::string detail{};
};

/// Basename, size, and digest of an attached log. The log body is not stored or parsed.
struct ChromiumNxDiagnosticLog {
    std::string sha256{};
    std::uint64_t byte_size{0};
    std::string filename{};
};

/// Versioned evaluation of pinned chromium-nx source requirements against one Host Profile.
/// `overall_compatibility` stays `not_claimed`. A passing prerequisite is not an app compatibility claim.
struct ChromiumNxEvaluation {
    std::string profile_version{"1"};
    std::string upstream_repository{"https://github.com/shodowlo/chromium-nx"};
    std::string upstream_path{"gx/host_nx.c"};
    std::string upstream_commit{"b76cc0ac638311e4b73c84c3e06bef0f3fac0eed"};
    std::string source_sha256{"4035244f704460ea02861ed8422d2e8fb5f04e3e01d715cc2ea3333eebcb84df"};
    std::string applies_to{"ns2"};
    std::string overall_compatibility{"not_claimed"};
    std::string launch_outcome{"untested"};
    std::vector<ChromiumNxPrerequisite> prerequisites{};
    std::optional<ChromiumNxDiagnosticLog> diagnostic_log{};
};

/// Manual record supplied beside a scan. It does not change prerequisite statuses.
struct ChromiumNxManualRecord {
    std::string launch_outcome{"untested"};
    std::optional<ChromiumNxDiagnosticLog> diagnostic_log{};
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
    /// Present when this profile was evaluated against the pinned chromium-nx requirements.
    /// Omitted on older reports. Not an application compatibility claim.
    std::optional<ChromiumNxEvaluation> chromium_nx{};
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
