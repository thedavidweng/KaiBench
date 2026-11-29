#include "platform/chromium_nx_profile.hpp"

#include "bench/cpu_workloads.hpp"

#include <filesystem>
#include <fstream>
#include <utility>
#include <vector>

namespace kaibench::platform {

namespace {

constexpr const char* kNotAppliedDetail =
    "Switch 2 chromium-nx source constants are not applied when console_generation is not ns2.";
constexpr const char* kOptInApis = "aligned_alloc or mmap";

std::string coerce_launch_outcome(std::string_view launch) {
    if (launch == "launched" || launch == "failed" || launch == "untested") {
        return std::string(launch);
    }
    return "untested";
}

std::optional<std::uint64_t> ok_u64(const ProbeValue<std::uint64_t>& probe) {
    if (!probe.ok()) {
        return std::nullopt;
    }
    return probe.value;
}

ChromiumNxPrerequisite make_row(std::size_t index, ChromiumNxStatus status, std::string detail) {
    ChromiumNxPrerequisite row{};
    row.id = kChromiumNxPrerequisiteIds[index];
    row.capacity = chromium_nx_capacity_at(index);
    row.status = status;
    row.detail = std::move(detail);
    return row;
}

void set_source(ChromiumNxPrerequisite& row,
                const char* symbol,
                std::optional<std::uint64_t> source_bytes,
                std::optional<std::uint64_t> observed_bytes) {
    row.source_symbol = symbol;
    row.source_bytes = source_bytes;
    row.observed_bytes = observed_bytes;
}

ChromiumNxEvaluation base_evaluation(std::string_view launch) {
    ChromiumNxEvaluation eval{};
    eval.profile_version = "1";
    eval.upstream_repository = kChromiumNxRepository;
    eval.upstream_path = kChromiumNxPath;
    eval.upstream_commit = kChromiumNxCommit;
    eval.source_sha256 = kChromiumNxSourceSha256;
    eval.applies_to = "ns2";
    eval.overall_compatibility = "not_claimed";
    eval.launch_outcome = coerce_launch_outcome(launch);
    eval.prerequisites.reserve(kChromiumNxPrerequisiteCount);
    return eval;
}

void append_not_applied(ChromiumNxEvaluation& eval) {
    for (std::size_t i = 0; i < kChromiumNxPrerequisiteCount; ++i) {
        eval.prerequisites.push_back(make_row(i, ChromiumNxStatus::NotTested, kNotAppliedDetail));
    }
}

ChromiumNxPrerequisite physical_total_row(const HostSnapshot& snap) {
    ChromiumNxPrerequisite row = make_row(
        0,
        ChromiumNxStatus::Unknown,
        "HOST_HEAP is the upstream heap-override size. This probe is physical memory capacity, which that override does not measure. A passing check is not a guest mapping.");
    const auto total = ok_u64(snap.physical_memory_bytes);
    if (total.has_value()) {
        row.status = *total > kChromiumNxHostHeapBytes ? ChromiumNxStatus::Satisfied
                                                       : ChromiumNxStatus::NotSatisfied;
    }
    set_source(row, "HOST_HEAP", kChromiumNxHostHeapBytes, total);
    return row;
}

ChromiumNxPrerequisite physical_remaining_row(const HostSnapshot& snap) {
    ChromiumNxPrerequisite row = make_row(
        1,
        ChromiumNxStatus::Unknown,
        "PHYSICAL_LOW is an upstream source threshold on remaining physical memory from svcGetInfo. It is not an official hardware limit.");
    const auto total = ok_u64(snap.physical_memory_bytes);
    const auto used = ok_u64(snap.physical_memory_used_bytes);
    std::optional<std::uint64_t> remaining{};
    if (total.has_value() && used.has_value() && *used <= *total) {
        remaining = *total - *used;
        row.status = *remaining >= kChromiumNxPhysicalLowBytes ? ChromiumNxStatus::Satisfied
                                                               : ChromiumNxStatus::NotSatisfied;
    }
    set_source(row, "PHYSICAL_LOW", kChromiumNxPhysicalLowBytes, remaining);
    return row;
}

ChromiumNxPrerequisite allocator_free_row(const HostSnapshot& snap) {
    ChromiumNxPrerequisite row = make_row(
        2,
        ChromiumNxStatus::Unknown,
        "This check uses the allocator free-byte observation only. The upstream source calls memalign. This check does not call memalign.");
    const auto free_bytes = ok_u64(snap.allocator_free_bytes);
    if (free_bytes.has_value()) {
        row.status = *free_bytes >= kChromiumNxImagePoolFloorBytes ? ChromiumNxStatus::Satisfied
                                                                   : ChromiumNxStatus::NotSatisfied;
    }
    set_source(row, "IMAGE_POOL_FLOOR", kChromiumNxImagePoolFloorBytes, free_bytes);
    return row;
}

ChromiumNxPrerequisite image_pool_row() {
    ChromiumNxPrerequisite row = make_row(
        3,
        ChromiumNxStatus::NotTested,
        "KaiBench does not call memalign(GX_PAGE, IMAGE_POOL). The opt-in test is a different API and is capped at 16 MiB, below the 256 MiB floor.");
    set_source(row, "memalign", kChromiumNxImagePoolBytes, std::nullopt);
    return row;
}

ChromiumNxPrerequisite opt_in_row(const HostProfile& profile) {
    const char* separate =
        " This is a different API from the upstream image-pool allocation and from guest physical mapping.";
    if (!profile.allocation_capability.has_value() ||
        !profile.allocation_capability->tested ||
        profile.allocation_capability->status == AllocationCapabilityStatus::NotTested) {
        ChromiumNxPrerequisite row = make_row(
            4,
            ChromiumNxStatus::NotTested,
            std::string("The read-only scan did not call ") + kOptInApis + ".");
        row.source_symbol = kOptInApis;
        return row;
    }
    const HostAllocationCapability& cap = *profile.allocation_capability;
    ChromiumNxStatus status = ChromiumNxStatus::Unknown;
    const char* lead = "The opt-in aligned_alloc or mmap attempt was unavailable.";
    if (cap.status == AllocationCapabilityStatus::Ok) {
        status = ChromiumNxStatus::Satisfied;
        lead = "Satisfied only for the requested byte count of the opt-in aligned_alloc or mmap attempt.";
    } else if (cap.status == AllocationCapabilityStatus::Failed) {
        status = ChromiumNxStatus::NotSatisfied;
        lead = "The opt-in aligned_alloc or mmap attempt failed for the requested byte count.";
    }
    ChromiumNxPrerequisite row = make_row(4, status, std::string(lead) + separate);
    set_source(row, kOptInApis, std::nullopt, cap.requested_bytes);
    return row;
}

bool space_largest(const HostSnapshot& snap, std::uint64_t& largest_out) {
    if (snap.address_space.status != ProbeStatus::Ok ||
        !snap.address_space.largest_contiguous_unmapped_bytes.has_value()) {
        return false;
    }
    largest_out = *snap.address_space.largest_contiguous_unmapped_bytes;
    return true;
}

ChromiumNxPrerequisite alias_row(const HostSnapshot& snap) {
    std::uint64_t largest = 0ULL;
    if (!space_largest(snap, largest)) {
        ChromiumNxPrerequisite row = make_row(
            5,
            ChromiumNxStatus::Unknown,
            "Address-space status is not OK or the largest unmapped span is missing, so the alias run cannot be decided.");
        set_source(row, "host_reserve", kChromiumNxAliasRunMinimumBytes, std::nullopt);
        return row;
    }
    // A whole-space span can disprove a 4 GiB alias run. It cannot prove the run is in the alias region.
    if (largest < kChromiumNxAliasRunMinimumBytes) {
        ChromiumNxPrerequisite row = make_row(
            5,
            ChromiumNxStatus::NotSatisfied,
            "The whole-space largest unmapped span is smaller than the 4 GiB alias run host_reserve refuses below. The span is not attributed to the alias region.");
        set_source(row, "host_reserve", kChromiumNxAliasRunMinimumBytes, largest);
        return row;
    }
    ChromiumNxPrerequisite row = make_row(
        5,
        ChromiumNxStatus::Unknown,
        "The whole-space largest unmapped span is at least 4 GiB. That does not show the run is inside the alias region. SPAN_MARGIN and 2 MiB alignment can shrink a per-region largest_free result. This check is not satisfied.");
    set_source(row, "host_reserve", kChromiumNxAliasRunMinimumBytes, largest);
    return row;
}

ChromiumNxPrerequisite stack_row(const HostSnapshot& snap) {
    std::uint64_t largest = 0ULL;
    if (!space_largest(snap, largest)) {
        ChromiumNxPrerequisite row = make_row(
            6,
            ChromiumNxStatus::Unknown,
            "Address-space status is not OK or the largest unmapped span is missing, so the stack image window cannot be decided.");
        set_source(row, "images_reserve", kChromiumNxStackImageNegativeBytes, std::nullopt);
        return row;
    }
    if (largest < kChromiumNxStackImageNegativeBytes) {
        ChromiumNxPrerequisite row = make_row(
            6,
            ChromiumNxStatus::NotSatisfied,
            "The whole-space largest unmapped span is below 896 MiB (STACKS_LEFT plus the 256 MiB image floor). No stack-region images_reserve of that size can exist inside this span.");
        set_source(row, "images_reserve", kChromiumNxStackImageNegativeBytes, largest);
        return row;
    }
    ChromiumNxPrerequisite row = make_row(
        6,
        ChromiumNxStatus::NotTested,
        "The scan did not call largest_free on the stack region. A whole-space span of at least 896 MiB does not prove images_reserve. 2 MiB alignment can drop a 256 MiB remainder.");
    set_source(row, "images_reserve", kChromiumNxStackImageNegativeBytes, largest);
    return row;
}

ChromiumNxPrerequisite guest_map_row() {
    ChromiumNxPrerequisite row = make_row(
        7,
        ChromiumNxStatus::NotTested,
        "KaiBench does not call svcMapPhysicalMemory. IsSvcPermitted observations are not interpreted as permission to map.");
    row.source_symbol = "svcMapPhysicalMemory";
    return row;
}

ChromiumNxPrerequisite egl_row() {
    ChromiumNxPrerequisite row = make_row(
        8,
        ChromiumNxStatus::NotTested,
        "KaiBench does not create an EGL display or window surface and does not parse an attached log into a pass or a root cause.");
    row.source_symbol = "eglCreateWindowSurface";
    return row;
}

ChromiumNxPrerequisite thread_row() {
    ChromiumNxPrerequisite row = make_row(
        9,
        ChromiumNxStatus::NotTested,
        "THREAD_STACK is 2 MiB and MAIN_STACK is 4 MiB in the pinned Switch 2 source. KaiBench does not create those threads. Available thread count is a separate observation and is not a hardware limit.");
    set_source(row, "THREAD_STACK", kChromiumNxThreadStackBytes, std::nullopt);
    return row;
}

bool sha256_text(std::string_view text) noexcept {
    if (text.size() != 64U) {
        return false;
    }
    for (const char ch : text) {
        const bool hex = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
        if (!hex) {
            return false;
        }
    }
    return true;
}

bool basename_text(std::string_view name) noexcept {
    if (name.empty() || name == "." || name == "..") {
        return false;
    }
    return name.find('/') == std::string_view::npos && name.find('\\') == std::string_view::npos;
}

std::string log_basename(std::string path) {
    while (!path.empty() && (path.back() == '/' || path.back() == '\\')) {
        path.pop_back();
    }
    const auto pos = path.find_last_of("/\\");
    if (pos == std::string::npos) {
        return path;
    }
    return path.substr(pos + 1U);
}

}  // namespace

const char* chromium_nx_status_id(ChromiumNxStatus status) noexcept {
    switch (status) {
        case ChromiumNxStatus::Satisfied:
            return "satisfied";
        case ChromiumNxStatus::NotSatisfied:
            return "not_satisfied";
        case ChromiumNxStatus::Unknown:
            return "unknown";
        case ChromiumNxStatus::NotTested:
            return "not_tested";
    }
    return "not_tested";
}

bool parse_chromium_nx_status(std::string_view text, ChromiumNxStatus& out) noexcept {
    if (text == "satisfied") {
        out = ChromiumNxStatus::Satisfied;
        return true;
    }
    if (text == "not_satisfied") {
        out = ChromiumNxStatus::NotSatisfied;
        return true;
    }
    if (text == "unknown") {
        out = ChromiumNxStatus::Unknown;
        return true;
    }
    if (text == "not_tested") {
        out = ChromiumNxStatus::NotTested;
        return true;
    }
    return false;
}

const char* chromium_nx_capacity_id(ChromiumNxCapacity capacity) noexcept {
    switch (capacity) {
        case ChromiumNxCapacity::PhysicalMemory:
            return "physical_memory";
        case ChromiumNxCapacity::Allocator:
            return "allocator";
        case ChromiumNxCapacity::VirtualAddressSpace:
            return "virtual_address_space";
        case ChromiumNxCapacity::ApiMapping:
            return "api_mapping";
    }
    return "api_mapping";
}

bool parse_chromium_nx_capacity(std::string_view text, ChromiumNxCapacity& out) noexcept {
    if (text == "physical_memory") {
        out = ChromiumNxCapacity::PhysicalMemory;
        return true;
    }
    if (text == "allocator") {
        out = ChromiumNxCapacity::Allocator;
        return true;
    }
    if (text == "virtual_address_space") {
        out = ChromiumNxCapacity::VirtualAddressSpace;
        return true;
    }
    if (text == "api_mapping") {
        out = ChromiumNxCapacity::ApiMapping;
        return true;
    }
    return false;
}

ChromiumNxCapacity chromium_nx_capacity_at(std::size_t index) noexcept {
    if (index <= 1U) {
        return ChromiumNxCapacity::PhysicalMemory;
    }
    if (index <= 4U) {
        return ChromiumNxCapacity::Allocator;
    }
    if (index <= 6U) {
        return ChromiumNxCapacity::VirtualAddressSpace;
    }
    return ChromiumNxCapacity::ApiMapping;
}

ChromiumNxEvaluation evaluate_chromium_nx_profile(const HostProfile& profile,
                                                  const ChromiumNxManualRecord& manual) {
    ChromiumNxEvaluation eval = base_evaluation(manual.launch_outcome);
    if (profile.console_generation != "ns2") {
        append_not_applied(eval);
    } else {
        const HostSnapshot& snap = profile.post_init;
        eval.prerequisites.push_back(physical_total_row(snap));
        eval.prerequisites.push_back(physical_remaining_row(snap));
        eval.prerequisites.push_back(allocator_free_row(snap));
        eval.prerequisites.push_back(image_pool_row());
        eval.prerequisites.push_back(opt_in_row(profile));
        eval.prerequisites.push_back(alias_row(snap));
        eval.prerequisites.push_back(stack_row(snap));
        eval.prerequisites.push_back(guest_map_row());
        eval.prerequisites.push_back(egl_row());
        eval.prerequisites.push_back(thread_row());
    }
    eval.overall_compatibility = "not_claimed";
    if (manual.diagnostic_log.has_value() && sha256_text(manual.diagnostic_log->sha256) &&
        basename_text(manual.diagnostic_log->filename)) {
        eval.diagnostic_log = manual.diagnostic_log;
    }
    return eval;
}

bool read_chromium_nx_diagnostic_log(const std::string& path,
                                     ChromiumNxDiagnosticLog& out,
                                     std::string& error) {
    out = {};
    error.clear();
    const std::string filename = log_basename(path);
    if (!basename_text(filename)) {
        error = "Chromium-NX diagnostic log filename must be a basename";
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        error = "Chromium-NX diagnostic log is not readable";
        return false;
    }
    const auto byte_size = std::filesystem::file_size(path, ec);
    if (ec) {
        error = "Chromium-NX diagnostic log is not readable";
        return false;
    }
    if (byte_size > kChromiumNxLogAttachMaxBytes) {
        error = "Chromium-NX diagnostic log exceeds 8 MiB";
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "Chromium-NX diagnostic log is not readable";
        return false;
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(byte_size));
    if (!bytes.empty()) {
        input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!input) {
            error = "Chromium-NX diagnostic log is not readable";
            return false;
        }
    }
    ChromiumNxDiagnosticLog log{};
    log.sha256 = kaibench::bench::sha256_hex(bytes.empty() ? nullptr : bytes.data(), bytes.size());
    log.byte_size = static_cast<std::uint64_t>(bytes.size());
    log.filename = filename;
    out = std::move(log);
    return true;
}

}  // namespace kaibench::platform
