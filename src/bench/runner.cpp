#include "bench/runner.hpp"
#include "bench/gpu_workloads.hpp"
#include "bench/memory_workloads.hpp"
#include "bench/stats.hpp"
#include "report/report_store.hpp"
#include "compiled_shaders.hpp"

#if defined(KAIBENCH_TARGET_NS2)
#include <switch.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <map>
#include <thread>

namespace kaibench::bench {

namespace {

std::atomic<std::uint64_t> g_run_sequence{0ULL};

std::uint64_t host_steady_now_ns() noexcept {
    const auto tp = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(tp).count());
}

void capture_wall_utc(std::string& iso_out, std::uint64_t& epoch_out) {
    const std::time_t t = std::time(nullptr);
    epoch_out = (t > 0) ? static_cast<std::uint64_t>(t) : 0ULL;
    std::tm tm_utc{};
    gmtime_r(&t, &tm_utc);
    char buf[80];
    std::snprintf(buf,
                  sizeof(buf),
                  "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  tm_utc.tm_year + 1900,
                  tm_utc.tm_mon + 1,
                  tm_utc.tm_mday,
                  tm_utc.tm_hour,
                  tm_utc.tm_min,
                  tm_utc.tm_sec);
    iso_out = buf;
}

std::string build_run_id(std::uint64_t counter, const std::string& report_dir, bool avoid_collision) {
    const std::time_t t = std::time(nullptr);
    std::tm tm_utc{};
    gmtime_r(&t, &tm_utc);
    for (std::uint64_t attempt = 0ULL; attempt < 1000ULL; ++attempt) {
        const std::uint64_t seq = counter + attempt;
        char buf[48];
        std::snprintf(buf,
                      sizeof(buf),
                      "kb-%04d%02d%02d-%02d%02d%02d-%04llu",
                      tm_utc.tm_year + 1900,
                      tm_utc.tm_mon + 1,
                      tm_utc.tm_mday,
                      tm_utc.tm_hour,
                      tm_utc.tm_min,
                      tm_utc.tm_sec,
                      static_cast<unsigned long long>(seq));
        std::string candidate(buf);
        if (!avoid_collision || report_dir.empty()) {
            return candidate;
        }
        std::error_code ec;
        const std::filesystem::path target = std::filesystem::path(report_dir) / (candidate + ".json");
        if (!std::filesystem::exists(target, ec)) {
            return candidate;
        }
    }
    return "kb-run-" + std::to_string(counter);
}

BuildInfo collect_build_info() {
    BuildInfo bi{};
#if defined(KAIBENCH_TARGET_NS2)
    bi.target = "ns2";
    bi.isa_flags = "-mcpu=cortex-a78c+crypto -mtp=soft -ftls-model=local-exec";
#else
    bi.target = "host";
#if defined(__aarch64__)
    bi.isa_flags = "host-aarch64";
#elif defined(__x86_64__)
    bi.isa_flags = "host-x86_64";
#else
    bi.isa_flags = "host-generic";
#endif
#endif

#if defined(__clang__)
    bi.compiler = "Clang " __clang_version__;
#elif defined(__GNUC__)
    bi.compiler = "GCC " __VERSION__;
#else
    bi.compiler = "Unknown C++20";
#endif

#if defined(NDEBUG)
    bi.optimization_flags = "-O2/-O3 (Release)";
#else
    bi.optimization_flags = "Debug/Default";
#endif
    bi.zstd_version = compiled_zstd_version();
    bi.shader_compiler = std::string(gpu::shaders::kShaderCompiler);
    bi.shader_flags = std::string(gpu::shaders::kShaderCompilerFlags);
    bi.shader_catalog_digest = std::string(gpu::shaders::kShaderCatalogSha256);
    return bi;
}

std::vector<CpuWorkloadOps> build_suite_for_config(const std::string& suite_id,
                                                   RunProfile profile,
                                                   const std::vector<std::int32_t>& permitted_cores,
                                                   const std::shared_ptr<gpu::IGpuBackend>& gpu_backend) {
    if (suite_id == "memory") {
        return build_p0_memory_suite(profile, permitted_cores);
    }
    if (suite_id == "gpu") {
        return build_p0_gpu_full_suite(profile, gpu_backend, gpu_backend);
    }
    if (suite_id == "full") {
        auto cpu = build_p0_cpu_suite(profile, permitted_cores);
        auto mem = build_p0_memory_suite(profile, permitted_cores);
        auto gpu = build_p0_gpu_full_suite(profile, gpu_backend, gpu_backend);
        cpu.insert(cpu.end(),
                   std::make_move_iterator(mem.begin()),
                   std::make_move_iterator(mem.end()));
        cpu.insert(cpu.end(),
                   std::make_move_iterator(gpu.begin()),
                   std::make_move_iterator(gpu.end()));
        return cpu;
    }
    return build_p0_cpu_suite(profile, permitted_cores);
}

EnvironmentInfo build_environment_info(const platform::SystemProbeSnapshot& snap,
                                       const std::vector<std::int32_t>& permitted_cores) {
    EnvironmentInfo env{};
    env.operation_mode = snap.operation_mode.ok() ? *snap.operation_mode.value
                                                  : platform::OperationMode::Unknown;
    env.performance_mode = snap.performance_mode.ok() ? *snap.performance_mode.value
                                                      : platform::PerformanceMode::Unknown;
    if (snap.hos_version_raw != 0U) {
        env.hos_version = platform::format_hos_version(snap.hos_version_raw);
    }
    if (snap.firmware_version.ok()) {
        env.firmware_version = *snap.firmware_version.value;
    }
    if (snap.allowed_core_mask.ok()) {
        env.allowed_core_mask = platform::format_hex64(*snap.allowed_core_mask.value);
    }
    env.permitted_cores = permitted_cores;
    return env;
}

void push_unique_u32(std::vector<std::uint32_t>& vec, std::uint32_t val) {
    if (std::find(vec.begin(), vec.end(), val) == vec.end()) {
        vec.push_back(val);
    }
}

void append_probe_errors(const platform::SystemProbeSnapshot& snap,
                         std::vector<StructuredError>& errors) {
    auto check_probe = [&](const char* name, const auto& p, const char* domain) {
        if (!p.ok() && (p.raw_result != 0U || p.status == platform::ProbeStatus::Failed)) {
            errors.push_back(StructuredError{
                domain,
                p.raw_result != 0U ? platform::format_hex32(p.raw_result) : "PROBE_FAILED",
                p.error_reason.empty() ? platform::format_probe_result(p) : p.error_reason,
                name,
            });
        }
    };
    check_probe("program_id", snap.program_id, "horizon_svc");
    check_probe("total_memory_bytes", snap.total_memory_bytes, "horizon_svc");
    check_probe("allowed_core_mask", snap.allowed_core_mask, "horizon_svc");
    check_probe("cpu_clock_hz", snap.cpu_clock_hz, "horizon_svc");
    check_probe("gpu_clock_hz", snap.gpu_clock_hz, "horizon_svc");
    check_probe("emc_clock_hz", snap.emc_clock_hz, "horizon_svc");
    check_probe("soc_temp_mc", snap.soc_temp_mc, "horizon_svc");
    check_probe("pcb_temp_mc", snap.pcb_temp_mc, "horizon_svc");
    if (!snap.vulkan_available && snap.vk_init_result != 0) {
        errors.push_back(StructuredError{
            "vulkan",
            std::to_string(snap.vk_init_result),
            "OunceVK initialization unavailable",
            "vkCreateInstance",
        });
    }
}

}  // namespace

PlatformHooks default_platform_hooks() {
    PlatformHooks hooks{};
#if defined(KAIBENCH_TARGET_NS2)
    hooks.now_ns = []() -> std::uint64_t {
        const std::uint64_t freq = static_cast<std::uint64_t>(armGetSystemTickFreq());
        const std::uint64_t ticks = static_cast<std::uint64_t>(armGetSystemTick());
        if (freq == 0ULL) {
            return host_steady_now_ns();
        }
        // Pure uint64_t split avoids overflow and non-standard __int128 under -Wpedantic.
        const std::uint64_t secs = ticks / freq;
        const std::uint64_t rem = ticks % freq;
        return secs * 1000000000ULL + (rem * 1000000000ULL) / freq;
    };
    hooks.tick_freq_hz = []() -> std::uint64_t {
        return static_cast<std::uint64_t>(armGetSystemTickFreq());
    };
    hooks.timing_method = "arm_cntpct";
    hooks.pin_current_thread = [](std::int32_t core_id) -> PinResult {
        if (core_id < 0 || core_id >= 32) {
            return PinResult{true, false, 0U, "Core ID out of 32-bit affinity mask range"};
        }
        const u32 mask = 1U << static_cast<u32>(core_id);
        const Result rc = svcSetThreadCoreMask(CUR_THREAD_HANDLE, core_id, mask);
        if (R_FAILED(rc)) {
            return PinResult{true, false, static_cast<std::uint32_t>(rc), "svcSetThreadCoreMask failed"};
        }
        return PinResult{true, true, 0U, ""};
    };
    hooks.current_processor_id = []() -> std::uint32_t {
        return static_cast<std::uint32_t>(svcGetCurrentProcessorNumber());
    };
#else
    hooks.now_ns = host_steady_now_ns;
    hooks.tick_freq_hz = []() -> std::uint64_t { return 1000000000ULL; };
    hooks.timing_method = "steady_clock";
    hooks.pin_current_thread = [](std::int32_t) -> PinResult {
        return PinResult{false, false, 0U, "Host scheduler (no svcSetThreadCoreMask)"};
    };
    hooks.current_processor_id = []() -> std::uint32_t { return 0U; };
#endif
    return hooks;
}

std::vector<std::int32_t> extract_permitted_cores(const platform::SystemProbeSnapshot& snap) {
    std::vector<std::int32_t> cores;
    if (snap.allowed_core_mask.ok() && *snap.allowed_core_mask.value != 0ULL) {
        const std::uint64_t mask = *snap.allowed_core_mask.value;
        for (std::int32_t bit = 0; bit < 64; ++bit) {
            if (((mask >> static_cast<unsigned>(bit)) & 1ULL) != 0ULL) {
                cores.push_back(bit);
            }
        }
        return cores;
    }

#if !defined(KAIBENCH_TARGET_NS2)
    const unsigned hc = std::thread::hardware_concurrency();
    const unsigned count = (hc > 0U && hc <= 16U) ? hc : (hc > 16U ? 8U : 1U);
    for (unsigned i = 0U; i < count; ++i) {
        cores.push_back(static_cast<std::int32_t>(i));
    }
#else
    cores.push_back(0);
#endif
    return cores;
}

std::optional<std::uint64_t> compute_available_memory_bytes(
    const platform::SystemProbeSnapshot& snap) {
    std::optional<std::uint64_t> avail;
    if (snap.total_memory_bytes.ok() && snap.used_memory_bytes.ok()) {
        const std::uint64_t tot = *snap.total_memory_bytes.value;
        const std::uint64_t used = *snap.used_memory_bytes.value;
        avail = (tot > used) ? (tot - used) : 0ULL;
    }
    if (snap.allocator_free_bytes.ok()) {
        if (avail.has_value()) {
            avail = std::min(*avail, *snap.allocator_free_bytes.value);
        } else {
            avail = *snap.allocator_free_bytes.value;
        }
    }
    if (!avail.has_value() && snap.heap_override_size_bytes.ok()) {
        avail = *snap.heap_override_size_bytes.value;
    }
    return avail;
}

BenchmarkRunner::~BenchmarkRunner() {
    request_cancel();
    wait();
}

bool BenchmarkRunner::start(const RunConfig& config,
                            const platform::SystemProbeSnapshot& initial_probes,
                            PlatformHooks hooks) {
    if (running_.load(std::memory_order_acquire)) {
        return false;
    }
    if (worker_.joinable()) {
        worker_.join();
    }

    cancel_requested_.store(false, std::memory_order_release);
    in_timed_slice_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);

    {
        std::lock_guard<std::mutex> lk(mtx_);
        progress_ = RunnerProgress{};
        progress_.state = RunnerState::Preflight;
        progress_.profile = config.profile;
        progress_.status_detail = "Initializing preflight...";
    }

    worker_ = std::thread(&BenchmarkRunner::execute_run, this, config, initial_probes, std::move(hooks));
    return true;
}

void BenchmarkRunner::request_cancel() noexcept {
    cancel_requested_.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lk(mtx_);
    progress_.cancel_requested = true;
}

RunnerProgress BenchmarkRunner::snapshot_progress() const {
    std::lock_guard<std::mutex> lk(mtx_);
    RunnerProgress copy = progress_;
    copy.in_timed_slice = in_timed_slice_.load(std::memory_order_acquire);
    copy.cancel_requested = cancel_requested_.load(std::memory_order_acquire);
    return copy;
}

void BenchmarkRunner::wait() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

BenchmarkReport BenchmarkRunner::latest_report() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return latest_report_;
}

void BenchmarkRunner::execute_run(RunConfig config,
                                  platform::SystemProbeSnapshot initial_probes,
                                  PlatformHooks hooks) {
    if (!hooks.now_ns) {
        hooks.now_ns = host_steady_now_ns;
    }
    if (hooks.timing_method.empty()) {
        hooks.timing_method = "steady_clock";
    }

    const std::uint64_t seq = g_run_sequence.fetch_add(1ULL, std::memory_order_relaxed) + 1ULL;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        ++run_counter_;
    }

    const std::vector<std::int32_t> permitted_cores = extract_permitted_cores(initial_probes);
    const std::vector<CpuWorkloadOps> suite =
        hooks.build_suite
            ? hooks.build_suite(config.profile, permitted_cores)
            : build_suite_for_config(config.suite, config.profile, permitted_cores, hooks.gpu_backend);

    const std::string resolved_dir =
        config.report_dir.empty() ? report::default_report_directory() : config.report_dir;

    BenchmarkReport rep{};
    rep.schema_version = "1.0";
    rep.run_id = config.run_id_override.empty()
                     ? build_run_id(seq, resolved_dir, config.persist_to_disk)
                     : config.run_id_override;
    rep.suite = config.suite;
    rep.profile = config.profile;
    capture_wall_utc(rep.created_at_utc, rep.created_at_epoch_s);
    rep.started_at_ns = hooks.now_ns();
    rep.build_info = collect_build_info();
    if (config.suite == "memory") {
        rep.build_info.workload_catalog_version = "mem-v1.0";
    } else if (config.suite == "gpu") {
        rep.build_info.workload_catalog_version = "gpu-v1.0";
    } else if (config.suite == "full") {
        rep.build_info.workload_catalog_version = "cpu-v1.0+mem-v1.0+gpu-v1.0";
    }
    rep.probes = initial_probes;
    rep.environment = build_environment_info(initial_probes, permitted_cores);
    append_probe_errors(initial_probes, rep.errors);

    std::uint32_t total_steps = 0U;
    for (const auto& w : suite) {
        total_steps += w.spec.warmup_count + w.spec.sample_count;
    }

    auto set_progress = [&](RunnerState st,
                            const WorkloadSpec* spec,
                            std::uint32_t completed_steps,
                            std::uint32_t sample_idx,
                            std::string detail) {
        std::lock_guard<std::mutex> lk(mtx_);
        progress_.state = st;
        progress_.profile = config.profile;
        progress_.completed_steps = completed_steps;
        progress_.total_steps = total_steps;
        if (spec != nullptr) {
            progress_.current_test_id = spec->test_id;
            progress_.current_test_name = spec->display_name;
            progress_.total_samples = spec->sample_count;
        }
        progress_.current_sample = sample_idx;
        progress_.status_detail = std::move(detail);
    };

    const std::optional<std::uint64_t> available_mem =
        hooks.override_available_bytes.has_value()
            ? hooks.override_available_bytes
            : compute_available_memory_bytes(initial_probes);

    std::uint32_t completed_steps = 0U;
    bool cancelled = false;
    bool suite_aborted = false;
    StructuredError suite_abort_error{};
    std::uint32_t completed_subtests = 0U;
    std::uint32_t failed_or_skipped_subtests = 0U;

    for (const auto& w : suite) {
        const WorkloadSpec& spec = w.spec;
        const std::string subtest_suite =
            spec.suite.empty() ? (config.suite.empty() ? "cpu" : config.suite) : spec.suite;

        if (cancel_requested_.load(std::memory_order_acquire)) {
            cancelled = true;
            WorkloadResult cr{};
            cr.test_id = spec.test_id;
            cr.display_name = spec.display_name;
            cr.suite = subtest_suite;
            cr.workload_version = spec.workload_version;
            cr.dataset_digest = spec.dataset_digest;
            cr.resolution = spec.resolution;
            cr.precision = spec.precision;
            cr.backend = spec.backend;
            cr.timing_method = hooks.timing_method;
            cr.profile = config.profile;
            cr.workload_mode = spec.workload_mode;
            cr.thread_count = spec.thread_count;
            cr.comparable = false;
            cr.status = SubtestStatus::Cancelled;
            cr.required_bytes = spec.required_bytes;
            cr.available_bytes = available_mem;
            cr.memory_meta = spec.memory_meta;
            cr.graphics_meta = spec.graphics_meta;
            cr.metrics.unit = spec.unit;
            cr.metrics.work_unit = spec.work_unit;
            cr.error = StructuredError{"runner", "CANCELLED", "Cancelled by user", spec.test_id};
            rep.errors.push_back(*cr.error);
            rep.results.push_back(std::move(cr));
            break;
        }

        if (suite_aborted) {
            WorkloadResult ar{};
            ar.test_id = spec.test_id;
            ar.display_name = spec.display_name;
            ar.suite = subtest_suite;
            ar.workload_version = spec.workload_version;
            ar.dataset_digest = spec.dataset_digest;
            ar.resolution = spec.resolution;
            ar.precision = spec.precision;
            ar.backend = spec.backend;
            ar.timing_method = hooks.timing_method;
            ar.profile = config.profile;
            ar.workload_mode = spec.workload_mode;
            ar.thread_count = spec.thread_count;
            ar.comparable = false;
            ar.status = SubtestStatus::Failed;
            ar.required_bytes = spec.required_bytes;
            ar.available_bytes = available_mem;
            ar.graphics_meta = spec.graphics_meta;
            ar.metrics.unit = spec.unit;
            ar.metrics.work_unit = spec.work_unit;
            ar.error = StructuredError{
                suite_abort_error.domain,
                suite_abort_error.code,
                "Stopped after fatal error: " + suite_abort_error.reason,
                spec.test_id,
            };
            rep.errors.push_back(*ar.error);
            rep.results.push_back(std::move(ar));
            ++failed_or_skipped_subtests;
            completed_steps += spec.warmup_count + spec.sample_count;
            continue;
        }

        set_progress(RunnerState::Preflight, &spec, completed_steps, 0U, "Preflight: " + spec.display_name);

        WorkloadResult res{};
        res.test_id = spec.test_id;
        res.display_name = spec.display_name;
        res.suite = subtest_suite;
        res.workload_version = spec.workload_version;
        res.dataset_digest = spec.dataset_digest;
        res.resolution = spec.resolution;
        res.precision = spec.precision;
        res.backend = spec.backend;
        res.timing_method = hooks.timing_method;
        res.profile = config.profile;
        res.workload_mode = spec.workload_mode;
        res.thread_count = spec.thread_count;
        res.required_bytes = spec.required_bytes;
        res.available_bytes = available_mem;
        res.memory_meta = spec.memory_meta;
        res.graphics_meta = spec.graphics_meta;
        res.metrics.unit = spec.unit;
        res.metrics.work_unit = spec.work_unit;
        res.metrics.warmup_count = spec.warmup_count;

        // Low-memory preflight check
        if (available_mem.has_value()) {
            const std::uint64_t safe_ceiling =
                (*available_mem > hooks.safety_margin_bytes)
                    ? (*available_mem - hooks.safety_margin_bytes)
                    : 0ULL;
            if (spec.required_bytes > safe_ceiling) {
                res.status = SubtestStatus::SkippedInsufficientMemory;
                res.comparable = false;
                res.error = StructuredError{
                    "runner",
                    "SKIPPED_INSUFFICIENT_MEMORY",
                    "Required " + std::to_string(spec.required_bytes) +
                        " bytes exceeds safe ceiling (" + std::to_string(safe_ceiling) +
                        " bytes; available=" + std::to_string(*available_mem) + ")",
                    spec.test_id,
                };
                rep.errors.push_back(*res.error);
                rep.results.push_back(std::move(res));
                ++failed_or_skipped_subtests;
                completed_steps += spec.warmup_count + spec.sample_count;
                continue;
            }
        }

        // Prepare deterministic dataset outside timed windows
        std::string prep_err;
        std::unique_ptr<PreparedWorkload> prepared = w.prepare ? w.prepare(prep_err) : nullptr;
        if (!prepared) {
            res.status = SubtestStatus::Failed;
            res.comparable = false;
            res.error = StructuredError{
                "runner",
                "PREPARE_FAILED",
                prep_err.empty() ? "Failed to prepare workload dataset" : prep_err,
                spec.test_id,
            };
            rep.errors.push_back(*res.error);
            rep.results.push_back(std::move(res));
            ++failed_or_skipped_subtests;
            completed_steps += spec.warmup_count + spec.sample_count;
            continue;
        }

        // Target core(s) & affinity setup (CPU suite only)
        std::vector<std::int32_t> target_cores;
        if (subtest_suite == "cpu") {
            for (std::uint32_t t = 0; t < spec.thread_count; ++t) {
                target_cores.push_back(permitted_cores.empty()
                                           ? static_cast<std::int32_t>(t)
                                           : permitted_cores[t % permitted_cores.size()]);
            }
            res.affinity.pin_requested = true;
            res.affinity.target_cores = target_cores;
            if (spec.thread_count == 1U && !target_cores.empty()) {
                res.target_core = target_cores[0];
                if (hooks.pin_current_thread) {
                    const PinResult pr = hooks.pin_current_thread(target_cores[0]);
                    res.affinity.pin_succeeded = pr.succeeded;
                    if (pr.pin_supported && !pr.succeeded) {
                        res.affinity.error = StructuredError{
                            "horizon_svc",
                            pr.raw_result != 0U ? platform::format_hex32(pr.raw_result) : "AFFINITY_FAILED",
                            pr.error_reason,
                            spec.test_id,
                        };
                        rep.errors.push_back(*res.affinity.error);
                    }
                }
            } else {
                res.affinity.pin_succeeded = true;
            }
        }

        std::mutex aff_mtx;
        auto worker_pin_fn = [&](std::int32_t core,
                                 std::uint32_t& cpu_before,
                                 std::uint32_t& cpu_after,
                                 bool& pin_ok,
                                 StructuredError& pin_err) {
            pin_ok = false;
            if (hooks.pin_current_thread) {
                const PinResult pr = hooks.pin_current_thread(core);
                pin_ok = pr.succeeded;
                if (pr.pin_supported && !pr.succeeded) {
                    pin_err = StructuredError{
                        "horizon_svc",
                        pr.raw_result != 0U ? platform::format_hex32(pr.raw_result) : "AFFINITY_FAILED",
                        pr.error_reason,
                        spec.test_id,
                    };
                    std::lock_guard<std::mutex> lk(aff_mtx);
                    res.affinity.pin_succeeded = false;
                    if (!res.affinity.error.has_value()) {
                        res.affinity.error = pin_err;
                    }
                }
            }
            cpu_before = hooks.current_processor_id ? hooks.current_processor_id() : 0U;
            cpu_after = cpu_before;
            std::lock_guard<std::mutex> lk(aff_mtx);
            push_unique_u32(res.affinity.observed_cores, cpu_before);
            if (pin_ok && static_cast<std::int32_t>(cpu_before) != core) {
                res.affinity.migrated = true;
            }
        };

        // Warmup slices
        bool warmup_failed = false;
        bool warmup_unsupported = false;
        bool warmup_insufficient_mem = false;
        StructuredError warmup_err{};
        for (std::uint32_t wu = 0; wu < spec.warmup_count; ++wu) {
            if (cancel_requested_.load(std::memory_order_acquire)) {
                cancelled = true;
                break;
            }
            set_progress(RunnerState::Warmup,
                         &spec,
                         completed_steps,
                         0U,
                         "Warmup " + std::to_string(wu + 1U) + "/" + std::to_string(spec.warmup_count));
            in_timed_slice_.store(true, std::memory_order_release);
            SliceExecution wu_exec = w.run_slice(*prepared, target_cores, worker_pin_fn, cancel_requested_);
            in_timed_slice_.store(false, std::memory_order_release);
            if (!wu_exec.timing_method.empty()) {
                res.timing_method = wu_exec.timing_method;
            }
            if (!wu_exec.ok) {
                if (cancel_requested_.load(std::memory_order_acquire)) {
                    cancelled = true;
                    break;
                }
                warmup_insufficient_mem = wu_exec.is_insufficient_memory;
                if (warmup_insufficient_mem) {
                    if (wu_exec.required_bytes > 0ULL) {
                        res.required_bytes = wu_exec.required_bytes;
                    }
                    if (wu_exec.available_bytes.has_value()) {
                        res.available_bytes = wu_exec.available_bytes;
                    }
                }
                warmup_unsupported = wu_exec.is_unsupported;
                warmup_failed = !wu_exec.is_unsupported && !wu_exec.is_insufficient_memory;
                warmup_err = wu_exec.error.has_value()
                                 ? *wu_exec.error
                                 : StructuredError{
                                       "runner",
                                       wu_exec.is_insufficient_memory
                                           ? "SKIPPED_INSUFFICIENT_MEMORY"
                                           : (wu_exec.is_unsupported ? "UNSUPPORTED" : "SLICE_FAILED"),
                                       wu_exec.error_reason.empty() ? "Warmup slice failed"
                                                                    : wu_exec.error_reason,
                                       spec.test_id,
                                   };
                if (wu_exec.abort_suite) {
                    suite_aborted = true;
                    suite_abort_error = warmup_err;
                }
                break;
            }
            ++completed_steps;
        }

        if (cancelled || cancel_requested_.load(std::memory_order_acquire)) {
            cancelled = true;
            res.status = SubtestStatus::Cancelled;
            res.comparable = false;
            res.error = StructuredError{"runner", "CANCELLED", "Cancelled during warmup", spec.test_id};
            rep.errors.push_back(*res.error);
            rep.results.push_back(std::move(res));
            break;
        }

        if (warmup_insufficient_mem || warmup_unsupported || warmup_failed) {
            res.status = warmup_insufficient_mem
                             ? SubtestStatus::SkippedInsufficientMemory
                             : (warmup_unsupported ? SubtestStatus::Unsupported : SubtestStatus::Failed);
            res.comparable = false;
            res.error = warmup_err;
            rep.errors.push_back(*res.error);
            rep.results.push_back(std::move(res));
            ++failed_or_skipped_subtests;
            completed_steps += spec.sample_count;
            continue;
        }

        // Calibrate empty/control loop overhead (e.g., for pointer-chase latency subtraction)
        bool has_control_calibration = false;
        std::uint64_t control_loop_ns = 0ULL;
        if (w.run_control_slice) {
            std::vector<std::uint64_t> ctrl_durs;
            ctrl_durs.reserve(3U);
            for (int ct = 0; ct < 3; ++ct) {
                if (cancel_requested_.load(std::memory_order_acquire)) {
                    cancelled = true;
                    break;
                }
                const std::uint64_t tc0 = hooks.now_ns();
                (void)w.run_control_slice(*prepared);
                const std::uint64_t tc1 = hooks.now_ns();
                ctrl_durs.push_back((tc1 > tc0) ? (tc1 - tc0) : 0ULL);
            }
            if (cancelled) {
                res.status = SubtestStatus::Cancelled;
                res.comparable = false;
                res.error = StructuredError{"runner", "CANCELLED", "Cancelled during calibration", spec.test_id};
                rep.errors.push_back(*res.error);
                rep.results.push_back(std::move(res));
                break;
            }
            std::sort(ctrl_durs.begin(), ctrl_durs.end());
            control_loop_ns = ctrl_durs[ctrl_durs.size() / 2U];
            has_control_calibration = true;
        }

        // Timed measurement slices
        SliceExecution last_exec{};
        bool slice_failed = false;
        bool slice_unsupported = false;
        bool slice_insufficient_mem = false;
        StructuredError slice_err{};
        for (std::uint32_t s = 0; s < spec.sample_count; ++s) {
            if (cancel_requested_.load(std::memory_order_acquire)) {
                cancelled = true;
                break;
            }
            set_progress(RunnerState::Measure,
                         &spec,
                         completed_steps,
                         s + 1U,
                         "Measuring sample " + std::to_string(s + 1U) + "/" +
                             std::to_string(spec.sample_count));

            const std::uint32_t cpu_b =
                (subtest_suite == "cpu" && hooks.current_processor_id) ? hooks.current_processor_id() : 0U;

            in_timed_slice_.store(true, std::memory_order_release);
            const std::uint64_t t0 = hooks.now_ns();
            SliceExecution exec = w.run_slice(*prepared, target_cores, worker_pin_fn, cancel_requested_);
            const std::uint64_t t1 = hooks.now_ns();
            in_timed_slice_.store(false, std::memory_order_release);

            const std::uint32_t cpu_a =
                (subtest_suite == "cpu" && hooks.current_processor_id) ? hooks.current_processor_id() : 0U;

            if (!exec.timing_method.empty()) {
                res.timing_method = exec.timing_method;
            }

            if (subtest_suite == "cpu" && spec.thread_count == 1U) {
                push_unique_u32(res.affinity.observed_cores, cpu_b);
                push_unique_u32(res.affinity.observed_cores, cpu_a);
                if (cpu_b != cpu_a ||
                    (res.affinity.pin_succeeded && res.target_core.has_value() &&
                     static_cast<std::int32_t>(cpu_b) != *res.target_core)) {
                    res.affinity.migrated = true;
                }
            }

            if (cancel_requested_.load(std::memory_order_acquire)) {
                cancelled = true;
                break;
            }
            if (!exec.ok) {
                slice_insufficient_mem = exec.is_insufficient_memory;
                if (slice_insufficient_mem) {
                    if (exec.required_bytes > 0ULL) {
                        res.required_bytes = exec.required_bytes;
                    }
                    if (exec.available_bytes.has_value()) {
                        res.available_bytes = exec.available_bytes;
                    }
                }
                slice_unsupported = exec.is_unsupported;
                slice_failed = !exec.is_unsupported && !exec.is_insufficient_memory;
                slice_err = exec.error.has_value()
                                ? *exec.error
                                : StructuredError{
                                      "runner",
                                      exec.is_insufficient_memory
                                          ? "SKIPPED_INSUFFICIENT_MEMORY"
                                          : (exec.is_unsupported ? "UNSUPPORTED" : "SLICE_FAILED"),
                                      exec.error_reason.empty() ? "Workload slice failed"
                                                                : exec.error_reason,
                                      spec.test_id,
                                  };
                if (exec.abort_suite) {
                    suite_aborted = true;
                    suite_abort_error = slice_err;
                }
                last_exec = std::move(exec);
                break;
            }

            const std::uint64_t raw_dt_ns =
                exec.measured_duration_ns.has_value()
                    ? ((*exec.measured_duration_ns > 0ULL) ? *exec.measured_duration_ns : 1ULL)
                    : ((t1 > t0) ? (t1 - t0) : 1ULL);
            if (has_control_calibration) {
                const std::uint64_t net_dt_ns =
                    (raw_dt_ns > control_loop_ns) ? (raw_dt_ns - control_loop_ns) : 0ULL;
                const auto metric_val =
                    compute_latency_ns_per_step(raw_dt_ns, control_loop_ns, exec.work_completed);
                res.raw_samples.push_back(
                    SampleRecord{net_dt_ns, metric_val, cpu_b, cpu_a, raw_dt_ns, control_loop_ns, std::nullopt, {}});
            } else {
                const auto metric_val = compute_metric_value(exec.work_completed, raw_dt_ns, spec.unit);
                res.raw_samples.push_back(
                    SampleRecord{raw_dt_ns, metric_val, cpu_b, cpu_a, std::nullopt, std::nullopt,
                                 exec.cpu_submit_ns, exec.frame_durations_ns});
            }
            last_exec = std::move(exec);
            ++completed_steps;
        }

        if (cancelled) {
            res.status = SubtestStatus::Cancelled;
            res.comparable = false;
            res.metrics = aggregate_samples(
                res.raw_samples, spec.work_count, spec.work_unit, spec.unit, spec.warmup_count);
            res.error = StructuredError{"runner", "CANCELLED", "Cancelled during measurement", spec.test_id};
            rep.errors.push_back(*res.error);
            rep.results.push_back(std::move(res));
            break;
        }

        if (slice_insufficient_mem || slice_unsupported || slice_failed) {
            res.status = slice_insufficient_mem
                             ? SubtestStatus::SkippedInsufficientMemory
                             : (slice_unsupported ? SubtestStatus::Unsupported : SubtestStatus::Failed);
            res.comparable = false;
            res.error = slice_err;
            rep.errors.push_back(*res.error);
            rep.results.push_back(std::move(res));
            ++failed_or_skipped_subtests;
            continue;
        }

        // Validate deterministic outputs outside timed window
        set_progress(RunnerState::Validate, &spec, completed_steps, spec.sample_count, "Validating " + spec.display_name);
        res.validation = w.validate ? w.validate(*prepared, last_exec)
                                    : ValidationReport{true, true, "", "", "No validator"};
        res.metrics = aggregate_samples(
            res.raw_samples, spec.work_count, spec.work_unit, spec.unit, spec.warmup_count);

        if (res.memory_meta.has_value()) {
            if (hooks.tick_freq_hz) {
                const std::uint64_t freq = hooks.tick_freq_hz();
                if (freq > 0ULL) {
                    res.memory_meta->min_timer_resolution_ns =
                        std::max<std::uint64_t>(1ULL, 1000000000ULL / freq);
                }
            }
            if (has_control_calibration) {
                res.memory_meta->control_loop_ns = control_loop_ns;
                res.memory_meta->net_median_batch_ns = res.metrics.median_duration_ns;
                std::vector<std::uint64_t> raw_durs;
                for (const auto& sr : res.raw_samples) {
                    if (sr.raw_duration_ns.has_value()) {
                        raw_durs.push_back(*sr.raw_duration_ns);
                    }
                }
                if (!raw_durs.empty()) {
                    std::sort(raw_durs.begin(), raw_durs.end());
                    const std::size_t rn = raw_durs.size();
                    res.memory_meta->raw_median_batch_ns =
                        (rn % 2U == 1U) ? raw_durs[rn / 2U]
                                        : (raw_durs[rn / 2U - 1U] + raw_durs[rn / 2U]) / 2ULL;
                }
            }
        }

        if (res.graphics_meta.has_value()) {
            if (!last_exec.color_format.empty()) {
                res.graphics_meta->color_format = last_exec.color_format;
            }
            if (!last_exec.depth_format.empty() && res.graphics_meta->depth_format != "NONE") {
                res.graphics_meta->depth_format = last_exec.depth_format;
            }
            std::vector<std::uint64_t> all_frames;
            std::vector<std::uint64_t> cpu_submits;
            std::uint64_t total_frame_gpu_ns = 0ULL;
            for (const auto& sr : res.raw_samples) {
                for (const std::uint64_t fns : sr.frame_durations_ns) {
                    all_frames.push_back(fns);
                    total_frame_gpu_ns += fns;
                }
                if (sr.cpu_submit_ns.has_value()) {
                    cpu_submits.push_back(*sr.cpu_submit_ns);
                }
            }
            res.graphics_meta->completed_frames = static_cast<std::uint64_t>(all_frames.size());
            res.graphics_meta->median_frame_ns = compute_percentile_u64(all_frames, 50.0);
            res.graphics_meta->p95_frame_ns = compute_percentile_u64(all_frames, 95.0);
            res.graphics_meta->p99_frame_ns = compute_percentile_u64(all_frames, 99.0);
            res.graphics_meta->gpu_exec_median_ns = res.graphics_meta->median_frame_ns;
            res.graphics_meta->cpu_submit_median_ns = compute_percentile_u64(cpu_submits, 50.0);
            if (res.graphics_meta->median_frame_ns.has_value()) {
                res.graphics_meta->median_frame_ms =
                    static_cast<double>(*res.graphics_meta->median_frame_ns) / 1e6;
            }
            if (!all_frames.empty() && total_frame_gpu_ns > 0ULL) {
                res.graphics_meta->mean_fps =
                    static_cast<double>(all_frames.size()) /
                    (static_cast<double>(total_frame_gpu_ns) * 1e-9);
            }
        }

        if (!res.validation.passed) {
            res.status = SubtestStatus::Failed;
            res.comparable = false;
            res.error = StructuredError{
                "validation",
                "VALIDATION_MISMATCH",
                res.validation.detail.empty() ? "Output checksum validation failed" : res.validation.detail,
                spec.test_id,
            };
            rep.errors.push_back(*res.error);
            ++failed_or_skipped_subtests;
        } else {
            res.status = SubtestStatus::Completed;
            res.comparable = true;
            ++completed_subtests;
        }

        rep.results.push_back(std::move(res));
    }

    // Compute multi-core scaling ratios relative to 1T in the same scaling group
    std::map<std::string, double> baseline_1t;
    for (std::size_t i = 0; i < suite.size() && i < rep.results.size(); ++i) {
        if (!suite[i].spec.scaling_group.empty() && rep.results[i].thread_count == 1U &&
            rep.results[i].status == SubtestStatus::Completed &&
            rep.results[i].metrics.median_value.has_value() &&
            *rep.results[i].metrics.median_value > 0.0) {
            baseline_1t[suite[i].spec.scaling_group] = *rep.results[i].metrics.median_value;
        }
    }
    for (std::size_t i = 0; i < suite.size() && i < rep.results.size(); ++i) {
        if (!suite[i].spec.scaling_group.empty() &&
            rep.results[i].status == SubtestStatus::Completed &&
            rep.results[i].metrics.median_value.has_value()) {
            const auto it = baseline_1t.find(suite[i].spec.scaling_group);
            if (it != baseline_1t.end() && it->second > 0.0) {
                rep.results[i].scaling_ratio = *rep.results[i].metrics.median_value / it->second;
            }
        }
    }

    // Infer memory cache/DRAM transitions separately from raw observations
    {
        std::vector<LatencySweepPoint> sweep_points;
        for (const auto& r : rep.results) {
            if (r.suite == "memory" && r.memory_meta.has_value() &&
                r.memory_meta->access_pattern == "dependent_random_chase") {
                sweep_points.push_back(LatencySweepPoint{
                    r.memory_meta->working_set_bytes,
                    r.metrics.median_value.value_or(0.0),
                    r.status,
                });
            }
        }
        if (!sweep_points.empty()) {
            rep.inferences = infer_cache_transitions(sweep_points);
        }
    }

    // Post-run environment change check (invalidate comparability if mode switched mid-run)
    if (hooks.refresh_probes) {
        const auto post_probes = hooks.refresh_probes();
        const auto post_op = post_probes.operation_mode.ok() ? *post_probes.operation_mode.value
                                                             : platform::OperationMode::Unknown;
        const auto post_pm = post_probes.performance_mode.ok() ? *post_probes.performance_mode.value
                                                               : platform::PerformanceMode::Unknown;
        if (post_op != rep.environment.operation_mode) {
            rep.environment.environment_changed = true;
            rep.environment.environment_change_notes.push_back("Operation mode changed during run");
        }
        if (post_pm != rep.environment.performance_mode) {
            rep.environment.environment_changed = true;
            rep.environment.environment_change_notes.push_back("Performance mode changed during run");
        }
        if (rep.environment.environment_changed) {
            for (auto& r : rep.results) {
                r.comparable = false;
            }
        }
    }

    rep.finished_at_ns = hooks.now_ns();

    if (cancelled) {
        rep.status = RunStatus::Cancelled;
    } else if (completed_subtests > 0U && failed_or_skipped_subtests == 0U) {
        rep.status = RunStatus::Completed;
    } else if (completed_subtests > 0U) {
        rep.status = RunStatus::Partial;
    } else {
        rep.status = RunStatus::Failed;
    }

    std::string report_path;
    if (config.persist_to_disk) {
        set_progress(RunnerState::Persist, nullptr, completed_steps, 0U, "Saving JSON v1 report...");
        const std::string dir =
            config.report_dir.empty() ? report::default_report_directory() : config.report_dir;
        const report::WriteReportResult wr = report::write_report_atomic(dir, rep);
        if (wr.ok) {
            report_path = wr.final_path;
        } else {
            rep.errors.push_back(wr.error);
        }
    }

    RunnerState final_state = RunnerState::Completed;
    if (rep.status == RunStatus::Cancelled) {
        final_state = RunnerState::Cancelled;
    } else if (rep.status == RunStatus::Failed) {
        final_state = RunnerState::Error;
    }

    {
        std::lock_guard<std::mutex> lk(mtx_);
        latest_report_ = rep;
        progress_.state = final_state;
        progress_.completed_steps = completed_steps;
        progress_.total_steps = total_steps;
        progress_.last_report_path = report_path;
        progress_.status_detail =
            (final_state == RunnerState::Cancelled)
                ? "Cancelled (partial report saved)"
                : (final_state == RunnerState::Error ? "Failed" : "Completed");
    }

    running_.store(false, std::memory_order_release);
}

}  // namespace kaibench::bench
