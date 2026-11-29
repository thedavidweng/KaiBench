#include "platform/system_probes.hpp"

#include <kaihen.h>
#include <switch.h>

#if defined(__SWITCH2__)
#include <switch2/memory/heap.h>
#endif

#include <cerrno>
#include <cmath>
#include <cstring>
#include <string>
#include <sys/statvfs.h>

namespace kaibench::platform {

namespace {

std::string bounded_cstr(const char* s, std::size_t max_len) {
    if (s == nullptr || max_len == 0U) {
        return {};
    }
    const void* nul = std::memchr(s, '\0', max_len);
    const std::size_t len = (nul != nullptr)
                                ? static_cast<std::size_t>(static_cast<const char*>(nul) - s)
                                : max_len;
    return std::string(s, len);
}

ProbeValue<std::uint64_t> probe_svc_u64(InfoType info_type,
                                        Handle handle,
                                        std::uint64_t sub_id,
                                        const char* name) {
    u64 out = 0;
    const Result rc = svcGetInfo(&out, static_cast<u32>(info_type), handle, sub_id);
    if (R_FAILED(rc)) {
        return ProbeValue<std::uint64_t>::failed(
            ProbeStatus::Failed, static_cast<std::uint32_t>(rc), "svcGetInfo", name);
    }
    return ProbeValue<std::uint64_t>::ok(static_cast<std::uint64_t>(out), "svcGetInfo");
}

ProbeValue<std::uint32_t> probe_clkrst_rate(PcvModuleId module_id, const char* label) {
    ClkrstSession sess{};
    Result rc = clkrstOpenSession(&sess, module_id, 3);
    if (R_FAILED(rc)) {
        return ProbeValue<std::uint32_t>::failed(
            ProbeStatus::Unavailable, static_cast<std::uint32_t>(rc), "clkrstOpenSession", label);
    }
    u32 hz = 0;
    rc = clkrstGetClockRate(&sess, &hz);
    clkrstCloseSession(&sess);
    if (R_FAILED(rc)) {
        return ProbeValue<std::uint32_t>::failed(
            ProbeStatus::Failed, static_cast<std::uint32_t>(rc), "clkrstGetClockRate", label);
    }
    return ProbeValue<std::uint32_t>::ok(static_cast<std::uint32_t>(hz), "clkrst");
}

ProbeValue<std::int32_t> probe_ts_temp(TsDeviceCode dev_code,
                                         TsLocation legacy_loc,
                                         const char* label) {
    if (hosversionAtLeast(10, 0, 0)) {
        TsSession sess{};
        Result rc = tsOpenSession(&sess, static_cast<u32>(dev_code));
        if (R_FAILED(rc)) {
            return ProbeValue<std::int32_t>::failed(
                ProbeStatus::Unavailable, static_cast<std::uint32_t>(rc), "tsOpenSession", label);
        }
        float temp_c = 0.0f;
        rc = tsSessionGetTemperature(&sess, &temp_c);
        tsSessionClose(&sess);
        if (R_FAILED(rc)) {
            return ProbeValue<std::int32_t>::failed(
                ProbeStatus::Failed, static_cast<std::uint32_t>(rc), "tsSessionGetTemperature", label);
        }
        if (!std::isfinite(temp_c)) {
            return ProbeValue<std::int32_t>::failed(
                ProbeStatus::Failed, 0U, "tsSessionGetTemperature", "Non-finite temperature reading");
        }
        return ProbeValue<std::int32_t>::ok(static_cast<std::int32_t>(std::lround(temp_c * 1000.0f)),
                                            "tsSessionGetTemperature");
    }

    if (hosversionBefore(14, 0, 0)) {
        s32 temp_mc = 0;
        const Result rc = tsGetTemperatureMilliC(legacy_loc, &temp_mc);
        if (R_FAILED(rc)) {
            return ProbeValue<std::int32_t>::failed(
                ProbeStatus::Failed, static_cast<std::uint32_t>(rc), "tsGetTemperatureMilliC", label);
        }
        return ProbeValue<std::int32_t>::ok(static_cast<std::int32_t>(temp_mc),
                                            "tsGetTemperatureMilliC");
    }

    return ProbeValue<std::int32_t>::failed(
        ProbeStatus::Unsupported, 0U, "ts", "Unsupported HOS version for ts probe");
}

}  // namespace

SystemProbeSnapshot collect_system_probes(bool vulkan_available,
                                          std::int32_t vk_init_result,
                                          std::uint32_t vk_device_count,
                                          std::uint32_t vk_api_version,
                                          std::uint32_t vk_driver_version,
                                          std::string vk_device_name) {
    SystemProbeSnapshot snap{};

    // Vulkan summary (supplied by OunceVK probe)
    snap.vulkan_available = vulkan_available;
    snap.vk_init_result = vk_init_result;
    snap.vk_device_count = vk_device_count;
    snap.vk_api_version = vk_api_version;
    snap.vk_driver_version = vk_driver_version;
    snap.vk_device_name = std::move(vk_device_name);

    // Environment & HOS flags
    snap.hos_version_raw = static_cast<std::uint32_t>(hosversionGet());
    snap.hos_is_kaihen = hosversionIsKaiHEN();
    snap.hos_is_atmosphere = hosversionIsAtmosphere();
    snap.env_is_nso = envIsNso();
    if (const char* loader = envGetLoaderInfo()) {
        const u64 loader_len = envGetLoaderInfoSize();
        snap.loader_info = bounded_cstr(loader, static_cast<std::size_t>(loader_len));
    }

    // Kernel SVC process info
    snap.program_id = probe_svc_u64(InfoType_ProgramId, CUR_PROCESS_HANDLE, 0, "InfoType_ProgramId");
    {
        const auto is_app =
            probe_svc_u64(InfoType_IsApplication, CUR_PROCESS_HANDLE, 0, "InfoType_IsApplication");
        if (is_app.ok()) {
            snap.is_application = ProbeValue<bool>::ok(*is_app.value != 0ULL, "svcGetInfo");
        } else {
            snap.is_application = ProbeValue<bool>::failed(
                is_app.status, is_app.raw_result, is_app.source, is_app.error_reason);
        }
    }

    snap.total_memory_bytes =
        probe_svc_u64(InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0, "InfoType_TotalMemorySize");
    snap.used_memory_bytes =
        probe_svc_u64(InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0, "InfoType_UsedMemorySize");
    if (snap.total_memory_bytes.ok() && snap.used_memory_bytes.ok()) {
        const std::uint64_t tot = *snap.total_memory_bytes.value;
        const std::uint64_t used = *snap.used_memory_bytes.value;
        snap.remaining_memory_bytes = ProbeValue<std::uint64_t>::ok(
            (tot > used) ? (tot - used) : 0ULL, "derived: TotalMemorySize - UsedMemorySize");
    } else if (!snap.total_memory_bytes.ok()) {
        snap.remaining_memory_bytes = snap.total_memory_bytes;
    } else {
        snap.remaining_memory_bytes = snap.used_memory_bytes;
    }
    snap.total_non_system_memory_bytes = probe_svc_u64(
        InfoType_TotalNonSystemMemorySize, CUR_PROCESS_HANDLE, 0, "InfoType_TotalNonSystemMemorySize");
    snap.used_non_system_memory_bytes = probe_svc_u64(
        InfoType_UsedNonSystemMemorySize, CUR_PROCESS_HANDLE, 0, "InfoType_UsedNonSystemMemorySize");
    snap.address_space_size_bytes = probe_svc_u64(
        InfoType_AddressSpaceSize, CUR_PROCESS_HANDLE, 0, "InfoType_AddressSpaceSize");
    snap.heap_region_size_bytes =
        probe_svc_u64(InfoType_HeapRegionSize, CUR_PROCESS_HANDLE, 0, "InfoType_HeapRegionSize");

    // NRO heap override vs allocator capacity (libounce mimalloc)
    if (envHasHeapOverride()) {
        snap.heap_override_size_bytes = ProbeValue<std::uint64_t>::ok(
            static_cast<std::uint64_t>(envGetHeapOverrideSize()), "envGetHeapOverrideSize");
    } else {
        snap.heap_override_size_bytes = ProbeValue<std::uint64_t>::failed(
            ProbeStatus::Unavailable, 0U, "envHasHeapOverride", "No heap override");
    }

#if defined(__SWITCH2__)
    {
        const std::uint64_t alloc_tot = static_cast<std::uint64_t>(heapGetTotalSize());
        const std::uint64_t alloc_free = static_cast<std::uint64_t>(heapGetFreeSize());
        snap.allocator_total_bytes = ProbeValue<std::uint64_t>::ok(alloc_tot, "heapGetTotalSize");
        snap.allocator_free_bytes = ProbeValue<std::uint64_t>::ok(alloc_free, "heapGetFreeSize");
        snap.allocator_used_bytes = ProbeValue<std::uint64_t>::ok(
            (alloc_tot > alloc_free) ? (alloc_tot - alloc_free) : 0ULL,
            "derived: heapGetTotalSize - heapGetFreeSize");
        snap.allocator_largest_free_block_bytes = ProbeValue<std::uint64_t>::failed(
            ProbeStatus::Unsupported,
            0U,
            "libounce_mimalloc",
            "libounce mimalloc does not expose largest contiguous free block");
    }
#else
    snap.allocator_total_bytes = ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Unsupported, 0U, "heapGetTotalSize", "Not a Switch 2 build");
    snap.allocator_used_bytes = ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Unsupported, 0U, "heapGetTotalSize", "Not a Switch 2 build");
    snap.allocator_free_bytes = ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Unsupported, 0U, "heapGetFreeSize", "Not a Switch 2 build");
    snap.allocator_largest_free_block_bytes = ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Unsupported, 0U, "libounce_mimalloc", "Not a Switch 2 build");
#endif

    // Resource limit (only call privileged SVC 0x30 when hinted)
    if (envIsSyscallHinted(0x30U)) {
        const auto reslimit =
            probe_svc_u64(InfoType_ResourceLimit, INVALID_HANDLE, 0, "InfoType_ResourceLimit");
        if (reslimit.ok() && *reslimit.value != INVALID_HANDLE) {
            s64 mem_limit = 0;
            const Result rc = svcGetResourceLimitLimitValue(
                &mem_limit, static_cast<Handle>(*reslimit.value), LimitableResource_Memory);
            svcCloseHandle(static_cast<Handle>(*reslimit.value));
            if (R_SUCCEEDED(rc) && mem_limit >= 0) {
                snap.resource_limit_memory_bytes = ProbeValue<std::uint64_t>::ok(
                    static_cast<std::uint64_t>(mem_limit), "svcGetResourceLimitLimitValue");
            } else {
                snap.resource_limit_memory_bytes = ProbeValue<std::uint64_t>::failed(
                    ProbeStatus::Failed,
                    static_cast<std::uint32_t>(rc),
                    "svcGetResourceLimitLimitValue",
                    "ResourceLimit memory query failed");
            }
        } else if (reslimit.ok()) {
            snap.resource_limit_memory_bytes = ProbeValue<std::uint64_t>::failed(
                ProbeStatus::Unavailable, reslimit.raw_result, "svcGetInfo", "No process resource limit handle");
        } else {
            snap.resource_limit_memory_bytes = reslimit;
        }
    } else {
        snap.resource_limit_memory_bytes = ProbeValue<std::uint64_t>::failed(
            ProbeStatus::Unsupported, 0U, "envIsSyscallHinted(0x30)", "SVC not hinted");
    }

    // Core affinity & observed processor
    snap.allowed_core_mask =
        probe_svc_u64(InfoType_CoreMask, CUR_PROCESS_HANDLE, 0, "InfoType_CoreMask");
    {
        s32 pref = -1;
        u64 aff = 0;
        const Result rc = svcGetThreadCoreMask(&pref, &aff, CUR_THREAD_HANDLE);
        if (R_SUCCEEDED(rc)) {
            snap.thread_preferred_core =
                ProbeValue<std::int32_t>::ok(static_cast<std::int32_t>(pref), "svcGetThreadCoreMask");
            snap.thread_affinity_mask = ProbeValue<std::uint64_t>::ok(
                static_cast<std::uint64_t>(aff), "svcGetThreadCoreMask");
        } else {
            snap.thread_preferred_core = ProbeValue<std::int32_t>::failed(
                ProbeStatus::Failed, static_cast<std::uint32_t>(rc), "svcGetThreadCoreMask", "Thread core mask");
            snap.thread_affinity_mask = ProbeValue<std::uint64_t>::failed(
                ProbeStatus::Failed, static_cast<std::uint32_t>(rc), "svcGetThreadCoreMask", "Thread affinity mask");
        }
    }
    snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(
        static_cast<std::uint32_t>(svcGetCurrentProcessorNumber()), "svcGetCurrentProcessorNumber");
    snap.tick_freq_hz = ProbeValue<std::uint64_t>::ok(
        static_cast<std::uint64_t>(armGetSystemTickFreq()), "armGetSystemTickFreq");

    // kaiHEN RO/HEN status (guarded)
    {
        Service ro{};
        Result rc = kaihenGetRoSession(&ro);
        if (R_FAILED(rc)) {
            snap.kaihen_status = ProbeValue<KaihenHenInfo>::failed(
                ProbeStatus::Unavailable, static_cast<std::uint32_t>(rc), "kaihenGetRoSession", "No ldr:ro override");
        } else {
            Service hen{};
            rc = kaihenOpenHomebrewSession(&ro, &hen);
            if (R_FAILED(rc)) {
                snap.kaihen_status = ProbeValue<KaihenHenInfo>::failed(
                    ProbeStatus::Unavailable,
                    static_cast<std::uint32_t>(rc),
                    "kaihenOpenHomebrewSession",
                    "HEN session unavailable");
            } else {
                HenStatus st{};
                rc = henGetStatus(&hen, &st);
                serviceClose(&hen);
                if (R_FAILED(rc)) {
                    snap.kaihen_status = ProbeValue<KaihenHenInfo>::failed(
                        ProbeStatus::Failed, static_cast<std::uint32_t>(rc), "henGetStatus", "henGetStatus failed");
                } else {
                    snap.kaihen_status = ProbeValue<KaihenHenInfo>::ok(
                        KaihenHenInfo{
                            static_cast<std::uint64_t>(st.process_id),
                            static_cast<std::uint32_t>(st.protocol_version),
                            static_cast<std::uint32_t>(st.initialization_result),
                            std::nullopt,
                            false,
                        },
                        "henGetStatus");
                }
            }
        }
    }

    // Firmware version via set:sys (guarded)
    {
        const Result init_rc = setsysInitialize();
        if (R_FAILED(init_rc)) {
            snap.firmware_version = ProbeValue<std::string>::failed(
                ProbeStatus::Unavailable, static_cast<std::uint32_t>(init_rc), "setsysInitialize", "set:sys unavailable");
        } else {
            SetSysFirmwareVersion fw{};
            const Result fw_rc = setsysGetFirmwareVersion(&fw);
            setsysExit();
            if (R_FAILED(fw_rc)) {
                snap.firmware_version = ProbeValue<std::string>::failed(
                    ProbeStatus::Failed, static_cast<std::uint32_t>(fw_rc), "setsysGetFirmwareVersion", "Firmware query failed");
            } else {
                const std::string ver = bounded_cstr(fw.display_version, sizeof(fw.display_version));
                snap.firmware_version = ProbeValue<std::string>::ok(ver, "setsysGetFirmwareVersion");
            }
        }
    }

    // Operation mode & APM performance mode
    {
        const AppletOperationMode op = appletGetOperationMode();
        if (op == AppletOperationMode_Handheld) {
            snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Handheld, "appletGetOperationMode");
        } else if (op == AppletOperationMode_Console) {
            snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Docked, "appletGetOperationMode");
        } else {
            snap.operation_mode = ProbeValue<OperationMode>::failed(
                ProbeStatus::Unavailable,
                0U,
                "appletGetOperationMode",
                "Unknown operation mode");
        }
    }
    {
        const Result apm_init = apmInitialize();
        if (R_FAILED(apm_init)) {
            snap.performance_mode = ProbeValue<PerformanceMode>::failed(
                ProbeStatus::Unavailable, static_cast<std::uint32_t>(apm_init), "apmInitialize", "apm unavailable");
            snap.performance_config = ProbeValue<std::uint32_t>::failed(
                ProbeStatus::Unavailable, static_cast<std::uint32_t>(apm_init), "apmInitialize", "apm unavailable");
        } else {
            ApmPerformanceMode pm = ApmPerformanceMode_Invalid;
            const Result pm_rc = apmGetPerformanceMode(&pm);
            if (R_FAILED(pm_rc)) {
                snap.performance_mode = ProbeValue<PerformanceMode>::failed(
                    ProbeStatus::Failed, static_cast<std::uint32_t>(pm_rc), "apmGetPerformanceMode", "Failed");
                snap.performance_config = ProbeValue<std::uint32_t>::failed(
                    ProbeStatus::Failed, static_cast<std::uint32_t>(pm_rc), "apmGetPerformanceMode", "Failed");
            } else {
                if (pm == ApmPerformanceMode_Normal) {
                    snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apmGetPerformanceMode");
                } else if (pm == ApmPerformanceMode_Boost) {
                    snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Boost, "apmGetPerformanceMode");
                } else {
                    snap.performance_mode = ProbeValue<PerformanceMode>::failed(
                        ProbeStatus::Failed, 0U, "apmGetPerformanceMode", "Invalid performance mode");
                }
                u32 cfg = 0;
                const Result cfg_rc = apmGetPerformanceConfiguration(pm, &cfg);
                if (R_SUCCEEDED(cfg_rc)) {
                    snap.performance_config = ProbeValue<std::uint32_t>::ok(static_cast<std::uint32_t>(cfg), "apmGetPerformanceConfiguration");
                } else {
                    snap.performance_config = ProbeValue<std::uint32_t>::failed(
                        ProbeStatus::Failed, static_cast<std::uint32_t>(cfg_rc), "apmGetPerformanceConfiguration", "Failed");
                }
            }
            apmExit();
        }
    }

    // Clocks via clkrst (read-only)
    if (hosversionAtLeast(8, 0, 0)) {
        const Result clk_init = clkrstInitialize();
        if (R_FAILED(clk_init)) {
            const auto fail = ProbeValue<std::uint32_t>::failed(
                ProbeStatus::Unavailable, static_cast<std::uint32_t>(clk_init), "clkrstInitialize", "clkrst unavailable");
            snap.cpu_clock_hz = fail;
            snap.gpu_clock_hz = fail;
            snap.emc_clock_hz = fail;
        } else {
            snap.cpu_clock_hz = probe_clkrst_rate(PcvModuleId_CpuBus, "CpuBus");
            snap.gpu_clock_hz = probe_clkrst_rate(PcvModuleId_GPU, "GPU");
            snap.emc_clock_hz = probe_clkrst_rate(PcvModuleId_EMC, "EMC");
            clkrstExit();
        }
    } else {
        const auto unsup = ProbeValue<std::uint32_t>::failed(
            ProbeStatus::Unsupported, 0U, "clkrst", "Requires HOS >= 8.0.0");
        snap.cpu_clock_hz = unsup;
        snap.gpu_clock_hz = unsup;
        snap.emc_clock_hz = unsup;
    }

    // Temperatures via ts (read-only)
    {
        const Result ts_init = tsInitialize();
        if (R_FAILED(ts_init)) {
            const auto fail = ProbeValue<std::int32_t>::failed(
                ProbeStatus::Unavailable, static_cast<std::uint32_t>(ts_init), "tsInitialize", "ts unavailable");
            snap.soc_temp_mc = fail;
            snap.pcb_temp_mc = fail;
        } else {
            snap.soc_temp_mc = probe_ts_temp(TsDeviceCode_LocationExternal, TsLocation_External, "SoC");
            snap.pcb_temp_mc = probe_ts_temp(TsDeviceCode_LocationInternal, TsLocation_Internal, "PCB");
            tsExit();
        }
    }

    // Non-destructive SD card capacity via statvfs("sdmc:/")
    {
        struct statvfs sv{};
        errno = 0;
        if (::statvfs("sdmc:/", &sv) == 0) {
            const std::uint64_t unit =
                (sv.f_frsize > 0UL) ? static_cast<std::uint64_t>(sv.f_frsize)
                                    : static_cast<std::uint64_t>(sv.f_bsize);
            if (unit > 0ULL) {
                snap.sd_total_bytes = ProbeValue<std::uint64_t>::ok(
                    static_cast<std::uint64_t>(sv.f_blocks) * unit, "statvfs(sdmc:/)");
                snap.sd_free_bytes = ProbeValue<std::uint64_t>::ok(
                    static_cast<std::uint64_t>(sv.f_bavail) * unit, "statvfs(sdmc:/)");
            } else {
                snap.sd_total_bytes = ProbeValue<std::uint64_t>::failed(
                    ProbeStatus::Unavailable, 0U, "statvfs(sdmc:/)", "Zero block size");
                snap.sd_free_bytes = snap.sd_total_bytes;
            }
        } else {
            const auto err = static_cast<std::uint32_t>(errno);
            const std::string reason = std::strerror(errno);
            snap.sd_total_bytes = ProbeValue<std::uint64_t>::failed(
                ProbeStatus::Unavailable, err, "statvfs(sdmc:/)", reason);
            snap.sd_free_bytes = snap.sd_total_bytes;
        }
    }

    snap.launch_context = classify_launch_context(snap);
    return snap;
}

}  // namespace kaibench::platform
