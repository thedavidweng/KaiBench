#include "report/comparison.hpp"

#include "i18n/strings.hpp"

#include <cmath>
#include <cstdio>
#include <map>
#include <utility>

namespace kaibench::report {

namespace {

using namespace kaibench::bench;
using namespace kaibench::platform;
using i18n::Str;
using i18n::tr;
using i18n::tr_fmt;

std::string format_signed_2(double v) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%+.2f", v);
    return std::string(buf);
}

std::string format_signed_pct_1(double v) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%+.1f%%", v);
    return std::string(buf);
}

std::string format_clocks_summary(const SystemProbeSnapshot& p) {
    auto fmt_one = [](const char* tag, const ProbeValue<std::uint32_t>& clk) {
        if (clk.ok()) {
            return std::string(tag) + ":" + format_hz_mhz(*clk.value);
        }
        return std::string(tag) + ":N/A";
    };
    return fmt_one("CPU", p.cpu_clock_hz) + " " + fmt_one("GPU", p.gpu_clock_hz) + " " +
           fmt_one("EMC", p.emc_clock_hz);
}

std::string format_driver_summary(const SystemProbeSnapshot& p) {
    if (!p.vulkan_available) {
        return tr_fmt(Str::CmpVulkanUnavailable, {std::to_string(p.vk_init_result)});
    }
    if (p.gpu_capabilities.has_value()) {
        const auto& c = *p.gpu_capabilities;
        std::string s = c.driver_name.empty() ? "OunceVK" : c.driver_name;
        if (!c.driver_info.empty()) {
            s += " " + c.driver_info;
        }
        s += " v" + std::to_string(c.driver_version);
        if (!c.device_name.empty()) {
            s += " (" + c.device_name + ")";
        }
        return s;
    }
    return p.vk_device_name.empty() ? "OunceVK active" : p.vk_device_name;
}

std::string format_sdk_summary(const BuildInfo& b) {
    std::string s = b.app_version + " / " + b.compiler;
    if (!b.libounce_version.empty()) s += " / " + b.libounce_version;
    if (!b.ouncevk_version.empty()) s += " / " + b.ouncevk_version;
    if (!b.optimization_flags.empty()) s += " / " + b.optimization_flags;
    if (!b.shader_catalog_digest.empty()) {
        s += " / shd:" + b.shader_catalog_digest.substr(0, std::min<std::size_t>(8U, b.shader_catalog_digest.size()));
    }
    return s;
}

std::string format_program_id_summary(const SystemProbeSnapshot& p) {
    if (!p.program_id.ok()) {
        return "unavailable";
    }
    std::string s = format_hex64(*p.program_id.value);
    if (!p.launch_context.program_id_classification.empty() &&
        p.launch_context.program_id_classification != "unavailable") {
        s += " (" + p.launch_context.program_id_classification + ")";
    }
    return s;
}

std::string format_fw_summary(const EnvironmentInfo& env, const SystemProbeSnapshot& p) {
    std::string fw = env.firmware_version.value_or(
        p.firmware_version.ok() ? *p.firmware_version.value : tr(Str::ValUnknown));
    if (env.hos_version.has_value() && *env.hos_version != fw) {
        fw += " (HOS " + *env.hos_version + ")";
    }
    return fw;
}

ComparisonContextSummary build_context_summary(const BenchmarkReport& a,
                                                 const BenchmarkReport& b) {
    ComparisonContextSummary ctx{};

    ctx.has_partial_or_cancelled_run =
        (a.status != RunStatus::Completed) || (b.status != RunStatus::Completed);
    if (ctx.has_partial_or_cancelled_run) {
        ctx.partial_notice = tr_fmt(Str::CmpPartial, {run_status_id(a.status), run_status_id(b.status)});
    }

    auto add_item = [&](const char* label,
                        std::string va,
                        std::string vb,
                        bool intentional,
                        bool uncontrolled_if_diff,
                        bool recorded_difference = false) {
        const bool differs = recorded_difference || va != vb;
        EnvironmentDiffItem item{};
        item.label = label;
        item.value_a = std::move(va);
        item.value_b = std::move(vb);
        item.differs = differs;
        item.intentional_axis = differs && intentional;
        item.uncontrolled_diff = differs && uncontrolled_if_diff;
        ctx.env_items.push_back(std::move(item));
        if (differs) {
            if (intentional) {
                ctx.intentional_axes.push_back(label);
            }
            if (uncontrolled_if_diff) {
                ctx.uncontrolled_diffs.push_back(label);
            }
        }
    };

    const std::string lc_a = launch_context_short_id(a.probes.launch_context.kind);
    const std::string lc_b = launch_context_short_id(b.probes.launch_context.kind);
    const auto host_id = [](const SystemProbeSnapshot& p) {
        return p.program_id.ok() ? format_hex64(*p.program_id.value) : tr(Str::ValUnknown);
    };
    const bool known_hosts = a.probes.program_id.ok() && b.probes.program_id.ok();
    add_item(tr(Str::EnvHostProgramId), host_id(a.probes), host_id(b.probes), known_hosts, !known_hosts);
    add_item(tr(Str::RowLaunchContext), lc_a, lc_b, true, false);

    const std::string pid_a = format_program_id_summary(a.probes);
    const std::string pid_b = format_program_id_summary(b.probes);
    add_item("Title / Program ID", pid_a, pid_b, true, false);
    if (a.probes.launch_context.kind == LaunchContextKind::Ns1Compat ||
        b.probes.launch_context.kind == LaunchContextKind::Ns1Compat) {
        ctx.title_scope_note =
            "NS1 compatibility results are title-specific (Program ID policy); do not generalize from one NS1 title";
    }

    const std::string mode_a = std::string(operation_mode_label(a.environment.operation_mode)) + "/" +
                               performance_mode_label(a.environment.performance_mode);
    const std::string mode_b = std::string(operation_mode_label(b.environment.operation_mode)) + "/" +
                               performance_mode_label(b.environment.performance_mode);
    add_item(tr(Str::EnvModePerf), mode_a, mode_b, true, false);

    add_item(tr(Str::EnvFirmware),
             format_fw_summary(a.environment, a.probes),
             format_fw_summary(b.environment, b.probes),
             false,
             true);
    const bool different_driver_version =
        a.probes.gpu_capabilities && b.probes.gpu_capabilities &&
        a.probes.gpu_capabilities->driver_version != b.probes.gpu_capabilities->driver_version;
    add_item(tr(Str::EnvDriverGpu),
             format_driver_summary(a.probes),
             format_driver_summary(b.probes),
             false,
             true,
             different_driver_version);
    add_item(tr(Str::EnvSdkBuild),
             format_sdk_summary(a.build_info),
             format_sdk_summary(b.build_info),
             false,
             true,
             a.build_info != b.build_info);
    add_item(tr(Str::EnvClocks),
             format_clocks_summary(a.probes),
             format_clocks_summary(b.probes),
             false,
             true);
    const auto core_mask = [](const SystemProbeSnapshot& p) {
        return p.allowed_core_mask.ok() ? format_hex64(*p.allowed_core_mask.value) : tr(Str::ValUnknown);
    };
    const auto memory_budget = [](const SystemProbeSnapshot& p) {
        return p.total_memory_bytes.ok() ? format_bytes_mib(*p.total_memory_bytes.value) : tr(Str::ValUnknown);
    };
    const auto perf_config = [](const SystemProbeSnapshot& p) {
        return p.performance_config.ok() ? format_hex32(*p.performance_config.value) : tr(Str::ValUnknown);
    };
    const auto temperature = [](const SystemProbeSnapshot& p) {
        return p.soc_temp_mc.ok() ? format_temp_mc(*p.soc_temp_mc.value) : tr(Str::ValUnknown);
    };
    add_item(tr(Str::EnvCpuMask), core_mask(a.probes), core_mask(b.probes), true, false);
    add_item(tr(Str::EnvMemBudget), memory_budget(a.probes), memory_budget(b.probes), true, false);
    add_item(tr(Str::EnvPerfConfig), perf_config(a.probes), perf_config(b.probes), false, true);
    add_item(tr(Str::EnvSocTemp), temperature(a.probes), temperature(b.probes), false, true);
    add_item(tr(Str::EnvProfileStatus),
             std::string(run_profile_id(a.profile)) + " (" + run_status_id(a.status) + ")",
             std::string(run_profile_id(b.profile)) + " (" + run_status_id(b.status) + ")",
             false,
             false);

    if (a.environment.environment_changed || b.environment.environment_changed) {
        ctx.uncontrolled_diffs.push_back("environment_changed");
    }

    const bool has_intent = !ctx.intentional_axes.empty();
    const bool has_uncontrolled = !ctx.uncontrolled_diffs.empty();
    if (has_intent && has_uncontrolled) {
        ctx.experiment_class = ComparisonExperimentClass::CrossContextWithUncontrolledDiffs;
    } else if (has_intent) {
        ctx.experiment_class = ComparisonExperimentClass::IntentionalCrossContext;
    } else if (has_uncontrolled) {
        ctx.experiment_class = ComparisonExperimentClass::UncontrolledDifferences;
    } else {
        ctx.experiment_class = ComparisonExperimentClass::Controlled;
    }
    ctx.classification_label = experiment_class_label(ctx.experiment_class);
    ctx.attribution_note = tr(Str::CmpAttribution);
    return ctx;
}

void collect_mismatch_reasons(const BenchmarkReport& rep_a,
                              const BenchmarkReport& rep_b,
                              const WorkloadResult& a,
                              const WorkloadResult& b,
                              std::vector<std::string>& reasons) {
    if (rep_a.environment.environment_changed) {
        reasons.push_back("environment_changed in Run A");
    }
    if (rep_b.environment.environment_changed) {
        reasons.push_back("environment_changed in Run B");
    }
    if (a.status != SubtestStatus::Completed) {
        reasons.push_back(tr_fmt(Str::CmpRunStatus, {"A", subtest_status_id(a.status)}));
    }
    if (b.status != SubtestStatus::Completed) {
        reasons.push_back(tr_fmt(Str::CmpRunStatus, {"B", subtest_status_id(b.status)}));
    }
    if (a.status == SubtestStatus::Completed && !a.comparable) {
        reasons.push_back(tr_fmt(Str::CmpNonComparable, {"A"}));
    }
    if (b.status == SubtestStatus::Completed && !b.comparable) {
        reasons.push_back(tr_fmt(Str::CmpNonComparable, {"B"}));
    }

    if (a.workload_version != b.workload_version) {
        reasons.push_back("workload_version (" + a.workload_version + " vs " + b.workload_version + ")");
    }
    if (a.dataset_digest != b.dataset_digest) {
        reasons.push_back("dataset_digest");
    }
    if (a.resolution != b.resolution) {
        reasons.push_back("resolution (" + a.resolution.value_or("none") + " vs " +
                          b.resolution.value_or("none") + ")");
    }
    if (a.precision != b.precision) {
        reasons.push_back("precision (" + a.precision + " vs " + b.precision + ")");
    }
    if (a.backend != b.backend) {
        reasons.push_back("backend (" + a.backend + " vs " + b.backend + ")");
    }
    if (a.timing_method != b.timing_method) {
        reasons.push_back("timing_method (" + a.timing_method + " vs " + b.timing_method + ")");
    }
    if (a.profile != b.profile) {
        reasons.push_back(std::string("profile (") + run_profile_id(a.profile) + " vs " +
                          run_profile_id(b.profile) + ")");
    }
    if (a.workload_mode != b.workload_mode) {
        reasons.push_back("workload_mode (" + a.workload_mode + " vs " + b.workload_mode + ")");
    } else if (a.workload_mode != "max_permitted_cores" && a.thread_count != b.thread_count) {
        reasons.push_back("thread_count (" + std::to_string(a.thread_count) + "T vs " +
                          std::to_string(b.thread_count) + "T)");
    }
    if (a.metrics.unit != b.metrics.unit || a.metrics.work_unit != b.metrics.work_unit) {
        reasons.push_back("measurement_definition (" + a.metrics.unit + "/" + a.metrics.work_unit +
                          " vs " + b.metrics.unit + "/" + b.metrics.work_unit + ")");
    }

    if (a.memory_meta.has_value() != b.memory_meta.has_value()) {
        reasons.push_back("memory_meta presence");
    } else if (a.memory_meta.has_value() && b.memory_meta.has_value()) {
        if (a.memory_meta->working_set_bytes != b.memory_meta->working_set_bytes ||
            a.memory_meta->access_pattern != b.memory_meta->access_pattern) {
            reasons.push_back("memory working_set/access_pattern");
        }
    }

    if (a.graphics_meta.has_value() != b.graphics_meta.has_value()) {
        reasons.push_back("graphics_meta presence");
    } else if (a.graphics_meta.has_value() && b.graphics_meta.has_value()) {
        const auto& ga = *a.graphics_meta;
        const auto& gb = *b.graphics_meta;
        if (ga.width != gb.width || ga.height != gb.height ||
            ga.sample_count_msaa != gb.sample_count_msaa ||
            ga.color_format != gb.color_format || ga.depth_format != gb.depth_format ||
            ga.presentation_mode != gb.presentation_mode ||
            ga.fps_basis != gb.fps_basis ||
            ga.vertex_shader_sha256 != gb.vertex_shader_sha256 ||
            ga.fragment_shader_sha256 != gb.fragment_shader_sha256) {
            reasons.push_back("graphics target definition");
        }
    }

    if (a.storage_meta.has_value() != b.storage_meta.has_value()) {
        reasons.push_back("storage_meta presence");
    } else if (a.storage_meta.has_value() && b.storage_meta.has_value()) {
        const auto& sa = *a.storage_meta;
        const auto& sb = *b.storage_meta;
        if (sa.io_path != sb.io_path) {
            reasons.push_back("storage io_path (" + sa.io_path + " vs " + sb.io_path + ")");
        }
        if (sa.fsync != sb.fsync || sa.presized != sb.presized) {
            reasons.push_back("storage fsync/presized semantics");
        }
        if (sa.block_size_bytes != sb.block_size_bytes || sa.dataset_bytes != sb.dataset_bytes) {
            reasons.push_back("storage block_size/dataset_bytes");
        }
    }

    if (a.stress_meta.has_value() != b.stress_meta.has_value()) {
        reasons.push_back("stress_meta presence");
    } else if (a.stress_meta.has_value() && b.stress_meta.has_value()) {
        if (a.stress_meta->preset_seconds != b.stress_meta->preset_seconds) {
            reasons.push_back("stress preset duration");
        }
        if (a.stress_meta->thermal_sensor_monitored != b.stress_meta->thermal_sensor_monitored) {
            reasons.push_back("stress thermal sensor monitoring");
        }
    }

    const auto affinity_invalid = [](const AffinityReport& af) {
        return af.error.has_value() || (af.pin_requested && !af.pin_succeeded);
    };
    if (affinity_invalid(a.affinity) || affinity_invalid(b.affinity)) {
        reasons.push_back("invalid affinity");
    }
}

std::optional<std::uint64_t> ok_probe_u64(const ProbeValue<std::uint64_t>& probe) {
    if (!probe.ok()) {
        return std::nullopt;
    }
    return *probe.value;
}

std::optional<std::uint64_t> ok_probe_u32(const ProbeValue<std::uint32_t>& probe) {
    if (!probe.ok()) {
        return std::nullopt;
    }
    return *probe.value;
}

bool known_generation(const std::string& generation) noexcept {
    return generation == "ns1" || generation == "ns2";
}

void push_host_item(ReportComparison& cmp, SubtestComparison item) {
    if (item.status == ComparisonStatus::Comparable) {
        ++cmp.comparable_count;
    } else if (item.status == ComparisonStatus::MissingInA ||
               item.status == ComparisonStatus::MissingInB) {
        ++cmp.missing_count;
    } else {
        ++cmp.incomparable_count;
    }
    cmp.items.push_back(std::move(item));
}

void append_host_profile_items(const BenchmarkReport& report_a,
                               const BenchmarkReport& report_b,
                               ReportComparison& cmp) {
    const bool has_a = report_a.host_profile.has_value();
    const bool has_b = report_b.host_profile.has_value();
    if (!has_a && !has_b) {
        return;
    }
    if (has_a != has_b) {
        SubtestComparison item{};
        item.test_id = "host_profile";
        item.display_name = "Host Profile";
        item.suite = "host_profile";
        item.unit = "profile";
        item.status = has_a ? ComparisonStatus::MissingInB : ComparisonStatus::MissingInA;
        item.mismatch_reasons.push_back("missing profile");
        item.summary_line = has_a ? "Missing in candidate" : "Missing in baseline";
        push_host_item(cmp, std::move(item));
        return;
    }

    const HostProfile& profile_a = *report_a.host_profile;
    const HostProfile& profile_b = *report_b.host_profile;
    const bool known_a = known_generation(profile_a.console_generation);
    const bool known_b = known_generation(profile_b.console_generation);
    const bool same_generation = known_a && profile_a.console_generation == profile_b.console_generation;
    const char* generation_reason = (known_a && known_b) ? "generation mismatch" : "generation unknown";

    auto add_identity = [&](const char* test_id, const char* name, const std::string& value_a,
                            const std::string& value_b, bool known) {
        SubtestComparison item{};
        item.test_id = test_id;
        item.display_name = name;
        item.suite = "host_profile";
        item.unit = "id";
        item.summary_line = value_a + " vs " + value_b;
        if (!known) {
            item.status = ComparisonStatus::Incomparable;
            item.mismatch_reasons.push_back("unknown probe");
        } else {
            item.status = ComparisonStatus::Comparable;
        }
        push_host_item(cmp, std::move(item));
    };
    add_identity("host_profile.program_id", "Program ID",
                 profile_a.program_id.value_or("unknown"),
                 profile_b.program_id.value_or("unknown"),
                 profile_a.program_id.has_value() && profile_b.program_id.has_value());
    add_identity("host_profile.title_name", "Title", profile_a.title_name, profile_b.title_name,
                 profile_a.title_identity_status == "ok" && profile_b.title_identity_status == "ok");

    SubtestComparison generation{};
    generation.test_id = "host_profile.generation";
    generation.display_name = "Generation";
    generation.suite = "host_profile";
    generation.unit = "id";
    generation.summary_line = profile_a.console_generation + " vs " + profile_b.console_generation;
    if (!same_generation) {
        generation.status = ComparisonStatus::Incomparable;
        generation.mismatch_reasons.push_back(generation_reason);
    } else {
        generation.status = ComparisonStatus::Comparable;
    }
    push_host_item(cmp, std::move(generation));

    auto add_measure = [&](const char* test_id, const char* name, const char* unit,
                           const std::optional<std::uint64_t>& value_a,
                           const std::optional<std::uint64_t>& value_b) {
        SubtestComparison item{};
        item.test_id = test_id;
        item.display_name = name;
        item.suite = "host_profile";
        item.unit = unit;
        item.direction = MetricDirection::HigherIsBetter;
        if (!same_generation) {
            item.status = ComparisonStatus::Incomparable;
            item.mismatch_reasons.push_back(generation_reason);
        } else if (!value_a.has_value() || !value_b.has_value()) {
            item.status = ComparisonStatus::Incomparable;
            item.mismatch_reasons.push_back("unknown probe");
        } else {
            item.status = ComparisonStatus::Comparable;
            item.value_a = static_cast<double>(*value_a);
            item.value_b = static_cast<double>(*value_b);
            item.signed_delta = *item.value_a - *item.value_b;
            if (*value_a > 0ULL && *value_b > 0ULL) {
                item.b_normalized_ratio = *item.value_a / *item.value_b;
            }
            item.summary_line = std::to_string(*value_a) + " vs " + std::to_string(*value_b) + " " + unit;
        }
        push_host_item(cmp, std::move(item));
    };

    const auto space_value = [](const HostAddressSpace& space, const std::optional<std::uint64_t>& value) {
        if (space.status != ProbeStatus::Ok) {
            return std::optional<std::uint64_t>{};
        }
        return value;
    };
    add_measure("host_profile.physical_total", "Physical memory", "bytes",
                ok_probe_u64(profile_a.post_init.physical_memory_bytes),
                ok_probe_u64(profile_b.post_init.physical_memory_bytes));
    add_measure("host_profile.largest_unmapped", "Largest unmapped", "bytes",
                space_value(profile_a.post_init.address_space,
                            profile_a.post_init.address_space.largest_contiguous_unmapped_bytes),
                space_value(profile_b.post_init.address_space,
                            profile_b.post_init.address_space.largest_contiguous_unmapped_bytes));
    add_measure("host_profile.aligned_free", "Aligned free", "bytes",
                space_value(profile_a.post_init.address_space,
                            profile_a.post_init.address_space.aligned_free_span_bytes),
                space_value(profile_b.post_init.address_space,
                            profile_b.post_init.address_space.aligned_free_span_bytes));
    add_measure("host_profile.free_threads", "Free threads", "count",
                ok_probe_u32(profile_a.post_init.available_thread_count),
                ok_probe_u32(profile_b.post_init.available_thread_count));
}

std::string join_reasons(const std::vector<std::string>& reasons) {
    std::string out;
    for (std::size_t i = 0; i < reasons.size(); ++i) {
        if (i > 0U) {
            out += "; ";
        }
        out += reasons[i];
    }
    return out;
}

}  // namespace

MetricDirection metric_direction_for_unit(const std::string& unit) noexcept {
    if (unit == "ns" || unit == "us" || unit == "ms") {
        return MetricDirection::LowerIsBetter;
    }
    return MetricDirection::HigherIsBetter;
}

const char* experiment_class_label(ComparisonExperimentClass c) noexcept {
    switch (c) {
        case ComparisonExperimentClass::Controlled:
            return tr(Str::ExpControlled);
        case ComparisonExperimentClass::IntentionalCrossContext:
            return tr(Str::ExpIntentional);
        case ComparisonExperimentClass::CrossContextWithUncontrolledDiffs:
            return tr(Str::ExpCrossUncontrolled);
        case ComparisonExperimentClass::UncontrolledDifferences:
            return tr(Str::ExpUncontrolled);
    }
    return tr(Str::ExpControlled);
}

ReportComparison compare_reports(const BenchmarkReport& report_a,
                                 const BenchmarkReport& report_b) {
    ReportComparison cmp{};
    cmp.run_id_a = report_a.run_id;
    cmp.run_id_b = report_b.run_id;
    cmp.publishes_category_score = false;
    cmp.context = build_context_summary(report_a, report_b);

    std::map<std::string, const WorkloadResult*> map_b;
    std::vector<const WorkloadResult*> ordered_b_only;
    for (const auto& rb : report_b.results) {
        map_b.emplace(rb.test_id, &rb);
    }

    std::map<std::string, bool> seen_in_a;
    for (const auto& ra : report_a.results) {
        seen_in_a[ra.test_id] = true;
        const auto it = map_b.find(ra.test_id);
        if (it == map_b.end()) {
            SubtestComparison item{};
            item.test_id = ra.test_id;
            item.display_name = ra.display_name.empty() ? ra.test_id : ra.display_name;
            item.suite = ra.suite;
            item.unit = ra.metrics.unit;
            item.direction = metric_direction_for_unit(ra.metrics.unit);
            item.status = ComparisonStatus::MissingInB;
            item.value_a = ra.metrics.median_value;
            item.thread_count_a = ra.thread_count;
            item.workload_mode_a = ra.workload_mode;
            item.timing_method_a = ra.timing_method;
            item.mismatch_reasons.push_back(tr(Str::CmpMissingB));
            item.summary_line = tr_fmt(Str::CmpIncomparable, {tr(Str::CmpMissingB)});
            ++cmp.missing_count;
            cmp.items.push_back(std::move(item));
            continue;
        }

        const WorkloadResult& rb = *it->second;
        SubtestComparison item{};
        item.test_id = ra.test_id;
        item.display_name = ra.display_name.empty() ? rb.display_name : ra.display_name;
        if (item.display_name.empty()) {
            item.display_name = ra.test_id;
        }
        item.suite = ra.suite;
        item.unit = ra.metrics.unit;
        item.direction = metric_direction_for_unit(ra.metrics.unit);
        item.value_a = ra.metrics.median_value;
        item.value_b = rb.metrics.median_value;
        item.cv_percent_a = ra.metrics.cv_percent;
        item.cv_percent_b = rb.metrics.cv_percent;
        item.thread_count_a = ra.thread_count;
        item.thread_count_b = rb.thread_count;
        item.workload_mode_a = ra.workload_mode;
        item.workload_mode_b = rb.workload_mode;
        item.timing_method_a = ra.timing_method;
        item.timing_method_b = rb.timing_method;

        collect_mismatch_reasons(report_a, report_b, ra, rb, item.mismatch_reasons);

        const bool values_finite =
            item.value_a.has_value() && item.value_b.has_value() &&
            std::isfinite(*item.value_a) && std::isfinite(*item.value_b);
        if (item.mismatch_reasons.empty()) {
            if (!values_finite) {
                item.mismatch_reasons.push_back(tr(Str::CmpMissingValue));
            } else if (*item.value_b <= 0.0 ||
                       (item.direction == MetricDirection::LowerIsBetter && *item.value_a <= 0.0)) {
                item.mismatch_reasons.push_back(tr(Str::CmpInvalidDenominator));
            }
        }

        if (!item.mismatch_reasons.empty()) {
            item.status = ComparisonStatus::Incomparable;
            item.summary_line = tr_fmt(Str::CmpIncomparable, {join_reasons(item.mismatch_reasons)});
            ++cmp.incomparable_count;
            cmp.items.push_back(std::move(item));
            continue;
        }

        const double va = *item.value_a;
        const double vb = *item.value_b;
        const double delta = va - vb;
        const double ratio = (item.direction == MetricDirection::LowerIsBetter) ? (vb / va) : (va / vb);
        const double raw_pct = ((va - vb) / vb) * 100.0;
        const double gain_pct = (ratio - 1.0) * 100.0;

        if (!std::isfinite(delta) || !std::isfinite(ratio) ||
            !std::isfinite(raw_pct) || !std::isfinite(gain_pct)) {
            item.status = ComparisonStatus::Incomparable;
            item.mismatch_reasons.push_back(tr(Str::CmpNonFinite));
            item.summary_line = tr_fmt(Str::CmpIncomparable, {tr(Str::CmpNonFinite)});
            ++cmp.incomparable_count;
            cmp.items.push_back(std::move(item));
            continue;
        }

        item.status = ComparisonStatus::Comparable;
        item.signed_delta = delta;
        item.b_normalized_ratio = ratio;
        item.raw_percent_delta = raw_pct;
        item.normalized_gain_percent = gain_pct;

        const std::string dir_lbl = tr(item.direction == MetricDirection::LowerIsBetter
                                           ? Str::CmpLowerBetter
                                           : Str::CmpHigherBetter);
        std::string thread_tag;
        if (ra.workload_mode == "max_permitted_cores" && ra.thread_count != rb.thread_count) {
            thread_tag = " [" + std::to_string(ra.thread_count) + "T vs " +
                         std::to_string(rb.thread_count) + "T]";
        }
        item.summary_line = "A " + format_double_2(va) + " vs B " + format_double_2(vb) + " " +
                            item.unit + " | " + format_signed_2(delta) + " " + item.unit +
                            " | " + format_double_2(ratio) + "x (" +
                            format_signed_pct_1(gain_pct) + ", " + dir_lbl + ")" + thread_tag;

        ++cmp.comparable_count;
        cmp.items.push_back(std::move(item));
    }

    for (const auto& rb : report_b.results) {
        if (seen_in_a.find(rb.test_id) == seen_in_a.end()) {
            SubtestComparison item{};
            item.test_id = rb.test_id;
            item.display_name = rb.display_name.empty() ? rb.test_id : rb.display_name;
            item.suite = rb.suite;
            item.unit = rb.metrics.unit;
            item.direction = metric_direction_for_unit(rb.metrics.unit);
            item.status = ComparisonStatus::MissingInA;
            item.value_b = rb.metrics.median_value;
            item.thread_count_b = rb.thread_count;
            item.workload_mode_b = rb.workload_mode;
            item.timing_method_b = rb.timing_method;
            item.mismatch_reasons.push_back(tr(Str::CmpMissingA));
            item.summary_line = tr_fmt(Str::CmpIncomparable, {tr(Str::CmpMissingA)});
            ++cmp.missing_count;
            cmp.items.push_back(std::move(item));
        }
    }

    append_host_profile_items(report_a, report_b, cmp);
    return cmp;
}

}  // namespace kaibench::report
