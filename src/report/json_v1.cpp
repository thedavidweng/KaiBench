#include "report/json_v1.hpp"

#include <cerrno>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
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

ProbeStatus parse_probe_status(const std::string& s) noexcept {
    if (s == "OK") return ProbeStatus::Ok;
    if (s == "UNSUPPORTED") return ProbeStatus::Unsupported;
    if (s == "FAILED") return ProbeStatus::Failed;
    return ProbeStatus::Unavailable;
}

RunProfile parse_profile(const std::string& s) noexcept {
    if (s == "standard") return RunProfile::Standard;
    return RunProfile::Quick;
}

RunStatus parse_run_status(const std::string& s) noexcept {
    if (s == "completed") return RunStatus::Completed;
    if (s == "partial") return RunStatus::Partial;
    if (s == "cancelled") return RunStatus::Cancelled;
    return RunStatus::Failed;
}

SubtestStatus parse_subtest_status(const std::string& s) noexcept {
    if (s == "COMPLETED") return SubtestStatus::Completed;
    if (s == "SKIPPED_INSUFFICIENT_MEMORY") return SubtestStatus::SkippedInsufficientMemory;
    if (s == "SKIPPED_INSUFFICIENT_STORAGE") return SubtestStatus::SkippedInsufficientStorage;
    if (s == "SKIPPED_THERMAL_SENSOR_UNAVAILABLE") return SubtestStatus::SkippedThermalSensorUnavailable;
    if (s == "UNSUPPORTED") return SubtestStatus::Unsupported;
    if (s == "CANCELLED") return SubtestStatus::Cancelled;
    return SubtestStatus::Failed;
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

OperationMode parse_op_mode(const std::string& s) noexcept {
    if (s == "handheld") return OperationMode::Handheld;
    if (s == "docked") return OperationMode::Docked;
    return OperationMode::Unknown;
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

PerformanceMode parse_perf_mode(const std::string& s) noexcept {
    if (s == "normal") return PerformanceMode::Normal;
    if (s == "boost") return PerformanceMode::Boost;
    return PerformanceMode::Unknown;
}

LaunchContextKind parse_launch_context_kind(const std::string& s) noexcept {
    if (s == "ns2_native") return LaunchContextKind::Ns2Native;
    if (s == "ns1_compat") return LaunchContextKind::Ns1Compat;
    return LaunchContextKind::Unknown;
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

template <typename T>
void append_probe_field(std::string& out,
                        const char* key,
                        const ProbeValue<T>& probe,
                        const char* unit,
                        bool as_signed = false,
                        const char* err_domain = "horizon_svc") {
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
            err_domain,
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

gpu::VulkanDeviceType parse_vk_device_type(const std::string& s) noexcept {
    if (s == "other") return gpu::VulkanDeviceType::Other;
    if (s == "integrated_gpu") return gpu::VulkanDeviceType::IntegratedGpu;
    if (s == "discrete_gpu") return gpu::VulkanDeviceType::DiscreteGpu;
    if (s == "virtual_gpu") return gpu::VulkanDeviceType::VirtualGpu;
    if (s == "cpu") return gpu::VulkanDeviceType::Cpu;
    return gpu::VulkanDeviceType::Unknown;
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
            obj.insert_or_assign(std::move(key), std::move(val));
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

std::string get_str(const JsonObject& obj, const char* key, const std::string& def = {}) {
    if (const auto* v = find_key(obj, key)) {
        if (const auto* s = v->as_str()) return *s;
    }
    return def;
}

std::optional<std::string> get_opt_str(const JsonObject& obj, const char* key) {
    if (const auto* v = find_key(obj, key)) {
        if (const auto* s = v->as_str()) return *s;
    }
    return std::nullopt;
}

bool get_bool(const JsonObject& obj, const char* key, bool def = false) {
    if (const auto* v = find_key(obj, key)) {
        if (const auto b = v->as_bool()) return *b;
    }
    return def;
}

std::uint64_t get_u64(const JsonObject& obj, const char* key, std::uint64_t def = 0ULL) {
    if (const auto* v = find_key(obj, key)) {
        if (const auto u = v->as_u64()) return *u;
    }
    return def;
}

std::optional<std::uint64_t> get_opt_u64(const JsonObject& obj, const char* key) {
    if (const auto* v = find_key(obj, key)) {
        return v->as_u64();
    }
    return std::nullopt;
}

std::optional<double> get_opt_double(const JsonObject& obj, const char* key) {
    if (const auto* v = find_key(obj, key)) {
        return v->as_double();
    }
    return std::nullopt;
}

struct IntegerOutOfRange {
    const char* field;
};

template <class Target, class Source>
Target checked_integer(Source value, const char* field) {
    if (!std::in_range<Target>(value)) throw IntegerOutOfRange{field};
    return static_cast<Target>(value);
}

std::optional<std::int32_t> get_opt_i32(const JsonObject& obj, const char* key) {
    if (const auto* v = find_key(obj, key)) {
        if (const auto i = v->as_i64()) return checked_integer<std::int32_t>(*i, key);
    }
    return std::nullopt;
}

std::optional<std::uint32_t> get_opt_u32(const JsonObject& obj, const char* key) {
    if (const auto* v = find_key(obj, key)) {
        if (const auto u = v->as_u64()) return checked_integer<std::uint32_t>(*u, key);
    }
    return std::nullopt;
}

StructuredError parse_error_obj(const JsonObject& obj) {
    StructuredError e;
    e.domain = get_str(obj, "domain");
    e.code = get_str(obj, "code");
    e.reason = get_str(obj, "reason");
    e.context = get_str(obj, "context");
    return e;
}

template <typename T>
void parse_probe_field(const JsonObject& probes_obj, const char* key, ProbeValue<T>& out) {
    const auto* pv = find_key(probes_obj, key);
    if (pv == nullptr) return;
    const auto* po = pv->as_obj();
    if (po == nullptr) return;

    out.status = parse_probe_status(get_str(*po, "status", "UNAVAILABLE"));
    out.source = get_str(*po, "source");
    out.raw_result = get_opt_u32(*po, "raw_result").value_or(0U);
    if (const auto* err_v = find_key(*po, "error")) {
        if (const auto* err_o = err_v->as_obj()) {
            out.error_reason = get_str(*err_o, "reason");
        }
    }
    if (const auto* val_v = find_key(*po, "value")) {
        if (!val_v->is_null() && out.status == ProbeStatus::Ok) {
            if constexpr (std::is_same_v<T, std::string>) {
                if (const auto* s = val_v->as_str()) out.value = *s;
            } else if constexpr (std::is_same_v<T, bool>) {
                if (const auto b = val_v->as_bool()) out.value = *b;
            } else if constexpr (std::is_signed_v<T>) {
                if (const auto i = val_v->as_i64()) out.value = checked_integer<T>(*i, key);
            } else {
                if (const auto u = val_v->as_u64()) out.value = checked_integer<T>(*u, key);
            }
        }
    }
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
    out += "],\"environment_changed\":";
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
    append_probe_field(out, "allocator_free_bytes", report.probes.allocator_free_bytes, "bytes");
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
    append_probe_field(out, "sd_total_bytes", report.probes.sd_total_bytes, "bytes", false, "filesystem");
    out += ",\n    ";
    append_probe_field(out, "sd_free_bytes", report.probes.sd_free_bytes, "bytes", false, "filesystem");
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
            out += ",\"frame_durations_ns\":[";
            for (std::size_t f = 0; f < r.raw_samples[s].frame_durations_ns.size(); ++f) {
                if (f > 0) out.push_back(',');
                out += std::to_string(r.raw_samples[s].frame_durations_ns[f]);
            }
            out += "]}";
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
        out += ",\"pin_succeeded\":";
        out += (r.affinity.pin_succeeded ? "true" : "false");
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

        // storage_meta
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

        // stress_meta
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
                append_opt_double(out, pt.throughput_value);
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
    out += "\n  ]\n}\n";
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

    const std::string ver = get_str(*obj, "schema_version");
    if (ver != "1.0") {
        error_out = "Unsupported or missing schema_version: " + ver;
        return false;
    }

    const auto required = [&](const char* key, auto accessor) {
        const auto* value = find_key(*obj, key);
        if (value && (value->*accessor)()) return true;
        error_out = std::string("Missing or invalid report field: ") + key;
        return false;
    };
    for (const char* key : {"run_id", "suite", "profile", "status", "created_at_utc"}) {
        if (!required(key, &JsonValue::as_str)) return false;
    }
    for (const char* key : {"created_at_epoch_s", "started_at_ns", "finished_at_ns"}) {
        if (!required(key, &JsonValue::as_u64)) return false;
    }
    for (const char* key : {"build_info", "environment", "launch_context", "probes"}) {
        if (!required(key, &JsonValue::as_obj)) return false;
    }
    for (const char* key : {"results", "inferences", "errors"}) {
        if (!required(key, &JsonValue::as_arr)) return false;
    }
    if (get_str(*obj, "run_id").empty()) {
        error_out = "Report run_id cannot be empty";
        return false;
    }
    BenchmarkReport rep{};
    rep.schema_version = ver;
    rep.run_id = get_str(*obj, "run_id");
    rep.suite = get_str(*obj, "suite", "cpu");
    rep.profile = parse_profile(get_str(*obj, "profile", "quick"));
    rep.status = parse_run_status(get_str(*obj, "status", "failed"));
    rep.created_at_utc = get_str(*obj, "created_at_utc");
    rep.created_at_epoch_s = get_u64(*obj, "created_at_epoch_s", 0ULL);
    rep.started_at_ns = get_u64(*obj, "started_at_ns", 0ULL);
    rep.finished_at_ns = get_u64(*obj, "finished_at_ns", 0ULL);

    if (const auto* bi_v = find_key(*obj, "build_info")) {
        if (const auto* bi = bi_v->as_obj()) {
            rep.build_info.app_name = get_str(*bi, "app_name", "KaiBench");
            rep.build_info.app_version = get_str(*bi, "app_version", "0.1.0");
            rep.build_info.target = get_str(*bi, "target");
            rep.build_info.compiler = get_str(*bi, "compiler");
            rep.build_info.cxx_standard = get_str(*bi, "cxx_standard", "C++20");
            rep.build_info.isa_flags = get_str(*bi, "isa_flags");
            rep.build_info.optimization_flags = get_str(*bi, "optimization_flags");
            rep.build_info.workload_catalog_version = get_str(*bi, "workload_catalog_version");
            rep.build_info.zstd_version = get_str(*bi, "zstd_version");
            rep.build_info.shader_compiler = get_str(*bi, "shader_compiler");
            rep.build_info.shader_flags = get_str(*bi, "shader_flags");
            rep.build_info.shader_catalog_digest = get_str(*bi, "shader_catalog_digest");
        }
    }

    if (const auto* env_v = find_key(*obj, "environment")) {
        if (const auto* env = env_v->as_obj()) {
            rep.environment.operation_mode = parse_op_mode(get_str(*env, "operation_mode"));
            rep.environment.performance_mode = parse_perf_mode(get_str(*env, "performance_mode"));
            rep.environment.hos_version = get_opt_str(*env, "hos_version");
            rep.environment.firmware_version = get_opt_str(*env, "firmware_version");
            rep.environment.allowed_core_mask = get_opt_str(*env, "allowed_core_mask");
            rep.environment.environment_changed = get_bool(*env, "environment_changed", false);
            if (const auto* pc_v = find_key(*env, "permitted_cores")) {
                if (const auto* pc = pc_v->as_arr()) {
                    for (const auto& elem : *pc) {
                        if (const auto iv = elem.as_i64()) {
                            rep.environment.permitted_cores.push_back(checked_integer<std::int32_t>(*iv, "permitted_cores"));
                        }
                    }
                }
            }
            if (const auto* notes_v = find_key(*env, "environment_change_notes")) {
                if (const auto* notes = notes_v->as_arr()) {
                    for (const auto& elem : *notes) {
                        if (const auto* s = elem.as_str()) {
                            rep.environment.environment_change_notes.push_back(*s);
                        }
                    }
                }
            }
        }
    }

    if (const auto* probes_v = find_key(*obj, "probes")) {
        if (const auto* probes = probes_v->as_obj()) {
            parse_probe_field(*probes, "program_id", rep.probes.program_id);
            parse_probe_field(*probes, "is_application", rep.probes.is_application);
            parse_probe_field(*probes, "firmware_version", rep.probes.firmware_version);
            parse_probe_field(*probes, "total_memory_bytes", rep.probes.total_memory_bytes);
            parse_probe_field(*probes, "used_memory_bytes", rep.probes.used_memory_bytes);
            parse_probe_field(*probes, "total_non_system_memory_bytes", rep.probes.total_non_system_memory_bytes);
            parse_probe_field(*probes, "used_non_system_memory_bytes", rep.probes.used_non_system_memory_bytes);
            parse_probe_field(*probes, "address_space_size_bytes", rep.probes.address_space_size_bytes);
            parse_probe_field(*probes, "heap_region_size_bytes", rep.probes.heap_region_size_bytes);
            parse_probe_field(*probes, "heap_override_size_bytes", rep.probes.heap_override_size_bytes);
            parse_probe_field(*probes, "allocator_total_bytes", rep.probes.allocator_total_bytes);
            parse_probe_field(*probes, "allocator_free_bytes", rep.probes.allocator_free_bytes);
            parse_probe_field(*probes, "resource_limit_memory_bytes", rep.probes.resource_limit_memory_bytes);
            parse_probe_field(*probes, "allowed_core_mask", rep.probes.allowed_core_mask);
            parse_probe_field(*probes, "observed_processor_id", rep.probes.observed_processor_id);
            parse_probe_field(*probes, "tick_freq_hz", rep.probes.tick_freq_hz);
            parse_probe_field(*probes, "cpu_clock_hz", rep.probes.cpu_clock_hz);
            parse_probe_field(*probes, "gpu_clock_hz", rep.probes.gpu_clock_hz);
            parse_probe_field(*probes, "emc_clock_hz", rep.probes.emc_clock_hz);
            parse_probe_field(*probes, "soc_temp_mc", rep.probes.soc_temp_mc);
            parse_probe_field(*probes, "pcb_temp_mc", rep.probes.pcb_temp_mc);
            parse_probe_field(*probes, "sd_total_bytes", rep.probes.sd_total_bytes);
            parse_probe_field(*probes, "sd_free_bytes", rep.probes.sd_free_bytes);
            rep.probes.hos_version_raw = get_opt_u32(*probes, "hos_version_raw").value_or(0U);
            rep.probes.vulkan_available = get_bool(*probes, "vulkan_available", false);
            if (const auto* vkr = find_key(*probes, "vk_init_result")) {
                if (const auto iv = vkr->as_i64()) {
                    rep.probes.vk_init_result = checked_integer<std::int32_t>(*iv, "vk_init_result");
                }
            }
            rep.probes.vk_device_count = get_opt_u32(*probes, "vk_device_count").value_or(0U);
            rep.probes.vk_device_name = get_str(*probes, "vk_device_name");
            if (const auto* vc_v = find_key(*probes, "vulkan_capabilities")) {
                if (const auto* vc = vc_v->as_obj()) {
                    auto parse_vk_err = [](const JsonObject& eo) {
                        gpu::VulkanErrorRecord r;
                        r.domain = get_str(eo, "domain", "vulkan");
                        r.vk_result = get_opt_i32(eo, "vk_result").value_or(0);
                        r.code = get_str(eo, "code");
                        r.reason = get_str(eo, "reason");
                        r.context = get_str(eo, "context");
                        return r;
                    };
                    gpu::VulkanCapabilityReport caps{};
                    caps.available = get_bool(*vc, "available", false);
                    caps.recorded_extension_count = get_u64(*vc, "extensions_count");
                    caps.init_result = get_opt_i32(*vc, "init_result").value_or(0);
                    if (const auto* fe_v = find_key(*vc, "fatal_error")) {
                        if (const auto* fe = fe_v->as_obj()) {
                            caps.fatal_error = parse_vk_err(*fe);
                        }
                    }
                    caps.instance_api_version = get_opt_u32(*vc, "instance_api_version").value_or(0U);
                    caps.device_count = get_opt_u32(*vc, "device_count").value_or(0U);
                    caps.device_api_version = get_opt_u32(*vc, "device_api_version").value_or(0U);
                    caps.driver_version = get_opt_u32(*vc, "driver_version").value_or(0U);
                    caps.vendor_id = get_opt_u32(*vc, "vendor_id").value_or(0U);
                    caps.device_id = get_opt_u32(*vc, "device_id").value_or(0U);
                    caps.device_type = parse_vk_device_type(get_str(*vc, "device_type"));
                    caps.device_name = get_str(*vc, "device_name");
                    caps.driver_id = get_opt_u32(*vc, "driver_id").value_or(0U);
                    caps.driver_name = get_str(*vc, "driver_name");
                    caps.driver_info = get_str(*vc, "driver_info");
                    caps.conformance_version = get_str(*vc, "conformance_version");
                    caps.is_unified_memory = get_bool(*vc, "is_unified_memory", false);
                    caps.memory_budget_ext_supported = get_bool(*vc, "memory_budget_ext_supported", false);
                    caps.selected_compute_queue_family = get_opt_u32(*vc, "selected_compute_queue_family");
                    caps.timestamp_valid_bits = get_opt_u32(*vc, "timestamp_valid_bits").value_or(0U);
                    if (const auto tp = get_opt_double(*vc, "timestamp_period_ns")) {
                        caps.timestamp_period_ns = static_cast<float>(*tp);
                    }
                    caps.timestamps_supported = get_bool(*vc, "timestamps_supported", false);
                    caps.recommended_timing_method = get_str(*vc, "recommended_timing_method", "wall_clock_fence");
                    caps.selected_graphics_queue_family = get_opt_u32(*vc, "selected_graphics_queue_family");
                    caps.graphics_timestamp_valid_bits =
                        get_opt_u32(*vc, "graphics_timestamp_valid_bits").value_or(0U);
                    caps.graphics_timestamps_supported =
                        get_bool(*vc, "graphics_timestamps_supported", false);
                    caps.graphics_recommended_timing_method =
                        get_str(*vc, "graphics_recommended_timing_method", "wall_clock_fence");
                    if (const auto* fv = find_key(*vc, "features")) {
                        if (const auto* fo = fv->as_obj()) {
                            caps.features.shader_float64 = get_bool(*fo, "shader_float64", false);
                            caps.features.shader_int64 = get_bool(*fo, "shader_int64", false);
                            caps.features.shader_int16 = get_bool(*fo, "shader_int16", false);
                            caps.features.shader_float16 = get_bool(*fo, "shader_float16", false);
                            caps.features.storage_buffer_16bit_access = get_bool(*fo, "storage_buffer_16bit_access", false);
                            caps.features.uniform_and_storage_buffer_16bit_access =
                                get_bool(*fo, "uniform_and_storage_buffer_16bit_access", false);
                            caps.features.subgroup_size_control = get_bool(*fo, "subgroup_size_control", false);
                        }
                    }
                    if (const auto* rtv = find_key(*vc, "ray_tracing")) {
                        if (const auto* rto = rtv->as_obj()) {
                            caps.ray_tracing.acceleration_structure_ext = get_bool(*rto, "acceleration_structure_ext", false);
                            caps.ray_tracing.ray_tracing_pipeline_ext = get_bool(*rto, "ray_tracing_pipeline_ext", false);
                            caps.ray_tracing.ray_query_ext = get_bool(*rto, "ray_query_ext", false);
                            caps.ray_tracing.acceleration_structure_supported =
                                get_bool(*rto, "acceleration_structure_supported", false);
                            caps.ray_tracing.ray_tracing_pipeline_supported =
                                get_bool(*rto, "ray_tracing_pipeline_supported", false);
                            caps.ray_tracing.ray_query_supported = get_bool(*rto, "ray_query_supported", false);
                        }
                    }
                    if (const auto* hv = find_key(*vc, "memory_heaps")) {
                        if (const auto* ha = hv->as_arr()) {
                            for (const auto& elem : *ha) {
                                if (const auto* ho = elem.as_obj()) {
                                    gpu::VulkanMemoryHeapInfo hi{};
                                    hi.heap_index = get_opt_u32(*ho, "heap_index").value_or(0U);
                                    hi.flags = get_opt_u32(*ho, "flags").value_or(0U);
                                    hi.is_device_local = get_bool(*ho, "is_device_local", false);
                                    hi.capacity_bytes = get_u64(*ho, "capacity_bytes", 0ULL);
                                    hi.budget_bytes = get_opt_u64(*ho, "budget_bytes");
                                    hi.usage_bytes = get_opt_u64(*ho, "usage_bytes");
                                    caps.memory_heaps.push_back(hi);
                                }
                            }
                        }
                    }
                    if (const auto* qv = find_key(*vc, "queue_families")) {
                        if (const auto* qa = qv->as_arr()) {
                            for (const auto& elem : *qa) {
                                if (const auto* qo = elem.as_obj()) {
                                    gpu::VulkanQueueFamilyInfo qi{};
                                    qi.family_index = get_opt_u32(*qo, "family_index").value_or(0U);
                                    qi.queue_flags = get_opt_u32(*qo, "queue_flags").value_or(0U);
                                    qi.queue_count = get_opt_u32(*qo, "queue_count").value_or(0U);
                                    qi.timestamp_valid_bits = get_opt_u32(*qo, "timestamp_valid_bits").value_or(0U);
                                    qi.supports_compute = get_bool(*qo, "supports_compute", false);
                                    qi.supports_graphics = get_bool(*qo, "supports_graphics", false);
                                    qi.supports_transfer = get_bool(*qo, "supports_transfer", false);
                                    caps.queue_families.push_back(qi);
                                }
                            }
                        }
                    }
                    if (const auto* sev = find_key(*vc, "sub_errors")) {
                        if (const auto* sea = sev->as_arr()) {
                            for (const auto& elem : *sea) {
                                if (const auto* seo = elem.as_obj()) {
                                    caps.sub_errors.push_back(parse_vk_err(*seo));
                                }
                            }
                        }
                    }
                    rep.probes.gpu_capabilities = std::move(caps);
                }
            }
        }
    }

    rep.probes.operation_mode = ProbeValue<OperationMode>::ok(rep.environment.operation_mode, "json");
    rep.probes.performance_mode = ProbeValue<PerformanceMode>::ok(rep.environment.performance_mode, "json");

    if (const auto* lc_v = find_key(*obj, "launch_context")) {
        if (const auto* lc = lc_v->as_obj()) {
            rep.probes.launch_context.kind = parse_launch_context_kind(get_str(*lc, "kind"));
            rep.probes.hos_is_kaihen = get_bool(*lc, "hos_is_kaihen", false);
            rep.probes.hos_is_atmosphere = get_bool(*lc, "hos_is_atmosphere", false);
            rep.probes.loader_info = get_str(*lc, "loader_info");
            if (const auto* ev_v = find_key(*lc, "evidence")) {
                if (const auto* ev = ev_v->as_arr()) {
                    for (const auto& item : *ev) {
                        if (const auto* s = item.as_str()) {
                            rep.probes.launch_context.evidence.push_back(*s);
                        }
                    }
                }
            }
        }
    }

    if (const auto* res_v = find_key(*obj, "results")) {
        if (const auto* res_arr = res_v->as_arr()) {
            for (const auto& item : *res_arr) {
                const auto* ro = item.as_obj();
                if (ro == nullptr) continue;

                WorkloadResult r{};
                r.test_id = get_str(*ro, "test_id");
                r.display_name = get_str(*ro, "display_name");
                r.suite = get_str(*ro, "suite", "cpu");
                r.workload_version = get_str(*ro, "workload_version", "1.0");
                r.dataset_digest = get_str(*ro, "dataset_digest");
                r.resolution = get_opt_str(*ro, "resolution");
                r.precision = get_str(*ro, "precision");
                r.backend = get_str(*ro, "backend");
                r.timing_method = get_str(*ro, "timing_method");
                r.profile = parse_profile(get_str(*ro, "profile", "quick"));
                r.workload_mode = get_str(*ro, "workload_mode");
                if (const auto* thread_count = find_key(*ro, "thread_count")) {
                    const auto count = thread_count->as_u64();
                    if (!count || *count == 0 || *count > std::numeric_limits<std::uint32_t>::max()) {
                        error_out = "Result thread_count exceeds its range or has the wrong type";
                        return false;
                    }
                    r.thread_count = static_cast<std::uint32_t>(*count);
                }
                r.target_core = get_opt_i32(*ro, "target_core");
                r.comparable = get_bool(*ro, "comparable", false);
                r.status = parse_subtest_status(get_str(*ro, "status", "FAILED"));
                r.required_bytes = get_u64(*ro, "required_bytes", 0ULL);
                r.available_bytes = get_opt_u64(*ro, "available_bytes");
                r.scaling_ratio = get_opt_double(*ro, "scaling_ratio");

                if (const auto* mv = find_key(*ro, "metrics")) {
                    if (const auto* mo = mv->as_obj()) {
                        r.metrics.unit = get_str(*mo, "unit");
                        r.metrics.median_value = get_opt_double(*mo, "median_value");
                        r.metrics.mean_value = get_opt_double(*mo, "mean_value");
                        r.metrics.stddev_value = get_opt_double(*mo, "stddev_value");
                        r.metrics.cv_percent = get_opt_double(*mo, "cv_percent");
                        r.metrics.min_value = get_opt_double(*mo, "min_value");
                        r.metrics.max_value = get_opt_double(*mo, "max_value");
                        r.metrics.median_duration_ns = get_opt_u64(*mo, "median_duration_ns");
                        r.metrics.total_duration_ns = get_opt_u64(*mo, "total_duration_ns");
                        r.metrics.work_count = get_opt_u64(*mo, "work_count");
                        r.metrics.work_unit = get_str(*mo, "work_unit");
                        r.metrics.warmup_count = get_opt_u32(*mo, "warmup_count").value_or(0U);
                        r.metrics.sample_count = get_opt_u32(*mo, "sample_count").value_or(0U);
                    }
                }

                if (const auto* rsv = find_key(*ro, "raw_samples")) {
                    if (const auto* rsa = rsv->as_arr()) {
                        for (const auto& se : *rsa) {
                            if (const auto* so = se.as_obj()) {
                                SampleRecord sr{};
                                sr.duration_ns = get_u64(*so, "duration_ns", 0ULL);
                                sr.value = get_opt_double(*so, "value");
                                sr.observed_core_before = get_opt_u32(*so, "observed_core_before");
                                sr.observed_core_after = get_opt_u32(*so, "observed_core_after");
                                sr.raw_duration_ns = get_opt_u64(*so, "raw_duration_ns");
                                sr.control_loop_ns = get_opt_u64(*so, "control_loop_ns");
                                sr.cpu_submit_ns = get_opt_u64(*so, "cpu_submit_ns");
                                if (const auto* fdv = find_key(*so, "frame_durations_ns")) {
                                    if (const auto* fda = fdv->as_arr()) {
                                        for (const auto& fe : *fda) {
                                            if (const auto fv = fe.as_u64()) {
                                                sr.frame_durations_ns.push_back(*fv);
                                            }
                                        }
                                    }
                                }
                                r.raw_samples.push_back(std::move(sr));
                            }
                        }
                    }
                }

                if (const auto* vv = find_key(*ro, "validation")) {
                    if (const auto* vo = vv->as_obj()) {
                        r.validation.checked = get_bool(*vo, "checked", false);
                        r.validation.passed = get_bool(*vo, "passed", false);
                        r.validation.expected_digest = get_str(*vo, "expected_digest");
                        r.validation.actual_digest = get_str(*vo, "actual_digest");
                        r.validation.detail = get_str(*vo, "detail");
                    }
                }

                if (const auto* av = find_key(*ro, "affinity")) {
                    if (const auto* ao = av->as_obj()) {
                        r.affinity.pin_requested = get_bool(*ao, "pin_requested", false);
                        r.affinity.pin_succeeded = get_bool(*ao, "pin_succeeded", false);
                        r.affinity.migrated = get_bool(*ao, "migrated", false);
                        if (const auto* tc_v = find_key(*ao, "target_cores")) {
                            if (const auto* tc = tc_v->as_arr()) {
                                for (const auto& c : *tc) {
                                    if (const auto iv = c.as_i64()) {
                                        r.affinity.target_cores.push_back(checked_integer<std::int32_t>(*iv, "target_cores"));
                                    }
                                }
                            }
                        }
                        if (const auto* oc_v = find_key(*ao, "observed_cores")) {
                            if (const auto* oc = oc_v->as_arr()) {
                                for (const auto& c : *oc) {
                                    if (const auto uv = c.as_u64()) {
                                        r.affinity.observed_cores.push_back(checked_integer<std::uint32_t>(*uv, "observed_cores"));
                                    }
                                }
                            }
                        }
                        if (const auto* ae_v = find_key(*ao, "error")) {
                            if (const auto* ae = ae_v->as_obj()) {
                                r.affinity.error = parse_error_obj(*ae);
                            }
                        }
                    }
                }

                if (const auto* ev = find_key(*ro, "error")) {
                    if (const auto* eo = ev->as_obj()) {
                        r.error = parse_error_obj(*eo);
                    }
                }

                if (const auto* mmv = find_key(*ro, "memory_meta")) {
                    if (const auto* mmo = mmv->as_obj()) {
                        MemoryWorkloadMeta mm{};
                        mm.working_set_bytes = get_u64(*mmo, "working_set_bytes", 0ULL);
                        mm.alignment_bytes =
                            get_opt_u32(*mmo, "alignment_bytes").value_or(64U);
                        mm.access_pattern = get_str(*mmo, "access_pattern");
                        mm.regime_hint = get_str(*mmo, "regime_hint");
                        mm.payload_bytes_per_sample = get_u64(*mmo, "payload_bytes_per_sample", 0ULL);
                        mm.bus_traffic_bytes_per_sample =
                            get_u64(*mmo, "bus_traffic_bytes_per_sample", 0ULL);
                        mm.steps_per_sample = get_u64(*mmo, "steps_per_sample", 0ULL);
                        mm.control_loop_ns = get_opt_u64(*mmo, "control_loop_ns");
                        mm.raw_median_batch_ns = get_opt_u64(*mmo, "raw_median_batch_ns");
                        mm.net_median_batch_ns = get_opt_u64(*mmo, "net_median_batch_ns");
                        mm.min_timer_resolution_ns = get_opt_u64(*mmo, "min_timer_resolution_ns");
                        r.memory_meta = std::move(mm);
                    }
                }

                if (const auto* gmv = find_key(*ro, "graphics_meta")) {
                    if (const auto* gmo = gmv->as_obj()) {
                        GraphicsWorkloadMeta gm{};
                        gm.width = get_opt_u32(*gmo, "width").value_or(0U);
                        gm.height = get_opt_u32(*gmo, "height").value_or(0U);
                        gm.sample_count_msaa =
                            get_opt_u32(*gmo, "sample_count_msaa").value_or(1U);
                        gm.color_format = get_str(*gmo, "color_format", "R8G8B8A8_UNORM");
                        gm.depth_format = get_str(*gmo, "depth_format", "D32_SFLOAT");
                        gm.triangles_per_frame = get_u64(*gmo, "triangles_per_frame", 0ULL);
                        gm.draw_calls_per_frame = get_u64(*gmo, "draw_calls_per_frame", 0ULL);
                        gm.completed_frames = get_u64(*gmo, "completed_frames", 0ULL);
                        gm.mean_fps = get_opt_double(*gmo, "mean_fps");
                        gm.median_frame_ms = get_opt_double(*gmo, "median_frame_ms");
                        gm.median_frame_ns = get_opt_u64(*gmo, "median_frame_ns");
                        gm.p95_frame_ns = get_opt_u64(*gmo, "p95_frame_ns");
                        gm.p99_frame_ns = get_opt_u64(*gmo, "p99_frame_ns");
                        gm.cpu_submit_median_ns = get_opt_u64(*gmo, "cpu_submit_median_ns");
                        gm.gpu_exec_median_ns = get_opt_u64(*gmo, "gpu_exec_median_ns");
                        gm.presentation_mode = get_str(*gmo, "presentation_mode", "offscreen_only");
                        gm.vertex_shader_sha256 = get_str(*gmo, "vertex_shader_sha256");
                        gm.fragment_shader_sha256 = get_str(*gmo, "fragment_shader_sha256");
                        r.graphics_meta = std::move(gm);
                    }
                }

                if (const auto* smv = find_key(*ro, "storage_meta")) {
                    if (const auto* smo = smv->as_obj()) {
                        StorageWorkloadMeta sm{};
                        sm.io_path = get_str(*smo, "io_path");
                        sm.fsync = get_bool(*smo, "fsync", false);
                        sm.presized = get_bool(*smo, "presized", false);
                        sm.block_size_bytes = get_u64(*smo, "block_size_bytes", 0ULL);
                        sm.dataset_bytes = get_u64(*smo, "dataset_bytes", 0ULL);
                        sm.required_storage_bytes = get_u64(*smo, "required_storage_bytes", 0ULL);
                        sm.available_storage_bytes = get_opt_u64(*smo, "available_storage_bytes");
                        sm.throughput_mib_s = get_opt_double(*smo, "throughput_mib_s");
                        r.storage_meta = std::move(sm);
                    }
                }

                if (const auto* stmv = find_key(*ro, "stress_meta")) {
                    if (const auto* stmo = stmv->as_obj()) {
                        StressWorkloadMeta stm{};
                        stm.preset_seconds =
                            get_opt_u32(*stmo, "preset_seconds").value_or(300U);
                        stm.sample_interval_ms =
                            get_opt_u32(*stmo, "sample_interval_ms").value_or(10000U);
                        stm.thermal_sensor_monitored =
                            get_bool(*stmo, "thermal_sensor_monitored", false);
                        stm.initial_throughput = get_opt_double(*stmo, "initial_throughput");
                        stm.final_throughput = get_opt_double(*stmo, "final_throughput");
                        stm.sustained_ratio = get_opt_double(*stmo, "sustained_ratio");
                        stm.peak_soc_temp_mc = get_opt_i32(*stmo, "peak_soc_temp_mc");
                        stm.peak_pcb_temp_mc = get_opt_i32(*stmo, "peak_pcb_temp_mc");
                        stm.min_cpu_clock_hz = get_opt_u32(*stmo, "min_cpu_clock_hz");
                        stm.max_cpu_clock_hz = get_opt_u32(*stmo, "max_cpu_clock_hz");
                        stm.min_gpu_clock_hz = get_opt_u32(*stmo, "min_gpu_clock_hz");
                        stm.max_gpu_clock_hz = get_opt_u32(*stmo, "max_gpu_clock_hz");
                        if (const auto* tsv = find_key(*stmo, "time_series")) {
                            if (const auto* tsa = tsv->as_arr()) {
                                for (const auto& te : *tsa) {
                                    if (const auto* to = te.as_obj()) {
                                        StressTelemetryPoint pt{};
                                        pt.elapsed_ms = get_u64(*to, "elapsed_ms", 0ULL);
                                        pt.throughput_value =
                                            get_opt_double(*to, "throughput_value").value_or(0.0);
                                        pt.soc_temp_mc = get_opt_i32(*to, "soc_temp_mc");
                                        pt.pcb_temp_mc = get_opt_i32(*to, "pcb_temp_mc");
                                        pt.cpu_clock_hz = get_opt_u32(*to, "cpu_clock_hz");
                                        pt.gpu_clock_hz = get_opt_u32(*to, "gpu_clock_hz");
                                        pt.emc_clock_hz = get_opt_u32(*to, "emc_clock_hz");
                                        stm.time_series.push_back(pt);
                                    }
                                }
                            }
                        }
                        r.stress_meta = std::move(stm);
                    }
                }

                rep.results.push_back(std::move(r));
            }
        }
    }

    if (const auto* inf_v = find_key(*obj, "inferences")) {
        if (const auto* inf_arr = inf_v->as_arr()) {
            for (const auto& elem : *inf_arr) {
                if (const auto* io = elem.as_obj()) {
                    CacheTransitionInference inf{};
                    inf.label = get_str(*io, "label");
                    inf.from_working_set_bytes = get_u64(*io, "from_working_set_bytes", 0ULL);
                    inf.to_working_set_bytes = get_u64(*io, "to_working_set_bytes", 0ULL);
                    const auto from = get_opt_double(*io, "from_latency_ns");
                    const auto to = get_opt_double(*io, "to_latency_ns");
                    const auto jump = get_opt_double(*io, "jump_ratio");
                    if (!from || !to || !jump) continue;
                    inf.from_latency_ns = *from;
                    inf.to_latency_ns = *to;
                    inf.jump_ratio = *jump;
                    inf.summary = get_str(*io, "summary");
                    rep.inferences.push_back(std::move(inf));
                }
            }
        }
    }

    if (const auto* errs_v = find_key(*obj, "errors")) {
        if (const auto* errs_arr = errs_v->as_arr()) {
            for (const auto& e : *errs_arr) {
                if (const auto* eo = e.as_obj()) {
                    rep.errors.push_back(parse_error_obj(*eo));
                }
            }
        }
    }

    out = std::move(rep);
    return true;
} catch (const IntegerOutOfRange& error) {
    error_out = std::string("Report integer out of range: ") + error.field;
    return false;
}

}  // namespace kaibench::report
