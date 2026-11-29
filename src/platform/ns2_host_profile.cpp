#include "platform/host_profile.hpp"

#include <switch.h>

#if defined(__SWITCH2__)
#include <switch2/memory/heap.h>
#endif

#include <memory>
#include <new>
#include <string>
#include <utility>

// Exported by the pinned libounce allocator. The public free counter combines
// this page pool with arena slices and cannot characterize >64 KiB alignment.
extern "C" u64 _heapPagesGetFreeSize(void);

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

void observe_svc_hint(std::vector<kaibench::bench::StructuredError>& out,
                      unsigned svc_id, const char* name) {
    const bool hinted = envIsSyscallHinted(svc_id);
    out.push_back({"syscall_hint", hinted ? "HINTED" : "NOT_HINTED",
                   "Runtime environment hint; does not establish kernel permission or execution.",
                   name});
}

void observe_preemption_permission(std::vector<kaibench::bench::StructuredError>& out) {
    // The pinned SDK documents this InfoType only for svcSynchronizePreemptionState.
    u64 value = 0;
    const Result rc = svcGetInfo(&value, InfoType_IsSvcPermitted, INVALID_HANDLE, 0x36U);
    out.push_back({"kernel_permission", std::to_string(static_cast<std::uint32_t>(rc)),
                   R_SUCCEEDED(rc) ? "InfoType_IsSvcPermitted returned " + std::to_string(value)
                                     + "; the target syscall was not executed."
                                   : "InfoType_IsSvcPermitted failed; permission is unknown.",
                   "svcSynchronizePreemptionState"});
}

void fill_allocator(HostSnapshot& snap) {
#if defined(__SWITCH2__)
    const std::uint64_t total = static_cast<std::uint64_t>(heapGetTotalSize());
    const std::uint64_t free_bytes = static_cast<std::uint64_t>(heapGetFreeSize());
    snap.allocator_total_bytes = ProbeValue<std::uint64_t>::ok(total, "heapGetTotalSize");
    snap.allocator_free_bytes = ProbeValue<std::uint64_t>::ok(free_bytes, "heapGetFreeSize");
    snap.allocator_largest_free_block_bytes = ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Unsupported,
        0U,
        "libounce_mimalloc",
        "libounce mimalloc does not expose largest contiguous free block");
#else
    snap.allocator_total_bytes = ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Unsupported, 0U, "heapGetTotalSize", "Not a Switch 2 build");
    snap.allocator_free_bytes = ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Unsupported, 0U, "heapGetFreeSize", "Not a Switch 2 build");
    snap.allocator_largest_free_block_bytes = ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Unsupported, 0U, "libounce_mimalloc", "Not a Switch 2 build");
#endif
}

RegionBounds bounds_from(const HostVirtualRegion& region) {
    RegionBounds bounds{};
    // present means the InfoType probe ran. A failed probe must stay failed;
    // leaving present false makes the walker publish Unavailable and drop the Result.
    bounds.present = true;
    bounds.status = region.status;
    bounds.raw_result = region.raw_result;
    if (region.status == ProbeStatus::Ok && region.base.has_value() && region.size.has_value()) {
        bounds.base = *region.base;
        bounds.size = *region.size;
    } else if (region.status == ProbeStatus::Ok) {
        bounds.status = ProbeStatus::Failed;
    }
    return bounds;
}

void fill_resource_limits(HostSnapshot& snap) {
    constexpr unsigned limit_id = 0x30U;
    constexpr unsigned current_id = 0x31U;
    const bool limit_hinted = envIsSyscallHinted(limit_id);
    const bool current_hinted = envIsSyscallHinted(current_id);
    // InfoType_ResourceLimit takes INVALID_HANDLE and returns an owned handle.
    u64 value = 0;
    const Result handle_rc = limit_hinted || current_hinted
                                 ? svcGetInfo(&value, InfoType_ResourceLimit, INVALID_HANDLE, 0)
                                 : 0;
    const Handle handle = static_cast<Handle>(value);
    using Probe = ProbeValue<std::uint64_t>;
    const auto handle_probe = R_FAILED(handle_rc)
        ? Probe::failed(ProbeStatus::Failed, handle_rc, "svcGetInfo", "InfoType_ResourceLimit")
        : (handle == INVALID_HANDLE
            ? Probe::failed(ProbeStatus::Unavailable, handle_rc, "svcGetInfo", "No process resource limit handle")
            : Probe::ok(value, "svcGetInfo"));
    const auto observe = [&](HostKernelLimit& out, LimitableResource resource) {
        out = observe_host_kernel_limit(limit_hinted, current_hinted, handle_probe,
            [resource](bool current, std::uint64_t resource_handle) {
                s64 count = 0;
                const Result rc = current
                    ? svcGetResourceLimitCurrentValue(&count, static_cast<Handle>(resource_handle), resource)
                    : svcGetResourceLimitLimitValue(&count, static_cast<Handle>(resource_handle), resource);
                return std::pair{rc, count};
            });
    };
    observe(snap.memory_limit, LimitableResource_Memory);
    observe(snap.thread_limit, LimitableResource_Threads);
    observe(snap.event_limit, LimitableResource_Events);
    observe(snap.transfer_memory_limit, LimitableResource_TransferMemories);
    observe(snap.session_limit, LimitableResource_Sessions);
    if (R_SUCCEEDED(handle_rc) && handle != INVALID_HANDLE) {
        svcCloseHandle(handle);
    }
}

void derive_remaining(HostSnapshot& snap) {
    if (snap.physical_memory_bytes.ok() && snap.physical_memory_used_bytes.ok()) {
        const std::uint64_t total = *snap.physical_memory_bytes.value;
        const std::uint64_t used = *snap.physical_memory_used_bytes.value;
        if (used <= total) {
            snap.physical_memory_remaining_bytes = ProbeValue<std::uint64_t>::ok(
                total - used, "derived: TotalMemorySize - UsedMemorySize");
        } else {
            snap.physical_memory_remaining_bytes = ProbeValue<std::uint64_t>::failed(
                ProbeStatus::Failed, 0U, "derived", "UsedMemorySize exceeds TotalMemorySize");
        }
        return;
    }
    if (!snap.physical_memory_bytes.ok()) {
        snap.physical_memory_remaining_bytes = snap.physical_memory_bytes;
    } else {
        snap.physical_memory_remaining_bytes = snap.physical_memory_used_bytes;
    }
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
    const std::string version =
        bounded_cstr(buffer->nacp.display_version, sizeof(buffer->nacp.display_version));
    nsExit();
    if (!version.empty()) {
        obs.application_version = version;
        obs.application_version_status = "ok";
    } else {
        obs.application_version_status = "unknown";
    }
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

AllocationBudget observe_device_allocation_budget(std::uint64_t alignment) {
    AllocationBudget budget{heapGetFreeSize()};
    if (alignment > kHostAllocationDefaultAlignment) {
        budget.alignment_pool_free_bytes = _heapPagesGetFreeSize();
    }
    return budget;
}

HostObservation collect_device_host_observation(bool query_title) {
    HostObservation obs{};
    obs.snapshot = unavailable_host_snapshot("svcGetInfo");
    obs.title_name = "unknown";
    obs.title_identity_status = "unknown";

    const auto program = probe_u64(InfoType_ProgramId, "InfoType_ProgramId");
    if (program.ok()) {
        obs.program_id = format_program_id_hex(*program.value);
    }
    obs.syscall_observations.push_back(
        {"syscall_execution", std::to_string(program.raw_result),
         program.ok() ? "Process Program ID read succeeded." : "Process Program ID read failed.",
         "svcGetInfo(InfoType_ProgramId)"});

    obs.snapshot.physical_memory_bytes =
        probe_u64(InfoType_TotalMemorySize, "InfoType_TotalMemorySize");
    obs.snapshot.physical_memory_used_bytes =
        probe_u64(InfoType_UsedMemorySize, "InfoType_UsedMemorySize");
    derive_remaining(obs.snapshot);
    obs.snapshot.non_system_memory_bytes =
        probe_u64(InfoType_TotalNonSystemMemorySize, "InfoType_TotalNonSystemMemorySize");
    obs.snapshot.non_system_memory_used_bytes =
        probe_u64(InfoType_UsedNonSystemMemorySize, "InfoType_UsedNonSystemMemorySize");
    if (envHasHeapOverride()) {
        obs.snapshot.heap_override_bytes = ProbeValue<std::uint64_t>::ok(
            static_cast<std::uint64_t>(envGetHeapOverrideSize()), "envGetHeapOverrideSize");
    } else {
        obs.snapshot.heap_override_bytes = ProbeValue<std::uint64_t>::failed(
            ProbeStatus::Unavailable, 0U, "envHasHeapOverride", "No heap override");
    }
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
    if (obs.snapshot.core_mask.ok()) {
        obs.snapshot.core_count = ProbeValue<std::uint32_t>::ok(
            static_cast<std::uint32_t>(popcount64(*obs.snapshot.core_mask.value)),
            "derived: popcount(CoreMask)");
    }
    obs.snapshot.priority_mask = probe_u64(InfoType_PriorityMask, "InfoType_PriorityMask");
    {
        s32 preferred = -1;
        u64 affinity = 0;
        const Result rc = svcGetThreadCoreMask(&preferred, &affinity, CUR_THREAD_HANDLE);
        if (R_SUCCEEDED(rc)) {
            obs.snapshot.preferred_core =
                ProbeValue<std::int32_t>::ok(static_cast<std::int32_t>(preferred), "svcGetThreadCoreMask");
            obs.snapshot.affinity_mask = ProbeValue<std::uint64_t>::ok(
                static_cast<std::uint64_t>(affinity), "svcGetThreadCoreMask");
        } else {
            obs.snapshot.preferred_core = ProbeValue<std::int32_t>::failed(
                ProbeStatus::Failed, static_cast<std::uint32_t>(rc), "svcGetThreadCoreMask", "Thread core mask");
            obs.snapshot.affinity_mask = ProbeValue<std::uint64_t>::failed(
                ProbeStatus::Failed, static_cast<std::uint32_t>(rc), "svcGetThreadCoreMask", "Thread affinity mask");
        }
    }
    fill_resource_limits(obs.snapshot);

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
    walk.stack = bounds_from(obs.snapshot.stack);
    walk.alias = bounds_from(obs.snapshot.alias);
    walk.heap = bounds_from(obs.snapshot.heap);
    walk.aslr = bounds_from(obs.snapshot.aslr);
    const auto space = probe_u64(InfoType_AddressSpaceSize, "InfoType_AddressSpaceSize");
    if (space.ok()) {
        walk.space_limit = *space.value;
    }
    const AddressSpaceMeasurement measured = measure_address_space(query_device_memory, walk);
    obs.snapshot.address_space = measured.process;
    obs.snapshot.stack = measured.stack;
    obs.snapshot.alias = measured.alias;
    obs.snapshot.heap = measured.heap;
    obs.snapshot.aslr = measured.aslr;

    if (measured.process.probe_complete) {
        obs.syscall_observations.push_back(
            {"syscall_execution", "0", "Address-space traversal completed.", "svcQueryMemory"});
    }

    observe_svc_hint(obs.syscall_observations, 0x06U, "svcQueryMemory");
    observe_svc_hint(obs.syscall_observations, 0x29U, "svcGetInfo");
    observe_svc_hint(obs.syscall_observations, 0x2CU, "svcMapPhysicalMemory");
    observe_svc_hint(obs.syscall_observations, 0x30U, "svcGetResourceLimitLimitValue");
    observe_svc_hint(obs.syscall_observations, 0x31U, "svcGetResourceLimitCurrentValue");
    observe_svc_hint(obs.syscall_observations, 0x36U, "svcSynchronizePreemptionState");
    observe_preemption_permission(obs.syscall_observations);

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

}  // namespace kaibench::platform
