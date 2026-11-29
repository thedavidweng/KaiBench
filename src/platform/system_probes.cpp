#include "platform/system_probes.hpp"

#include "i18n/strings.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/statvfs.h>

namespace kaibench::platform {

namespace {

constexpr std::uint64_t kNs2AppIdMin = 0x0400000000010000ULL;
constexpr std::uint64_t kNs2AppIdMax = 0x04FFFFFFFFFFFFFFULL;
constexpr std::uint64_t kNs1AppIdMin = 0x0100000000010000ULL;
constexpr std::uint64_t kNs1AppIdMax = 0x01FFFFFFFFFFFFFFULL;
constexpr std::uint32_t kHosVersion20 = (20U << 16U);

const char* probe_status_name(ProbeStatus status) noexcept {
    switch (status) {
        case ProbeStatus::Ok:
            return "Ok";
        case ProbeStatus::Unavailable:
            return "Unavailable";
        case ProbeStatus::Unsupported:
            return "Unsupported";
        case ProbeStatus::Failed:
            return "Failed";
    }
    return "Unavailable";
}

}  // namespace

std::string format_hex64(std::uint64_t value) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%016llX", static_cast<unsigned long long>(value));
    return std::string(buf);
}

std::string format_hex32(std::uint32_t value) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned int>(value));
    return std::string(buf);
}

std::string format_unavailable_status(ProbeStatus status,
                                      std::uint32_t raw_result,
                                      const std::string& reason) {
    std::string out = probe_status_name(status);
    if (raw_result != 0U) {
        out += " (rc=" + format_hex32(raw_result) + ")";
    } else if (!reason.empty()) {
        out += " (" + reason + ")";
    }
    return out;
}

std::string format_bytes_mib(std::uint64_t bytes) {
    const double mib = static_cast<double>(bytes) / (1024.0 * 1024.0);
    char buf[40];
    if (mib >= 1024.0) {
        std::snprintf(buf, sizeof(buf), "%.2f GiB (%.0f MiB)", mib / 1024.0, mib);
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f MiB", mib);
    }
    return std::string(buf);
}

std::string format_hz_mhz(std::uint64_t hz) {
    const double mhz = static_cast<double>(hz) / 1'000'000.0;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f MHz", mhz);
    return std::string(buf);
}

std::string format_temp_mc(std::int32_t millicelsius) {
    const double c = static_cast<double>(millicelsius) / 1000.0;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f °C (%d mC)", c, millicelsius);
    return std::string(buf);
}

std::string format_hos_version(std::uint32_t hos_version_raw) {
    const unsigned major = (hos_version_raw >> 16U) & 0xFFU;
    const unsigned minor = (hos_version_raw >> 8U) & 0xFFU;
    const unsigned micro = hos_version_raw & 0xFFU;
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%u.%u.%u", major, minor, micro);
    return std::string(buf);
}

std::string format_double_2(double value) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.2f", value);
    return std::string(buf);
}

unsigned popcount64(std::uint64_t mask) noexcept {
    unsigned count = 0U;
    while (mask != 0ULL) {
        count += static_cast<unsigned>(mask & 1ULL);
        mask >>= 1U;
    }
    return count;
}

const char* launch_context_label(LaunchContextKind kind) noexcept {
    switch (kind) {
        case LaunchContextKind::Ns2Native:
            return i18n::tr(i18n::Str::LaunchNs2Native);
        case LaunchContextKind::Ns1Compat:
            return i18n::tr(i18n::Str::LaunchNs1Compat);
        case LaunchContextKind::Unknown:
            return i18n::tr(i18n::Str::LaunchUnknown);
    }
    return i18n::tr(i18n::Str::LaunchUnknown);
}

const char* launch_context_short_id(LaunchContextKind kind) noexcept {
    switch (kind) {
        case LaunchContextKind::Ns2Native:
            return "ns2_native";
        case LaunchContextKind::Ns1Compat:
            return "ns1_compat";
        case LaunchContextKind::Unknown:
            return "unknown";
    }
    return "unknown";
}

const char* operation_mode_label(OperationMode mode) noexcept {
    switch (mode) {
        case OperationMode::Handheld:
            return i18n::tr(i18n::Str::ModeHandheld);
        case OperationMode::Docked:
            return i18n::tr(i18n::Str::ModeDocked);
        case OperationMode::Unknown:
            return i18n::tr(i18n::Str::ModeUnknown);
    }
    return i18n::tr(i18n::Str::ModeUnknown);
}

const char* performance_mode_label(PerformanceMode mode) noexcept {
    switch (mode) {
        case PerformanceMode::Normal:
            return i18n::tr(i18n::Str::PerfNormal);
        case PerformanceMode::Boost:
            return i18n::tr(i18n::Str::PerfBoost);
        case PerformanceMode::Unknown:
            return i18n::tr(i18n::Str::ValUnknown);
    }
    return i18n::tr(i18n::Str::ValUnknown);
}

const char* classify_program_id_range(std::uint64_t program_id) noexcept {
    if (program_id >= kNs2AppIdMin && program_id <= kNs2AppIdMax) {
        return "ns2_app_range";
    }
    if (program_id >= kNs1AppIdMin && program_id <= kNs1AppIdMax) {
        return "ns1_app_range";
    }
    return "outside_app_range";
}

RuntimePolicyObservation observe_runtime_policy(const SystemProbeSnapshot& snap) {
    RuntimePolicyObservation pol{};
    if (snap.is_application.ok()) {
        pol.is_application = *snap.is_application.value;
    }
    if (snap.allowed_core_mask.ok()) {
        pol.allowed_core_mask = *snap.allowed_core_mask.value;
        pol.permitted_core_count = static_cast<std::uint32_t>(popcount64(*snap.allowed_core_mask.value));
    }
    if (snap.total_memory_bytes.ok()) {
        pol.process_memory_limit_bytes = *snap.total_memory_bytes.value;
    }
    if (snap.used_memory_bytes.ok()) {
        pol.process_memory_used_bytes = *snap.used_memory_bytes.value;
    }
    if (snap.remaining_memory_bytes.ok()) {
        pol.process_memory_remaining_bytes = *snap.remaining_memory_bytes.value;
    } else if (snap.total_memory_bytes.ok() && snap.used_memory_bytes.ok()) {
        const std::uint64_t tot = *snap.total_memory_bytes.value;
        const std::uint64_t used = *snap.used_memory_bytes.value;
        pol.process_memory_remaining_bytes = (tot > used) ? (tot - used) : 0ULL;
    }
    if (snap.heap_override_size_bytes.ok()) {
        pol.heap_override_bytes = *snap.heap_override_size_bytes.value;
    }
    pol.vulkan_available = snap.vulkan_available;
    pol.vk_init_result = snap.vk_init_result;

    std::string s;
    if (pol.allowed_core_mask.has_value()) {
        s += "cores=" + std::to_string(pol.permitted_core_count) + " (" + format_hex64(*pol.allowed_core_mask) + ")";
    } else {
        s += "cores=unavailable";
    }
    if (pol.process_memory_limit_bytes.has_value()) {
        s += ", mem_limit=" + format_bytes_mib(*pol.process_memory_limit_bytes);
    } else {
        s += ", mem_limit=unavailable";
    }
    if (pol.process_memory_remaining_bytes.has_value()) {
        s += ", mem_rem=" + format_bytes_mib(*pol.process_memory_remaining_bytes);
    }
    if (pol.heap_override_bytes.has_value()) {
        s += ", heap_override=" + format_bytes_mib(*pol.heap_override_bytes);
    }
    s += pol.vulkan_available ? ", vulkan=ok" : (", vulkan=unavailable(" + std::to_string(pol.vk_init_result) + ")");
    pol.summary = std::move(s);
    return pol;
}

LaunchContext classify_launch_context(const SystemProbeSnapshot& snap) {
    LaunchContext ctx{};
    ctx.hardware_limits_inferred_from_program_id = false;
    ctx.runtime_policy = observe_runtime_policy(snap);
    bool has_conflict = false;

    // Signal 1: Program ID classification ONLY (never infer hardware limits from Program ID)
    LaunchContextKind pid_candidate = LaunchContextKind::Unknown;
    if (!snap.program_id.ok()) {
        ctx.program_id_classification = "unavailable";
        ctx.evidence.push_back("program_id=" + format_probe_result(snap.program_id));
        ctx.evidence.push_back("program_id_classification=unavailable (limits_inferred=false)");
        has_conflict = true;
    } else {
        const std::uint64_t pid = *snap.program_id.value;
        ctx.program_id_classification = classify_program_id_range(pid);
        if (ctx.program_id_classification == "ns2_app_range") {
            pid_candidate = LaunchContextKind::Ns2Native;
        } else if (ctx.program_id_classification == "ns1_app_range") {
            pid_candidate = LaunchContextKind::Ns1Compat;
        } else {
            has_conflict = true;
        }
        ctx.evidence.push_back("program_id=" + format_hex64(pid) + " (" +
                               ctx.program_id_classification + ", limits_inferred=false)");
    }

    // Signal 2: Loader / HEN / HOS runtime evidence
    std::string hos_ev = "hos_version=";
    if (snap.hos_version_raw != 0U) {
        hos_ev += format_hos_version(snap.hos_version_raw);
    } else {
        hos_ev += "unavailable";
    }
    hos_ev += snap.hos_is_kaihen ? " kaihen=true" : " kaihen=false";
    if (snap.hos_is_atmosphere) {
        hos_ev += " atmosphere=true";
    }
    if (!snap.loader_info.empty()) {
        hos_ev += " loader=" + snap.loader_info;
    }
    ctx.evidence.push_back(hos_ev);

    if (snap.kaihen_status.ok()) {
        std::string hen_ev = "kaihen_hen=proto_v" +
                             std::to_string(snap.kaihen_status.value->protocol_version) +
                             " init_rc=" + format_hex32(snap.kaihen_status.value->initialization_result);
        if (snap.kaihen_status.value->build_identity.has_value() &&
            !snap.kaihen_status.value->build_identity->empty()) {
            hen_ev += " build=" + *snap.kaihen_status.value->build_identity;
        } else {
            hen_ev += " build=unavailable (protocol_does_not_identify_build)";
        }
        ctx.evidence.push_back(std::move(hen_ev));
    } else if (snap.kaihen_status.raw_result != 0U) {
        ctx.evidence.push_back("kaihen_hen=" + format_probe_result(snap.kaihen_status));
    }

    if (snap.loader_context_hint.has_value() && pid_candidate != LaunchContextKind::Unknown &&
        *snap.loader_context_hint != pid_candidate) {
        ctx.evidence.push_back(std::string("conflict: loader_hint=") +
                               launch_context_short_id(*snap.loader_context_hint) +
                               " disagrees with program_id");
        has_conflict = true;
    }

    if (pid_candidate == LaunchContextKind::Ns2Native && snap.hos_version_raw != 0U &&
        snap.hos_version_raw < kHosVersion20) {
        ctx.evidence.push_back("conflict: ns2_app_range requires HOS >= 20.0.0");
        has_conflict = true;
    }

    if (snap.is_application.ok()) {
        ctx.evidence.push_back(std::string("is_application=") +
                               (*snap.is_application.value ? "true" : "false"));
        if (!*snap.is_application.value && pid_candidate != LaunchContextKind::Unknown) {
            ctx.evidence.push_back("conflict: app Program ID reported is_application=false");
            has_conflict = true;
        }
    }

    // Signal 3: Corroborating runtime policy & resource probes (observed, never inferred from Program ID)
    ctx.evidence.push_back("observed_runtime_policy: " + ctx.runtime_policy.summary);

    if (!snap.total_memory_bytes.ok() || *snap.total_memory_bytes.value == 0ULL) {
        ctx.evidence.push_back("total_memory=" + format_probe_result(snap.total_memory_bytes));
        has_conflict = true;
    } else {
        ctx.evidence.push_back("total_memory=" + format_bytes_mib(*snap.total_memory_bytes.value));
        if (snap.used_memory_bytes.ok() && *snap.used_memory_bytes.value > *snap.total_memory_bytes.value) {
            ctx.evidence.push_back("conflict: used_memory exceeds total_memory");
            has_conflict = true;
        }
        if (snap.heap_override_size_bytes.ok() &&
            *snap.heap_override_size_bytes.value > *snap.total_memory_bytes.value) {
            ctx.evidence.push_back("conflict: heap_override exceeds total_memory");
            has_conflict = true;
        }
    }

    if (!snap.allowed_core_mask.ok() || *snap.allowed_core_mask.value == 0ULL) {
        ctx.evidence.push_back("core_mask=" + format_probe_result(snap.allowed_core_mask));
        has_conflict = true;
    } else {
        const std::uint64_t mask = *snap.allowed_core_mask.value;
        ctx.evidence.push_back("core_mask=" + format_hex64(mask) +
                               " (" + std::to_string(popcount64(mask)) + " cores)");
        if (snap.observed_processor_id.ok()) {
            const std::uint32_t cpu = *snap.observed_processor_id.value;
            ctx.evidence.push_back("observed_cpu=" + std::to_string(cpu));
            if (cpu >= 64U || ((mask >> cpu) & 1ULL) == 0ULL) {
                ctx.evidence.push_back("conflict: observed_cpu not permitted by core_mask");
                has_conflict = true;
            }
        }
    }

    if (snap.heap_override_size_bytes.ok()) {
        ctx.evidence.push_back("heap_override=" + format_bytes_mib(*snap.heap_override_size_bytes.value));
    }

    if (snap.vulkan_available) {
        ctx.evidence.push_back("vulkan=ok");
    } else {
        ctx.evidence.push_back("vulkan=unavailable (VkResult=" +
                               std::to_string(snap.vk_init_result) + ")");
    }

    if (has_conflict || pid_candidate == LaunchContextKind::Unknown) {
        ctx.kind = LaunchContextKind::Unknown;
    } else {
        ctx.kind = pid_candidate;
    }
    return ctx;
}

#if !defined(KAIBENCH_TARGET_NS2)
SystemProbeSnapshot collect_system_probes(bool vulkan_available,
                                          std::int32_t vk_init_result,
                                          std::uint32_t vk_device_count,
                                          std::uint32_t vk_api_version,
                                          std::uint32_t vk_driver_version,
                                          std::string vk_device_name) {
    SystemProbeSnapshot snap{};
    snap.vulkan_available = vulkan_available;
    snap.vk_init_result = vk_init_result;
    snap.vk_device_count = vk_device_count;
    snap.vk_api_version = vk_api_version;
    snap.vk_driver_version = vk_driver_version;
    snap.vk_device_name = std::move(vk_device_name);
    struct statvfs sv{};
    errno = 0;
    if (::statvfs(".", &sv) == 0) {
        const std::uint64_t unit =
            (sv.f_frsize > 0UL) ? static_cast<std::uint64_t>(sv.f_frsize)
                                : static_cast<std::uint64_t>(sv.f_bsize);
        if (unit > 0ULL) {
            snap.sd_total_bytes = ProbeValue<std::uint64_t>::ok(
                static_cast<std::uint64_t>(sv.f_blocks) * unit, "statvfs(.)");
            snap.sd_free_bytes = ProbeValue<std::uint64_t>::ok(
                static_cast<std::uint64_t>(sv.f_bavail) * unit, "statvfs(.)");
        }
    }
    snap.launch_context = classify_launch_context(snap);
    return snap;
}
#endif

}  // namespace kaibench::platform
