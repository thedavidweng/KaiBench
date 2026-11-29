#include "report/json_v1.hpp"
#include "platform/host_profile.hpp"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace kaibench::report {

namespace {

using namespace kaibench::bench;
using namespace kaibench::platform;

const char* probe_status_str(ProbeStatus s) noexcept {
    switch (s) {
        case ProbeStatus::Ok:
            return "OK";
        case ProbeStatus::Unavailable:
            return "UNAVAILABLE";
        case ProbeStatus::Unsupported:
            return "UNSUPPORTED";
        case ProbeStatus::Failed:
            return "FAILED";
    }
    return "UNAVAILABLE";
}

bool parse_probe_status_strict(std::string_view s, ProbeStatus& out) noexcept {
    if (s == "OK") { out = ProbeStatus::Ok; return true; }
    if (s == "UNAVAILABLE") { out = ProbeStatus::Unavailable; return true; }
    if (s == "UNSUPPORTED") { out = ProbeStatus::Unsupported; return true; }
    if (s == "FAILED") { out = ProbeStatus::Failed; return true; }
    return false;
}

bool parse_profile_strict(std::string_view s, RunProfile& out) noexcept {
    if (s == "quick") { out = RunProfile::Quick; return true; }
    if (s == "standard") { out = RunProfile::Standard; return true; }
    return false;
}

bool parse_run_status_strict(std::string_view s, RunStatus& out) noexcept {
    if (s == "completed") { out = RunStatus::Completed; return true; }
    if (s == "partial") { out = RunStatus::Partial; return true; }
    if (s == "cancelled") { out = RunStatus::Cancelled; return true; }
    if (s == "failed") { out = RunStatus::Failed; return true; }
    return false;
}

bool parse_subtest_status_strict(std::string_view s, SubtestStatus& out) noexcept {
    if (s == "COMPLETED") { out = SubtestStatus::Completed; return true; }
    if (s == "SKIPPED_INSUFFICIENT_MEMORY") { out = SubtestStatus::SkippedInsufficientMemory; return true; }
    if (s == "SKIPPED_INSUFFICIENT_STORAGE") { out = SubtestStatus::SkippedInsufficientStorage; return true; }
    if (s == "SKIPPED_THERMAL_SENSOR_UNAVAILABLE") { out = SubtestStatus::SkippedThermalSensorUnavailable; return true; }
    if (s == "UNSUPPORTED") { out = SubtestStatus::Unsupported; return true; }
    if (s == "FAILED") { out = SubtestStatus::Failed; return true; }
    if (s == "CANCELLED") { out = SubtestStatus::Cancelled; return true; }
    if (s == "THERMAL_ABORT") { out = SubtestStatus::ThermalAbort; return true; }
    if (s == "disabled_pending_live_display_lifecycle") {
        out = SubtestStatus::DisabledPendingLiveDisplayLifecycle;
        return true;
    }
    return false;
}

const char* op_mode_id(OperationMode m) noexcept {
    switch (m) {
        case OperationMode::Handheld:
            return "handheld";
        case OperationMode::Docked:
            return "docked";
        case OperationMode::Unknown:
            return "unknown";
    }
    return "unknown";
}

bool parse_op_mode_strict(std::string_view s, OperationMode& out) noexcept {
    if (s == "handheld") { out = OperationMode::Handheld; return true; }
    if (s == "docked") { out = OperationMode::Docked; return true; }
    if (s == "unknown") { out = OperationMode::Unknown; return true; }
    return false;
}

const char* perf_mode_id(PerformanceMode m) noexcept {
    switch (m) {
        case PerformanceMode::Normal:
            return "normal";
        case PerformanceMode::Boost:
            return "boost";
        case PerformanceMode::Unknown:
            return "unknown";
    }
    return "unknown";
}

bool parse_perf_mode_strict(std::string_view s, PerformanceMode& out) noexcept {
    if (s == "normal") { out = PerformanceMode::Normal; return true; }
    if (s == "boost") { out = PerformanceMode::Boost; return true; }
    if (s == "unknown") { out = PerformanceMode::Unknown; return true; }
    return false;
}

bool parse_launch_context_kind_strict(std::string_view s, LaunchContextKind& out) noexcept {
    if (s == "ns2_native") { out = LaunchContextKind::Ns2Native; return true; }
    if (s == "ns1_compat") { out = LaunchContextKind::Ns1Compat; return true; }
    if (s == "unknown") { out = LaunchContextKind::Unknown; return true; }
    return false;
}

bool is_valid_iso_utc(std::string_view iso) noexcept {
    if (iso.size() != 20U || iso[4] != '-' || iso[7] != '-' || iso[10] != 'T' ||
        iso[13] != ':' || iso[16] != ':' || iso[19] != 'Z') {
        return false;
    }
    for (std::size_t idx : {0U, 1U, 2U, 3U, 5U, 6U, 8U, 9U, 11U, 12U, 14U, 15U, 17U, 18U}) {
        if (iso[idx] < '0' || iso[idx] > '9') {
            return false;
        }
    }
    const auto d2 = [&](std::size_t off) -> int {
        return (iso[off] - '0') * 10 + (iso[off + 1U] - '0');
    };
    const int mo = d2(5U);
    const int day = d2(8U);
    const int hr = d2(11U);
    const int mi = d2(14U);
    const int sec = d2(17U);
    return mo >= 1 && mo <= 12 && day >= 1 && day <= 31 &&
           hr >= 0 && hr <= 23 && mi >= 0 && mi <= 59 && sec >= 0 && sec <= 60;
}

bool is_valid_hex64(std::string_view s) noexcept {
    if (s.size() != 18U || s[0] != '0' || (s[1] != 'x' && s[1] != 'X')) {
        return false;
    }
    for (std::size_t i = 2U; i < s.size(); ++i) {
        const char c = s[i];
        const bool is_hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!is_hex) return false;
    }
    return true;
}

bool is_canonical_result_unit(std::string_view u) noexcept {
    return u == "ns" || u == "MiB/s" || u == "IOPS" || u == "files/s" || u == "GFLOP/s" || u == "GOPS" ||
           u == "MTris/s" || u == "MPix/s" || u == "MTex/s" || u == "FPS" || u == "KDraws/s";
}

bool is_valid_report_suite(std::string_view s) noexcept {
    return s == "cpu" || s == "memory" || s == "gpu" || s == "storage" || s == "storage_sweep" ||
           s == "stress" || s == "host_profile" || s == "full";
}

bool is_valid_subtest_suite(std::string_view s) noexcept {
    return s == "cpu" || s == "memory" || s == "gpu" || s == "storage" || s == "stress";
}

bool is_valid_timing_method_vk(std::string_view s) noexcept {
    return s == "vk_timestamp" || s == "wall_clock_fence";
}

void append_escaped(std::string& out, std::string_view s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (c < 0x20U) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

void append_opt_double(std::string& out, const std::optional<double>& val) {
    if (!val.has_value() || !std::isfinite(*val)) {
        out += "null";
        return;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.12g", *val);
    std::string_view sv(buf);
    if (sv == "nan" || sv == "NaN" || sv == "inf" || sv == "-inf" || sv == "Infinity" ||
        sv == "-Infinity") {
        out += "null";
        return;
    }
    out += buf;
}

void append_opt_u64(std::string& out, const std::optional<std::uint64_t>& val) {
    if (!val.has_value()) {
        out += "null";
        return;
    }
    out += std::to_string(*val);
}

void append_opt_i32(std::string& out, const std::optional<std::int32_t>& val) {
    if (!val.has_value()) {
        out += "null";
        return;
    }
    out += std::to_string(*val);
}

void append_opt_u32(std::string& out, const std::optional<std::uint32_t>& val) {
    if (!val.has_value()) {
        out += "null";
        return;
    }
    out += std::to_string(*val);
}

void append_opt_string(std::string& out, const std::optional<std::string>& val) {
    if (!val.has_value()) {
        out += "null";
        return;
    }
    append_escaped(out, *val);
}

void append_structured_error(std::string& out, const StructuredError& err) {
    out += "{\"domain\":";
    append_escaped(out, err.domain);
    out += ",\"code\":";
    append_escaped(out, err.code);
    out += ",\"reason\":";
    append_escaped(out, err.reason);
    out += ",\"context\":";
    append_escaped(out, err.context);
    out += "}";
}

void append_worker_observations(std::string& out,
                                const std::vector<WorkerAffinityObservation>& obs) {
    out += "[";
    for (std::size_t i = 0; i < obs.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& w = obs[i];
        out += "{\"worker_index\":" + std::to_string(w.worker_index);
        out += ",\"target_core\":";
        append_opt_i32(out, w.target_core);
        out += ",\"observed_core_before\":";
        append_opt_u32(out, w.observed_core_before);
        out += ",\"observed_core_after\":";
        append_opt_u32(out, w.observed_core_after);
        out += ",\"pin_requested\":";
        out += (w.pin_requested ? "true" : "false");
        out += ",\"pin_attempted\":";
        out += (w.pin_attempted ? "true" : "false");
        out += ",\"pin_succeeded\":";
        out += (w.pin_succeeded ? "true" : "false");
        out += ",\"migrated\":";
        out += (w.migrated ? "true" : "false");
        out += ",\"error\":";
        if (w.error.has_value()) {
            append_structured_error(out, *w.error);
        } else {
            out += "null";
        }
        out += "}";
    }
    out += "]";
}

const char* display_scaling_mode_id(DisplayScalingMode m) noexcept {
    switch (m) {
        case DisplayScalingMode::Native720p: return "native_720p";
        case DisplayScalingMode::Native1080p: return "native_1080p";
        case DisplayScalingMode::Upscaled720pTo1080p: return "upscaled_720p_to_1080p";
        case DisplayScalingMode::Custom: return "custom";
        case DisplayScalingMode::Unknown: return "unknown";
    }
    return "unknown";
}

DisplayScalingMode parse_display_scaling_mode(std::string_view s) noexcept {
    if (s == "native_720p") return DisplayScalingMode::Native720p;
    if (s == "native_1080p") return DisplayScalingMode::Native1080p;
    if (s == "upscaled_720p_to_1080p") return DisplayScalingMode::Upscaled720pTo1080p;
    if (s == "custom") return DisplayScalingMode::Custom;
    return DisplayScalingMode::Unknown;
}

template <typename T>
void append_probe_field(std::string& out,
                        const char* key,
                        const ProbeValue<T>& probe,
                        const char* unit,
                        bool as_signed = false) {
    append_escaped(out, key);
    out += ":{\"value\":";
    if (probe.ok()) {
        if constexpr (std::is_same_v<T, std::string>) {
            append_escaped(out, *probe.value);
        } else if constexpr (std::is_same_v<T, bool>) {
            out += (*probe.value ? "true" : "false");
        } else if (as_signed) {
            out += std::to_string(static_cast<std::int64_t>(*probe.value));
        } else {
            out += std::to_string(static_cast<std::uint64_t>(*probe.value));
        }
    } else {
        out += "null";
    }
    out += ",\"unit\":";
    append_escaped(out, unit);
    out += ",\"status\":";
    append_escaped(out, probe_status_str(probe.status));
    out += ",\"source\":";
    append_escaped(out, probe.source);
    out += ",\"raw_result\":";
    out += std::to_string(probe.raw_result);
    out += ",\"error\":";
    if (!probe.ok() && (!probe.error_reason.empty() || probe.raw_result != 0U ||
                        probe.status != ProbeStatus::Unavailable)) {
        StructuredError err{
            "horizon_svc",
            probe.raw_result != 0U ? format_hex32(probe.raw_result) : probe_status_str(probe.status),
            probe.error_reason.empty() ? std::string(probe_status_str(probe.status))
                                       : probe.error_reason,
            key};
        append_structured_error(out, err);
    } else {
        out += "null";
    }
    out += "}";
}

void append_vulkan_error(std::string& out, const gpu::VulkanErrorRecord& err) {
    out += "{\"domain\":";
    append_escaped(out, err.domain);
    out += ",\"vk_result\":" + std::to_string(err.vk_result);
    out += ",\"code\":";
    append_escaped(out, err.code);
    out += ",\"reason\":";
    append_escaped(out, err.reason);
    out += ",\"context\":";
    append_escaped(out, err.context);
    out += "}";
}

const char* vk_device_type_id(gpu::VulkanDeviceType t) noexcept {
    switch (t) {
        case gpu::VulkanDeviceType::Other: return "other";
        case gpu::VulkanDeviceType::IntegratedGpu: return "integrated_gpu";
        case gpu::VulkanDeviceType::DiscreteGpu: return "discrete_gpu";
        case gpu::VulkanDeviceType::VirtualGpu: return "virtual_gpu";
        case gpu::VulkanDeviceType::Cpu: return "cpu";
        case gpu::VulkanDeviceType::Unknown: return "unknown";
    }
    return "unknown";
}

bool parse_vk_device_type_strict(std::string_view s, gpu::VulkanDeviceType& out) noexcept {
    if (s == "other") { out = gpu::VulkanDeviceType::Other; return true; }
    if (s == "integrated_gpu") { out = gpu::VulkanDeviceType::IntegratedGpu; return true; }
    if (s == "discrete_gpu") { out = gpu::VulkanDeviceType::DiscreteGpu; return true; }
    if (s == "virtual_gpu") { out = gpu::VulkanDeviceType::VirtualGpu; return true; }
    if (s == "cpu") { out = gpu::VulkanDeviceType::Cpu; return true; }
    if (s == "unknown") { out = gpu::VulkanDeviceType::Unknown; return true; }
    return false;
}

void append_vulkan_capabilities(std::string& out, const gpu::VulkanCapabilityReport& caps) {
    out += "{\"available\":";
    out += (caps.available ? "true" : "false");
    out += ",\"init_result\":" + std::to_string(caps.init_result);
    out += ",\"fatal_error\":";
    if (caps.fatal_error.has_value()) {
        append_vulkan_error(out, *caps.fatal_error);
    } else {
        out += "null";
    }
    out += ",\"instance_api_version\":" + std::to_string(caps.instance_api_version);
    out += ",\"device_count\":" + std::to_string(caps.device_count);
    out += ",\"device_api_version\":" + std::to_string(caps.device_api_version);
    out += ",\"driver_version\":" + std::to_string(caps.driver_version);
    out += ",\"vendor_id\":" + std::to_string(caps.vendor_id);
    out += ",\"device_id\":" + std::to_string(caps.device_id);
    out += ",\"device_type\":";
    append_escaped(out, vk_device_type_id(caps.device_type));
    out += ",\"device_name\":";
    append_escaped(out, caps.device_name);
    out += ",\"driver_id\":" + std::to_string(caps.driver_id);
    out += ",\"driver_name\":";
    append_escaped(out, caps.driver_name);
    out += ",\"driver_info\":";
    append_escaped(out, caps.driver_info);
    out += ",\"conformance_version\":";
    append_escaped(out, caps.conformance_version);
    out += ",\"is_unified_memory\":";
    out += (caps.is_unified_memory ? "true" : "false");
    out += ",\"memory_budget_ext_supported\":";
    out += (caps.memory_budget_ext_supported ? "true" : "false");
    out += ",\"selected_compute_queue_family\":";
    append_opt_u32(out, caps.selected_compute_queue_family);
    out += ",\"timestamp_valid_bits\":" + std::to_string(caps.timestamp_valid_bits);
    out += ",\"timestamp_period_ns\":";
    append_opt_double(out, static_cast<double>(caps.timestamp_period_ns));
    out += ",\"timestamps_supported\":";
    out += (caps.timestamps_supported ? "true" : "false");
    out += ",\"recommended_timing_method\":";
    append_escaped(out, caps.recommended_timing_method);
    out += ",\"selected_graphics_queue_family\":";
    append_opt_u32(out, caps.selected_graphics_queue_family);
    out += ",\"graphics_timestamp_valid_bits\":" + std::to_string(caps.graphics_timestamp_valid_bits);
    out += ",\"graphics_timestamps_supported\":";
    out += (caps.graphics_timestamps_supported ? "true" : "false");
    out += ",\"graphics_recommended_timing_method\":";
    append_escaped(out, caps.graphics_recommended_timing_method);

    out += ",\"features\":{";
    out += "\"shader_float64\":"; out += (caps.features.shader_float64 ? "true" : "false");
    out += ",\"shader_int64\":"; out += (caps.features.shader_int64 ? "true" : "false");
    out += ",\"shader_int16\":"; out += (caps.features.shader_int16 ? "true" : "false");
    out += ",\"shader_float16\":"; out += (caps.features.shader_float16 ? "true" : "false");
    out += ",\"storage_buffer_16bit_access\":"; out += (caps.features.storage_buffer_16bit_access ? "true" : "false");
    out += ",\"uniform_and_storage_buffer_16bit_access\":"; out += (caps.features.uniform_and_storage_buffer_16bit_access ? "true" : "false");
    out += ",\"subgroup_size_control\":"; out += (caps.features.subgroup_size_control ? "true" : "false");
    out += "}";

    out += ",\"ray_tracing\":{";
    out += "\"acceleration_structure_ext\":"; out += (caps.ray_tracing.acceleration_structure_ext ? "true" : "false");
    out += ",\"ray_tracing_pipeline_ext\":"; out += (caps.ray_tracing.ray_tracing_pipeline_ext ? "true" : "false");
    out += ",\"ray_query_ext\":"; out += (caps.ray_tracing.ray_query_ext ? "true" : "false");
    out += ",\"acceleration_structure_supported\":"; out += (caps.ray_tracing.acceleration_structure_supported ? "true" : "false");
    out += ",\"ray_tracing_pipeline_supported\":"; out += (caps.ray_tracing.ray_tracing_pipeline_supported ? "true" : "false");
    out += ",\"ray_query_supported\":"; out += (caps.ray_tracing.ray_query_supported ? "true" : "false");
    out += "}";

    out += ",\"memory_heaps\":[";
    for (std::size_t i = 0; i < caps.memory_heaps.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& h = caps.memory_heaps[i];
        out += "{\"heap_index\":" + std::to_string(h.heap_index);
        out += ",\"flags\":" + std::to_string(h.flags);
        out += ",\"is_device_local\":"; out += (h.is_device_local ? "true" : "false");
        out += ",\"capacity_bytes\":" + std::to_string(h.capacity_bytes);
        out += ",\"budget_bytes\":"; append_opt_u64(out, h.budget_bytes);
        out += ",\"usage_bytes\":"; append_opt_u64(out, h.usage_bytes);
        out += "}";
    }
    out += "]";

    out += ",\"queue_families\":[";
    for (std::size_t i = 0; i < caps.queue_families.size(); ++i) {
        if (i > 0) out.push_back(',');
        const auto& q = caps.queue_families[i];
        out += "{\"family_index\":" + std::to_string(q.family_index);
        out += ",\"queue_flags\":" + std::to_string(q.queue_flags);
        out += ",\"queue_count\":" + std::to_string(q.queue_count);
        out += ",\"timestamp_valid_bits\":" + std::to_string(q.timestamp_valid_bits);
        out += ",\"supports_compute\":"; out += (q.supports_compute ? "true" : "false");
        out += ",\"supports_graphics\":"; out += (q.supports_graphics ? "true" : "false");
        out += ",\"supports_transfer\":"; out += (q.supports_transfer ? "true" : "false");
        out += "}";
    }
    out += "]";

    out += ",\"extensions_count\":" + std::to_string(caps.extensions.empty() ? caps.recorded_extension_count : caps.extensions.size());
    out += ",\"sub_errors\":[";
    for (std::size_t i = 0; i < caps.sub_errors.size(); ++i) {
        if (i > 0) out.push_back(',');
        append_vulkan_error(out, caps.sub_errors[i]);
    }
    out += "]}";
}

// Minimal strict JSON DOM parser
struct JsonValue;
using JsonArray = std::vector<JsonValue>;
using JsonObject = std::map<std::string, JsonValue>;

struct JsonValue {
    std::variant<std::nullptr_t, bool, double, std::uint64_t, std::int64_t, std::string, JsonArray, JsonObject>
        data{nullptr};

    [[nodiscard]] bool is_null() const noexcept {
        return std::holds_alternative<std::nullptr_t>(data);
    }
    [[nodiscard]] const JsonObject* as_obj() const noexcept {
        return std::get_if<JsonObject>(&data);
    }
    [[nodiscard]] const JsonArray* as_arr() const noexcept {
        return std::get_if<JsonArray>(&data);
    }
    [[nodiscard]] const std::string* as_str() const noexcept {
        return std::get_if<std::string>(&data);
    }
    [[nodiscard]] std::optional<bool> as_bool() const noexcept {
        if (const auto* b = std::get_if<bool>(&data)) return *b;
        return std::nullopt;
    }
    [[nodiscard]] std::optional<double> as_double() const noexcept {
        if (const auto* d = std::get_if<double>(&data)) return *d;
        if (const auto* u = std::get_if<std::uint64_t>(&data)) return static_cast<double>(*u);
        if (const auto* i = std::get_if<std::int64_t>(&data)) return static_cast<double>(*i);
        return std::nullopt;
    }
    [[nodiscard]] std::optional<std::uint64_t> as_u64() const noexcept {
        if (const auto* u = std::get_if<std::uint64_t>(&data)) return *u;
        if (const auto* i = std::get_if<std::int64_t>(&data)) {
            return *i >= 0 ? std::optional<std::uint64_t>(static_cast<std::uint64_t>(*i))
                           : std::nullopt;
        }
        return std::nullopt;
    }
    [[nodiscard]] std::optional<std::int64_t> as_i64() const noexcept {
        if (const auto* i = std::get_if<std::int64_t>(&data)) return *i;
        if (const auto* u = std::get_if<std::uint64_t>(&data);
            u && *u <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return static_cast<std::int64_t>(*u);
        }
        return std::nullopt;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view src) noexcept : s_(src) {}

    bool parse(JsonValue& out, std::string& err) {
        skip_ws();
        if (!parse_value(out, err)) {
            return false;
        }
        skip_ws();
        if (pos_ != s_.size()) {
            err = "Unexpected trailing content in JSON";
            return false;
        }
        return true;
    }

private:
    std::string_view s_;
    std::size_t pos_{0};

    void skip_ws() noexcept {
        while (pos_ < s_.size() &&
               (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) {
            ++pos_;
        }
    }

    bool consume(char ch) noexcept {
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ch) {
            ++pos_;
            return true;
        }
        return false;
    }

    bool parse_value(JsonValue& out, std::string& err, unsigned depth = 0) {
        skip_ws();
        if (pos_ >= s_.size()) {
            err = "Unexpected end of JSON";
            return false;
        }
        const char ch = s_[pos_];
        if (depth >= 64 && (ch == '{' || ch == '[')) {
            err = "JSON exceeds the nesting limit";
            return false;
        }
        if (ch == '{') return parse_object(out, err, depth + 1);
        if (ch == '[') return parse_array(out, err, depth + 1);
        if (ch == '"') {
            std::string str;
            if (!parse_string(str, err)) return false;
            out.data = std::move(str);
            return true;
        }
        if (ch == 't' && s_.substr(pos_, 4) == "true") {
            pos_ += 4;
            out.data = true;
            return true;
        }
        if (ch == 'f' && s_.substr(pos_, 5) == "false") {
            pos_ += 5;
            out.data = false;
            return true;
        }
        if (ch == 'n' && s_.substr(pos_, 4) == "null") {
            pos_ += 4;
            out.data = nullptr;
            return true;
        }
        if (ch == '-' || std::isdigit(static_cast<unsigned char>(ch))) {
            return parse_number(out, err);
        }
        err = std::string("Unexpected character in JSON: ") + ch;
        return false;
    }

    bool parse_string(std::string& out, std::string& err) {
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            err = "Expected '\"'";
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') {
                return true;
            }
            if (c == '\\') {
                if (pos_ >= s_.size()) {
                    err = "Unterminated escape";
                    return false;
                }
                const char esc = s_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        auto code = parse_hex_quad();
                        if (code && *code >= 0xD800U && *code <= 0xDBFFU &&
                            s_.substr(pos_, 2) == "\\u") {
                            pos_ += 2;
                            const auto low = parse_hex_quad();
                            if (low && *low >= 0xDC00U && *low <= 0xDFFFU) {
                                *code = 0x10000U + ((*code - 0xD800U) << 10U) + (*low - 0xDC00U);
                            }
                        }
                        if (!code || (*code >= 0xD800U && *code <= 0xDFFFU)) {
                            err = "Invalid JSON Unicode escape";
                            return false;
                        }
                        if (*code <= 0x7FU) {
                            out.push_back(static_cast<char>(*code));
                        } else {
                            const unsigned tail = *code <= 0x7FFU ? 1U : (*code <= 0xFFFFU ? 2U : 3U);
                            const unsigned lead = tail == 1U ? 0xC0U : (tail == 2U ? 0xE0U : 0xF0U);
                            out.push_back(static_cast<char>(lead | (*code >> (6U * tail))));
                            for (unsigned i = tail; i > 0U; --i) {
                                out.push_back(static_cast<char>(0x80U | ((*code >> (6U * (i - 1U))) & 0x3FU)));
                            }
                        }
                        break;
                    }
                    default:
                        err = "Unknown escape sequence";
                        return false;
                }
            } else {
                if (static_cast<unsigned char>(c) < 0x20U) {
                    err = "Unescaped control character in JSON string";
                    return false;
                }
                out.push_back(c);
            }
        }
        err = "Unterminated string";
        return false;
    }

    std::optional<unsigned> parse_hex_quad() {
        if (s_.size() - pos_ < 4U) return std::nullopt;
        unsigned code = 0;
        for (int i = 0; i < 4; ++i) {
            const char digit = s_[pos_++];
            code <<= 4U;
            if (digit >= '0' && digit <= '9') code |= static_cast<unsigned>(digit - '0');
            else if (digit >= 'a' && digit <= 'f') code |= static_cast<unsigned>(digit - 'a' + 10);
            else if (digit >= 'A' && digit <= 'F') code |= static_cast<unsigned>(digit - 'A' + 10);
            else return std::nullopt;
        }
        return code;
    }

    bool parse_number(JsonValue& out, std::string& err) {
        const auto digit = [&] { return pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9'; };
        const auto digits = [&] {
            const auto start = pos_;
            while (digit()) ++pos_;
            return pos_ != start;
        };
        const auto invalid_number = [&] { err = "Invalid JSON number"; return false; };
        const std::size_t start = pos_;
        const bool is_neg = s_[pos_] == '-';
        if (is_neg) ++pos_;
        if (!digit()) return invalid_number();
        if (s_[pos_] == '0') {
            ++pos_;
            if (digit()) return invalid_number();
        } else {
            digits();
        }

        bool is_float = false;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            is_float = true;
            ++pos_;
            if (!digits()) return invalid_number();
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            is_float = true;
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (!digits()) return invalid_number();
        }
        const std::string token(s_.substr(start, pos_ - start));
        errno = 0;
        char* end_ptr = nullptr;
        if (is_float) {
            const double val = std::strtod(token.c_str(), &end_ptr);
            if (end_ptr != token.c_str() + token.size() || !std::isfinite(val)) {
                err = "Invalid floating point JSON number";
                return false;
            }
            out.data = val;
        } else if (is_neg) {
            const long long val = std::strtoll(token.c_str(), &end_ptr, 10);
            if (errno == ERANGE || end_ptr != token.c_str() + token.size()) {
                err = "Invalid signed integer JSON number";
                return false;
            }
            out.data = static_cast<std::int64_t>(val);
        } else {
            const unsigned long long val = std::strtoull(token.c_str(), &end_ptr, 10);
            if (errno == ERANGE || end_ptr != token.c_str() + token.size()) {
                err = "Invalid unsigned integer JSON number";
                return false;
            }
            out.data = static_cast<std::uint64_t>(val);
        }
        return true;
    }

    bool parse_array(JsonValue& out, std::string& err, unsigned depth) {
        if (!consume('[')) {
            err = "Expected '['";
            return false;
        }
        JsonArray arr;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            out.data = std::move(arr);
            return true;
        }
        while (true) {
            JsonValue elem;
            if (!parse_value(elem, err, depth)) return false;
            arr.push_back(std::move(elem));
            if (consume(']')) {
                out.data = std::move(arr);
                return true;
            }
            if (!consume(',')) {
                err = "Expected ',' or ']' in array";
                return false;
            }
        }
    }

    bool parse_object(JsonValue& out, std::string& err, unsigned depth) {
        if (!consume('{')) {
            err = "Expected '{'";
            return false;
        }
        JsonObject obj;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            out.data = std::move(obj);
            return true;
        }
        while (true) {
            skip_ws();
            std::string key;
            if (!parse_string(key, err)) return false;
            if (!consume(':')) {
                err = "Expected ':' after object key";
                return false;
            }
            JsonValue val;
            if (!parse_value(val, err, depth)) return false;
            if (!obj.emplace(std::move(key), std::move(val)).second) {
                err = "Duplicate key in JSON object";
                return false;
            }
            if (consume('}')) {
                out.data = std::move(obj);
                return true;
            }
            if (!consume(',')) {
                err = "Expected ',' or '}' in object";
                return false;
            }
        }
    }
};

const JsonValue* find_key(const JsonObject& obj, const char* key) {
    const auto it = obj.find(key);
    return it == obj.end() ? nullptr : &it->second;
}

struct IntegerOutOfRange {
    const char* field;
};

template <class Target, class Source>
Target checked_integer(Source value, const char* field) {
    if (!std::in_range<Target>(value)) throw IntegerOutOfRange{field};
    return static_cast<Target>(value);
}

bool require_str_field(const JsonObject& obj, const char* key, std::string& out, std::string& err) {
    const auto* v = find_key(obj, key);
    if (v == nullptr) {
        err = std::string("Missing required string field: ") + key;
        return false;
    }
    const auto* s = v->as_str();
    if (s == nullptr) {
        err = std::string("Field must be a string: ") + key;
        return false;
    }
    out = *s;
    return true;
}

bool require_nonempty_str_field(const JsonObject& obj,
                                const char* key,
                                std::string& out,
                                std::string& err) {
    if (!require_str_field(obj, key, out, err)) return false;
    if (out.empty()) {
        err = std::string("Field must be non-empty: ") + key;
        return false;
    }
    return true;
}

bool require_bool_field(const JsonObject& obj, const char* key, bool& out, std::string& err) {
    const auto* v = find_key(obj, key);
    if (v == nullptr) {
        err = std::string("Missing required boolean field: ") + key;
        return false;
    }
    const auto b = v->as_bool();
    if (!b.has_value()) {
        err = std::string("Field must be a boolean: ") + key;
        return false;
    }
    out = *b;
    return true;
}

bool require_u64_field(const JsonObject& obj,
                       const char* key,
                       std::uint64_t& out,
                       std::string& err) {
    const auto* v = find_key(obj, key);
    if (v == nullptr) {
        err = std::string("Missing required uint64 field: ") + key;
        return false;
    }
    const auto u = v->as_u64();
    if (!u.has_value()) {
        err = std::string("Field must be a non-negative integer: ") + key;
        return false;
    }
    out = *u;
    return true;
}

bool require_u32_field(const JsonObject& obj,
                       const char* key,
                       std::uint32_t& out,
                       std::string& err) {
    std::uint64_t tmp = 0ULL;
    if (!require_u64_field(obj, key, tmp, err)) return false;
    out = checked_integer<std::uint32_t>(tmp, key);
    return true;
}

bool require_i32_field(const JsonObject& obj,
                       const char* key,
                       std::int32_t& out,
                       std::string& err) {
    const auto* v = find_key(obj, key);
    if (v == nullptr) {
        err = std::string("Missing required int32 field: ") + key;
        return false;
    }
    const auto i = v->as_i64();
    if (!i.has_value()) {
        err = std::string("Field must be an integer: ") + key;
        return false;
    }
    out = checked_integer<std::int32_t>(*i, key);
    return true;
}

bool require_obj_field(const JsonObject& obj,
                       const char* key,
                       const JsonObject*& out,
                       std::string& err) {
    const auto* v = find_key(obj, key);
    if (v == nullptr) {
        err = std::string("Missing required object field: ") + key;
        return false;
    }
    out = v->as_obj();
    if (out == nullptr) {
        err = std::string("Field must be an object: ") + key;
        return false;
    }
    return true;
}

bool require_arr_field(const JsonObject& obj,
                       const char* key,
                       const JsonArray*& out,
                       std::string& err) {
    const auto* v = find_key(obj, key);
    if (v == nullptr) {
        err = std::string("Missing required array field: ") + key;
        return false;
    }
    out = v->as_arr();
    if (out == nullptr) {
        err = std::string("Field must be an array: ") + key;
        return false;
    }
    return true;
}

bool parse_opt_str_strict(const JsonObject& obj,
                          const char* key,
                          std::optional<std::string>& out,
                          std::string& err) {
    const auto* v = find_key(obj, key);
    if (v == nullptr || v->is_null()) {
        out = std::nullopt;
        return true;
    }
    const auto* s = v->as_str();
    if (s == nullptr) {
        err = std::string("Field must be string or null: ") + key;
        return false;
    }
    out = *s;
    return true;
}

bool parse_opt_u64_strict(const JsonObject& obj,
                          const char* key,
                          std::optional<std::uint64_t>& out,
                          std::string& err) {
    const auto* v = find_key(obj, key);
    if (v == nullptr || v->is_null()) {
        out = std::nullopt;
        return true;
    }
    const auto u = v->as_u64();
    if (!u.has_value()) {
        err = std::string("Field must be non-negative integer or null: ") + key;
        return false;
    }
    out = *u;
    return true;
}

bool parse_opt_u32_strict(const JsonObject& obj,
                          const char* key,
                          std::optional<std::uint32_t>& out,
                          std::string& err) {
    std::optional<std::uint64_t> tmp;
    if (!parse_opt_u64_strict(obj, key, tmp, err)) return false;
    if (tmp.has_value()) {
        out = checked_integer<std::uint32_t>(*tmp, key);
    } else {
        out = std::nullopt;
    }
    return true;
}

bool parse_opt_i32_strict(const JsonObject& obj,
                          const char* key,
                          std::optional<std::int32_t>& out,
                          std::string& err) {
    const auto* v = find_key(obj, key);
    if (v == nullptr || v->is_null()) {
        out = std::nullopt;
        return true;
    }
    const auto i = v->as_i64();
    if (!i.has_value()) {
        err = std::string("Field must be integer or null: ") + key;
        return false;
    }
    out = checked_integer<std::int32_t>(*i, key);
    return true;
}

bool parse_opt_double_strict(const JsonObject& obj,
                             const char* key,
                             std::optional<double>& out,
                             std::string& err) {
    const auto* v = find_key(obj, key);
    if (v == nullptr || v->is_null()) {
        out = std::nullopt;
        return true;
    }
    const auto d = v->as_double();
    if (!d.has_value() || !std::isfinite(*d)) {
        err = std::string("Field must be finite number or null: ") + key;
        return false;
    }
    out = *d;
    return true;
}

bool parse_opt_bool_strict(const JsonObject& obj,
                           const char* key,
                           std::optional<bool>& out,
                           std::string& err) {
    const auto* v = find_key(obj, key);
    if (v == nullptr || v->is_null()) {
        out = std::nullopt;
        return true;
    }
    const auto b = v->as_bool();
    if (!b.has_value()) {
        err = std::string("Field must be boolean or null: ") + key;
        return false;
    }
    out = *b;
    return true;
}

bool parse_optional_str_field_strict(const JsonObject& obj,
                                     const char* key,
                                     std::string& out,
                                     std::string& err) {
    const auto* v = find_key(obj, key);
    if (v == nullptr) return true;
    const auto* s = v->as_str();
    if (s == nullptr) {
        err = std::string("Field must be a string: ") + key;
        return false;
    }
    out = *s;
    return true;
}

bool parse_optional_bool_field_strict(const JsonObject& obj,
                                      const char* key,
                                      bool& out,
                                      std::string& err) {
    const auto* v = find_key(obj, key);
    if (v == nullptr) return true;
    const auto b = v->as_bool();
    if (!b.has_value()) {
        err = std::string("Field must be a boolean: ") + key;
        return false;
    }
    out = *b;
    return true;
}

bool parse_error_obj_strict(const JsonObject& obj, StructuredError& out, std::string& err) {
    if (!require_nonempty_str_field(obj, "domain", out.domain, err)) return false;
    if (!require_nonempty_str_field(obj, "code", out.code, err)) return false;
    if (!require_nonempty_str_field(obj, "reason", out.reason, err)) return false;
    if (const auto* cv = find_key(obj, "context")) {
        const auto* cs = cv->as_str();
        if (cs == nullptr) {
            err = "Error context must be a string";
            return false;
        }
        out.context = *cs;
    }
    return true;
}

bool parse_worker_observations_strict(const JsonObject& obj,
                                      const char* key,
                                      std::vector<WorkerAffinityObservation>& out,
                                      std::string& err) {
    const auto* wov = find_key(obj, key);
    if (wov == nullptr) return true;
    const auto* arr = wov->as_arr();
    if (arr == nullptr) {
        err = std::string("Field must be an array: ") + key;
        return false;
    }
    for (const auto& elem : *arr) {
        const auto* wo = elem.as_obj();
        if (wo == nullptr) {
            err = std::string(key) + " entries must be objects";
            return false;
        }
        WorkerAffinityObservation obs{};
        if (!require_u32_field(*wo, "worker_index", obs.worker_index, err)) return false;
        if (!parse_opt_i32_strict(*wo, "target_core", obs.target_core, err)) return false;
        if (!parse_opt_u32_strict(*wo, "observed_core_before", obs.observed_core_before, err)) return false;
        if (!parse_opt_u32_strict(*wo, "observed_core_after", obs.observed_core_after, err)) return false;
        if (!require_bool_field(*wo, "pin_requested", obs.pin_requested, err)) return false;
        if (!require_bool_field(*wo, "pin_attempted", obs.pin_attempted, err)) return false;
        if (!require_bool_field(*wo, "pin_succeeded", obs.pin_succeeded, err)) return false;
        if (!require_bool_field(*wo, "migrated", obs.migrated, err)) return false;
        const auto* ev = find_key(*wo, "error");
        if (ev != nullptr && !ev->is_null()) {
            const auto* eo = ev->as_obj();
            if (eo == nullptr) {
                err = "worker_observations[].error must be object or null";
                return false;
            }
            StructuredError se{};
            if (!parse_error_obj_strict(*eo, se, err)) return false;
            obs.error = std::move(se);
        }
        out.push_back(std::move(obs));
    }
    return true;
}

bool parse_vk_error_strict(const JsonObject& obj, gpu::VulkanErrorRecord& out, std::string& err) {
    if (!require_nonempty_str_field(obj, "domain", out.domain, err)) return false;
    if (!require_i32_field(obj, "vk_result", out.vk_result, err)) return false;
    if (!require_nonempty_str_field(obj, "code", out.code, err)) return false;
    if (!require_nonempty_str_field(obj, "reason", out.reason, err)) return false;
    if (const auto* cv = find_key(obj, "context")) {
        const auto* cs = cv->as_str();
        if (cs == nullptr) {
            err = "Vulkan error context must be a string";
            return false;
        }
        out.context = *cs;
    }
    return true;
}

template <typename T>
bool parse_probe_field_strict(const JsonObject& probes_obj,
                              const char* key,
                              ProbeValue<T>& out,
                              std::string& err) {
    const auto* pv = find_key(probes_obj, key);
    if (pv == nullptr) return true;
    const auto* po = pv->as_obj();
    if (po == nullptr) {
        err = std::string("Probe entry must be an object: ") + key;
        return false;
    }

    std::string status_str;
    if (!require_nonempty_str_field(*po, "status", status_str, err)) return false;
    if (!parse_probe_status_strict(status_str, out.status)) {
        err = std::string("Invalid probe status for ") + key + ": " + status_str;
        return false;
    }
    std::string unit_str;
    if (!require_nonempty_str_field(*po, "unit", unit_str, err)) return false;
    if (!require_str_field(*po, "source", out.source, err)) return false;
    if (!require_u32_field(*po, "raw_result", out.raw_result, err)) return false;

    const auto* err_v = find_key(*po, "error");
    if (err_v == nullptr) {
        err = std::string("Missing probe error field for ") + key;
        return false;
    }
    if (!err_v->is_null()) {
        const auto* err_o = err_v->as_obj();
        if (err_o == nullptr) {
            err = std::string("Probe error must be object or null for ") + key;
            return false;
        }
        if (out.status == ProbeStatus::Ok) {
            err = std::string("OK probe must have null error for ") + key;
            return false;
        }
        StructuredError se{};
        if (!parse_error_obj_strict(*err_o, se, err)) return false;
        out.error_reason = se.reason;
    }

    const auto* val_v = find_key(*po, "value");
    if (val_v == nullptr) {
        err = std::string("Missing probe value field for ") + key;
        return false;
    }
    if (out.status == ProbeStatus::Ok) {
        if (val_v->is_null()) {
            err = std::string("OK probe cannot have null value for ") + key;
            return false;
        }
        if constexpr (std::is_same_v<T, std::string>) {
            const auto* s = val_v->as_str();
            if (s == nullptr) {
                err = std::string("Probe value must be string for ") + key;
                return false;
            }
            out.value = *s;
        } else if constexpr (std::is_same_v<T, bool>) {
            const auto b = val_v->as_bool();
            if (!b.has_value()) {
                err = std::string("Probe value must be boolean for ") + key;
                return false;
            }
            out.value = *b;
        } else if constexpr (std::is_signed_v<T>) {
            const auto i = val_v->as_i64();
            if (!i.has_value()) {
                err = std::string("Probe value must be signed integer for ") + key;
                return false;
            }
            out.value = checked_integer<T>(*i, key);
        } else {
            const auto u = val_v->as_u64();
            if (!u.has_value()) {
                err = std::string("Probe value must be unsigned integer for ") + key;
                return false;
            }
            out.value = checked_integer<T>(*u, key);
        }
    } else {
        if (!val_v->is_null()) {
            err = std::string("Non-OK probe must have null value for ") + key;
            return false;
        }
        out.value = std::nullopt;
    }
    return true;
}

template <typename T>
bool validate_probe_value_invariant(const ProbeValue<T>& probe,
                                    const char* name,
                                    bool disallow_fixture_source,
                                    std::string& err) {
    if (probe.status == ProbeStatus::Ok) {
        if (!probe.value.has_value()) {
            err = std::string("OK probe missing value: ") + name;
            return false;
        }
    } else {
        if (probe.value.has_value()) {
            err = std::string("Non-OK probe must not carry a value: ") + name;
            return false;
        }
    }
    if (disallow_fixture_source && probe.source == "fixture") {
        err = std::string("Real report cannot use synthetic fixture probe source on ") + name;
        return false;
    }
    return true;
}

bool validate_structured_error_value(const StructuredError& se,
                                     const char* where,
                                     std::string& err) {
    if (se.domain.empty() || se.code.empty() || se.reason.empty()) {
        err = std::string("Structured error missing domain/code/reason in ") + where;
        return false;
    }
    return true;
}

void append_nullable_u64(std::string& out, const std::optional<std::uint64_t>& value) {
    if (value.has_value()) {
        out += std::to_string(*value);
    } else {
        out += "null";
    }
}

void append_optional_u32(std::string& out, const std::optional<std::uint32_t>& value) {
    if (value.has_value()) {
        out += std::to_string(*value);
    } else {
        out += "null";
    }
}

void append_host_region(std::string& out, const char* key, const HostVirtualRegion& region) {
    out += ",\"";
    out += key;
    out += "\":{\"base\":";
    append_nullable_u64(out, region.base);
    out += ",\"size\":";
    append_nullable_u64(out, region.size);
    out += ",\"mapped_bytes\":";
    append_nullable_u64(out, region.mapped_bytes);
    out += ",\"unmapped_bytes\":";
    append_nullable_u64(out, region.unmapped_bytes);
    out += ",\"largest_contiguous_unmapped_bytes\":";
    append_nullable_u64(out, region.largest_contiguous_unmapped_bytes);
    out += ",\"aligned_free_span_bytes\":";
    append_nullable_u64(out, region.aligned_free_span_bytes);
    out += ",\"unmapped_span_count\":";
    append_optional_u32(out, region.unmapped_span_count);
    if (region.alignment_parameters_known) {
        out += ",\"alignment_bytes\":" + std::to_string(region.alignment_bytes == 0ULL ? 1ULL : region.alignment_bytes);
        out += ",\"margin_bytes\":" + std::to_string(region.margin_bytes);
    }
    out += ",\"probe_complete\":";
    out += region.probe_complete ? "true" : "false";
    out += ",\"status\":";
    append_escaped(out, probe_status_str(region.status));
    out += ",\"raw_result\":" + std::to_string(region.raw_result);
    out += "}";
}

void append_host_limit(std::string& out, const char* key, const HostKernelLimit& limit) {
    out += ",\"";
    out += key;
    out += "\":{";
    append_probe_field(out, "limit", limit.limit, "count");
    out += ",";
    append_probe_field(out, "current", limit.current, "count");
    out += "}";
}

void append_host_snapshot(std::string& out, const HostSnapshot& snap) {
    out += "{";
    append_probe_field(out, "physical_memory_bytes", snap.physical_memory_bytes, "bytes");
    out += ",";
    append_probe_field(out, "physical_memory_used_bytes", snap.physical_memory_used_bytes, "bytes");
    out += ",";
    append_probe_field(out, "physical_memory_remaining_bytes", snap.physical_memory_remaining_bytes, "bytes");
    out += ",";
    append_probe_field(out, "non_system_memory_bytes", snap.non_system_memory_bytes, "bytes");
    out += ",";
    append_probe_field(out, "non_system_memory_used_bytes", snap.non_system_memory_used_bytes, "bytes");
    out += ",";
    append_probe_field(out, "heap_override_bytes", snap.heap_override_bytes, "bytes");
    out += ",";
    append_probe_field(out, "allocator_total_bytes", snap.allocator_total_bytes, "bytes");
    out += ",";
    append_probe_field(out, "allocator_free_bytes", snap.allocator_free_bytes, "bytes");
    out += ",";
    append_probe_field(out, "allocator_largest_free_block_bytes",
                       snap.allocator_largest_free_block_bytes, "bytes");
    append_host_region(out, "stack", snap.stack);
    append_host_region(out, "alias", snap.alias);
    append_host_region(out, "heap", snap.heap);
    append_host_region(out, "aslr", snap.aslr);
    const auto& space = snap.address_space;
    out += ",\"address_space\":{\"total_bytes\":";
    append_nullable_u64(out, space.total_bytes);
    out += ",\"mapped_bytes\":";
    append_nullable_u64(out, space.mapped_bytes);
    out += ",\"unmapped_bytes\":";
    append_nullable_u64(out, space.unmapped_bytes);
    out += ",\"largest_contiguous_unmapped_bytes\":";
    append_nullable_u64(out, space.largest_contiguous_unmapped_bytes);
    out += ",\"aligned_free_span_bytes\":";
    append_nullable_u64(out, space.aligned_free_span_bytes);
    out += ",\"unmapped_span_count\":";
    append_optional_u32(out, space.unmapped_span_count);
    out += ",\"alignment_bytes\":" + std::to_string(space.alignment_bytes == 0ULL ? 1ULL : space.alignment_bytes);
    out += ",\"margin_bytes\":" + std::to_string(space.margin_bytes);
    out += ",\"probe_complete\":";
    out += space.probe_complete ? "true" : "false";
    out += ",\"status\":";
    append_escaped(out, probe_status_str(space.status));
    out += ",\"raw_result\":" + std::to_string(space.raw_result);
    out += "}";
    out += ",";
    append_probe_field(out, "kernel_resource_limit", snap.kernel_resource_limit, "bytes");
    out += ",";
    append_probe_field(out, "kernel_resource_used", snap.kernel_resource_used, "bytes");
    out += ",";
    append_probe_field(out, "available_thread_count", snap.available_thread_count, "count");
    out += ",";
    append_probe_field(out, "core_mask", snap.core_mask, "bitmask");
    out += ",";
    append_probe_field(out, "core_count", snap.core_count, "count");
    out += ",";
    append_probe_field(out, "preferred_core", snap.preferred_core, "core_id", /*as_signed=*/true);
    out += ",";
    append_probe_field(out, "affinity_mask", snap.affinity_mask, "bitmask");
    out += ",";
    append_probe_field(out, "priority_mask", snap.priority_mask, "bitmask");
    append_host_limit(out, "thread_limit", snap.thread_limit);
    append_host_limit(out, "event_limit", snap.event_limit);
    append_host_limit(out, "transfer_memory_limit", snap.transfer_memory_limit);
    append_host_limit(out, "session_limit", snap.session_limit);
    append_host_limit(out, "memory_limit", snap.memory_limit);
    out += "}";
}

void append_host_observations(std::string& out,
                              const char* key,
                              const std::vector<StructuredError>& rows) {
    out += ",\"";
    out += key;
    out += "\":[";
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (i > 0U) {
            out += ",";
        }
        append_structured_error(out, rows[i]);
    }
    out += "]";
}

void append_host_profile(std::string& out, const HostProfile& profile) {
    out += "{\"profile_version\":";
    append_escaped(out, profile.profile_version);
    out += ",\"program_id\":";
    if (profile.program_id.has_value()) {
        append_escaped(out, *profile.program_id);
    } else {
        out += "null";
    }
    out += ",\"title_name\":";
    append_escaped(out, profile.title_name);
    out += ",\"title_identity_status\":";
    append_escaped(out, profile.title_identity_status);
    out += ",\"application_version\":";
    append_escaped(out, profile.application_version);
    out += ",\"application_version_status\":";
    append_escaped(out, profile.application_version_status);
    out += ",\"launch_context\":";
    append_escaped(out, profile.launch_context);
    out += ",\"launch_context_status\":";
    append_escaped(out, profile.launch_context_status);
    out += ",\"hos_version\":";
    append_escaped(out, profile.hos_version);
    out += ",\"hos_version_status\":";
    append_escaped(out, profile.hos_version_status);
    out += ",\"hen_identity\":";
    append_escaped(out, profile.hen_identity);
    out += ",\"hen_identity_status\":";
    append_escaped(out, profile.hen_identity_status);
    out += ",\"loader_identity\":";
    append_escaped(out, profile.loader_identity);
    out += ",\"loader_identity_status\":";
    append_escaped(out, profile.loader_identity_status);
    out += ",\"kaibench_build_version\":";
    append_escaped(out, profile.kaibench_build_version);
    out += ",\"kaibench_build_status\":";
    append_escaped(out, profile.kaibench_build_status);
    out += ",\"donor_modules_status\":";
    append_escaped(out, profile.donor_modules_status);
    out += ",\"bootstrap_entrypoint_status\":";
    append_escaped(out, profile.bootstrap_entrypoint_status);
    out += ",\"console_generation\":";
    append_escaped(out, profile.console_generation);
    out += ",\"is_real_hardware\":";
    out += profile.is_real_hardware ? "true" : "false";
    out += ",\"startup\":";
    append_host_snapshot(out, profile.startup);
    out += ",\"post_init\":";
    append_host_snapshot(out, profile.post_init);
    out += ",";
    append_probe_field(out, "kaibench_footprint_bytes", profile.kaibench_footprint_bytes, "bytes");
    out += ",\"later_snapshots\":[";
    for (std::size_t i = 0U; i < profile.later_snapshots.size(); ++i) {
        if (i > 0U) {
            out += ",";
        }
        append_host_snapshot(out, profile.later_snapshots[i]);
    }
    out += "],\"graphics\":{\"vulkan_status\":";
    append_escaped(out, profile.graphics.vulkan_status);
    out += ",\"device_name\":";
    append_escaped(out, profile.graphics.device_name);
    out += ",\"driver_name\":";
    append_escaped(out, profile.graphics.driver_name);
    out += ",\"driver_info\":";
    append_escaped(out, profile.graphics.driver_info);
    out += ",\"queue_family_count\":";
    append_optional_u32(out, profile.graphics.queue_family_count);
    out += ",\"api_version\":";
    append_optional_u32(out, profile.graphics.api_version);
    out += ",\"extension_count\":";
    append_optional_u32(out, profile.graphics.extension_count);
    out += ",\"device_local_bytes\":";
    append_nullable_u64(out, profile.graphics.device_local_bytes);
    out += ",\"device_local_budget_bytes\":";
    append_nullable_u64(out, profile.graphics.device_local_budget_bytes);
    out += ",\"memory_budget_status\":";
    append_escaped(out, profile.graphics.memory_budget_status);
    out += ",\"features\":";
    append_escaped(out, profile.graphics.features);
    out += ",\"egl_gles_status\":";
    append_escaped(out, profile.graphics.egl_gles_status);
    out += ",\"jit_status\":";
    append_escaped(out, profile.graphics.jit_status);
    out += ",\"video_decoder_status\":";
    append_escaped(out, profile.graphics.video_decoder_status);
    out += "}";
    append_host_observations(out, "syscall_observations", profile.syscall_observations);
    append_host_observations(out, "service_observations", profile.service_observations);
    out += ",\"allocation_capability\":";
    if (!profile.allocation_capability.has_value()) {
        out += "null";
    } else {
        const auto& cap = *profile.allocation_capability;
        out += "{\"tested\":";
        out += cap.tested ? "true" : "false";
        out += ",\"status\":";
        append_escaped(out, allocation_capability_status_id(cap.status));
        out += ",\"requested_bytes\":";
        append_nullable_u64(out, cap.requested_bytes);
        out += ",\"mapped_bytes\":";
        append_nullable_u64(out, cap.mapped_bytes);
        out += ",\"last_attempted_bytes\":";
        append_nullable_u64(out, cap.last_attempted_bytes);
        out += ",\"largest_reserved_bytes\":";
        append_nullable_u64(out, cap.largest_reserved_bytes);
        out += ",\"alignment_pool_safety_reserve_bytes\":";
        append_nullable_u64(out, cap.alignment_pool_safety_reserve_bytes);
        out += ",\"largest_verified_bytes\":";
        append_nullable_u64(out, cap.largest_verified_bytes);
        out += ",\"safety_reserve_bytes\":";
        append_nullable_u64(out, cap.safety_reserve_bytes);
        out += ",\"preflight_ceiling_bytes\":";
        append_nullable_u64(out, cap.preflight_ceiling_bytes);
        out += ",\"alignment_bytes\":" + std::to_string(cap.alignment_bytes);
        out += ",\"raw_result\":" + std::to_string(cap.raw_result);
        out += ",\"stop_reason\":";
        append_escaped(out, cap.stop_reason);
        out += ",\"detail\":";
        append_escaped(out, cap.detail);
        out += "}";
    }
    out += "}";
}

bool parse_optional_u32_field(const JsonObject& obj,
                              const char* key,
                              std::optional<std::uint32_t>& out,
                              std::string& err) {
    const auto* value = find_key(obj, key);
    if (value == nullptr || value->is_null()) {
        out.reset();
        return true;
    }
    const auto parsed = value->as_u64();
    if (!parsed.has_value() || *parsed > 0xFFFFFFFFULL) {
        err = std::string(key) + " must be a uint32 or null";
        return false;
    }
    out = static_cast<std::uint32_t>(*parsed);
    return true;
}

bool parse_optional_bool_field(const JsonObject& obj, const char* key, bool& present, bool& out, std::string& err) {
    const auto* value = find_key(obj, key);
    if (value == nullptr) {
        present = false;
        return true;
    }
    if (!value->as_bool().has_value()) {
        err = std::string(key) + " must be a boolean";
        return false;
    }
    present = true;
    out = *value->as_bool();
    return true;
}

bool parse_nullable_u64_field(const JsonObject& obj,
                              const char* key,
                              std::optional<std::uint64_t>& out,
                              std::string& err) {
    const auto* value = find_key(obj, key);
    if (value == nullptr) {
        err = std::string("Missing ") + key;
        return false;
    }
    if (value->is_null()) {
        out.reset();
        return true;
    }
    const auto parsed = value->as_u64();
    if (!parsed.has_value()) {
        err = std::string(key) + " must be an unsigned integer or null";
        return false;
    }
    out = *parsed;
    return true;
}

bool require_probe_field(const JsonObject& obj,
                         const char* key,
                         auto& probe,
                         std::string& err) {
    if (find_key(obj, key) == nullptr) {
        err = std::string("Missing host probe ") + key;
        return false;
    }
    return parse_probe_field_strict(obj, key, probe, err);
}

bool parse_host_region(const JsonObject& obj, const char* key, HostVirtualRegion& out, std::string& err) {
    const auto* value = find_key(obj, key);
    if (value == nullptr || value->as_obj() == nullptr) {
        err = std::string("Missing host region ") + key;
        return false;
    }
    const JsonObject& region = *value->as_obj();
    std::string status;
    if (!require_nonempty_str_field(region, "status", status, err) ||
        !parse_probe_status_strict(status, out.status)) {
        err = std::string("Invalid host region status for ") + key;
        return false;
    }
    if (!require_u32_field(region, "raw_result", out.raw_result, err)) {
        return false;
    }
    if (!parse_nullable_u64_field(region, "base", out.base, err) ||
        !parse_nullable_u64_field(region, "size", out.size, err)) {
        return false;
    }
    if (find_key(region, "mapped_bytes") != nullptr &&
        !parse_nullable_u64_field(region, "mapped_bytes", out.mapped_bytes, err)) {
        return false;
    }
    if (find_key(region, "unmapped_bytes") != nullptr &&
        !parse_nullable_u64_field(region, "unmapped_bytes", out.unmapped_bytes, err)) {
        return false;
    }
    if (find_key(region, "largest_contiguous_unmapped_bytes") != nullptr &&
        !parse_nullable_u64_field(region, "largest_contiguous_unmapped_bytes",
                                  out.largest_contiguous_unmapped_bytes, err)) {
        return false;
    }
    if (find_key(region, "aligned_free_span_bytes") != nullptr &&
        !parse_nullable_u64_field(region, "aligned_free_span_bytes", out.aligned_free_span_bytes, err)) {
        return false;
    }
    if (find_key(region, "unmapped_span_count") != nullptr &&
        !parse_optional_u32_field(region, "unmapped_span_count", out.unmapped_span_count, err)) {
        return false;
    }
    out.alignment_parameters_known = find_key(region, "alignment_bytes") != nullptr &&
                                     find_key(region, "margin_bytes") != nullptr;
    if (find_key(region, "alignment_bytes") != nullptr) {
        if (!require_u64_field(region, "alignment_bytes", out.alignment_bytes, err) ||
            out.alignment_bytes == 0ULL) {
            err = std::string(key) + " alignment_bytes must be >= 1";
            return false;
        }
    }
    if (find_key(region, "margin_bytes") != nullptr &&
        !require_u64_field(region, "margin_bytes", out.margin_bytes, err)) {
        return false;
    }
    bool saw_complete = false;
    bool complete = false;
    if (!parse_optional_bool_field(region, "probe_complete", saw_complete, complete, err)) {
        return false;
    }
    out.probe_complete = saw_complete ? complete : (out.status == ProbeStatus::Ok);
    return true;
}

bool parse_optional_probe(const JsonObject& obj, const char* key, auto& probe, std::string& err) {
    if (find_key(obj, key) == nullptr) {
        return true;
    }
    return parse_probe_field_strict(obj, key, probe, err);
}

bool parse_host_limit(const JsonObject& obj, const char* key, HostKernelLimit& out, std::string& err) {
    const auto* value = find_key(obj, key);
    if (value == nullptr) {
        return true;
    }
    const auto* limit = value->as_obj();
    if (limit == nullptr) {
        err = std::string(key) + " must be an object";
        return false;
    }
    return parse_probe_field_strict(*limit, "limit", out.limit, err) &&
           parse_probe_field_strict(*limit, "current", out.current, err);
}

bool parse_host_snapshot(const JsonObject& obj, HostSnapshot& out, std::string& err) {
    if (!require_probe_field(obj, "physical_memory_bytes", out.physical_memory_bytes, err) ||
        !require_probe_field(obj, "allocator_free_bytes", out.allocator_free_bytes, err) ||
        !require_probe_field(obj, "allocator_largest_free_block_bytes",
                             out.allocator_largest_free_block_bytes, err) ||
        !parse_host_region(obj, "stack", out.stack, err) ||
        !parse_host_region(obj, "alias", out.alias, err) ||
        !parse_host_region(obj, "heap", out.heap, err) ||
        !parse_host_region(obj, "aslr", out.aslr, err)) {
        return false;
    }
    if (find_key(obj, "physical_memory_used_bytes") != nullptr &&
        !parse_probe_field_strict(obj, "physical_memory_used_bytes", out.physical_memory_used_bytes, err)) {
        return false;
    }
    if (find_key(obj, "kernel_resource_limit") != nullptr &&
        !parse_probe_field_strict(obj, "kernel_resource_limit", out.kernel_resource_limit, err)) {
        return false;
    }
    if (find_key(obj, "kernel_resource_used") != nullptr &&
        !parse_probe_field_strict(obj, "kernel_resource_used", out.kernel_resource_used, err)) {
        return false;
    }
    if (find_key(obj, "available_thread_count") != nullptr &&
        !parse_probe_field_strict(obj, "available_thread_count", out.available_thread_count, err)) {
        return false;
    }
    if (find_key(obj, "core_mask") != nullptr &&
        !parse_probe_field_strict(obj, "core_mask", out.core_mask, err)) {
        return false;
    }
    if (find_key(obj, "priority_mask") != nullptr &&
        !parse_probe_field_strict(obj, "priority_mask", out.priority_mask, err)) {
        return false;
    }
    if (!parse_optional_probe(obj, "physical_memory_remaining_bytes", out.physical_memory_remaining_bytes, err) ||
        !parse_optional_probe(obj, "non_system_memory_bytes", out.non_system_memory_bytes, err) ||
        !parse_optional_probe(obj, "non_system_memory_used_bytes", out.non_system_memory_used_bytes, err) ||
        !parse_optional_probe(obj, "heap_override_bytes", out.heap_override_bytes, err) ||
        !parse_optional_probe(obj, "allocator_total_bytes", out.allocator_total_bytes, err) ||
        !parse_optional_probe(obj, "core_count", out.core_count, err) ||
        !parse_optional_probe(obj, "preferred_core", out.preferred_core, err) ||
        !parse_optional_probe(obj, "affinity_mask", out.affinity_mask, err) ||
        !parse_host_limit(obj, "thread_limit", out.thread_limit, err) ||
        !parse_host_limit(obj, "event_limit", out.event_limit, err) ||
        !parse_host_limit(obj, "transfer_memory_limit", out.transfer_memory_limit, err) ||
        !parse_host_limit(obj, "session_limit", out.session_limit, err) ||
        !parse_host_limit(obj, "memory_limit", out.memory_limit, err)) {
        return false;
    }
    const auto* space_value = find_key(obj, "address_space");
    if (space_value == nullptr || space_value->as_obj() == nullptr) {
        err = "Missing host address_space";
        return false;
    }
    const JsonObject& space = *space_value->as_obj();
    if (!parse_nullable_u64_field(space, "total_bytes", out.address_space.total_bytes, err) ||
        !parse_nullable_u64_field(space, "mapped_bytes", out.address_space.mapped_bytes, err) ||
        !parse_nullable_u64_field(space, "unmapped_bytes", out.address_space.unmapped_bytes, err) ||
        !parse_nullable_u64_field(space, "largest_contiguous_unmapped_bytes",
                                  out.address_space.largest_contiguous_unmapped_bytes, err) ||
        !parse_nullable_u64_field(space, "aligned_free_span_bytes",
                                  out.address_space.aligned_free_span_bytes, err)) {
        return false;
    }
    if (!require_u64_field(space, "alignment_bytes", out.address_space.alignment_bytes, err) ||
        out.address_space.alignment_bytes == 0ULL) {
        err = "address_space.alignment_bytes must be >= 1";
        return false;
    }
    if (!require_u64_field(space, "margin_bytes", out.address_space.margin_bytes, err)) {
        return false;
    }
    if (find_key(space, "unmapped_span_count") != nullptr &&
        !parse_optional_u32_field(space, "unmapped_span_count", out.address_space.unmapped_span_count, err)) {
        return false;
    }
    std::string status;
    if (!require_nonempty_str_field(space, "status", status, err) ||
        !parse_probe_status_strict(status, out.address_space.status)) {
        err = "Invalid address_space status";
        return false;
    }
    if (!require_u32_field(space, "raw_result", out.address_space.raw_result, err)) {
        return false;
    }
    bool saw_complete = false;
    bool complete = false;
    if (!parse_optional_bool_field(space, "probe_complete", saw_complete, complete, err)) {
        return false;
    }
    out.address_space.probe_complete = saw_complete ? complete : (out.address_space.status == ProbeStatus::Ok);
    return true;
}

bool parse_observation_array(const JsonObject& obj,
                             const char* key,
                             std::vector<StructuredError>& out,
                             std::string& err) {
    const auto* value = find_key(obj, key);
    if (value == nullptr) {
        return true;
    }
    const auto* rows = value->as_arr();
    if (rows == nullptr) {
        err = std::string(key) + " must be an array";
        return false;
    }
    for (const auto& row : *rows) {
        const auto* error_obj = row.as_obj();
        if (error_obj == nullptr) {
            err = std::string(key) + " entries must be objects";
            return false;
        }
        StructuredError error{};
        if (!parse_error_obj_strict(*error_obj, error, err)) {
            return false;
        }
        out.push_back(std::move(error));
    }
    return true;
}

bool valid_program_id_text(std::string_view text) noexcept {
    if (text.size() != 18U || text[0] != '0' || text[1] != 'x') {
        return false;
    }
    for (std::size_t i = 2U; i < text.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(text[i]);
        const bool hex = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') ||
                         (ch >= 'A' && ch <= 'F');
        if (!hex) {
            return false;
        }
    }
    return true;
}

bool parse_host_profile_obj(const JsonObject& obj, HostProfile& out, std::string& err) {
    if (!require_nonempty_str_field(obj, "profile_version", out.profile_version, err) ||
        (out.profile_version != "1" && out.profile_version != "2")) {
        err = "host_profile.profile_version must be \"1\" or \"2\"";
        return false;
    }
    const auto* program = find_key(obj, "program_id");
    if (program == nullptr) {
        err = "Missing host_profile.program_id";
        return false;
    }
    if (!program->is_null()) {
        const auto* text = program->as_str();
        if (text == nullptr || !valid_program_id_text(*text)) {
            err = "host_profile.program_id must match 0x and 16 hex digits";
            return false;
        }
        out.program_id = *text;
    }
    if (!require_str_field(obj, "title_name", out.title_name, err)) {
        return false;
    }
    if (!require_nonempty_str_field(obj, "title_identity_status", out.title_identity_status, err) ||
        (out.title_identity_status != "ok" && out.title_identity_status != "unknown" &&
         out.title_identity_status != "unavailable")) {
        err = "Invalid host_profile.title_identity_status";
        return false;
    }
    if (!require_nonempty_str_field(obj, "console_generation", out.console_generation, err) ||
        !is_known_console_generation(out.console_generation)) {
        err = "Invalid host_profile.console_generation";
        return false;
    }
    if (!require_bool_field(obj, "is_real_hardware", out.is_real_hardware, err)) {
        return false;
    }
    const auto* startup = find_key(obj, "startup");
    const auto* post = find_key(obj, "post_init");
    if (startup == nullptr || startup->as_obj() == nullptr || post == nullptr ||
        post->as_obj() == nullptr) {
        err = "host_profile startup and post_init must be objects";
        return false;
    }
    if (!parse_host_snapshot(*startup->as_obj(), out.startup, err) ||
        !parse_host_snapshot(*post->as_obj(), out.post_init, err) ||
        !parse_observation_array(obj, "syscall_observations", out.syscall_observations, err) ||
        !parse_observation_array(obj, "service_observations", out.service_observations, err)) {
        return false;
    }
    const auto* cap_value = find_key(obj, "allocation_capability");
    if (cap_value == nullptr || cap_value->is_null()) {
        out.allocation_capability.reset();
    } else {
        const auto* cap_obj = cap_value->as_obj();
        if (cap_obj == nullptr) {
            err = "host_profile.allocation_capability must be an object or null";
            return false;
        }
        HostAllocationCapability cap{};
        if (!require_bool_field(*cap_obj, "tested", cap.tested, err)) {
            return false;
        }
        std::string status;
        if (!require_nonempty_str_field(*cap_obj, "status", status, err) ||
            !parse_allocation_capability_status(status, cap.status)) {
            err = "Invalid allocation_capability.status";
            return false;
        }
        if (!parse_nullable_u64_field(*cap_obj, "requested_bytes", cap.requested_bytes, err) ||
            !parse_nullable_u64_field(*cap_obj, "mapped_bytes", cap.mapped_bytes, err) ||
            !require_u32_field(*cap_obj, "raw_result", cap.raw_result, err)) {
            return false;
        }
        if (find_key(*cap_obj, "last_attempted_bytes") != nullptr &&
            !parse_nullable_u64_field(*cap_obj, "last_attempted_bytes", cap.last_attempted_bytes, err)) {
            return false;
        }
        if (find_key(*cap_obj, "largest_reserved_bytes") != nullptr &&
            !parse_nullable_u64_field(*cap_obj, "largest_reserved_bytes", cap.largest_reserved_bytes, err)) {
            return false;
        }
        if (find_key(*cap_obj, "alignment_pool_safety_reserve_bytes") != nullptr &&
            !parse_nullable_u64_field(*cap_obj, "alignment_pool_safety_reserve_bytes", cap.alignment_pool_safety_reserve_bytes, err)) {
            return false;
        }
        if (find_key(*cap_obj, "largest_verified_bytes") != nullptr &&
            !parse_nullable_u64_field(*cap_obj, "largest_verified_bytes", cap.largest_verified_bytes, err)) {
            return false;
        }
        if (find_key(*cap_obj, "safety_reserve_bytes") != nullptr &&
            !parse_nullable_u64_field(*cap_obj, "safety_reserve_bytes", cap.safety_reserve_bytes, err)) {
            return false;
        }
        if (find_key(*cap_obj, "preflight_ceiling_bytes") != nullptr &&
            !parse_nullable_u64_field(*cap_obj, "preflight_ceiling_bytes", cap.preflight_ceiling_bytes, err)) {
            return false;
        }
        if (find_key(*cap_obj, "alignment_bytes") != nullptr &&
            !require_u64_field(*cap_obj, "alignment_bytes", cap.alignment_bytes, err)) {
            return false;
        }
        if (find_key(*cap_obj, "stop_reason") != nullptr) {
            if (!require_str_field(*cap_obj, "stop_reason", cap.stop_reason, err)) {
                return false;
            }
        } else if (cap.tested) {
            cap.stop_reason = "unknown";
        }
        if (find_key(*cap_obj, "detail") != nullptr &&
            !require_str_field(*cap_obj, "detail", cap.detail, err)) {
            return false;
        }
        out.allocation_capability = cap;
    }
    const auto assign_optional_text = [&](const char* key, std::string& dest) {
        if (find_key(obj, key) == nullptr) {
            return true;
        }
        return require_str_field(obj, key, dest, err);
    };
    const auto assign_optional_identity = [&](const char* key, std::string& dest) {
        if (find_key(obj, key) == nullptr) {
            return true;
        }
        if (!require_nonempty_str_field(obj, key, dest, err)) {
            return false;
        }
        if (dest != "ok" && dest != "unknown" && dest != "unavailable" && dest != "unsupported" &&
            dest != "not_tested" && dest != "failed") {
            err = std::string("Invalid ") + key;
            return false;
        }
        return true;
    };
    if (!assign_optional_text("application_version", out.application_version) ||
        !assign_optional_identity("application_version_status", out.application_version_status) ||
        !assign_optional_text("launch_context", out.launch_context) ||
        !assign_optional_identity("launch_context_status", out.launch_context_status) ||
        !assign_optional_text("hos_version", out.hos_version) ||
        !assign_optional_identity("hos_version_status", out.hos_version_status) ||
        !assign_optional_text("hen_identity", out.hen_identity) ||
        !assign_optional_identity("hen_identity_status", out.hen_identity_status) ||
        !assign_optional_text("loader_identity", out.loader_identity) ||
        !assign_optional_identity("loader_identity_status", out.loader_identity_status) ||
        !assign_optional_text("kaibench_build_version", out.kaibench_build_version) ||
        !assign_optional_identity("kaibench_build_status", out.kaibench_build_status) ||
        !assign_optional_identity("donor_modules_status", out.donor_modules_status) ||
        !assign_optional_identity("bootstrap_entrypoint_status", out.bootstrap_entrypoint_status) ||
        !parse_optional_probe(obj, "kaibench_footprint_bytes", out.kaibench_footprint_bytes, err)) {
        return false;
    }
    if (const auto* later = find_key(obj, "later_snapshots")) {
        const auto* rows = later->as_arr();
        if (rows == nullptr) {
            err = "host_profile.later_snapshots must be an array";
            return false;
        }
        for (const auto& row : *rows) {
            const auto* snap = row.as_obj();
            if (snap == nullptr) {
                err = "host_profile.later_snapshots entries must be objects";
                return false;
            }
            HostSnapshot parsed{};
            if (!parse_host_snapshot(*snap, parsed, err)) {
                return false;
            }
            out.later_snapshots.push_back(std::move(parsed));
        }
    }
    if (const auto* graphics_value = find_key(obj, "graphics")) {
        const auto* graphics = graphics_value->as_obj();
        if (graphics == nullptr) {
            err = "host_profile.graphics must be an object";
            return false;
        }
        const auto assign_capability = [&](const char* key, std::string& dest) {
            if (!require_nonempty_str_field(*graphics, key, dest, err)) {
                return false;
            }
            if (dest != "ok" && dest != "not_tested" && dest != "unsupported" && dest != "unavailable" &&
                dest != "failed" && dest != "cancelled" && dest != "integrity_failed" && dest != "unknown") {
                err = std::string("Invalid graphics.") + key;
                return false;
            }
            return true;
        };
        if (!assign_capability("vulkan_status", out.graphics.vulkan_status) ||
            !assign_capability("egl_gles_status", out.graphics.egl_gles_status) ||
            !assign_capability("jit_status", out.graphics.jit_status) ||
            !assign_capability("video_decoder_status", out.graphics.video_decoder_status)) {
            return false;
        }
        if (find_key(*graphics, "device_name") != nullptr &&
            !require_str_field(*graphics, "device_name", out.graphics.device_name, err)) {
            return false;
        }
        if (find_key(*graphics, "driver_name") != nullptr &&
            !require_str_field(*graphics, "driver_name", out.graphics.driver_name, err)) {
            return false;
        }
        if (find_key(*graphics, "driver_info") != nullptr &&
            !require_str_field(*graphics, "driver_info", out.graphics.driver_info, err)) {
            return false;
        }
        if (find_key(*graphics, "features") != nullptr &&
            !require_str_field(*graphics, "features", out.graphics.features, err)) {
            return false;
        }
        if (find_key(*graphics, "memory_budget_status") != nullptr &&
            !assign_capability("memory_budget_status", out.graphics.memory_budget_status)) {
            return false;
        }
        if ((find_key(*graphics, "queue_family_count") != nullptr &&
             !parse_optional_u32_field(*graphics, "queue_family_count", out.graphics.queue_family_count, err)) ||
            (find_key(*graphics, "api_version") != nullptr &&
             !parse_optional_u32_field(*graphics, "api_version", out.graphics.api_version, err)) ||
            (find_key(*graphics, "extension_count") != nullptr &&
             !parse_optional_u32_field(*graphics, "extension_count", out.graphics.extension_count, err)) ||
            (find_key(*graphics, "device_local_bytes") != nullptr &&
             !parse_nullable_u64_field(*graphics, "device_local_bytes", out.graphics.device_local_bytes, err)) ||
            (find_key(*graphics, "device_local_budget_bytes") != nullptr &&
             !parse_nullable_u64_field(*graphics, "device_local_budget_bytes",
                                       out.graphics.device_local_budget_bytes, err))) {
            return false;
        }
    }
    // Older reports may carry an application-specific evaluation. It is not
    // interpreted and is not written back.
    (void)find_key(obj, "chromium_nx");
    return true;
}

}  // namespace

std::string serialize_report_json_v1(const BenchmarkReport& report) {
    std::string out;
    out.reserve(8192);

    out += "{\n";
    out += "  \"schema_version\": ";
    append_escaped(out, report.schema_version);
    out += ",\n  \"run_id\": ";
    append_escaped(out, report.run_id);
    out += ",\n  \"suite\": ";
    append_escaped(out, report.suite);
    out += ",\n  \"profile\": ";
    append_escaped(out, run_profile_id(report.profile));
    out += ",\n  \"status\": ";
    append_escaped(out, run_status_id(report.status));
    out += ",\n  \"created_at_utc\": ";
    append_escaped(out, report.created_at_utc);
    out += ",\n  \"created_at_epoch_s\": " + std::to_string(report.created_at_epoch_s);
    out += ",\n  \"started_at_ns\": " + std::to_string(report.started_at_ns);
    out += ",\n  \"finished_at_ns\": " + std::to_string(report.finished_at_ns);

    // build_info
    out += ",\n  \"build_info\": {";
    out += "\"app_name\":";
    append_escaped(out, report.build_info.app_name);
    out += ",\"app_version\":";
    append_escaped(out, report.build_info.app_version);
    out += ",\"target\":";
    append_escaped(out, report.build_info.target);
    out += ",\"compiler\":";
    append_escaped(out, report.build_info.compiler);
    out += ",\"cxx_standard\":";
    append_escaped(out, report.build_info.cxx_standard);
    out += ",\"isa_flags\":";
    append_escaped(out, report.build_info.isa_flags);
    out += ",\"optimization_flags\":";
    append_escaped(out, report.build_info.optimization_flags);
    out += ",\"workload_catalog_version\":";
    append_escaped(out, report.build_info.workload_catalog_version);
    out += ",\"zstd_version\":";
    append_escaped(out, report.build_info.zstd_version);
    out += ",\"shader_compiler\":";
    append_escaped(out, report.build_info.shader_compiler);
    out += ",\"shader_flags\":";
    append_escaped(out, report.build_info.shader_flags);
    out += ",\"shader_catalog_digest\":";
    append_escaped(out, report.build_info.shader_catalog_digest);
    out += ",\"libounce_version\":";
    append_escaped(out, report.build_info.libounce_version);
    out += ",\"ouncevk_version\":";
    append_escaped(out, report.build_info.ouncevk_version);
    out += "}";

    // environment
    out += ",\n  \"environment\": {";
    out += "\"operation_mode\":";
    append_escaped(out, op_mode_id(report.environment.operation_mode));
    out += ",\"performance_mode\":";
    append_escaped(out, perf_mode_id(report.environment.performance_mode));
    out += ",\"hos_version\":";
    append_opt_string(out, report.environment.hos_version);
    out += ",\"firmware_version\":";
    append_opt_string(out, report.environment.firmware_version);
    out += ",\"allowed_core_mask\":";
    append_opt_string(out, report.environment.allowed_core_mask);
    out += ",\"permitted_cores\":[";
    for (std::size_t i = 0; i < report.environment.permitted_cores.size(); ++i) {
        if (i > 0) out.push_back(',');
        out += std::to_string(report.environment.permitted_cores[i]);
    }
    out += "],\"performance_config\":";
    append_opt_u32(out, report.environment.performance_config);
    out += ",\"environment_changed\":";
    out += (report.environment.environment_changed ? "true" : "false");
    out += ",\"environment_change_notes\":[";
    for (std::size_t i = 0; i < report.environment.environment_change_notes.size(); ++i) {
        if (i > 0) out.push_back(',');
        append_escaped(out, report.environment.environment_change_notes[i]);
    }
    out += "]}";

    // launch_context
    out += ",\n  \"launch_context\": {";
    out += "\"kind\":";
    append_escaped(out, launch_context_short_id(report.probes.launch_context.kind));
    out += ",\"program_id\":";
    if (report.probes.program_id.ok()) {
        append_escaped(out, format_hex64(*report.probes.program_id.value));
    } else {
        out += "null";
    }
    out += ",\"hos_is_kaihen\":";
    out += (report.probes.hos_is_kaihen ? "true" : "false");
    out += ",\"hos_is_atmosphere\":";
    out += (report.probes.hos_is_atmosphere ? "true" : "false");
    out += ",\"loader_info\":";
    append_escaped(out, report.probes.loader_info);
    out += ",\"program_id_classification\":";
    append_escaped(out, report.probes.launch_context.program_id_classification);
    out += ",\"hardware_limits_inferred_from_program_id\":";
    out += (report.probes.launch_context.hardware_limits_inferred_from_program_id ? "true" : "false");
    out += ",\"kaihen_hen\":";
    if (report.probes.kaihen_status.ok()) {
        const auto& kh = *report.probes.kaihen_status.value;
        out += "{\"hen_process_id\":" + std::to_string(kh.hen_process_id);
        out += ",\"protocol_version\":" + std::to_string(kh.protocol_version);
        out += ",\"initialization_result\":" + std::to_string(kh.initialization_result);
        out += ",\"build_identity\":";
        append_opt_string(out, kh.build_identity);
        out += ",\"protocol_identifies_build\":";
        out += (kh.protocol_identifies_build ? "true" : "false");
        out += "}";
    } else {
        out += "null";
    }
    out += ",\"runtime_policy\":{";
    {
        const auto& rp = report.probes.launch_context.runtime_policy;
        out += "\"is_application\":";
        if (rp.is_application.has_value()) out += (*rp.is_application ? "true" : "false");
        else out += "null";
        out += ",\"allowed_core_mask\":";
        append_opt_u64(out, rp.allowed_core_mask);
        out += ",\"permitted_core_count\":" + std::to_string(rp.permitted_core_count);
        out += ",\"process_memory_limit_bytes\":";
        append_opt_u64(out, rp.process_memory_limit_bytes);
        out += ",\"process_memory_used_bytes\":";
        append_opt_u64(out, rp.process_memory_used_bytes);
        out += ",\"process_memory_remaining_bytes\":";
        append_opt_u64(out, rp.process_memory_remaining_bytes);
        out += ",\"heap_override_bytes\":";
        append_opt_u64(out, rp.heap_override_bytes);
        out += ",\"vulkan_available\":";
        out += (rp.vulkan_available ? "true" : "false");
        out += ",\"vk_init_result\":" + std::to_string(rp.vk_init_result);
        out += ",\"summary\":";
        append_escaped(out, rp.summary);
    }
    out += "}";
    out += ",\"evidence\":[";
    for (std::size_t i = 0; i < report.probes.launch_context.evidence.size(); ++i) {
        if (i > 0) out.push_back(',');
        append_escaped(out, report.probes.launch_context.evidence[i]);
    }
    out += "]}";

    // probes
    out += ",\n  \"probes\": {\n    ";
    append_probe_field(out, "program_id", report.probes.program_id, "id");
    out += ",\n    ";
    append_probe_field(out, "is_application", report.probes.is_application, "bool");
    out += ",\n    ";
    append_probe_field(out, "firmware_version", report.probes.firmware_version, "string");
    out += ",\n    ";
    append_probe_field(out, "total_memory_bytes", report.probes.total_memory_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "used_memory_bytes", report.probes.used_memory_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "remaining_memory_bytes", report.probes.remaining_memory_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "total_non_system_memory_bytes", report.probes.total_non_system_memory_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "used_non_system_memory_bytes", report.probes.used_non_system_memory_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "address_space_size_bytes", report.probes.address_space_size_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "heap_region_size_bytes", report.probes.heap_region_size_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "heap_override_size_bytes", report.probes.heap_override_size_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "allocator_total_bytes", report.probes.allocator_total_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "allocator_used_bytes", report.probes.allocator_used_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "allocator_free_bytes", report.probes.allocator_free_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "allocator_largest_free_block_bytes", report.probes.allocator_largest_free_block_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "resource_limit_memory_bytes", report.probes.resource_limit_memory_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "allowed_core_mask", report.probes.allowed_core_mask, "bitmask");
    out += ",\n    ";
    append_probe_field(out, "observed_processor_id", report.probes.observed_processor_id, "core_id");
    out += ",\n    ";
    append_probe_field(out, "tick_freq_hz", report.probes.tick_freq_hz, "Hz");
    out += ",\n    ";
    append_probe_field(out, "cpu_clock_hz", report.probes.cpu_clock_hz, "Hz");
    out += ",\n    ";
    append_probe_field(out, "gpu_clock_hz", report.probes.gpu_clock_hz, "Hz");
    out += ",\n    ";
    append_probe_field(out, "emc_clock_hz", report.probes.emc_clock_hz, "Hz");
    out += ",\n    ";
    append_probe_field(out, "soc_temp_mc", report.probes.soc_temp_mc, "mC", /*as_signed=*/true);
    out += ",\n    ";
    append_probe_field(out, "pcb_temp_mc", report.probes.pcb_temp_mc, "mC", /*as_signed=*/true);
    out += ",\n    ";
    append_probe_field(out, "sd_total_bytes", report.probes.sd_total_bytes, "bytes");
    out += ",\n    ";
    append_probe_field(out, "sd_free_bytes", report.probes.sd_free_bytes, "bytes");
    out += ",\n    \"hos_version_raw\": " + std::to_string(report.probes.hos_version_raw);
    out += ",\n    \"vulkan_available\": ";
    out += (report.probes.vulkan_available ? "true" : "false");
    out += ",\n    \"vk_init_result\": " + std::to_string(report.probes.vk_init_result);
    out += ",\n    \"vk_device_count\": " + std::to_string(report.probes.vk_device_count);
    out += ",\n    \"vk_device_name\": ";
    append_escaped(out, report.probes.vk_device_name);
    out += ",\n    \"vulkan_capabilities\": ";
    if (report.probes.gpu_capabilities.has_value()) {
        append_vulkan_capabilities(out, *report.probes.gpu_capabilities);
    } else {
        out += "null";
    }
    out += ",\n    \"display_scaling\": {";
    out += "\"display_width_px\":" + std::to_string(report.probes.display_scaling.display_width_px);
    out += ",\"display_height_px\":" + std::to_string(report.probes.display_scaling.display_height_px);
    out += ",\"framebuffer_width_px\":" + std::to_string(report.probes.display_scaling.framebuffer_width_px);
    out += ",\"framebuffer_height_px\":" + std::to_string(report.probes.display_scaling.framebuffer_height_px);
    out += ",\"display_resolution_available\":";
    out += (report.probes.display_scaling.display_resolution_available ? "true" : "false");
    out += ",\"mode\":";
    append_escaped(out, display_scaling_mode_id(report.probes.display_scaling.mode));
    out += ",\"source\":";
    append_escaped(out, report.probes.display_scaling.source);
    out += "}";
    out += "\n  }";

    // results
    out += ",\n  \"results\": [";
    for (std::size_t idx = 0; idx < report.results.size(); ++idx) {
        const WorkloadResult& r = report.results[idx];
        if (idx > 0) out += ",";
        out += "\n    {";
        out += "\"test_id\":";
        append_escaped(out, r.test_id);
        out += ",\"display_name\":";
        append_escaped(out, r.display_name);
        out += ",\"suite\":";
        append_escaped(out, r.suite);
        out += ",\"workload_version\":";
        append_escaped(out, r.workload_version);
        out += ",\"dataset_digest\":";
        append_escaped(out, r.dataset_digest);
        out += ",\"resolution\":";
        append_opt_string(out, r.resolution);
        out += ",\"precision\":";
        append_escaped(out, r.precision);
        out += ",\"backend\":";
        append_escaped(out, r.backend);
        out += ",\"timing_method\":";
        append_escaped(out, r.timing_method);
        out += ",\"profile\":";
        append_escaped(out, run_profile_id(r.profile));
        out += ",\"workload_mode\":";
        append_escaped(out, r.workload_mode);
        out += ",\"thread_count\":" + std::to_string(r.thread_count);
        out += ",\"target_core\":";
        append_opt_i32(out, r.target_core);
        out += ",\"comparable\":";
        out += (r.comparable ? "true" : "false");
        out += ",\"status\":";
        append_escaped(out, subtest_status_id(r.status));
        out += ",\"required_bytes\":" + std::to_string(r.required_bytes);
        out += ",\"available_bytes\":";
        append_opt_u64(out, r.available_bytes);
        out += ",\"scaling_ratio\":";
        append_opt_double(out, r.scaling_ratio);

        // metrics
        out += ",\"metrics\":{";
        out += "\"unit\":";
        append_escaped(out, r.metrics.unit);
        out += ",\"median_value\":";
        append_opt_double(out, r.metrics.median_value);
        out += ",\"mean_value\":";
        append_opt_double(out, r.metrics.mean_value);
        out += ",\"stddev_value\":";
        append_opt_double(out, r.metrics.stddev_value);
        out += ",\"cv_percent\":";
        append_opt_double(out, r.metrics.cv_percent);
        out += ",\"min_value\":";
        append_opt_double(out, r.metrics.min_value);
        out += ",\"max_value\":";
        append_opt_double(out, r.metrics.max_value);
        out += ",\"median_duration_ns\":";
        append_opt_u64(out, r.metrics.median_duration_ns);
        out += ",\"total_duration_ns\":";
        append_opt_u64(out, r.metrics.total_duration_ns);
        out += ",\"work_count\":";
        append_opt_u64(out, r.metrics.work_count);
        out += ",\"work_unit\":";
        append_escaped(out, r.metrics.work_unit);
        out += ",\"warmup_count\":" + std::to_string(r.metrics.warmup_count);
        out += ",\"sample_count\":" + std::to_string(r.metrics.sample_count);
        out += "}";

        // raw_samples
        out += ",\"raw_samples\":[";
        for (std::size_t s = 0; s < r.raw_samples.size(); ++s) {
            if (s > 0) out += ",";
            out += "{\"duration_ns\":" + std::to_string(r.raw_samples[s].duration_ns);
            out += ",\"value\":";
            append_opt_double(out, r.raw_samples[s].value);
            out += ",\"observed_core_before\":";
            append_opt_u32(out, r.raw_samples[s].observed_core_before);
            out += ",\"observed_core_after\":";
            append_opt_u32(out, r.raw_samples[s].observed_core_after);
            out += ",\"raw_duration_ns\":";
            append_opt_u64(out, r.raw_samples[s].raw_duration_ns);
            out += ",\"control_loop_ns\":";
            append_opt_u64(out, r.raw_samples[s].control_loop_ns);
            out += ",\"cpu_submit_ns\":";
            append_opt_u64(out, r.raw_samples[s].cpu_submit_ns);
            out += ",\"cpu_record_ns\":";
            append_opt_u64(out, r.raw_samples[s].cpu_record_ns);
            out += ",\"cpu_queue_submit_ns\":";
            append_opt_u64(out, r.raw_samples[s].cpu_queue_submit_ns);
            out += ",\"frame_durations_ns\":[";
            for (std::size_t f = 0; f < r.raw_samples[s].frame_durations_ns.size(); ++f) {
                if (f > 0) out.push_back(',');
                out += std::to_string(r.raw_samples[s].frame_durations_ns[f]);
            }
            out += "],\"worker_observations\":";
            append_worker_observations(out, r.raw_samples[s].worker_observations);
            out += "}";
        }
        out += "]";

        // validation
        out += ",\"validation\":{";
        out += "\"checked\":";
        out += (r.validation.checked ? "true" : "false");
        out += ",\"passed\":";
        out += (r.validation.passed ? "true" : "false");
        out += ",\"expected_digest\":";
        append_escaped(out, r.validation.expected_digest);
        out += ",\"actual_digest\":";
        append_escaped(out, r.validation.actual_digest);
        out += ",\"detail\":";
        append_escaped(out, r.validation.detail);
        out += "}";

        // affinity
        out += ",\"affinity\":{";
        out += "\"pin_requested\":";
        out += (r.affinity.pin_requested ? "true" : "false");
        out += ",\"pin_supported\":";
        out += (r.affinity.pin_supported ? "true" : "false");
        out += ",\"pin_succeeded\":";
        out += (r.affinity.pin_succeeded ? "true" : "false");
        out += ",\"verified\":";
        out += (r.affinity.verified ? "true" : "false");
        out += ",\"target_cores\":[";
        for (std::size_t c = 0; c < r.affinity.target_cores.size(); ++c) {
            if (c > 0) out.push_back(',');
            out += std::to_string(r.affinity.target_cores[c]);
        }
        out += "],\"observed_cores\":[";
        for (std::size_t c = 0; c < r.affinity.observed_cores.size(); ++c) {
            if (c > 0) out.push_back(',');
            out += std::to_string(r.affinity.observed_cores[c]);
        }
        out += "],\"migrated\":";
        out += (r.affinity.migrated ? "true" : "false");
        out += ",\"worker_observations\":";
        append_worker_observations(out, r.affinity.worker_observations);
        out += ",\"error\":";
        if (r.affinity.error.has_value()) {
            append_structured_error(out, *r.affinity.error);
        } else {
            out += "null";
        }
        out += "}";

        // error
        out += ",\"error\":";
        if (r.error.has_value()) {
            append_structured_error(out, *r.error);
        } else {
            out += "null";
        }

        // memory_meta
        out += ",\"memory_meta\":";
        if (r.memory_meta.has_value()) {
            const auto& m = *r.memory_meta;
            out += "{\"working_set_bytes\":" + std::to_string(m.working_set_bytes);
            out += ",\"alignment_bytes\":" + std::to_string(m.alignment_bytes);
            out += ",\"access_pattern\":";
            append_escaped(out, m.access_pattern);
            out += ",\"regime_hint\":";
            append_escaped(out, m.regime_hint);
            out += ",\"payload_bytes_per_sample\":" + std::to_string(m.payload_bytes_per_sample);
            out += ",\"bus_traffic_bytes_per_sample\":" + std::to_string(m.bus_traffic_bytes_per_sample);
            out += ",\"logical_rw_bytes_per_sample\":";
            append_opt_u64(out, m.logical_rw_bytes_per_sample);
            out += ",\"traffic_accounting_model\":";
            append_escaped(out, m.traffic_accounting_model);
            out += ",\"steps_per_sample\":" + std::to_string(m.steps_per_sample);
            out += ",\"control_loop_ns\":";
            append_opt_u64(out, m.control_loop_ns);
            out += ",\"raw_median_batch_ns\":";
            append_opt_u64(out, m.raw_median_batch_ns);
            out += ",\"net_median_batch_ns\":";
            append_opt_u64(out, m.net_median_batch_ns);
            out += ",\"min_timer_resolution_ns\":";
            append_opt_u64(out, m.min_timer_resolution_ns);
            out += "}";
        } else {
            out += "null";
        }

        // graphics_meta
        out += ",\"graphics_meta\":";
        if (r.graphics_meta.has_value()) {
            const auto& g = *r.graphics_meta;
            out += "{\"width\":" + std::to_string(g.width);
            out += ",\"height\":" + std::to_string(g.height);
            out += ",\"sample_count_msaa\":" + std::to_string(g.sample_count_msaa);
            out += ",\"color_format\":";
            append_escaped(out, g.color_format);
            out += ",\"depth_format\":";
            append_escaped(out, g.depth_format);
            out += ",\"triangles_per_frame\":" + std::to_string(g.triangles_per_frame);
            out += ",\"draw_calls_per_frame\":" + std::to_string(g.draw_calls_per_frame);
            out += ",\"completed_frames\":" + std::to_string(g.completed_frames);
            out += ",\"mean_fps\":";
            append_opt_double(out, g.mean_fps);
            out += ",\"median_frame_ms\":";
            append_opt_double(out, g.median_frame_ms);
            out += ",\"median_frame_ns\":";
            append_opt_u64(out, g.median_frame_ns);
            out += ",\"p95_frame_ns\":";
            append_opt_u64(out, g.p95_frame_ns);
            out += ",\"p99_frame_ns\":";
            append_opt_u64(out, g.p99_frame_ns);
            out += ",\"cpu_submit_median_ns\":";
            append_opt_u64(out, g.cpu_submit_median_ns);
            out += ",\"gpu_exec_median_ns\":";
            append_opt_u64(out, g.gpu_exec_median_ns);
            out += ",\"fps_basis\":";
            append_escaped(out, g.fps_basis);
            out += ",\"presented_fps\":";
            append_opt_double(out, g.presented_fps);
            out += ",\"cpu_record_median_ns\":";
            append_opt_u64(out, g.cpu_record_median_ns);
            out += ",\"cpu_queue_submit_median_ns\":";
            append_opt_u64(out, g.cpu_queue_submit_median_ns);
            out += ",\"presentation_mode\":";
            append_escaped(out, g.presentation_mode);
            out += ",\"vertex_shader_sha256\":";
            append_escaped(out, g.vertex_shader_sha256);
            out += ",\"fragment_shader_sha256\":";
            append_escaped(out, g.fragment_shader_sha256);
            out += "}";
        } else {
            out += "null";
        }

        out += ",\"storage_meta\":";
        if (r.storage_meta.has_value()) {
            const auto& sm = *r.storage_meta;
            out += "{\"io_path\":";
            append_escaped(out, sm.io_path);
            out += ",\"fsync\":";
            out += (sm.fsync ? "true" : "false");
            out += ",\"presized\":";
            out += (sm.presized ? "true" : "false");
            out += ",\"block_size_bytes\":" + std::to_string(sm.block_size_bytes);
            out += ",\"dataset_bytes\":" + std::to_string(sm.dataset_bytes);
            out += ",\"required_storage_bytes\":" + std::to_string(sm.required_storage_bytes);
            out += ",\"available_storage_bytes\":";
            append_opt_u64(out, sm.available_storage_bytes);
            out += ",\"throughput_mib_s\":";
            append_opt_double(out, sm.throughput_mib_s);
            out += "}";
        } else {
            out += "null";
        }

        out += ",\"stress_meta\":";
        if (r.stress_meta.has_value()) {
            const auto& stm = *r.stress_meta;
            out += "{\"preset_seconds\":" + std::to_string(stm.preset_seconds);
            out += ",\"sample_interval_ms\":" + std::to_string(stm.sample_interval_ms);
            out += ",\"thermal_sensor_monitored\":";
            out += (stm.thermal_sensor_monitored ? "true" : "false");
            out += ",\"initial_throughput\":";
            append_opt_double(out, stm.initial_throughput);
            out += ",\"final_throughput\":";
            append_opt_double(out, stm.final_throughput);
            out += ",\"sustained_ratio\":";
            append_opt_double(out, stm.sustained_ratio);
            out += ",\"peak_soc_temp_mc\":";
            append_opt_i32(out, stm.peak_soc_temp_mc);
            out += ",\"peak_pcb_temp_mc\":";
            append_opt_i32(out, stm.peak_pcb_temp_mc);
            out += ",\"min_cpu_clock_hz\":";
            append_opt_u32(out, stm.min_cpu_clock_hz);
            out += ",\"max_cpu_clock_hz\":";
            append_opt_u32(out, stm.max_cpu_clock_hz);
            out += ",\"min_gpu_clock_hz\":";
            append_opt_u32(out, stm.min_gpu_clock_hz);
            out += ",\"max_gpu_clock_hz\":";
            append_opt_u32(out, stm.max_gpu_clock_hz);
            out += ",\"time_series\":[";
            for (std::size_t ti = 0; ti < stm.time_series.size(); ++ti) {
                if (ti > 0) out.push_back(',');
                const auto& pt = stm.time_series[ti];
                out += "{\"elapsed_ms\":" + std::to_string(pt.elapsed_ms);
                out += ",\"throughput_value\":";
                append_opt_double(out, std::optional<double>(pt.throughput_value));
                out += ",\"soc_temp_mc\":";
                append_opt_i32(out, pt.soc_temp_mc);
                out += ",\"pcb_temp_mc\":";
                append_opt_i32(out, pt.pcb_temp_mc);
                out += ",\"cpu_clock_hz\":";
                append_opt_u32(out, pt.cpu_clock_hz);
                out += ",\"gpu_clock_hz\":";
                append_opt_u32(out, pt.gpu_clock_hz);
                out += ",\"emc_clock_hz\":";
                append_opt_u32(out, pt.emc_clock_hz);
                out += "}";
            }
            out += "]}";
        } else {
            out += "null";
        }
        out += "}";
    }
    out += "\n  ]";

    // inferences (stored separately from raw observations)
    out += ",\n  \"inferences\": [";
    for (std::size_t i = 0; i < report.inferences.size(); ++i) {
        if (i > 0) out += ",";
        const auto& inf = report.inferences[i];
        out += "\n    {\"label\":";
        append_escaped(out, inf.label);
        out += ",\"from_working_set_bytes\":" + std::to_string(inf.from_working_set_bytes);
        out += ",\"to_working_set_bytes\":" + std::to_string(inf.to_working_set_bytes);
        out += ",\"from_latency_ns\":";
        append_opt_double(out, inf.from_latency_ns);
        out += ",\"to_latency_ns\":";
        append_opt_double(out, inf.to_latency_ns);
        out += ",\"jump_ratio\":";
        append_opt_double(out, inf.jump_ratio);
        out += ",\"summary\":";
        append_escaped(out, inf.summary);
        out += "}";
    }
    out += "\n  ]";

    // errors
    out += ",\n  \"errors\": [";
    for (std::size_t i = 0; i < report.errors.size(); ++i) {
        if (i > 0) out += ",";
        out += "\n    ";
        append_structured_error(out, report.errors[i]);
    }
    out += "\n  ]";
    if (report.host_profile.has_value()) {
        out += ",\n  \"host_profile\": ";
        append_host_profile(out, *report.host_profile);
    }
    out += "\n}\n";
    return out;
}

bool deserialize_report_json_v1(std::string_view json_text,
                                BenchmarkReport& out,
                                std::string& error_out) try {
    JsonValue root;
    JsonParser parser(json_text);
    if (!parser.parse(root, error_out)) {
        return false;
    }
    const auto* obj = root.as_obj();
    if (obj == nullptr) {
        error_out = "Top-level JSON value must be an object";
        return false;
    }

    std::string ver;
    if (!require_str_field(*obj, "schema_version", ver, error_out) || ver != "1.0") {
        error_out = "Unsupported or missing schema_version: " + ver;
        return false;
    }

    BenchmarkReport rep{};
    rep.schema_version = std::move(ver);
    if (!require_nonempty_str_field(*obj, "run_id", rep.run_id, error_out)) return false;
    if (!require_nonempty_str_field(*obj, "suite", rep.suite, error_out)) return false;
    if (!is_valid_report_suite(rep.suite)) {
        error_out = "Invalid report suite: " + rep.suite;
        return false;
    }

    std::string profile_str;
    if (!require_nonempty_str_field(*obj, "profile", profile_str, error_out) ||
        !parse_profile_strict(profile_str, rep.profile)) {
        error_out = "Invalid report profile: " + profile_str;
        return false;
    }

    std::string status_str;
    if (!require_nonempty_str_field(*obj, "status", status_str, error_out) ||
        !parse_run_status_strict(status_str, rep.status)) {
        error_out = "Invalid report status: " + status_str;
        return false;
    }

    if (!require_str_field(*obj, "created_at_utc", rep.created_at_utc, error_out)) return false;
    if (!rep.created_at_utc.empty() && !is_valid_iso_utc(rep.created_at_utc)) {
        error_out = "Invalid created_at_utc ISO-8601 UTC timestamp: " + rep.created_at_utc;
        return false;
    }
    if (!require_u64_field(*obj, "created_at_epoch_s", rep.created_at_epoch_s, error_out)) return false;
    if (!require_u64_field(*obj, "started_at_ns", rep.started_at_ns, error_out)) return false;
    if (!require_u64_field(*obj, "finished_at_ns", rep.finished_at_ns, error_out)) return false;
    if (rep.finished_at_ns < rep.started_at_ns) {
        error_out = "Report finished_at_ns cannot precede started_at_ns";
        return false;
    }

    const JsonObject* bi = nullptr;
    if (!require_obj_field(*obj, "build_info", bi, error_out)) return false;
    for (const char* k : {"app_name", "app_version", "target", "compiler", "cxx_standard",
                          "isa_flags", "optimization_flags", "workload_catalog_version",
                          "zstd_version", "shader_compiler", "shader_flags", "shader_catalog_digest"}) {
        std::string tmp;
        if (!require_str_field(*bi, k, tmp, error_out)) return false;
    }
    require_str_field(*bi, "app_name", rep.build_info.app_name, error_out);
    require_str_field(*bi, "app_version", rep.build_info.app_version, error_out);
    require_str_field(*bi, "target", rep.build_info.target, error_out);
    require_str_field(*bi, "compiler", rep.build_info.compiler, error_out);
    require_str_field(*bi, "cxx_standard", rep.build_info.cxx_standard, error_out);
    require_str_field(*bi, "isa_flags", rep.build_info.isa_flags, error_out);
    require_str_field(*bi, "optimization_flags", rep.build_info.optimization_flags, error_out);
    require_str_field(*bi, "workload_catalog_version", rep.build_info.workload_catalog_version, error_out);
    require_str_field(*bi, "zstd_version", rep.build_info.zstd_version, error_out);
    require_str_field(*bi, "shader_compiler", rep.build_info.shader_compiler, error_out);
    require_str_field(*bi, "shader_flags", rep.build_info.shader_flags, error_out);
    require_str_field(*bi, "shader_catalog_digest", rep.build_info.shader_catalog_digest, error_out);
    if (!parse_optional_str_field_strict(*bi, "libounce_version", rep.build_info.libounce_version, error_out)) return false;
    if (!parse_optional_str_field_strict(*bi, "ouncevk_version", rep.build_info.ouncevk_version, error_out)) return false;

    const JsonObject* env = nullptr;
    if (!require_obj_field(*obj, "environment", env, error_out)) return false;
    {
        std::string op_str, perf_str;
        if (!require_nonempty_str_field(*env, "operation_mode", op_str, error_out) ||
            !parse_op_mode_strict(op_str, rep.environment.operation_mode)) {
            error_out = "Invalid environment operation_mode: " + op_str;
            return false;
        }
        if (!require_nonempty_str_field(*env, "performance_mode", perf_str, error_out) ||
            !parse_perf_mode_strict(perf_str, rep.environment.performance_mode)) {
            error_out = "Invalid environment performance_mode: " + perf_str;
            return false;
        }
        if (!parse_opt_str_strict(*env, "hos_version", rep.environment.hos_version, error_out)) return false;
        if (!parse_opt_str_strict(*env, "firmware_version", rep.environment.firmware_version, error_out)) return false;
        if (!parse_opt_str_strict(*env, "allowed_core_mask", rep.environment.allowed_core_mask, error_out)) return false;
        if (!parse_opt_u32_strict(*env, "performance_config", rep.environment.performance_config, error_out)) return false;
        if (!require_bool_field(*env, "environment_changed", rep.environment.environment_changed, error_out)) return false;

        const JsonArray* pc = nullptr;
        if (!require_arr_field(*env, "permitted_cores", pc, error_out)) return false;
        for (const auto& elem : *pc) {
            const auto iv = elem.as_i64();
            if (!iv.has_value() || *iv < 0) {
                error_out = "permitted_cores entries must be non-negative integers";
                return false;
            }
            rep.environment.permitted_cores.push_back(checked_integer<std::int32_t>(*iv, "permitted_cores"));
        }

        const JsonArray* notes = nullptr;
        if (!require_arr_field(*env, "environment_change_notes", notes, error_out)) return false;
        for (const auto& elem : *notes) {
            const auto* s = elem.as_str();
            if (s == nullptr) {
                error_out = "environment_change_notes entries must be strings";
                return false;
            }
            rep.environment.environment_change_notes.push_back(*s);
        }
    }

    const JsonObject* probes = nullptr;
    if (!require_obj_field(*obj, "probes", probes, error_out)) return false;
    {
        if (!parse_probe_field_strict(*probes, "program_id", rep.probes.program_id, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "is_application", rep.probes.is_application, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "firmware_version", rep.probes.firmware_version, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "total_memory_bytes", rep.probes.total_memory_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "used_memory_bytes", rep.probes.used_memory_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "remaining_memory_bytes", rep.probes.remaining_memory_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "total_non_system_memory_bytes", rep.probes.total_non_system_memory_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "used_non_system_memory_bytes", rep.probes.used_non_system_memory_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "address_space_size_bytes", rep.probes.address_space_size_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "heap_region_size_bytes", rep.probes.heap_region_size_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "heap_override_size_bytes", rep.probes.heap_override_size_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "allocator_total_bytes", rep.probes.allocator_total_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "allocator_used_bytes", rep.probes.allocator_used_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "allocator_free_bytes", rep.probes.allocator_free_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "allocator_largest_free_block_bytes", rep.probes.allocator_largest_free_block_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "resource_limit_memory_bytes", rep.probes.resource_limit_memory_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "allowed_core_mask", rep.probes.allowed_core_mask, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "observed_processor_id", rep.probes.observed_processor_id, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "tick_freq_hz", rep.probes.tick_freq_hz, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "cpu_clock_hz", rep.probes.cpu_clock_hz, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "gpu_clock_hz", rep.probes.gpu_clock_hz, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "emc_clock_hz", rep.probes.emc_clock_hz, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "soc_temp_mc", rep.probes.soc_temp_mc, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "pcb_temp_mc", rep.probes.pcb_temp_mc, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "sd_total_bytes", rep.probes.sd_total_bytes, error_out)) return false;
        if (!parse_probe_field_strict(*probes, "sd_free_bytes", rep.probes.sd_free_bytes, error_out)) return false;

        if (!require_u32_field(*probes, "hos_version_raw", rep.probes.hos_version_raw, error_out)) return false;
        if (!require_bool_field(*probes, "vulkan_available", rep.probes.vulkan_available, error_out)) return false;
        if (!require_i32_field(*probes, "vk_init_result", rep.probes.vk_init_result, error_out)) return false;
        if (!require_u32_field(*probes, "vk_device_count", rep.probes.vk_device_count, error_out)) return false;
        if (!require_str_field(*probes, "vk_device_name", rep.probes.vk_device_name, error_out)) return false;

        const auto* vc_v = find_key(*probes, "vulkan_capabilities");
        if (vc_v == nullptr) {
            error_out = "Missing probes.vulkan_capabilities field";
            return false;
        }
        if (!vc_v->is_null()) {
            const auto* vc = vc_v->as_obj();
            if (vc == nullptr) {
                error_out = "probes.vulkan_capabilities must be object or null";
                return false;
            }
            gpu::VulkanCapabilityReport caps{};
            if (!require_bool_field(*vc, "available", caps.available, error_out)) return false;
            if (!require_u64_field(*vc, "extensions_count", caps.recorded_extension_count, error_out)) return false;
            if (!require_i32_field(*vc, "init_result", caps.init_result, error_out)) return false;

            const auto* fe_v = find_key(*vc, "fatal_error");
            if (fe_v == nullptr) {
                error_out = "Missing vulkan_capabilities.fatal_error";
                return false;
            }
            if (!fe_v->is_null()) {
                const auto* fe = fe_v->as_obj();
                if (fe == nullptr) {
                    error_out = "vulkan_capabilities.fatal_error must be object or null";
                    return false;
                }
                gpu::VulkanErrorRecord vk_err{};
                if (!parse_vk_error_strict(*fe, vk_err, error_out)) return false;
                caps.fatal_error = std::move(vk_err);
            }

            if (!require_u32_field(*vc, "instance_api_version", caps.instance_api_version, error_out)) return false;
            if (!require_u32_field(*vc, "device_count", caps.device_count, error_out)) return false;
            if (!require_u32_field(*vc, "device_api_version", caps.device_api_version, error_out)) return false;
            if (!require_u32_field(*vc, "driver_version", caps.driver_version, error_out)) return false;
            if (!require_u32_field(*vc, "vendor_id", caps.vendor_id, error_out)) return false;
            if (!require_u32_field(*vc, "device_id", caps.device_id, error_out)) return false;

            std::string dev_type_str;
            if (!require_nonempty_str_field(*vc, "device_type", dev_type_str, error_out) ||
                !parse_vk_device_type_strict(dev_type_str, caps.device_type)) {
                error_out = "Invalid vulkan_capabilities.device_type: " + dev_type_str;
                return false;
            }
            if (!require_str_field(*vc, "device_name", caps.device_name, error_out)) return false;
            if (!require_u32_field(*vc, "driver_id", caps.driver_id, error_out)) return false;
            if (!require_str_field(*vc, "driver_name", caps.driver_name, error_out)) return false;
            if (!require_str_field(*vc, "driver_info", caps.driver_info, error_out)) return false;
            if (!require_str_field(*vc, "conformance_version", caps.conformance_version, error_out)) return false;
            if (!require_bool_field(*vc, "is_unified_memory", caps.is_unified_memory, error_out)) return false;
            if (!require_bool_field(*vc, "memory_budget_ext_supported", caps.memory_budget_ext_supported, error_out)) return false;
            if (!parse_opt_u32_strict(*vc, "selected_compute_queue_family", caps.selected_compute_queue_family, error_out)) return false;
            if (!require_u32_field(*vc, "timestamp_valid_bits", caps.timestamp_valid_bits, error_out)) return false;

            std::optional<double> tp;
            if (!parse_opt_double_strict(*vc, "timestamp_period_ns", tp, error_out) || !tp.has_value() || *tp < 0.0) {
                error_out = "Invalid vulkan_capabilities.timestamp_period_ns";
                return false;
            }
            caps.timestamp_period_ns = static_cast<float>(*tp);

            if (!require_bool_field(*vc, "timestamps_supported", caps.timestamps_supported, error_out)) return false;
            if (!require_nonempty_str_field(*vc, "recommended_timing_method", caps.recommended_timing_method, error_out) ||
                !is_valid_timing_method_vk(caps.recommended_timing_method)) {
                error_out = "Invalid vulkan_capabilities.recommended_timing_method";
                return false;
            }
            if (!parse_opt_u32_strict(*vc, "selected_graphics_queue_family", caps.selected_graphics_queue_family, error_out)) return false;
            if (!require_u32_field(*vc, "graphics_timestamp_valid_bits", caps.graphics_timestamp_valid_bits, error_out)) return false;
            if (!require_bool_field(*vc, "graphics_timestamps_supported", caps.graphics_timestamps_supported, error_out)) return false;
            if (!require_nonempty_str_field(*vc, "graphics_recommended_timing_method", caps.graphics_recommended_timing_method, error_out) ||
                !is_valid_timing_method_vk(caps.graphics_recommended_timing_method)) {
                error_out = "Invalid vulkan_capabilities.graphics_recommended_timing_method";
                return false;
            }

            const JsonObject* fo = nullptr;
            if (!require_obj_field(*vc, "features", fo, error_out)) return false;
            if (!require_bool_field(*fo, "shader_float64", caps.features.shader_float64, error_out)) return false;
            if (!require_bool_field(*fo, "shader_int64", caps.features.shader_int64, error_out)) return false;
            if (!require_bool_field(*fo, "shader_int16", caps.features.shader_int16, error_out)) return false;
            if (!require_bool_field(*fo, "shader_float16", caps.features.shader_float16, error_out)) return false;
            if (!require_bool_field(*fo, "storage_buffer_16bit_access", caps.features.storage_buffer_16bit_access, error_out)) return false;
            if (!require_bool_field(*fo, "uniform_and_storage_buffer_16bit_access", caps.features.uniform_and_storage_buffer_16bit_access, error_out)) return false;
            if (!require_bool_field(*fo, "subgroup_size_control", caps.features.subgroup_size_control, error_out)) return false;

            const JsonObject* rto = nullptr;
            if (!require_obj_field(*vc, "ray_tracing", rto, error_out)) return false;
            if (!require_bool_field(*rto, "acceleration_structure_ext", caps.ray_tracing.acceleration_structure_ext, error_out)) return false;
            if (!require_bool_field(*rto, "ray_tracing_pipeline_ext", caps.ray_tracing.ray_tracing_pipeline_ext, error_out)) return false;
            if (!require_bool_field(*rto, "ray_query_ext", caps.ray_tracing.ray_query_ext, error_out)) return false;
            if (!require_bool_field(*rto, "acceleration_structure_supported", caps.ray_tracing.acceleration_structure_supported, error_out)) return false;
            if (!require_bool_field(*rto, "ray_tracing_pipeline_supported", caps.ray_tracing.ray_tracing_pipeline_supported, error_out)) return false;
            if (!require_bool_field(*rto, "ray_query_supported", caps.ray_tracing.ray_query_supported, error_out)) return false;

            const JsonArray* ha = nullptr;
            if (!require_arr_field(*vc, "memory_heaps", ha, error_out)) return false;
            for (const auto& elem : *ha) {
                const auto* ho = elem.as_obj();
                if (ho == nullptr) {
                    error_out = "memory_heaps entries must be objects";
                    return false;
                }
                gpu::VulkanMemoryHeapInfo hi{};
                if (!require_u32_field(*ho, "heap_index", hi.heap_index, error_out)) return false;
                if (!require_u32_field(*ho, "flags", hi.flags, error_out)) return false;
                if (!require_bool_field(*ho, "is_device_local", hi.is_device_local, error_out)) return false;
                if (!require_u64_field(*ho, "capacity_bytes", hi.capacity_bytes, error_out)) return false;
                if (!parse_opt_u64_strict(*ho, "budget_bytes", hi.budget_bytes, error_out)) return false;
                if (!parse_opt_u64_strict(*ho, "usage_bytes", hi.usage_bytes, error_out)) return false;
                caps.memory_heaps.push_back(hi);
            }

            const JsonArray* qa = nullptr;
            if (!require_arr_field(*vc, "queue_families", qa, error_out)) return false;
            for (const auto& elem : *qa) {
                const auto* qo = elem.as_obj();
                if (qo == nullptr) {
                    error_out = "queue_families entries must be objects";
                    return false;
                }
                gpu::VulkanQueueFamilyInfo qi{};
                if (!require_u32_field(*qo, "family_index", qi.family_index, error_out)) return false;
                if (!require_u32_field(*qo, "queue_flags", qi.queue_flags, error_out)) return false;
                if (!require_u32_field(*qo, "queue_count", qi.queue_count, error_out)) return false;
                if (!require_u32_field(*qo, "timestamp_valid_bits", qi.timestamp_valid_bits, error_out)) return false;
                if (!require_bool_field(*qo, "supports_compute", qi.supports_compute, error_out)) return false;
                if (!require_bool_field(*qo, "supports_graphics", qi.supports_graphics, error_out)) return false;
                if (!require_bool_field(*qo, "supports_transfer", qi.supports_transfer, error_out)) return false;
                caps.queue_families.push_back(qi);
            }

            const JsonArray* sea = nullptr;
            if (!require_arr_field(*vc, "sub_errors", sea, error_out)) return false;
            for (const auto& elem : *sea) {
                const auto* seo = elem.as_obj();
                if (seo == nullptr) {
                    error_out = "sub_errors entries must be objects";
                    return false;
                }
                gpu::VulkanErrorRecord se{};
                if (!parse_vk_error_strict(*seo, se, error_out)) return false;
                caps.sub_errors.push_back(std::move(se));
            }
            rep.probes.gpu_capabilities = std::move(caps);
        }
        if (const auto* ds_v = find_key(*probes, "display_scaling")) {
            const auto* ds = ds_v->as_obj();
            if (ds == nullptr) {
                error_out = "probes.display_scaling must be an object";
                return false;
            }
            if (!require_u32_field(*ds, "display_width_px", rep.probes.display_scaling.display_width_px, error_out)) return false;
            if (!require_u32_field(*ds, "display_height_px", rep.probes.display_scaling.display_height_px, error_out)) return false;
            if (!require_u32_field(*ds, "framebuffer_width_px", rep.probes.display_scaling.framebuffer_width_px, error_out)) return false;
            if (!require_u32_field(*ds, "framebuffer_height_px", rep.probes.display_scaling.framebuffer_height_px, error_out)) return false;
            if (!require_bool_field(*ds, "display_resolution_available", rep.probes.display_scaling.display_resolution_available, error_out)) return false;
            std::string mode_str;
            if (!require_nonempty_str_field(*ds, "mode", mode_str, error_out)) return false;
            rep.probes.display_scaling.mode = parse_display_scaling_mode(mode_str);
            if (!require_str_field(*ds, "source", rep.probes.display_scaling.source, error_out)) return false;
        }
    }

    if (rep.environment.operation_mode == OperationMode::Unknown) {
        rep.probes.operation_mode = ProbeValue<OperationMode>::failed(
            ProbeStatus::Unavailable, 0U, "json", "Unknown operation mode");
    } else {
        rep.probes.operation_mode = ProbeValue<OperationMode>::ok(rep.environment.operation_mode, "json");
    }
    if (rep.environment.performance_mode == PerformanceMode::Unknown) {
        rep.probes.performance_mode = ProbeValue<PerformanceMode>::failed(
            ProbeStatus::Unavailable, 0U, "json", "Unknown performance mode");
    } else {
        rep.probes.performance_mode = ProbeValue<PerformanceMode>::ok(rep.environment.performance_mode, "json");
    }

    const JsonObject* lc = nullptr;
    if (!require_obj_field(*obj, "launch_context", lc, error_out)) return false;
    {
        std::string lc_kind;
        if (!require_nonempty_str_field(*lc, "kind", lc_kind, error_out) ||
            !parse_launch_context_kind_strict(lc_kind, rep.probes.launch_context.kind)) {
            error_out = "Invalid launch_context.kind: " + lc_kind;
            return false;
        }
        std::optional<std::string> lc_pid;
        if (!parse_opt_str_strict(*lc, "program_id", lc_pid, error_out)) return false;
        if (lc_pid.has_value() && !is_valid_hex64(*lc_pid)) {
            error_out = "Invalid launch_context.program_id hex64 format: " + *lc_pid;
            return false;
        }
        if (!require_bool_field(*lc, "hos_is_kaihen", rep.probes.hos_is_kaihen, error_out)) return false;
        if (!require_bool_field(*lc, "hos_is_atmosphere", rep.probes.hos_is_atmosphere, error_out)) return false;
        if (!require_str_field(*lc, "loader_info", rep.probes.loader_info, error_out)) return false;
        if (!parse_optional_str_field_strict(*lc, "program_id_classification",
                                             rep.probes.launch_context.program_id_classification, error_out)) {
            return false;
        }
        if (!parse_optional_bool_field_strict(*lc, "hardware_limits_inferred_from_program_id",
                                              rep.probes.launch_context.hardware_limits_inferred_from_program_id,
                                              error_out)) {
            return false;
        }
        if (const auto* kh_v = find_key(*lc, "kaihen_hen")) {
            if (!kh_v->is_null()) {
                const auto* kh = kh_v->as_obj();
                if (kh == nullptr) {
                    error_out = "launch_context.kaihen_hen must be object or null";
                    return false;
                }
                KaihenHenInfo info{};
                if (!require_u64_field(*kh, "hen_process_id", info.hen_process_id, error_out)) return false;
                if (!require_u32_field(*kh, "protocol_version", info.protocol_version, error_out)) return false;
                if (!require_u32_field(*kh, "initialization_result", info.initialization_result, error_out)) return false;
                if (!parse_opt_str_strict(*kh, "build_identity", info.build_identity, error_out)) return false;
                if (!require_bool_field(*kh, "protocol_identifies_build", info.protocol_identifies_build, error_out)) return false;
                rep.probes.kaihen_status = ProbeValue<KaihenHenInfo>::ok(std::move(info), "json");
            }
        }
        if (const auto* rp_v = find_key(*lc, "runtime_policy")) {
            const auto* rp = rp_v->as_obj();
            if (rp == nullptr) {
                error_out = "launch_context.runtime_policy must be an object";
                return false;
            }
            auto& out_rp = rep.probes.launch_context.runtime_policy;
            if (!parse_opt_bool_strict(*rp, "is_application", out_rp.is_application, error_out)) return false;
            if (!parse_opt_u64_strict(*rp, "allowed_core_mask", out_rp.allowed_core_mask, error_out)) return false;
            if (!require_u32_field(*rp, "permitted_core_count", out_rp.permitted_core_count, error_out)) return false;
            if (!parse_opt_u64_strict(*rp, "process_memory_limit_bytes", out_rp.process_memory_limit_bytes, error_out)) return false;
            if (!parse_opt_u64_strict(*rp, "process_memory_used_bytes", out_rp.process_memory_used_bytes, error_out)) return false;
            if (!parse_opt_u64_strict(*rp, "process_memory_remaining_bytes", out_rp.process_memory_remaining_bytes, error_out)) return false;
            if (!parse_opt_u64_strict(*rp, "heap_override_bytes", out_rp.heap_override_bytes, error_out)) return false;
            if (!require_bool_field(*rp, "vulkan_available", out_rp.vulkan_available, error_out)) return false;
            if (!require_i32_field(*rp, "vk_init_result", out_rp.vk_init_result, error_out)) return false;
            if (!require_str_field(*rp, "summary", out_rp.summary, error_out)) return false;
        }

        const JsonArray* ev = nullptr;
        if (!require_arr_field(*lc, "evidence", ev, error_out)) return false;
        for (const auto& item : *ev) {
            const auto* s = item.as_str();
            if (s == nullptr) {
                error_out = "launch_context.evidence entries must be strings";
                return false;
            }
            rep.probes.launch_context.evidence.push_back(*s);
        }
    }

    const JsonArray* res_arr = nullptr;
    if (!require_arr_field(*obj, "results", res_arr, error_out)) return false;
    std::set<std::string> seen_test_ids;
    for (const auto& item : *res_arr) {
        const auto* ro = item.as_obj();
        if (ro == nullptr) {
            error_out = "results[] entries must be objects";
            return false;
        }

        WorkloadResult r{};
        if (!require_nonempty_str_field(*ro, "test_id", r.test_id, error_out)) return false;
        if (!seen_test_ids.insert(r.test_id).second) {
            error_out = "Duplicate test_id in results[]: " + r.test_id;
            return false;
        }
        if (!require_str_field(*ro, "display_name", r.display_name, error_out)) return false;
        if (!require_nonempty_str_field(*ro, "suite", r.suite, error_out) ||
            !is_valid_subtest_suite(r.suite)) {
            error_out = "Invalid result suite: " + r.suite;
            return false;
        }
        if (!require_nonempty_str_field(*ro, "workload_version", r.workload_version, error_out)) return false;
        if (!require_str_field(*ro, "dataset_digest", r.dataset_digest, error_out)) return false;
        if (!parse_opt_str_strict(*ro, "resolution", r.resolution, error_out)) return false;
        if (!require_str_field(*ro, "precision", r.precision, error_out)) return false;
        if (!require_str_field(*ro, "backend", r.backend, error_out)) return false;
        if (!require_str_field(*ro, "timing_method", r.timing_method, error_out)) return false;

        std::string res_prof;
        if (!require_nonempty_str_field(*ro, "profile", res_prof, error_out) ||
            !parse_profile_strict(res_prof, r.profile)) {
            error_out = "Invalid result profile: " + res_prof;
            return false;
        }
        if (!require_str_field(*ro, "workload_mode", r.workload_mode, error_out)) return false;
        if (!require_u32_field(*ro, "thread_count", r.thread_count, error_out) || r.thread_count == 0U) {
            error_out = "Result thread_count must be >= 1";
            return false;
        }
        if (!parse_opt_i32_strict(*ro, "target_core", r.target_core, error_out)) return false;
        if (r.target_core.has_value() && *r.target_core < 0) {
            error_out = "Result target_core cannot be negative";
            return false;
        }
        if (!require_bool_field(*ro, "comparable", r.comparable, error_out)) return false;

        std::string res_status;
        if (!require_nonempty_str_field(*ro, "status", res_status, error_out) ||
            !parse_subtest_status_strict(res_status, r.status)) {
            error_out = "Invalid result status: " + res_status;
            return false;
        }
        if (!require_u64_field(*ro, "required_bytes", r.required_bytes, error_out)) return false;
        if (!parse_opt_u64_strict(*ro, "available_bytes", r.available_bytes, error_out)) return false;
        if (!parse_opt_double_strict(*ro, "scaling_ratio", r.scaling_ratio, error_out)) return false;
        if (r.scaling_ratio.has_value() && *r.scaling_ratio <= 0.0) {
            error_out = "Result scaling_ratio must be > 0 when present";
            return false;
        }

        const JsonObject* mo = nullptr;
        if (!require_obj_field(*ro, "metrics", mo, error_out)) return false;
        if (!require_nonempty_str_field(*mo, "unit", r.metrics.unit, error_out) ||
            !is_canonical_result_unit(r.metrics.unit)) {
            error_out = "Non-canonical result unit: " + r.metrics.unit;
            return false;
        }
        if (!parse_opt_double_strict(*mo, "median_value", r.metrics.median_value, error_out)) return false;
        if (!parse_opt_double_strict(*mo, "mean_value", r.metrics.mean_value, error_out)) return false;
        if (!parse_opt_double_strict(*mo, "stddev_value", r.metrics.stddev_value, error_out)) return false;
        if (!parse_opt_double_strict(*mo, "cv_percent", r.metrics.cv_percent, error_out)) return false;
        if (!parse_opt_double_strict(*mo, "min_value", r.metrics.min_value, error_out)) return false;
        if (!parse_opt_double_strict(*mo, "max_value", r.metrics.max_value, error_out)) return false;
        if (!parse_opt_u64_strict(*mo, "median_duration_ns", r.metrics.median_duration_ns, error_out)) return false;
        if (!parse_opt_u64_strict(*mo, "total_duration_ns", r.metrics.total_duration_ns, error_out)) return false;
        if (!parse_opt_u64_strict(*mo, "work_count", r.metrics.work_count, error_out)) return false;
        if (!require_str_field(*mo, "work_unit", r.metrics.work_unit, error_out)) return false;
        if (!require_u32_field(*mo, "warmup_count", r.metrics.warmup_count, error_out)) return false;
        if (!require_u32_field(*mo, "sample_count", r.metrics.sample_count, error_out)) return false;

        const JsonArray* rsa = nullptr;
        if (!require_arr_field(*ro, "raw_samples", rsa, error_out)) return false;
        for (const auto& se : *rsa) {
            const auto* so = se.as_obj();
            if (so == nullptr) {
                error_out = "raw_samples[] entries must be objects";
                return false;
            }
            SampleRecord sr{};
            if (!require_u64_field(*so, "duration_ns", sr.duration_ns, error_out)) return false;
            if (!parse_opt_double_strict(*so, "value", sr.value, error_out)) return false;
            if (!parse_opt_u32_strict(*so, "observed_core_before", sr.observed_core_before, error_out)) return false;
            if (!parse_opt_u32_strict(*so, "observed_core_after", sr.observed_core_after, error_out)) return false;
            if (!parse_opt_u64_strict(*so, "raw_duration_ns", sr.raw_duration_ns, error_out)) return false;
            if (!parse_opt_u64_strict(*so, "control_loop_ns", sr.control_loop_ns, error_out)) return false;
            if (!parse_opt_u64_strict(*so, "cpu_submit_ns", sr.cpu_submit_ns, error_out)) return false;
            if (!parse_opt_u64_strict(*so, "cpu_record_ns", sr.cpu_record_ns, error_out)) return false;
            if (!parse_opt_u64_strict(*so, "cpu_queue_submit_ns", sr.cpu_queue_submit_ns, error_out)) return false;
            if (!parse_worker_observations_strict(*so, "worker_observations", sr.worker_observations, error_out)) return false;
            const JsonArray* fda = nullptr;
            if (!require_arr_field(*so, "frame_durations_ns", fda, error_out)) return false;
            for (const auto& fe : *fda) {
                const auto fv = fe.as_u64();
                if (!fv.has_value()) {
                    error_out = "frame_durations_ns entries must be non-negative integers";
                    return false;
                }
                sr.frame_durations_ns.push_back(*fv);
            }
            r.raw_samples.push_back(std::move(sr));
        }

        const JsonObject* vo = nullptr;
        if (!require_obj_field(*ro, "validation", vo, error_out)) return false;
        if (!require_bool_field(*vo, "checked", r.validation.checked, error_out)) return false;
        if (!require_bool_field(*vo, "passed", r.validation.passed, error_out)) return false;
        if (!require_str_field(*vo, "expected_digest", r.validation.expected_digest, error_out)) return false;
        if (!require_str_field(*vo, "actual_digest", r.validation.actual_digest, error_out)) return false;
        if (!require_str_field(*vo, "detail", r.validation.detail, error_out)) return false;

        const JsonObject* ao = nullptr;
        if (!require_obj_field(*ro, "affinity", ao, error_out)) return false;
        if (!require_bool_field(*ao, "pin_requested", r.affinity.pin_requested, error_out)) return false;
        if (!parse_optional_bool_field_strict(*ao, "pin_supported", r.affinity.pin_supported, error_out)) return false;
        if (!require_bool_field(*ao, "pin_succeeded", r.affinity.pin_succeeded, error_out)) return false;
        if (!parse_optional_bool_field_strict(*ao, "verified", r.affinity.verified, error_out)) return false;
        if (!require_bool_field(*ao, "migrated", r.affinity.migrated, error_out)) return false;
        if (!parse_worker_observations_strict(*ao, "worker_observations", r.affinity.worker_observations, error_out)) return false;
        const JsonArray* tc = nullptr;
        if (!require_arr_field(*ao, "target_cores", tc, error_out)) return false;
        for (const auto& c : *tc) {
            const auto iv = c.as_i64();
            if (!iv.has_value() || *iv < 0) {
                error_out = "affinity.target_cores entries must be non-negative integers";
                return false;
            }
            r.affinity.target_cores.push_back(checked_integer<std::int32_t>(*iv, "target_cores"));
        }
        const JsonArray* oc = nullptr;
        if (!require_arr_field(*ao, "observed_cores", oc, error_out)) return false;
        for (const auto& c : *oc) {
            const auto uv = c.as_u64();
            if (!uv.has_value()) {
                error_out = "affinity.observed_cores entries must be non-negative integers";
                return false;
            }
            r.affinity.observed_cores.push_back(checked_integer<std::uint32_t>(*uv, "observed_cores"));
        }
        const auto* ae_v = find_key(*ao, "error");
        if (ae_v == nullptr) {
            error_out = "Missing affinity.error field";
            return false;
        }
        if (!ae_v->is_null()) {
            const auto* ae = ae_v->as_obj();
            if (ae == nullptr) {
                error_out = "affinity.error must be object or null";
                return false;
            }
            StructuredError se{};
            if (!parse_error_obj_strict(*ae, se, error_out)) return false;
            r.affinity.error = std::move(se);
        }

        const auto* ev = find_key(*ro, "error");
        if (ev == nullptr) {
            error_out = "Missing result.error field";
            return false;
        }
        if (!ev->is_null()) {
            const auto* eo = ev->as_obj();
            if (eo == nullptr) {
                error_out = "result.error must be object or null";
                return false;
            }
            StructuredError se{};
            if (!parse_error_obj_strict(*eo, se, error_out)) return false;
            r.error = std::move(se);
        }

        const auto* mmv = find_key(*ro, "memory_meta");
        if (mmv == nullptr) {
            error_out = "Missing result.memory_meta field";
            return false;
        }
        if (!mmv->is_null()) {
            const auto* mmo = mmv->as_obj();
            if (mmo == nullptr) {
                error_out = "result.memory_meta must be object or null";
                return false;
            }
            MemoryWorkloadMeta mm{};
            if (!require_u64_field(*mmo, "working_set_bytes", mm.working_set_bytes, error_out) ||
                mm.working_set_bytes == 0ULL) {
                error_out = "memory_meta.working_set_bytes must be >= 1";
                return false;
            }
            if (!require_u32_field(*mmo, "alignment_bytes", mm.alignment_bytes, error_out) ||
                mm.alignment_bytes == 0U) {
                error_out = "memory_meta.alignment_bytes must be >= 1";
                return false;
            }
            if (!require_nonempty_str_field(*mmo, "access_pattern", mm.access_pattern, error_out)) return false;
            if (!require_str_field(*mmo, "regime_hint", mm.regime_hint, error_out)) return false;
            if (!require_u64_field(*mmo, "payload_bytes_per_sample", mm.payload_bytes_per_sample, error_out)) return false;
            if (!require_u64_field(*mmo, "bus_traffic_bytes_per_sample", mm.bus_traffic_bytes_per_sample, error_out)) return false;
            if (!parse_opt_u64_strict(*mmo, "logical_rw_bytes_per_sample", mm.logical_rw_bytes_per_sample, error_out)) return false;
            if (!parse_optional_str_field_strict(*mmo, "traffic_accounting_model", mm.traffic_accounting_model, error_out)) return false;
            if (!require_u64_field(*mmo, "steps_per_sample", mm.steps_per_sample, error_out)) return false;
            if (!parse_opt_u64_strict(*mmo, "control_loop_ns", mm.control_loop_ns, error_out)) return false;
            if (!parse_opt_u64_strict(*mmo, "raw_median_batch_ns", mm.raw_median_batch_ns, error_out)) return false;
            if (!parse_opt_u64_strict(*mmo, "net_median_batch_ns", mm.net_median_batch_ns, error_out)) return false;
            if (!parse_opt_u64_strict(*mmo, "min_timer_resolution_ns", mm.min_timer_resolution_ns, error_out)) return false;
            r.memory_meta = std::move(mm);
        }

        const auto* gmv = find_key(*ro, "graphics_meta");
        if (gmv == nullptr) {
            error_out = "Missing result.graphics_meta field";
            return false;
        }
        if (!gmv->is_null()) {
            const auto* gmo = gmv->as_obj();
            if (gmo == nullptr) {
                error_out = "result.graphics_meta must be object or null";
                return false;
            }
            GraphicsWorkloadMeta gm{};
            if (!require_u32_field(*gmo, "width", gm.width, error_out) || gm.width == 0U) {
                error_out = "graphics_meta.width must be >= 1";
                return false;
            }
            if (!require_u32_field(*gmo, "height", gm.height, error_out) || gm.height == 0U) {
                error_out = "graphics_meta.height must be >= 1";
                return false;
            }
            if (!require_u32_field(*gmo, "sample_count_msaa", gm.sample_count_msaa, error_out) ||
                gm.sample_count_msaa == 0U) {
                error_out = "graphics_meta.sample_count_msaa must be >= 1";
                return false;
            }
            if (!require_nonempty_str_field(*gmo, "color_format", gm.color_format, error_out)) return false;
            if (!require_nonempty_str_field(*gmo, "depth_format", gm.depth_format, error_out)) return false;
            if (!require_u64_field(*gmo, "triangles_per_frame", gm.triangles_per_frame, error_out)) return false;
            if (!require_u64_field(*gmo, "draw_calls_per_frame", gm.draw_calls_per_frame, error_out)) return false;
            if (!require_u64_field(*gmo, "completed_frames", gm.completed_frames, error_out)) return false;
            if (!parse_opt_double_strict(*gmo, "mean_fps", gm.mean_fps, error_out)) return false;
            if (!parse_opt_double_strict(*gmo, "median_frame_ms", gm.median_frame_ms, error_out)) return false;
            if (!parse_opt_u64_strict(*gmo, "median_frame_ns", gm.median_frame_ns, error_out)) return false;
            if (!parse_opt_u64_strict(*gmo, "p95_frame_ns", gm.p95_frame_ns, error_out)) return false;
            if (!parse_opt_u64_strict(*gmo, "p99_frame_ns", gm.p99_frame_ns, error_out)) return false;
            if (!parse_opt_u64_strict(*gmo, "cpu_submit_median_ns", gm.cpu_submit_median_ns, error_out)) return false;
            if (!parse_opt_u64_strict(*gmo, "gpu_exec_median_ns", gm.gpu_exec_median_ns, error_out)) return false;
            if (!parse_optional_str_field_strict(*gmo, "fps_basis", gm.fps_basis, error_out)) return false;
            if (!parse_opt_double_strict(*gmo, "presented_fps", gm.presented_fps, error_out)) return false;
            if (!parse_opt_u64_strict(*gmo, "cpu_record_median_ns", gm.cpu_record_median_ns, error_out)) return false;
            if (!parse_opt_u64_strict(*gmo, "cpu_queue_submit_median_ns", gm.cpu_queue_submit_median_ns, error_out)) return false;
            if (!require_nonempty_str_field(*gmo, "presentation_mode", gm.presentation_mode, error_out)) return false;
            if (!require_str_field(*gmo, "vertex_shader_sha256", gm.vertex_shader_sha256, error_out)) return false;
            if (!require_str_field(*gmo, "fragment_shader_sha256", gm.fragment_shader_sha256, error_out)) return false;
            r.graphics_meta = std::move(gm);
        }

        const auto* smv = find_key(*ro, "storage_meta");
        if (smv != nullptr && !smv->is_null()) {
            const auto* smo = smv->as_obj();
            if (smo == nullptr) {
                error_out = "result.storage_meta must be object or null";
                return false;
            }
            StorageWorkloadMeta sm{};
            if (!require_str_field(*smo, "io_path", sm.io_path, error_out)) return false;
            if (!require_bool_field(*smo, "fsync", sm.fsync, error_out)) return false;
            if (!require_bool_field(*smo, "presized", sm.presized, error_out)) return false;
            if (!require_u64_field(*smo, "block_size_bytes", sm.block_size_bytes, error_out)) return false;
            if (!require_u64_field(*smo, "dataset_bytes", sm.dataset_bytes, error_out)) return false;
            if (!require_u64_field(*smo, "required_storage_bytes", sm.required_storage_bytes, error_out)) return false;
            if (!parse_opt_u64_strict(*smo, "available_storage_bytes", sm.available_storage_bytes, error_out)) return false;
            if (!parse_opt_double_strict(*smo, "throughput_mib_s", sm.throughput_mib_s, error_out)) return false;
            r.storage_meta = std::move(sm);
        }

        const auto* stmv = find_key(*ro, "stress_meta");
        if (stmv != nullptr && !stmv->is_null()) {
            const auto* stmo = stmv->as_obj();
            if (stmo == nullptr) {
                error_out = "result.stress_meta must be object or null";
                return false;
            }
            StressWorkloadMeta stm{};
            if (!require_u32_field(*stmo, "preset_seconds", stm.preset_seconds, error_out) ||
                stm.preset_seconds == 0U) {
                error_out = "stress_meta.preset_seconds must be >= 1";
                return false;
            }
            if (!require_u32_field(*stmo, "sample_interval_ms", stm.sample_interval_ms, error_out)) return false;
            if (!require_bool_field(*stmo, "thermal_sensor_monitored", stm.thermal_sensor_monitored, error_out)) return false;
            if (!parse_opt_double_strict(*stmo, "initial_throughput", stm.initial_throughput, error_out)) return false;
            if (!parse_opt_double_strict(*stmo, "final_throughput", stm.final_throughput, error_out)) return false;
            if (!parse_opt_double_strict(*stmo, "sustained_ratio", stm.sustained_ratio, error_out)) return false;
            if (!parse_opt_i32_strict(*stmo, "peak_soc_temp_mc", stm.peak_soc_temp_mc, error_out)) return false;
            if (!parse_opt_i32_strict(*stmo, "peak_pcb_temp_mc", stm.peak_pcb_temp_mc, error_out)) return false;
            if (!parse_opt_u32_strict(*stmo, "min_cpu_clock_hz", stm.min_cpu_clock_hz, error_out)) return false;
            if (!parse_opt_u32_strict(*stmo, "max_cpu_clock_hz", stm.max_cpu_clock_hz, error_out)) return false;
            if (!parse_opt_u32_strict(*stmo, "min_gpu_clock_hz", stm.min_gpu_clock_hz, error_out)) return false;
            if (!parse_opt_u32_strict(*stmo, "max_gpu_clock_hz", stm.max_gpu_clock_hz, error_out)) return false;
            const auto* tsv = find_key(*stmo, "time_series");
            if (tsv != nullptr && !tsv->is_null()) {
                const auto* tsa = tsv->as_arr();
                if (tsa == nullptr) {
                    error_out = "stress_meta.time_series must be an array";
                    return false;
                }
                for (const auto& te : *tsa) {
                    const auto* to = te.as_obj();
                    if (to == nullptr) {
                        error_out = "stress_meta.time_series entries must be objects";
                        return false;
                    }
                    StressTelemetryPoint pt{};
                    if (!require_u64_field(*to, "elapsed_ms", pt.elapsed_ms, error_out)) return false;
                    std::optional<double> throughput;
                    if (!parse_opt_double_strict(*to, "throughput_value", throughput, error_out)) return false;
                    pt.throughput_value = throughput.value_or(0.0);
                    if (!parse_opt_i32_strict(*to, "soc_temp_mc", pt.soc_temp_mc, error_out)) return false;
                    if (!parse_opt_i32_strict(*to, "pcb_temp_mc", pt.pcb_temp_mc, error_out)) return false;
                    if (!parse_opt_u32_strict(*to, "cpu_clock_hz", pt.cpu_clock_hz, error_out)) return false;
                    if (!parse_opt_u32_strict(*to, "gpu_clock_hz", pt.gpu_clock_hz, error_out)) return false;
                    if (!parse_opt_u32_strict(*to, "emc_clock_hz", pt.emc_clock_hz, error_out)) return false;
                    stm.time_series.push_back(pt);
                }
            }
            r.stress_meta = std::move(stm);
        }

        rep.results.push_back(std::move(r));
    }

    const JsonArray* inf_arr = nullptr;
    if (!require_arr_field(*obj, "inferences", inf_arr, error_out)) return false;
    for (const auto& elem : *inf_arr) {
        const auto* io = elem.as_obj();
        if (io == nullptr) {
            error_out = "inferences[] entries must be objects";
            return false;
        }
        CacheTransitionInference inf{};
        if (!require_nonempty_str_field(*io, "label", inf.label, error_out)) return false;
        if (!require_u64_field(*io, "from_working_set_bytes", inf.from_working_set_bytes, error_out) ||
            inf.from_working_set_bytes == 0ULL) {
            error_out = "inference from_working_set_bytes must be >= 1";
            return false;
        }
        if (!require_u64_field(*io, "to_working_set_bytes", inf.to_working_set_bytes, error_out) ||
            inf.to_working_set_bytes == 0ULL) {
            error_out = "inference to_working_set_bytes must be >= 1";
            return false;
        }
        std::optional<double> from, to, jump;
        if (!parse_opt_double_strict(*io, "from_latency_ns", from, error_out) || !from.has_value() || *from <= 0.0 ||
            !parse_opt_double_strict(*io, "to_latency_ns", to, error_out) || !to.has_value() || *to <= 0.0 ||
            !parse_opt_double_strict(*io, "jump_ratio", jump, error_out) || !jump.has_value() || *jump <= 0.0) {
            error_out = "inference latencies and jump_ratio must be finite positive numbers";
            return false;
        }
        inf.from_latency_ns = *from;
        inf.to_latency_ns = *to;
        inf.jump_ratio = *jump;
        if (!require_nonempty_str_field(*io, "summary", inf.summary, error_out)) return false;
        rep.inferences.push_back(std::move(inf));
    }

    const JsonArray* errs_arr = nullptr;
    if (!require_arr_field(*obj, "errors", errs_arr, error_out)) return false;
    for (const auto& e : *errs_arr) {
        const auto* eo = e.as_obj();
        if (eo == nullptr) {
            error_out = "errors[] entries must be objects";
            return false;
        }
        StructuredError se{};
        if (!parse_error_obj_strict(*eo, se, error_out)) return false;
        rep.errors.push_back(std::move(se));
    }

    if (const auto* host_profile = find_key(*obj, "host_profile")) {
        if (!host_profile->is_null()) {
            const auto* host_obj = host_profile->as_obj();
            if (host_obj == nullptr) {
                error_out = "host_profile must be an object or null";
                return false;
            }
            HostProfile profile{};
            if (!parse_host_profile_obj(*host_obj, profile, error_out)) {
                return false;
            }
            rep.host_profile = std::move(profile);
        }
    }

    out = std::move(rep);
    return true;
} catch (const IntegerOutOfRange& error) {
    error_out = std::string("Report integer out of range: ") + error.field;
    return false;
}

namespace {

bool known_host_capability_status(const std::string& status) noexcept {
    return status == "ok" || status == "not_tested" || status == "unsupported" ||
           status == "unavailable" || status == "failed" || status == "cancelled" ||
           status == "integrity_failed" || status == "unknown";
}

bool complete_host_region(const HostVirtualRegion& region, const char* name, std::string& error_out) {
    if (region.status != ProbeStatus::Ok) {
        return true;
    }
    if (!region.probe_complete || !region.base.has_value() || !region.size.has_value() ||
        !region.mapped_bytes.has_value() || !region.unmapped_bytes.has_value() ||
        !region.largest_contiguous_unmapped_bytes.has_value() ||
        !region.aligned_free_span_bytes.has_value() || !region.unmapped_span_count.has_value()) {
        error_out = std::string("Complete host region is missing measurements: ") + name;
        return false;
    }
    return true;
}

bool complete_host_space(const HostAddressSpace& space, const char* name, std::string& error_out) {
    if (space.status != ProbeStatus::Ok) {
        return true;
    }
    if (!space.probe_complete || !space.total_bytes.has_value() || !space.mapped_bytes.has_value() ||
        !space.unmapped_bytes.has_value() || !space.largest_contiguous_unmapped_bytes.has_value() ||
        !space.aligned_free_span_bytes.has_value() || !space.unmapped_span_count.has_value()) {
        error_out = std::string("Complete address space is missing measurements: ") + name;
        return false;
    }
    return true;
}

bool validate_host_snapshot_v2(const HostSnapshot& snap, const char* name, std::string& error_out) {
    return complete_host_region(snap.stack, (std::string(name) + ".stack").c_str(), error_out) &&
           complete_host_region(snap.alias, (std::string(name) + ".alias").c_str(), error_out) &&
           complete_host_region(snap.heap, (std::string(name) + ".heap").c_str(), error_out) &&
           complete_host_region(snap.aslr, (std::string(name) + ".aslr").c_str(), error_out) &&
           complete_host_space(snap.address_space, (std::string(name) + ".address_space").c_str(), error_out);
}

bool validate_host_profile_semantics(const HostProfile& profile, std::string& error_out) {
    if (profile.profile_version != "1" && profile.profile_version != "2") {
        error_out = "host_profile.profile_version must be \"1\" or \"2\"";
        return false;
    }
    if (profile.allocation_capability.has_value()) {
        const HostAllocationCapability& cap = *profile.allocation_capability;
        const bool not_tested = cap.status == AllocationCapabilityStatus::NotTested;
        if (cap.tested == not_tested) {
            error_out = "allocation_capability.tested is false only when status is not_tested";
            return false;
        }
        if (cap.status == AllocationCapabilityStatus::Ok && !cap.largest_verified_bytes.has_value() &&
            !cap.mapped_bytes.has_value()) {
            error_out = "allocation_capability status ok requires a verified size";
            return false;
        }
    }
    if (profile.profile_version != "2") {
        return true;
    }
    if (!validate_host_snapshot_v2(profile.startup, "startup", error_out) ||
        !validate_host_snapshot_v2(profile.post_init, "post_init", error_out)) {
        return false;
    }
    for (std::size_t i = 0U; i < profile.later_snapshots.size(); ++i) {
        if (!validate_host_snapshot_v2(profile.later_snapshots[i], "later_snapshot", error_out)) {
            return false;
        }
    }
    const HostGraphicsObservation& graphics = profile.graphics;
    if (!known_host_capability_status(graphics.vulkan_status) ||
        !known_host_capability_status(graphics.egl_gles_status) ||
        !known_host_capability_status(graphics.jit_status) ||
        !known_host_capability_status(graphics.video_decoder_status) ||
        !known_host_capability_status(graphics.memory_budget_status)) {
        error_out = "host_profile.graphics status is not a known capability state";
        return false;
    }
    return true;
}

}  // namespace

bool validate_report_semantics(const BenchmarkReport& report,
                               std::string& error_out,
                               const ReportValidationOptions& options) {
    if (report.schema_version != "1.0") {
        error_out = "Unsupported schema_version: " + report.schema_version;
        return false;
    }
    if (report.run_id.empty()) {
        error_out = "Report run_id cannot be empty";
        return false;
    }
    if (!is_valid_report_suite(report.suite)) {
        error_out = "Invalid report suite: " + report.suite;
        return false;
    }
    if (report.finished_at_ns < report.started_at_ns) {
        error_out = "finished_at_ns cannot precede started_at_ns";
        return false;
    }
    if (!is_valid_iso_utc(report.created_at_utc)) {
        error_out = "created_at_utc must be valid ISO-8601 UTC timestamp";
        return false;
    }

    const bool is_fixture_id = report.run_id.rfind("fixture-", 0) == 0;
    if (options.require_real_run_provenance) {
        if (is_fixture_id) {
            error_out = "Real report cannot use fixture-* run_id";
            return false;
        }
        if (report.run_id.rfind("kb-", 0) != 0) {
            error_out = "Real report run_id must start with 'kb-'";
            return false;
        }
        if (report.build_info.target.empty() || report.build_info.compiler.empty()) {
            error_out = "Real report must populate build_info.target and build_info.compiler";
            return false;
        }
        if (report.probes.loader_info == "synthetic_host_fixture") {
            error_out = "Real report cannot claim synthetic_host_fixture loader_info";
            return false;
        }
        for (const auto& ev : report.probes.launch_context.evidence) {
            if (ev.rfind("synthetic_fixture", 0) == 0) {
                error_out = "Real report cannot contain synthetic_fixture evidence";
                return false;
            }
        }
    }

    // Probe invariants
    const bool no_fixture_src = options.require_real_run_provenance;
    if (!validate_probe_value_invariant(report.probes.program_id, "program_id", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.is_application, "is_application", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.firmware_version, "firmware_version", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.total_memory_bytes, "total_memory_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.used_memory_bytes, "used_memory_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.remaining_memory_bytes, "remaining_memory_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.total_non_system_memory_bytes, "total_non_system_memory_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.used_non_system_memory_bytes, "used_non_system_memory_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.address_space_size_bytes, "address_space_size_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.heap_region_size_bytes, "heap_region_size_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.heap_override_size_bytes, "heap_override_size_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.allocator_total_bytes, "allocator_total_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.allocator_used_bytes, "allocator_used_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.allocator_free_bytes, "allocator_free_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.allocator_largest_free_block_bytes, "allocator_largest_free_block_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.resource_limit_memory_bytes, "resource_limit_memory_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.allowed_core_mask, "allowed_core_mask", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.observed_processor_id, "observed_processor_id", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.tick_freq_hz, "tick_freq_hz", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.cpu_clock_hz, "cpu_clock_hz", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.gpu_clock_hz, "gpu_clock_hz", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.emc_clock_hz, "emc_clock_hz", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.soc_temp_mc, "soc_temp_mc", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.pcb_temp_mc, "pcb_temp_mc", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.sd_total_bytes, "sd_total_bytes", no_fixture_src, error_out) ||
        !validate_probe_value_invariant(report.probes.sd_free_bytes, "sd_free_bytes", no_fixture_src, error_out)) {
        return false;
    }

    // Launch context unknown semantics
    const bool missing_required_lc_signals =
        !report.probes.program_id.ok() ||
        !report.probes.total_memory_bytes.ok() || *report.probes.total_memory_bytes.value == 0ULL ||
        !report.probes.allowed_core_mask.ok() || *report.probes.allowed_core_mask.value == 0ULL ||
        (report.probes.used_memory_bytes.ok() &&
         *report.probes.used_memory_bytes.value > *report.probes.total_memory_bytes.value);
    if (missing_required_lc_signals && report.probes.launch_context.kind != LaunchContextKind::Unknown) {
        error_out = "launch_context.kind must be 'unknown' when required identity/resource probes fail or conflict";
        return false;
    }
    if (report.probes.launch_context.kind != LaunchContextKind::Unknown &&
        report.probes.launch_context.evidence.empty()) {
        error_out = "Non-unknown launch_context must include supporting evidence";
        return false;
    }

    // Vulkan capability probe invariants
    if (report.probes.gpu_capabilities.has_value()) {
        const auto& vc = *report.probes.gpu_capabilities;
        if (!std::isfinite(vc.timestamp_period_ns) || vc.timestamp_period_ns < 0.0f) {
            error_out = "vulkan_capabilities.timestamp_period_ns must be finite and >= 0";
            return false;
        }
        if (vc.available && vc.device_count == 0U) {
            error_out = "Available Vulkan capability probe must report device_count >= 1";
            return false;
        }
        if (!vc.available && vc.init_result == 0 && !vc.fatal_error.has_value()) {
            error_out = "Unavailable Vulkan capability probe must retain init_result or fatal_error";
            return false;
        }
        if (vc.timestamps_supported) {
            if (vc.timestamp_valid_bits == 0U || vc.timestamp_period_ns <= 0.0f ||
                vc.recommended_timing_method != "vk_timestamp") {
                error_out = "Inconsistent compute Vulkan timestamp capability flags";
                return false;
            }
        } else if (vc.recommended_timing_method != "wall_clock_fence") {
            error_out = "Unsupported compute Vulkan timestamps must recommend wall_clock_fence";
            return false;
        }
        if (vc.graphics_timestamps_supported) {
            if (vc.graphics_timestamp_valid_bits == 0U || vc.timestamp_period_ns <= 0.0f ||
                vc.graphics_recommended_timing_method != "vk_timestamp") {
                error_out = "Inconsistent graphics Vulkan timestamp capability flags";
                return false;
            }
        } else if (vc.graphics_recommended_timing_method != "wall_clock_fence") {
            error_out = "Unsupported graphics Vulkan timestamps must recommend wall_clock_fence";
            return false;
        }
    }

    for (const auto& se : report.errors) {
        if (!validate_structured_error_value(se, "report.errors", error_out)) return false;
    }

    if (report.environment.environment_changed && report.environment.environment_change_notes.empty()) {
        error_out = "environment_changed=true requires non-empty environment_change_notes";
        return false;
    }

    const bool host_profile_scan =
        report.suite == "host_profile" && report.host_profile.has_value();
    if (options.require_nonempty_results && report.results.empty() && !host_profile_scan) {
        error_out = "Report results[] cannot be empty";
        return false;
    }

    std::set<std::string> seen_ids;
    std::size_t completed_count = 0U;
    std::size_t non_completed_count = 0U;
    bool has_cancelled_subtest = false;

    for (const auto& r : report.results) {
        if (r.test_id.empty() || !seen_ids.insert(r.test_id).second) {
            error_out = "Missing or duplicate test_id: " + r.test_id;
            return false;
        }
        if (!is_valid_subtest_suite(r.suite)) {
            error_out = "Invalid subtest suite: " + r.suite;
            return false;
        }
        if (!is_canonical_result_unit(r.metrics.unit)) {
            error_out = "Non-canonical metric unit: " + r.metrics.unit;
            return false;
        }
        if (r.thread_count == 0U) {
            error_out = "thread_count must be >= 1 for " + r.test_id;
            return false;
        }
        if (report.environment.environment_changed && r.comparable) {
            error_out = "Results must be marked comparable=false when environment_changed=true";
            return false;
        }

        const auto check_opt_finite = [&](const std::optional<double>& v, const char* fname) {
            if (v.has_value() && !std::isfinite(*v)) {
                error_out = std::string("Non-finite float in ") + r.test_id + "." + fname;
                return false;
            }
            return true;
        };
        if (!check_opt_finite(r.scaling_ratio, "scaling_ratio") ||
            !check_opt_finite(r.metrics.median_value, "median_value") ||
            !check_opt_finite(r.metrics.mean_value, "mean_value") ||
            !check_opt_finite(r.metrics.stddev_value, "stddev_value") ||
            !check_opt_finite(r.metrics.cv_percent, "cv_percent") ||
            !check_opt_finite(r.metrics.min_value, "min_value") ||
            !check_opt_finite(r.metrics.max_value, "max_value")) {
            return false;
        }
        if (r.error.has_value() && !validate_structured_error_value(*r.error, r.test_id.c_str(), error_out)) {
            return false;
        }
        if (r.affinity.error.has_value() &&
            !validate_structured_error_value(*r.affinity.error, r.test_id.c_str(), error_out)) {
            return false;
        }

        if (r.status == SubtestStatus::Completed) {
            ++completed_count;
            if (!r.metrics.median_value.has_value()) {
                error_out = "COMPLETED subtest missing median_value: " + r.test_id;
                return false;
            }
            if (!r.validation.checked || !r.validation.passed) {
                error_out = "COMPLETED subtest must pass validation: " + r.test_id;
                return false;
            }
            if (r.error.has_value()) {
                error_out = "COMPLETED subtest must have null error: " + r.test_id;
                return false;
            }
            if (r.metrics.sample_count == 0U) {
                error_out = "COMPLETED subtest must have sample_count >= 1: " + r.test_id;
                return false;
            }
            if (!options.allow_abbreviated_fixture_samples &&
                r.raw_samples.size() != r.metrics.sample_count) {
                error_out = "raw_samples.size() must equal metrics.sample_count for " + r.test_id;
                return false;
            }
            if (options.require_profile_sample_floors) {
                const std::uint32_t min_warmups = (r.profile == RunProfile::Quick) ? 1U : 2U;
                const std::uint32_t min_samples = (r.profile == RunProfile::Quick) ? 3U : 5U;
                if (r.metrics.warmup_count < min_warmups || r.metrics.sample_count < min_samples) {
                    error_out = "COMPLETED subtest violates profile warmup/sample floor: " + r.test_id;
                    return false;
                }
            }
            if (r.scaling_ratio.has_value() && (*r.scaling_ratio <= 0.0 || *r.metrics.median_value <= 0.0)) {
                error_out = "Invalid scaling_ratio or denominator on " + r.test_id;
                return false;
            }
            for (const auto& sr : r.raw_samples) {
                if (!sr.value.has_value() || !std::isfinite(*sr.value) ||
                    (sr.duration_ns == 0ULL && sr.raw_duration_ns.value_or(0ULL) == 0ULL)) {
                    error_out = "Invalid raw_sample in COMPLETED subtest: " + r.test_id;
                    return false;
                }
            }
        } else {
            ++non_completed_count;
            if (r.status == SubtestStatus::Cancelled) {
                has_cancelled_subtest = true;
            }
            if (r.comparable) {
                error_out = "Non-COMPLETED subtest cannot be marked comparable: " + r.test_id;
                return false;
            }
            if (!r.error.has_value()) {
                error_out = "Non-COMPLETED subtest must record structured error: " + r.test_id;
                return false;
            }
            if (r.status == SubtestStatus::SkippedInsufficientMemory ||
                r.status == SubtestStatus::SkippedInsufficientStorage ||
                r.status == SubtestStatus::SkippedThermalSensorUnavailable ||
                r.status == SubtestStatus::Unsupported ||
                r.status == SubtestStatus::Failed ||
                r.status == SubtestStatus::DisabledPendingLiveDisplayLifecycle) {
                if (r.metrics.median_value.has_value()) {
                    error_out = "Skipped/unsupported/failed subtest must have null median_value: " + r.test_id;
                    return false;
                }
            }
            if (r.status == SubtestStatus::SkippedInsufficientMemory ||
                r.status == SubtestStatus::SkippedInsufficientStorage ||
                r.status == SubtestStatus::SkippedThermalSensorUnavailable ||
                r.status == SubtestStatus::Unsupported ||
                r.status == SubtestStatus::DisabledPendingLiveDisplayLifecycle) {
                if (!r.raw_samples.empty() || r.metrics.sample_count != 0U) {
                    error_out = "Skipped/unsupported subtest must have 0 samples: " + r.test_id;
                    return false;
                }
            }
            if (r.status == SubtestStatus::SkippedInsufficientMemory && r.required_bytes == 0ULL) {
                error_out = "SKIPPED_INSUFFICIENT_MEMORY must record required_bytes > 0: " + r.test_id;
                return false;
            }
            if (r.status == SubtestStatus::SkippedInsufficientStorage &&
                r.required_bytes == 0ULL &&
                (!r.storage_meta.has_value() || r.storage_meta->required_storage_bytes == 0ULL)) {
                error_out = "SKIPPED_INSUFFICIENT_STORAGE must record required storage bytes: " + r.test_id;
                return false;
            }
            if (r.status == SubtestStatus::Cancelled && !options.allow_abbreviated_fixture_samples &&
                r.raw_samples.size() != r.metrics.sample_count) {
                error_out = "CANCELLED subtest raw_samples.size() must equal sample_count: " + r.test_id;
                return false;
            }
        }

        if (r.suite == "gpu") {
            if (r.backend != "vulkan_ouncevk") {
                error_out = "GPU subtest must use vulkan_ouncevk backend (no CPU fallback): " + r.test_id;
                return false;
            }
            if (r.status == SubtestStatus::Completed) {
                if (r.workload_mode == "offscreen_draw_submission") {
                    if (r.timing_method != "cpu_submission") {
                        error_out = "Draw submission workload must use timing_method cpu_submission";
                        return false;
                    }
                } else if (!is_valid_timing_method_vk(r.timing_method)) {
                    error_out = "GPU workload timing_method must be vk_timestamp or wall_clock_fence: " + r.test_id;
                    return false;
                }
                if (r.timing_method == "vk_timestamp") {
                    if (!report.probes.gpu_capabilities.has_value()) {
                        error_out = "vk_timestamp result requires probes.vulkan_capabilities";
                        return false;
                    }
                    const auto& vc = *report.probes.gpu_capabilities;
                    const bool ts_ok = (r.workload_mode == "offscreen_graphics")
                                           ? vc.graphics_timestamps_supported
                                           : vc.timestamps_supported;
                    if (!ts_ok) {
                        error_out = "vk_timestamp result conflicts with unsupported Vulkan timestamps: " + r.test_id;
                        return false;
                    }
                }
                if (r.workload_mode == "offscreen_graphics") {
                    if (!r.graphics_meta.has_value() || !r.resolution.has_value() ||
                        r.graphics_meta->width == 0U || r.graphics_meta->height == 0U ||
                        r.graphics_meta->completed_frames == 0ULL ||
                        r.graphics_meta->vertex_shader_sha256.empty() ||
                        r.graphics_meta->fragment_shader_sha256.empty()) {
                        error_out = "COMPLETED offscreen_graphics subtest missing graphics_meta/shaders: " + r.test_id;
                        return false;
                    }
                    if (!options.allow_abbreviated_fixture_samples) {
                        std::size_t total_frame_durs = 0U;
                        for (const auto& sr : r.raw_samples) {
                            total_frame_durs += sr.frame_durations_ns.size();
                        }
                        if (total_frame_durs != r.graphics_meta->completed_frames) {
                            error_out = "graphics_meta.completed_frames does not match frame_durations_ns count";
                            return false;
                        }
                    }
                }
            }
        } else if (r.suite == "memory") {
            if (!r.memory_meta.has_value() || r.memory_meta->working_set_bytes == 0ULL ||
                r.memory_meta->alignment_bytes == 0U || r.memory_meta->access_pattern.empty()) {
                error_out = "Memory subtest missing required memory_meta fields: " + r.test_id;
                return false;
            }
            if (r.status == SubtestStatus::Completed &&
                r.memory_meta->access_pattern == "dependent_random_chase") {
                if (r.metrics.unit != "ns" || r.memory_meta->steps_per_sample == 0ULL ||
                    !r.memory_meta->control_loop_ns.has_value()) {
                    error_out = "Pointer-chase subtest missing latency/control calibration metadata: " + r.test_id;
                    return false;
                }
            }
        } else if (r.suite == "cpu") {
            if (r.timing_method == "vk_timestamp" || r.timing_method == "wall_clock_fence") {
                error_out = "CPU subtest cannot claim GPU timing_method: " + r.test_id;
                return false;
            }
        } else if (r.suite == "storage") {
            if (!r.storage_meta.has_value() || r.storage_meta->io_path.empty()) {
                error_out = "Storage subtest missing storage_meta.io_path: " + r.test_id;
                return false;
            }
            if (r.status == SubtestStatus::Completed &&
                (r.storage_meta->block_size_bytes == 0ULL || r.storage_meta->dataset_bytes == 0ULL)) {
                error_out = "COMPLETED storage subtest missing block_size_bytes or dataset_bytes: " + r.test_id;
                return false;
            }
        } else if (r.suite == "stress") {
            if (!r.stress_meta.has_value() || r.stress_meta->preset_seconds == 0U) {
                error_out = "Stress subtest missing stress_meta.preset_seconds: " + r.test_id;
                return false;
            }
        }
    }

    const bool host_profile_only =
        report.suite == "host_profile" && report.host_profile.has_value() &&
        report.results.empty() && report.errors.empty();
    switch (report.status) {
        case RunStatus::Completed:
            if (host_profile_only) {
                break;
            }
            if (completed_count == 0U || non_completed_count > 0U) {
                error_out = "Completed run status requires >= 1 COMPLETED subtest and zero non-completed subtests";
                return false;
            }
            break;
        case RunStatus::Partial:
            if (completed_count == 0U || (non_completed_count == 0U && report.errors.empty())) {
                error_out = "Partial run status requires >= 1 COMPLETED subtest and a skipped/failed subtest or error";
                return false;
            }
            break;
        case RunStatus::Failed:
            if (completed_count > 0U) {
                error_out = "Failed run status cannot contain COMPLETED subtests";
                return false;
            }
            break;
        case RunStatus::Cancelled:
            if (!has_cancelled_subtest &&
                std::none_of(report.errors.begin(), report.errors.end(), [](const StructuredError& e) {
                    return e.code == "CANCELLED";
                })) {
                error_out = "Cancelled run status requires a CANCELLED subtest or error";
                return false;
            }
            break;
    }

    if (report.host_profile.has_value() &&
        !validate_host_profile_semantics(*report.host_profile, error_out)) {
        return false;
    }

    for (const auto& inf : report.inferences) {
        if (inf.label.empty() || inf.summary.empty() ||
            inf.from_working_set_bytes == 0ULL ||
            inf.from_working_set_bytes >= inf.to_working_set_bytes ||
            !std::isfinite(inf.from_latency_ns) || inf.from_latency_ns <= 0.0 ||
            !std::isfinite(inf.to_latency_ns) || inf.to_latency_ns <= 0.0 ||
            !std::isfinite(inf.jump_ratio) || inf.jump_ratio <= 0.0) {
            error_out = "Invalid CacheTransitionInference invariant";
            return false;
        }
    }

    return true;
}

}  // namespace kaibench::report
