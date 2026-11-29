#include "test_runner.hpp"
#include "platform/system_probes.hpp"

namespace {

using kaibench::platform::LaunchContextKind;
using kaibench::platform::OperationMode;
using kaibench::platform::PerformanceMode;
using kaibench::platform::ProbeStatus;
using kaibench::platform::ProbeValue;
using kaibench::platform::SystemProbeSnapshot;
using kaibench::platform::classify_launch_context;
using kaibench::platform::format_probe_result;

SystemProbeSnapshot make_valid_ns2_snapshot() {
    SystemProbeSnapshot snap{};
    snap.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000010000ULL, "svcGetInfo");
    snap.is_application = ProbeValue<bool>::ok(true, "svcGetInfo");
    snap.hos_version_raw = (20U << 16U);  // 20.0.0
    snap.hos_is_kaihen = true;
    snap.hos_is_atmosphere = true;
    snap.loader_info = "nx-hbloader";
    snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(4ULL * 1024ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.used_memory_bytes = ProbeValue<std::uint64_t>::ok(256ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.heap_override_size_bytes = ProbeValue<std::uint64_t>::ok(512ULL * 1024ULL * 1024ULL, "envGetHeapOverrideSize");
    snap.allocator_total_bytes = ProbeValue<std::uint64_t>::ok(512ULL * 1024ULL * 1024ULL, "heapGetTotalSize");
    snap.allocator_free_bytes = ProbeValue<std::uint64_t>::ok(500ULL * 1024ULL * 1024ULL, "heapGetFreeSize");
    snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(0x3FULL, "svcGetInfo");
    snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(0U, "svcGetCurrentProcessorNumber");
    snap.tick_freq_hz = ProbeValue<std::uint64_t>::ok(31250000ULL, "armGetSystemTickFreq");
    snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Handheld, "appletGetOperationMode");
    snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apmGetPerformanceMode");
    snap.vulkan_available = true;
    snap.vk_init_result = 0;
    return snap;
}

KB_TEST(classifies_ns2_native_when_program_id_and_probes_agree) {
    const SystemProbeSnapshot snap = make_valid_ns2_snapshot();
    const auto ctx = classify_launch_context(snap);
    KB_EXPECT_EQ(ctx.kind, LaunchContextKind::Ns2Native);
    KB_EXPECT_FALSE(ctx.evidence.empty());
}

KB_TEST(classifies_ns1_compat_even_when_vulkan_is_unavailable) {
    SystemProbeSnapshot snap = make_valid_ns2_snapshot();
    snap.program_id = ProbeValue<std::uint64_t>::ok(0x0100000000010000ULL, "svcGetInfo");
    snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(3ULL * 1024ULL * 1024ULL * 1024ULL, "svcGetInfo");
    snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(0x07ULL, "svcGetInfo");
    snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(2U, "svcGetCurrentProcessorNumber");
    snap.vulkan_available = false;
    snap.vk_init_result = -3;  // VK_ERROR_INITIALIZATION_FAILED

    const auto ctx = classify_launch_context(snap);
    KB_EXPECT_EQ(ctx.kind, LaunchContextKind::Ns1Compat);
    KB_EXPECT_FALSE(ctx.evidence.empty());
}

KB_TEST(classifies_unknown_when_program_id_probe_fails_and_preserves_error) {
    SystemProbeSnapshot snap = make_valid_ns2_snapshot();
    constexpr std::uint32_t kSvcInvalidEnum = 0xF001U;
    snap.program_id = ProbeValue<std::uint64_t>::failed(
        ProbeStatus::Failed, kSvcInvalidEnum, "svcGetInfo", "InfoType_ProgramId failed");

    KB_EXPECT_FALSE(snap.program_id.ok());
    KB_EXPECT_FALSE(snap.program_id.value.has_value());
    KB_EXPECT_EQ(snap.program_id.raw_result, kSvcInvalidEnum);
    KB_EXPECT_TRUE(format_probe_result(snap.program_id).find("0x0000F001") != std::string::npos);

    const auto ctx = classify_launch_context(snap);
    KB_EXPECT_EQ(ctx.kind, LaunchContextKind::Unknown);
    KB_EXPECT_FALSE(ctx.evidence.empty());
}

KB_TEST(classifies_unknown_for_non_app_program_id_range) {
    SystemProbeSnapshot snap = make_valid_ns2_snapshot();
    snap.program_id = ProbeValue<std::uint64_t>::ok(0x0100000000001000ULL, "svcGetInfo");

    const auto ctx = classify_launch_context(snap);
    KB_EXPECT_EQ(ctx.kind, LaunchContextKind::Unknown);
}

KB_TEST(classifies_unknown_when_resource_probes_are_missing_or_conflicting) {
    // Missing memory budget probe -> unknown
    {
        SystemProbeSnapshot snap = make_valid_ns2_snapshot();
        snap.total_memory_bytes = ProbeValue<std::uint64_t>::failed(
            ProbeStatus::Unsupported, 0xD801U, "svcGetInfo", "TotalMemorySize unsupported");
        KB_EXPECT_EQ(classify_launch_context(snap).kind, LaunchContextKind::Unknown);
    }
    // Observed CPU outside allowed core mask -> unknown
    {
        SystemProbeSnapshot snap = make_valid_ns2_snapshot();
        snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(0x07ULL, "svcGetInfo");
        snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(4U, "svcGetCurrentProcessorNumber");
        KB_EXPECT_EQ(classify_launch_context(snap).kind, LaunchContextKind::Unknown);
    }
    // NS2 Program ID with HOS < 20.0.0 -> conflict -> unknown
    {
        SystemProbeSnapshot snap = make_valid_ns2_snapshot();
        snap.hos_version_raw = (19U << 16U);  // 19.0.0
        KB_EXPECT_EQ(classify_launch_context(snap).kind, LaunchContextKind::Unknown);
    }
    // NS2 Program ID with explicit IsApplication == false -> conflict -> unknown
    {
        SystemProbeSnapshot snap = make_valid_ns2_snapshot();
        snap.is_application = ProbeValue<bool>::ok(false, "svcGetInfo");
        KB_EXPECT_EQ(classify_launch_context(snap).kind, LaunchContextKind::Unknown);
    }
    // Missing allowed_core_mask -> unknown
    {
        SystemProbeSnapshot snap = make_valid_ns2_snapshot();
        snap.allowed_core_mask = ProbeValue<std::uint64_t>::failed(
            ProbeStatus::Failed, 0xE401U, "svcGetInfo", "CoreMask failed");
        KB_EXPECT_EQ(classify_launch_context(snap).kind, LaunchContextKind::Unknown);
    }
    // Explicit loader context hint conflicts with Program ID -> unknown
    {
        SystemProbeSnapshot snap = make_valid_ns2_snapshot();
        snap.loader_context_hint = LaunchContextKind::Ns1Compat;
        KB_EXPECT_EQ(classify_launch_context(snap).kind, LaunchContextKind::Unknown);
    }
}

KB_TEST(failed_telemetry_probes_never_report_zero_as_valid_value) {
    constexpr std::uint32_t kIncompatSysVer = 0x4A01U;
    const auto temp = ProbeValue<std::int32_t>::failed(
        ProbeStatus::Unsupported, kIncompatSysVer, "tsSessionGetTemperature", "Unsupported on HOS");
    KB_EXPECT_FALSE(temp.ok());
    KB_EXPECT_FALSE(temp.value.has_value());
    KB_EXPECT_EQ(temp.raw_result, kIncompatSysVer);
    const std::string text = format_probe_result(temp);
    KB_EXPECT_TRUE(text.find("Unsupported") != std::string::npos);
    KB_EXPECT_TRUE(text.find("0x00004A01") != std::string::npos);
}

KB_TEST(program_id_classification_is_separate_from_runtime_policy_and_hen_build_identity) {
    SystemProbeSnapshot snap = make_valid_ns2_snapshot();
    snap.remaining_memory_bytes = ProbeValue<std::uint64_t>::ok(
        3840ULL * 1024ULL * 1024ULL, "derived: TotalMemorySize - UsedMemorySize");
    snap.kaihen_status = ProbeValue<kaibench::platform::KaihenHenInfo>::ok(
        kaibench::platform::KaihenHenInfo{0x1234ULL, 7U, 0U, std::nullopt, false},
        "henGetStatus");

    const auto ctx = classify_launch_context(snap);
    KB_EXPECT_EQ(ctx.kind, LaunchContextKind::Ns2Native);
    KB_EXPECT_EQ(ctx.program_id_classification, "ns2_app_range");
    KB_EXPECT_FALSE(ctx.hardware_limits_inferred_from_program_id);
    KB_EXPECT_EQ(ctx.runtime_policy.permitted_core_count, 6U);
    KB_EXPECT_EQ(ctx.runtime_policy.process_memory_limit_bytes,
                 std::optional<std::uint64_t>(4ULL * 1024ULL * 1024ULL * 1024ULL));
    KB_EXPECT_EQ(ctx.runtime_policy.process_memory_remaining_bytes,
                 std::optional<std::uint64_t>(3840ULL * 1024ULL * 1024ULL));
    KB_EXPECT_EQ(ctx.runtime_policy.heap_override_bytes,
                 std::optional<std::uint64_t>(512ULL * 1024ULL * 1024ULL));
    KB_EXPECT_TRUE(ctx.runtime_policy.vulkan_available);

    bool saw_hen_proto_note = false;
    bool saw_policy_ev = false;
    for (const auto& ev : ctx.evidence) {
        if (ev.find("protocol_does_not_identify_build") != std::string::npos) {
            saw_hen_proto_note = true;
        }
        if (ev.find("observed_runtime_policy:") != std::string::npos) {
            saw_policy_ev = true;
        }
    }
    KB_EXPECT_TRUE(saw_hen_proto_note);
    KB_EXPECT_TRUE(saw_policy_ev);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
