#pragma once

// Include only after kaibench::bench::StructuredError is complete.

#include "platform/system_probes.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kaibench::platform {

/// Software measurement parameters. Not hardware limits and not another title's requirements.
inline constexpr std::uint64_t kHostAddressAlignmentBytes = 2ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kHostAddressMarginBytes = 0ULL;
inline constexpr std::uint32_t kHostAddressMaxSpans = 4096U;

/// Opt-in allocation ceiling. The read-only scan does not allocate.
inline constexpr std::uint64_t kHostAllocationDefaultCapBytes = 1024ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kHostAllocationSafetyFloorBytes = 128ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kHostAllocationDefaultAlignment = 64ULL * 1024ULL;
inline constexpr std::uint64_t kHostAllocationPageBytes = 4096ULL;
inline constexpr std::uint64_t kHostAllocationProbeMaxBytes = kHostAllocationDefaultCapBytes;
inline constexpr std::uint64_t kHostAllocationLargeAlignment = 2ULL * 1024ULL * 1024ULL;
inline constexpr std::uint64_t kHostAllocationPoolReserveBytes = 4ULL * 1024ULL * 1024ULL;

/// One kernel memory region, or the whole process address space clipped to that region.
/// `probe_complete` is false when the bounds or the walk did not cover the region.
/// Virtual spans are not physical capacity and not mapping permission.
struct HostVirtualRegion {
    ProbeStatus status{ProbeStatus::Unavailable};
    std::uint32_t raw_result{0};
    std::optional<std::uint64_t> base{};
    std::optional<std::uint64_t> size{};
    std::optional<std::uint64_t> mapped_bytes{};
    std::optional<std::uint64_t> unmapped_bytes{};
    std::optional<std::uint64_t> largest_contiguous_unmapped_bytes{};
    std::optional<std::uint64_t> aligned_free_span_bytes{};
    std::optional<std::uint32_t> unmapped_span_count{};
    std::uint64_t alignment_bytes{kHostAddressAlignmentBytes};
    std::uint64_t margin_bytes{kHostAddressMarginBytes};
    // Legacy reports may omit the aligned-span parameters.
    bool alignment_parameters_known{true};
    bool probe_complete{false};
};

struct HostAddressSpace {
    ProbeStatus status{ProbeStatus::Unavailable};
    std::uint32_t raw_result{0};
    std::optional<std::uint64_t> total_bytes{};
    std::optional<std::uint64_t> mapped_bytes{};
    std::optional<std::uint64_t> unmapped_bytes{};
    std::optional<std::uint64_t> largest_contiguous_unmapped_bytes{};
    std::optional<std::uint64_t> aligned_free_span_bytes{};
    std::optional<std::uint32_t> unmapped_span_count{};
    std::uint64_t alignment_bytes{kHostAddressAlignmentBytes};
    std::uint64_t margin_bytes{kHostAddressMarginBytes};
    bool probe_complete{false};
    /// Walker diagnostic. Not serialized.
    std::uint32_t spans_visited{0};
};

/// Limit and current value of one LimitableResource, guarded by separate SVC hints.
struct HostKernelLimit {
    ProbeValue<std::uint64_t> limit{};
    ProbeValue<std::uint64_t> current{};
};

struct HostSnapshot {
    /// Process memory budget from InfoType_TotalMemorySize. Not installed RAM.
    ProbeValue<std::uint64_t> physical_memory_bytes{};
    ProbeValue<std::uint64_t> physical_memory_used_bytes{};
    ProbeValue<std::uint64_t> physical_memory_remaining_bytes{};
    ProbeValue<std::uint64_t> non_system_memory_bytes{};
    ProbeValue<std::uint64_t> non_system_memory_used_bytes{};
    ProbeValue<std::uint64_t> heap_override_bytes{};
    ProbeValue<std::uint64_t> allocator_total_bytes{};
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
    ProbeValue<std::uint32_t> core_count{};
    ProbeValue<std::int32_t> preferred_core{};
    ProbeValue<std::uint64_t> affinity_mask{};
    ProbeValue<std::uint64_t> priority_mask{};
    HostKernelLimit thread_limit{};
    HostKernelLimit event_limit{};
    HostKernelLimit transfer_memory_limit{};
    HostKernelLimit session_limit{};
    HostKernelLimit memory_limit{};
};

/// Outcome of the opt-in allocation ladder. `not_tested` means the read-only scan did not call it.
enum class AllocationCapabilityStatus {
    NotTested,
    Ok,
    Failed,
    Unavailable,
    Cancelled,
    IntegrityFailed,
};

struct HostAllocationCapability {
    bool tested{false};
    AllocationCapabilityStatus status{AllocationCapabilityStatus::NotTested};
    /// Configured ceiling. Not the largest size that succeeded.
    std::optional<std::uint64_t> requested_bytes{};
    /// Legacy field. The allocation ladder does not test physical mapping.
    std::optional<std::uint64_t> mapped_bytes{};
    std::optional<std::uint64_t> last_attempted_bytes{};
    /// Largest successful aligned_alloc request, including blocks with incomplete page checks.
    std::optional<std::uint64_t> largest_reserved_bytes{};
    /// Largest request whose page-touch readback passed and whose block was released.
    std::optional<std::uint64_t> largest_verified_bytes{};
    std::optional<std::uint64_t> safety_reserve_bytes{};
    std::optional<std::uint64_t> alignment_pool_safety_reserve_bytes{};
    /// Most recent preflight ceiling, before rounding down to ladder steps.
    std::optional<std::uint64_t> preflight_ceiling_bytes{};
    std::uint64_t alignment_bytes{0};
    std::uint32_t raw_result{0};
    std::string stop_reason{"not_tested"};
    std::string detail{};
};

/// Read-only graphics and runtime capability notes. EGL, JIT, and the hardware
/// decoder stay unsupported or not_tested unless a pinned SDK probe already ran.
struct HostGraphicsObservation {
    std::string vulkan_status{"not_tested"};
    std::string device_name{};
    std::string driver_name{};
    std::string driver_info{};
    std::optional<std::uint32_t> queue_family_count{};
    std::optional<std::uint32_t> api_version{};
    std::optional<std::uint32_t> extension_count{};
    std::optional<std::uint64_t> device_local_bytes{};
    std::optional<std::uint64_t> device_local_budget_bytes{};
    std::string memory_budget_status{"not_tested"};
    std::string features{};
    std::string egl_gles_status{"unsupported"};
    std::string jit_status{"not_tested"};
    std::string video_decoder_status{"not_tested"};
};

/// Read-only host resource profile. A populated profile is not an application compatibility claim.
struct HostProfile {
    std::string profile_version{"2"};
    std::optional<std::string> program_id{};
    std::string title_name{"unknown"};
    std::string title_identity_status{"unknown"};
    std::string application_version{"unknown"};
    std::string application_version_status{"unknown"};
    std::string launch_context{"unknown"};
    std::string launch_context_status{"unknown"};
    std::string hos_version{"unknown"};
    std::string hos_version_status{"unknown"};
    std::string hen_identity{"unknown"};
    std::string hen_identity_status{"unknown"};
    std::string loader_identity{"unknown"};
    std::string loader_identity_status{"unknown"};
    std::string kaibench_build_version{"unknown"};
    std::string kaibench_build_status{"unknown"};
    /// Donor modules and the jailbreak bootstrap entrypoint are not inferred.
    std::string donor_modules_status{"not_tested"};
    std::string bootstrap_entrypoint_status{"not_tested"};
    /// `ns2` or `ns1` is the KaiBench build target or an explicitly recorded label.
    /// It is never inferred from Program ID.
    std::string console_generation{"unknown"};
    /// True only when the on-device process collected the snapshot. Not a hardware qualification.
    bool is_real_hardware{false};
    HostSnapshot startup{};
    HostSnapshot post_init{};
    /// post_init used minus startup used, when both observations succeeded.
    ProbeValue<std::uint64_t> kaibench_footprint_bytes{};
    std::vector<HostSnapshot> later_snapshots{};
    HostGraphicsObservation graphics{};
    std::vector<kaibench::bench::StructuredError> syscall_observations{};
    std::vector<kaibench::bench::StructuredError> service_observations{};
    std::optional<HostAllocationCapability> allocation_capability{};
};

struct HostObservation {
    HostSnapshot snapshot{};
    std::optional<std::string> program_id{};
    std::string title_name{"unknown"};
    std::string title_identity_status{"unknown"};
    std::string application_version{"unknown"};
    std::string application_version_status{"unknown"};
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

/// Bounds supplied by the caller. The walker does not query InfoType itself.
struct RegionBounds {
    bool present{false};
    ProbeStatus status{ProbeStatus::Unavailable};
    std::uint32_t raw_result{0};
    std::uint64_t base{0};
    std::uint64_t size{0};
};

struct AddressSpaceWalkConfig {
    std::uint64_t space_limit{0};
    std::uint64_t alignment_bytes{kHostAddressAlignmentBytes};
    std::uint64_t margin_bytes{kHostAddressMarginBytes};
    std::uint32_t max_spans{kHostAddressMaxSpans};
    RegionBounds stack{};
    RegionBounds alias{};
    RegionBounds heap{};
    RegionBounds aslr{};
};

struct AddressSpaceMeasurement {
    HostAddressSpace process{};
    HostVirtualRegion stack{};
    HostVirtualRegion alias{};
    HostVirtualRegion heap{};
    HostVirtualRegion aslr{};
};

}  // namespace kaibench::platform
