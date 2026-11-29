#include "platform/host_profile.hpp"

#include <switch.h>

#if defined(__SWITCH2__)
#include <switch2/memory/heap.h>
#endif

#include <cerrno>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>

namespace kaibench::platform {
namespace {

std::string bounded_cstr(const char* text, std::size_t max_len) {
    if (text == nullptr || max_len == 0U) {
        return {};
    }
    std::size_t len = 0U;
    while (len < max_len && text[len] != '\0') {
        ++len;
    }
    return std::string(text, len);
}

ProbeValue<std::uint64_t> probe_u64(InfoType info_type, const char* name) {
    u64 out = 0;
    const Result rc = svcGetInfo(&out, static_cast<u32>(info_type), CUR_PROCESS_HANDLE, 0);
    if (R_FAILED(rc)) {
        return ProbeValue<std::uint64_t>::failed(
            ProbeStatus::Failed, static_cast<std::uint32_t>(rc), "svcGetInfo", name);
    }
    return ProbeValue<std::uint64_t>::ok(static_cast<std::uint64_t>(out), "svcGetInfo");
}

HostVirtualRegion make_region(InfoType address_id, const char* address_name,
                              InfoType size_id, const char* size_name) {
    const auto address = probe_u64(address_id, address_name);
    const auto size = probe_u64(size_id, size_name);
    HostVirtualRegion region{};
    if (address.ok() && size.ok()) {
        region.status = ProbeStatus::Ok;
        region.base = *address.value;
        region.size = *size.value;
        region.raw_result = 0U;
        return region;
    }
    const auto& failed = address.ok() ? size : address;
    region.status = failed.status;
    region.raw_result = failed.raw_result;
    return region;
}

MemoryQuerySpan query_device_memory(std::uint64_t address) {
    MemoryInfo info{};
    u32 page_info = 0;
    const Result rc = svcQueryMemory(&info, &page_info, address);
    MemoryQuerySpan span{};
    span.address = address;
    span.raw_result = static_cast<std::uint32_t>(rc);
    if (R_FAILED(rc)) {
        span.ok = false;
        return span;
    }
    span.ok = true;
    span.address = info.addr;
    span.size = info.size;
    span.type = static_cast<std::uint32_t>(info.type);
    span.perm = static_cast<std::uint32_t>(info.perm);
    span.raw_result = 0U;
    return span;
}

void observe_svc_permission(std::vector<kaibench::bench::StructuredError>& out,
                            std::uint64_t svc_id,
                            const char* name) {
    u64 value = 0;
    const Result rc = svcGetInfo(&value,
                                 static_cast<u32>(InfoType_IsSvcPermitted),
                                 CUR_PROCESS_HANDLE,
                                 svc_id);
    const std::string context = std::string(name) + " svc=0x" +
                                std::to_string(svc_id);
    if (R_FAILED(rc)) {
        out.push_back({"syscall",
                       std::to_string(static_cast<std::uint32_t>(rc)),
                       "InfoType_IsSvcPermitted failed. This is not proof the syscall is forbidden.",
                       context});
        return;
    }
    out.push_back({"syscall",
                   "OK",
                   "InfoType_IsSvcPermitted returned " + std::to_string(value) +
                       ". The raw value is not interpreted as compatibility.",
                   context});
}

void fill_allocator(HostSnapshot& snap) {
#if defined(__SWITCH2__)
    const std::uint64_t total = static_cast<std::uint64_t>(heapGetTotalSize());
    const std::uint64_t free_bytes = static_cast<std::uint64_t>(heapGetFreeSize());
    (void)total;
    snap.allocator_free_bytes = ProbeValue<std::uint64_t>::ok(free_bytes, "heapGetFreeSize");
    snap.allocator_largest_free_block_bytes = ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Unsupported,
        0U,
        "libounce_mimalloc",
        "libounce mimalloc does not expose largest contiguous free block");
#else
    snap.allocator_free_bytes = ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Unsupported, 0U, "heapGetFreeSize", "Not a Switch 2 build");
    snap.allocator_largest_free_block_bytes = ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Unsupported, 0U, "libounce_mimalloc", "Not a Switch 2 build");
#endif
}

void try_read_title(HostObservation& obs, std::uint64_t program_id) {
    const Result init_rc = nsInitialize();
    if (R_FAILED(init_rc)) {
        obs.title_name = "unknown";
        obs.title_identity_status = "unavailable";
        obs.service_observations.push_back(
            {"service",
             std::to_string(static_cast<std::uint32_t>(init_rc)),
             "nsInitialize failed. Title identity was not read.",
             "nsInitialize"});
        return;
    }
    auto buffer = std::unique_ptr<NsApplicationControlData>(new (std::nothrow) NsApplicationControlData());
    if (!buffer) {
        nsExit();
        obs.title_name = "unknown";
        obs.title_identity_status = "unavailable";
        obs.service_observations.push_back(
            {"service",
             "UNAVAILABLE",
             "Control-data buffer was not allocated. Title identity was not read.",
             "NsApplicationControlData"});
        return;
    }
    u64 actual = 0;
    Result rc = nsGetApplicationControlData(NsApplicationControlSource_Storage,
                                            program_id,
                                            buffer.get(),
                                            sizeof(NsApplicationControlData),
                                            &actual);
    if (R_FAILED(rc)) {
        rc = nsGetApplicationControlData(NsApplicationControlSource_CacheOnly,
                                         program_id,
                                         buffer.get(),
                                         sizeof(NsApplicationControlData),
                                         &actual);
    }
    if (R_FAILED(rc) || actual < sizeof(NacpStruct)) {
        nsExit();
        obs.title_name = "unknown";
        obs.title_identity_status = "unavailable";
        obs.service_observations.push_back(
            {"service",
             std::to_string(static_cast<std::uint32_t>(rc)),
             "Read-only application control data was unavailable. Title name is unknown.",
             "nsGetApplicationControlData"});
        return;
    }
    NacpLanguageEntry* entry = nullptr;
    const Result lang_rc = nacpGetLanguageEntry(&buffer->nacp, &entry);
    std::string name{};
    if (R_SUCCEEDED(lang_rc) && entry != nullptr) {
        name = bounded_cstr(entry->name, sizeof(entry->name));
    }
    nsExit();
    if (name.empty()) {
        obs.title_name = "unknown";
        obs.title_identity_status = "unknown";
        obs.service_observations.push_back(
            {"service",
             "UNKNOWN",
             "Application control data did not contain a title name.",
             "nacpGetLanguageEntry"});
        return;
    }
    obs.title_name = std::move(name);
    obs.title_identity_status = "ok";
    obs.service_observations.push_back(
        {"service",
         "OK",
         "Title name came from read-only application control data.",
         "nsGetApplicationControlData"});
}

}  // namespace

HostObservation collect_device_host_observation(bool query_title) {
    HostObservation obs{};
    obs.snapshot = unavailable_host_snapshot("svcGetInfo");
    obs.title_name = "unknown";
    obs.title_identity_status = "unknown";

    const auto program = probe_u64(InfoType_ProgramId, "InfoType_ProgramId");
    if (program.ok()) {
        obs.program_id = format_program_id_hex(*program.value);
    } else {
        obs.service_observations.push_back(
            {"syscall",
             std::to_string(program.raw_result),
             program.error_reason.empty() ? "Program ID probe failed" : program.error_reason,
             "InfoType_ProgramId"});
    }

    obs.snapshot.physical_memory_bytes =
        probe_u64(InfoType_TotalMemorySize, "InfoType_TotalMemorySize");
    obs.snapshot.physical_memory_used_bytes =
        probe_u64(InfoType_UsedMemorySize, "InfoType_UsedMemorySize");
    fill_allocator(obs.snapshot);
    obs.snapshot.stack = make_region(InfoType_StackRegionAddress, "InfoType_StackRegionAddress",
                                     InfoType_StackRegionSize, "InfoType_StackRegionSize");
    obs.snapshot.alias = make_region(InfoType_AliasRegionAddress, "InfoType_AliasRegionAddress",
                                     InfoType_AliasRegionSize, "InfoType_AliasRegionSize");
    obs.snapshot.heap = make_region(InfoType_HeapRegionAddress, "InfoType_HeapRegionAddress",
                                    InfoType_HeapRegionSize, "InfoType_HeapRegionSize");
    obs.snapshot.aslr = make_region(InfoType_AslrRegionAddress, "InfoType_AslrRegionAddress",
                                    InfoType_AslrRegionSize, "InfoType_AslrRegionSize");
    obs.snapshot.kernel_resource_limit =
        probe_u64(InfoType_SystemResourceSizeTotal, "InfoType_SystemResourceSizeTotal");
    obs.snapshot.kernel_resource_used =
        probe_u64(InfoType_SystemResourceSizeUsed, "InfoType_SystemResourceSizeUsed");
    obs.snapshot.core_mask = probe_u64(InfoType_CoreMask, "InfoType_CoreMask");
    obs.snapshot.priority_mask = probe_u64(InfoType_PriorityMask, "InfoType_PriorityMask");

    const auto threads = probe_u64(InfoType_FreeThreadCount, "InfoType_FreeThreadCount");
    if (threads.ok() && *threads.value <= 0xFFFFFFFFULL) {
        obs.snapshot.available_thread_count = ProbeValue<std::uint32_t>::ok(
            static_cast<std::uint32_t>(*threads.value), "svcGetInfo");
    } else if (threads.ok()) {
        obs.snapshot.available_thread_count = ProbeValue<std::uint32_t>::failed(
            ProbeStatus::Failed, 0U, "svcGetInfo", "FreeThreadCount does not fit in uint32");
    } else {
        obs.snapshot.available_thread_count = ProbeValue<std::uint32_t>::failed(
            threads.status, threads.raw_result, threads.source, threads.error_reason);
    }

    AddressSpaceWalkConfig walk{};
    const auto space = probe_u64(InfoType_AddressSpaceSize, "InfoType_AddressSpaceSize");
    if (space.ok()) {
        walk.space_limit = *space.value;
    }
    obs.snapshot.address_space = walk_address_space(query_device_memory, walk);

    observe_svc_permission(obs.syscall_observations, 0x06ULL, "svcQueryMemory");
    observe_svc_permission(obs.syscall_observations, 0x29ULL, "svcGetInfo");
    observe_svc_permission(obs.syscall_observations, 0x2CULL, "svcMapPhysicalMemory");

    if (query_title && program.ok()) {
        try_read_title(obs, *program.value);
    } else if (!query_title) {
        obs.service_observations.push_back(
            {"service",
             "NOT_QUERIED",
             "Startup snapshot does not open services or read a title name.",
             "startup"});
    }
    return obs;
}

HostAllocationCapability device_allocation_attempt(std::uint64_t bytes, std::uint64_t alignment) {
    HostAllocationCapability cap{};
    cap.tested = true;
    cap.requested_bytes = bytes;
    const bool alignment_ok = alignment >= sizeof(void*) && (alignment & (alignment - 1ULL)) == 0ULL;
    if (bytes == 0ULL || bytes > kHostAllocationProbeMaxBytes || !alignment_ok ||
        (bytes % alignment) != 0ULL) {
        cap.status = AllocationCapabilityStatus::Failed;
        cap.raw_result = static_cast<std::uint32_t>(EINVAL);
        return cap;
    }
    void* block = std::aligned_alloc(static_cast<std::size_t>(alignment),
                                     static_cast<std::size_t>(bytes));
    if (block == nullptr) {
        cap.status = AllocationCapabilityStatus::Failed;
        cap.raw_result = static_cast<std::uint32_t>(errno);
        return cap;
    }
    cap.status = AllocationCapabilityStatus::Ok;
    cap.mapped_bytes = bytes;
    cap.raw_result = 0U;
    std::free(block);
    return cap;
}

}  // namespace kaibench::platform
