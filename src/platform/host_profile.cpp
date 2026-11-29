#include "platform/host_profile.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>

#if !defined(KAIBENCH_TARGET_NS2)
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace kaibench::platform {
namespace {

bool add_u64(std::uint64_t a, std::uint64_t b, std::uint64_t& out) noexcept {
    if (a > std::numeric_limits<std::uint64_t>::max() - b) {
        return false;
    }
    out = a + b;
    return true;
}

bool align_up_u64(std::uint64_t value, std::uint64_t alignment, std::uint64_t& out) noexcept {
    if (alignment <= 1ULL) {
        out = value;
        return true;
    }
    const std::uint64_t rem = value % alignment;
    if (rem == 0ULL) {
        out = value;
        return true;
    }
    return add_u64(value, alignment - rem, out);
}

std::uint64_t aligned_free_in_span(std::uint64_t base,
                                   std::uint64_t size,
                                   std::uint64_t alignment,
                                   std::uint64_t margin) noexcept {
    if (size == 0ULL || margin > (size / 2ULL)) {
        return 0ULL;
    }
    std::uint64_t usable_begin = 0ULL;
    std::uint64_t usable_end = 0ULL;
    if (!add_u64(base, margin, usable_begin)) {
        return 0ULL;
    }
    const std::uint64_t span_end_ok = size >= margin;
    if (!span_end_ok) {
        return 0ULL;
    }
    const std::uint64_t end_with_margin = size - margin;
    if (!add_u64(base, end_with_margin, usable_end) || usable_end <= usable_begin) {
        return 0ULL;
    }
    std::uint64_t aligned = 0ULL;
    if (!align_up_u64(usable_begin, alignment == 0ULL ? 1ULL : alignment, aligned) ||
        aligned >= usable_end) {
        return 0ULL;
    }
    return usable_end - aligned;
}

ProbeValue<std::uint64_t> unavailable_u64(std::string_view source) {
    return ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Unavailable, 0U, std::string(source), "");
}

}  // namespace

const char* allocation_capability_status_id(AllocationCapabilityStatus status) noexcept {
    switch (status) {
        case AllocationCapabilityStatus::NotTested:
            return "not_tested";
        case AllocationCapabilityStatus::Ok:
            return "ok";
        case AllocationCapabilityStatus::Failed:
            return "failed";
        case AllocationCapabilityStatus::Unavailable:
            return "unavailable";
    }
    return "unavailable";
}

bool parse_allocation_capability_status(std::string_view text,
                                        AllocationCapabilityStatus& out) noexcept {
    if (text == "not_tested") {
        out = AllocationCapabilityStatus::NotTested;
        return true;
    }
    if (text == "ok") {
        out = AllocationCapabilityStatus::Ok;
        return true;
    }
    if (text == "failed") {
        out = AllocationCapabilityStatus::Failed;
        return true;
    }
    if (text == "unavailable") {
        out = AllocationCapabilityStatus::Unavailable;
        return true;
    }
    return false;
}

bool is_known_console_generation(std::string_view generation) noexcept {
    return generation == "unknown" || generation == "ns1" || generation == "ns2";
}

std::optional<std::string> format_program_id_hex(std::uint64_t program_id) {
    char buf[19];
    std::snprintf(buf, sizeof(buf), "0x%016llX", static_cast<unsigned long long>(program_id));
    return std::string(buf);
}

HostAddressSpace walk_address_space(const MemoryQueryFn& query, AddressSpaceWalkConfig config) {
    HostAddressSpace out{};
    out.alignment_bytes = config.alignment_bytes == 0ULL ? 1ULL : config.alignment_bytes;
    out.margin_bytes = config.margin_bytes;
    if (!query) {
        out.status = ProbeStatus::Unavailable;
        return out;
    }

    const std::uint32_t max_spans = config.max_spans == 0U ? kHostAddressMaxSpans : config.max_spans;
    std::uint64_t cursor = 0ULL;
    std::uint64_t mapped = 0ULL;
    std::uint64_t unmapped = 0ULL;
    std::uint64_t largest_unmapped = 0ULL;
    std::uint64_t best_aligned = 0ULL;
    bool failed = false;
    std::uint32_t fail_rc = 0U;
    bool saw_span = false;

    while (out.spans_visited < max_spans) {
        if (config.space_limit != 0ULL && cursor >= config.space_limit) {
            break;
        }
        const MemoryQuerySpan span = query(cursor);
        if (!span.ok || span.size == 0ULL) {
            if (!span.ok) {
                failed = true;
                fail_rc = span.raw_result;
            }
            break;
        }
        if (span.address > cursor) {
            failed = true;
            break;
        }
        std::uint64_t region_end = 0ULL;
        if (!add_u64(span.address, span.size, region_end) || region_end <= cursor) {
            failed = true;
            break;
        }
        std::uint64_t piece_end = region_end;
        if (config.space_limit != 0ULL && piece_end > config.space_limit) {
            piece_end = config.space_limit;
        }
        if (piece_end <= cursor) {
            break;
        }
        const std::uint64_t piece = piece_end - cursor;
        const bool is_unmapped = span.type == 0U;
        if (is_unmapped) {
            unmapped += piece;
            if (piece > largest_unmapped) {
                largest_unmapped = piece;
            }
            const std::uint64_t aligned =
                aligned_free_in_span(cursor, piece, out.alignment_bytes, out.margin_bytes);
            if (aligned > best_aligned) {
                best_aligned = aligned;
            }
        } else {
            mapped += piece;
        }
        saw_span = true;
        ++out.spans_visited;
        cursor = piece_end;
        if (config.space_limit != 0ULL && cursor >= config.space_limit) {
            break;
        }
    }

    if (out.spans_visited >= max_spans &&
        (config.space_limit == 0ULL || cursor < config.space_limit)) {
        failed = true;
    }

    if (!saw_span) {
        out.status = failed ? ProbeStatus::Failed : ProbeStatus::Ok;
        out.raw_result = fail_rc;
        if (!failed) {
            out.total_bytes = 0ULL;
            out.mapped_bytes = 0ULL;
            out.unmapped_bytes = 0ULL;
            out.largest_contiguous_unmapped_bytes = 0ULL;
            out.aligned_free_span_bytes = 0ULL;
        }
        return out;
    }

    out.total_bytes = mapped + unmapped;
    out.mapped_bytes = mapped;
    out.unmapped_bytes = unmapped;
    out.largest_contiguous_unmapped_bytes = largest_unmapped;
    out.aligned_free_span_bytes = best_aligned;
    out.status = failed ? ProbeStatus::Failed : ProbeStatus::Ok;
    out.raw_result = fail_rc;
    return out;
}

HostSnapshot unavailable_host_snapshot(std::string_view source) {
    HostSnapshot snap{};
    snap.physical_memory_bytes = unavailable_u64(source);
    snap.physical_memory_used_bytes = unavailable_u64(source);
    snap.allocator_free_bytes = unavailable_u64(source);
    snap.allocator_largest_free_block_bytes = ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Unsupported, 0U, std::string(source), "Largest free block was not queried");
    snap.kernel_resource_limit = unavailable_u64(source);
    snap.kernel_resource_used = unavailable_u64(source);
    snap.available_thread_count = ProbeValue<std::uint32_t>::failed(
        ProbeStatus::Unavailable, 0U, std::string(source), "");
    snap.core_mask = unavailable_u64(source);
    snap.priority_mask = unavailable_u64(source);
    const std::string src(source);
    for (HostVirtualRegion* region : {&snap.stack, &snap.alias, &snap.heap, &snap.aslr}) {
        region->status = ProbeStatus::Unavailable;
        region->raw_result = 0U;
    }
    snap.address_space.status = ProbeStatus::Unavailable;
    snap.address_space.alignment_bytes = kHostAddressAlignmentBytes;
    snap.address_space.margin_bytes = kHostAddressMarginBytes;
    (void)src;
    return snap;
}

HostObservation unavailable_host_observation(std::string_view reason) {
    HostObservation obs{};
    obs.snapshot = unavailable_host_snapshot("host_profile");
    obs.title_name = "unknown";
    obs.title_identity_status = "unknown";
    obs.service_observations.push_back(
        {"host_profile", "UNAVAILABLE", std::string(reason), "host_profile"});
    return obs;
}

HostObservation observation_from_probes(const SystemProbeSnapshot& snap) {
    HostObservation obs = unavailable_host_observation(
        "Host build has no Horizon services");
    obs.snapshot.physical_memory_bytes = snap.total_memory_bytes;
    obs.snapshot.physical_memory_used_bytes = snap.used_memory_bytes;
    obs.snapshot.allocator_free_bytes = snap.allocator_free_bytes;
    obs.snapshot.allocator_largest_free_block_bytes = snap.allocator_largest_free_block_bytes;
    obs.snapshot.core_mask = snap.allowed_core_mask;
    if (snap.program_id.ok()) {
        obs.program_id = format_program_id_hex(*snap.program_id.value);
    }
    obs.syscall_observations.push_back(
        {"syscall",
         "UNAVAILABLE",
         "Host build has no svcGetInfo",
         "svcGetInfo"});
    return obs;
}

HostAllocationCapability allocation_not_tested() {
    HostAllocationCapability cap{};
    cap.tested = false;
    cap.status = AllocationCapabilityStatus::NotTested;
    return cap;
}

HostAllocationCapability host_anonymous_mapping_attempt(std::uint64_t bytes,
                                                        std::uint64_t alignment) {
    HostAllocationCapability cap{};
    cap.tested = true;
    cap.requested_bytes = bytes;
#if defined(KAIBENCH_TARGET_NS2)
    (void)alignment;
    cap.status = AllocationCapabilityStatus::Unavailable;
    cap.raw_result = 0U;
    return cap;
#else
    if (bytes == 0ULL || bytes > kHostAllocationProbeMaxBytes || alignment == 0ULL ||
        alignment > bytes) {
        cap.status = AllocationCapabilityStatus::Failed;
        cap.raw_result = static_cast<std::uint32_t>(EINVAL);
        return cap;
    }
    void* mapped = ::mmap(nullptr,
                          static_cast<std::size_t>(bytes),
                          PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANON,
                          -1,
                          0);
    if (mapped == MAP_FAILED) {
        cap.status = AllocationCapabilityStatus::Failed;
        cap.raw_result = static_cast<std::uint32_t>(errno);
        return cap;
    }
    cap.status = AllocationCapabilityStatus::Ok;
    cap.mapped_bytes = bytes;
    cap.raw_result = 0U;
    ::munmap(mapped, static_cast<std::size_t>(bytes));
    return cap;
#endif
}

}  // namespace kaibench::platform
