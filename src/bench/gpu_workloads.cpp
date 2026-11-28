#include "bench/gpu_workloads.hpp"
#include "compiled_shaders.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace kaibench::bench {

namespace {

using namespace kaibench::gpu;

StructuredError to_structured_error(const VulkanErrorRecord& vk_err, const std::string& fallback_ctx) {
    return StructuredError{
        vk_err.domain.empty() ? "vulkan" : vk_err.domain,
        vk_err.code.empty() ? format_vk_result(vk_err.vk_result) : vk_err.code,
        vk_err.reason,
        vk_err.context.empty() ? fallback_ctx : vk_err.context,
    };
}

struct GpuPreparedState : PreparedWorkload {
    std::shared_ptr<IGpuComputeBackend> backend{};
    GpuDispatchParams dispatch{};
    std::vector<std::uint8_t> input_bytes{};
    std::vector<std::uint8_t> last_output_bytes{};
    std::string expected_summary{};
    std::uint64_t work_count{0};
    bool unavailable{false};
    std::optional<StructuredError> unsupported_error{};
};

std::string format_digest_with_spv(std::string_view spv_sha256, const char* tag) {
    return std::string("spv:") + std::string(spv_sha256.substr(0, 16)) + ":" + tag;
}

std::string format_fp_value(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.6f", v);
    return std::string(buf);
}

SliceExecution run_gpu_dispatch_slice(PreparedWorkload& base,
                                      const std::atomic<bool>& cancel_flag) {
    auto& state = static_cast<GpuPreparedState&>(base);
    if (state.unavailable) {
        return SliceExecution{
            false,
            0ULL,
            "",
            state.unsupported_error ? state.unsupported_error->reason : "Vulkan unavailable",
            std::nullopt,
            state.backend ? state.backend->capabilities().recommended_timing_method : "wall_clock_fence",
            state.unsupported_error,
            false,
            true,
        };
    }

    if (state.backend->is_device_lost()) {
        return SliceExecution{
            false,
            0ULL,
            "",
            "Stopped after VK_ERROR_DEVICE_LOST",
            std::nullopt,
            state.backend->capabilities().recommended_timing_method,
            StructuredError{
                "vulkan",
                format_vk_result(-4),
                "Vulkan device lost",
                state.dispatch.test_id,
            },
            true,
            false,
        };
    }

    state.last_output_bytes.clear();
    const GpuDispatchResult dres = state.backend->dispatch_compute(
        state.dispatch, state.input_bytes, state.last_output_bytes, cancel_flag);

    if (!dres.ok) {
        StructuredError err = dres.error.has_value()
                                  ? to_structured_error(*dres.error, state.dispatch.test_id)
                                  : StructuredError{
                                        "vulkan",
                                        format_vk_result(dres.vk_result),
                                        dres.timed_out ? "Vulkan fence wait timed out"
                                                       : "Vulkan dispatch failed",
                                        state.dispatch.test_id,
                                    };
        return SliceExecution{
            false,
            0ULL,
            "",
            err.reason,
            std::nullopt,
            dres.timing_method,
            err,
            dres.device_lost,
            dres.unsupported,
        };
    }

    return SliceExecution{
        true,
        state.work_count,
        "gpu_dispatch_ok",
        "",
        dres.duration_ns,
        dres.timing_method,
        std::nullopt,
        false,
        false,
    };
}

CpuWorkloadOps make_fp32_workload(RunProfile profile, std::shared_ptr<IGpuComputeBackend> backend) {
    const std::uint32_t elements = (profile == RunProfile::Quick) ? 131072U : 524288U;
    const std::uint32_t iterations = (profile == RunProfile::Quick) ? 128U : 512U;
    constexpr float kScale = 0.9990234375f;  // 1023/1024 exact binary
    constexpr float kBias = 0.0009765625f;   // 1/1024 exact binary
    // 2 fma(vec4) per iteration = 8 FMAs = 16 FLOPs per element per iteration.
    const std::uint64_t work_flops =
        static_cast<std::uint64_t>(elements) * static_cast<std::uint64_t>(iterations) * 16ULL;

    CpuWorkloadOps op{};
    op.spec = WorkloadSpec{
        "gpu.compute.fp32.fma",
        "GPU Compute FP32 FMA",
        "1.0",
        format_digest_with_spv(shaders::kFmaFp32SpvSha256, profile == RunProfile::Quick ? "q1" : "s1"),
        "fp32",
        "vulkan_ouncevk",
        "offscreen_compute",
        "GFLOP/s",
        "flops",
        1U,
        profile == RunProfile::Quick ? 1U : 2U,
        profile == RunProfile::Quick ? 3U : 5U,
        static_cast<std::uint64_t>(elements) * sizeof(float) * 3ULL,
        work_flops,
        "",
        "gpu",
    };

    op.prepare = [backend, spec = op.spec, elements, iterations, work_flops](std::string&) {
        auto st = std::make_unique<GpuPreparedState>();
        st->backend = backend;
        st->work_count = work_flops;
        st->dispatch = GpuDispatchParams{
            GpuKernelKind::Fp32Fma,
            spec.test_id,
            shaders::kFmaFp32SpvWords.data(),
            shaders::kFmaFp32SpvWords.size(),
            std::string(shaders::kFmaFp32SpvSha256),
            64U,
            elements,
            iterations,
            kScale,
            kBias,
            1U,
            500'000'000ULL,
        };
        const auto& caps = backend->capabilities();
        if (!caps.available) {
            st->unavailable = true;
            st->unsupported_error = caps.fatal_error.has_value()
                                        ? to_structured_error(*caps.fatal_error, spec.test_id)
                                        : StructuredError{
                                              "vulkan",
                                              format_vk_result(caps.init_result != 0 ? caps.init_result : -3),
                                              "Vulkan context unavailable (no CPU fallback)",
                                              spec.test_id,
                                          };
            return st;
        }
        st->input_bytes.resize(static_cast<std::size_t>(elements) * sizeof(float));
        auto* in_f = reinterpret_cast<float*>(st->input_bytes.data());
        for (std::uint32_t i = 0U; i < elements; ++i) {
            in_f[i] = static_cast<float>(i % 64U) * 0.03125f;
        }
        return st;
    };

    op.run_slice = [](PreparedWorkload& base,
                      const std::vector<std::int32_t>&,
                      const std::function<void(std::int32_t, std::uint32_t&, std::uint32_t&, bool&, StructuredError&)>&,
                      const std::atomic<bool>& cancel_flag) {
        return run_gpu_dispatch_slice(base, cancel_flag);
    };

    op.validate = [elements, iterations](const PreparedWorkload& base,
                                         const SliceExecution&) -> ValidationReport {
        const auto& st = static_cast<const GpuPreparedState&>(base);
        const std::size_t expected_bytes = static_cast<std::size_t>(elements) * sizeof(float);
        if (st.last_output_bytes.size() != expected_bytes) {
            return ValidationReport{true, false, "len=" + std::to_string(expected_bytes),
                                    "len=" + std::to_string(st.last_output_bytes.size()),
                                    "Output buffer length mismatch"};
        }
        const auto* in_f = reinterpret_cast<const float*>(st.input_bytes.data());
        const auto* out_f = reinterpret_cast<const float*>(st.last_output_bytes.data());
        // Deterministic spot + full stride check outside timed window
        double max_abs_err = 0.0;
        std::size_t worst_idx = 0U;
        for (std::uint32_t i = 0U; i < elements; ++i) {
            const float out_v = out_f[i];
            if (!std::isfinite(out_v)) {
                return ValidationReport{true, false, "finite", "non-finite",
                                        "Non-finite FP32 output at index " + std::to_string(i)};
            }
            if ((i < 64U) || ((i & 255U) == 0U) || (i + 1U == elements)) {
                const float exp_v = reference_fma_fp32_element(in_f[i], iterations, kScale, kBias);
                const double err = std::abs(static_cast<double>(out_v) - static_cast<double>(exp_v));
                if (err > max_abs_err) {
                    max_abs_err = err;
                    worst_idx = i;
                }
            }
        }
        const bool ok = max_abs_err <= 1e-3;
        return ValidationReport{
            true,
            ok,
            format_fp_value(reference_fma_fp32_element(in_f[worst_idx], iterations, kScale, kBias)),
            format_fp_value(out_f[worst_idx]),
            ok ? ("FP32 FMA verified (max_err=" + format_fp_value(max_abs_err) + ")")
               : ("FP32 FMA mismatch at idx=" + std::to_string(worst_idx) +
                  " err=" + format_fp_value(max_abs_err)),
        };
    };

    return op;
}

CpuWorkloadOps make_fp16_workload(RunProfile profile, std::shared_ptr<IGpuComputeBackend> backend) {
    const std::uint32_t elements = (profile == RunProfile::Quick) ? 262144U : 1048576U;
    const std::uint32_t iterations = (profile == RunProfile::Quick) ? 128U : 512U;
    constexpr float kScale = 0.9375f;
    constexpr float kBias = 0.0625f;
    const std::uint64_t work_flops =
        static_cast<std::uint64_t>(elements) * static_cast<std::uint64_t>(iterations) * 16ULL;

    CpuWorkloadOps op{};
    op.spec = WorkloadSpec{
        "gpu.compute.fp16.fma",
        "GPU Compute FP16 FMA",
        "1.0",
        format_digest_with_spv(shaders::kFmaFp16SpvSha256, profile == RunProfile::Quick ? "q1" : "s1"),
        "fp16",
        "vulkan_ouncevk",
        "offscreen_compute",
        "GFLOP/s",
        "flops",
        1U,
        profile == RunProfile::Quick ? 1U : 2U,
        profile == RunProfile::Quick ? 3U : 5U,
        static_cast<std::uint64_t>(elements) * sizeof(std::uint16_t) * 3ULL,
        work_flops,
        "",
        "gpu",
    };

    op.prepare = [backend, spec = op.spec, elements, iterations, work_flops](std::string&) {
        auto st = std::make_unique<GpuPreparedState>();
        st->backend = backend;
        st->work_count = work_flops;
        st->dispatch = GpuDispatchParams{
            GpuKernelKind::Fp16Fma,
            spec.test_id,
            shaders::kFmaFp16SpvWords.data(),
            shaders::kFmaFp16SpvWords.size(),
            std::string(shaders::kFmaFp16SpvSha256),
            64U,
            elements,
            iterations,
            kScale,
            kBias,
            1U,
            500'000'000ULL,
        };
        const auto& caps = backend->capabilities();
        if (!caps.available) {
            st->unavailable = true;
            st->unsupported_error = caps.fatal_error.has_value()
                                        ? to_structured_error(*caps.fatal_error, spec.test_id)
                                        : StructuredError{
                                              "vulkan",
                                              format_vk_result(caps.init_result != 0 ? caps.init_result : -3),
                                              "Vulkan context unavailable (no CPU fallback)",
                                              spec.test_id,
                                          };
            return st;
        }
        if (!(caps.features.shader_float16 && caps.features.storage_buffer_16bit_access)) {
            st->unavailable = true;
            st->unsupported_error = StructuredError{
                "vulkan",
                format_vk_result(-8),
                "FP16 compute gated: requires shaderFloat16 and storageBuffer16BitAccess",
                spec.test_id,
            };
            return st;
        }
        st->input_bytes.resize(static_cast<std::size_t>(elements) * sizeof(std::uint16_t));
        auto* in_h = reinterpret_cast<std::uint16_t*>(st->input_bytes.data());
        for (std::uint32_t i = 0U; i < elements; ++i) {
            in_h[i] = float32_to_fp16_bits(static_cast<float>(i % 32U) * 0.0625f);
        }
        return st;
    };

    op.run_slice = [](PreparedWorkload& base,
                      const std::vector<std::int32_t>&,
                      const std::function<void(std::int32_t, std::uint32_t&, std::uint32_t&, bool&, StructuredError&)>&,
                      const std::atomic<bool>& cancel_flag) {
        return run_gpu_dispatch_slice(base, cancel_flag);
    };

    op.validate = [elements, iterations](const PreparedWorkload& base,
                                         const SliceExecution&) -> ValidationReport {
        const auto& st = static_cast<const GpuPreparedState&>(base);
        const std::size_t expected_bytes = static_cast<std::size_t>(elements) * sizeof(std::uint16_t);
        if (st.last_output_bytes.size() != expected_bytes) {
            return ValidationReport{true, false, "len=" + std::to_string(expected_bytes),
                                    "len=" + std::to_string(st.last_output_bytes.size()),
                                    "FP16 output buffer length mismatch"};
        }
        const auto* in_h = reinterpret_cast<const std::uint16_t*>(st.input_bytes.data());
        const auto* out_h = reinterpret_cast<const std::uint16_t*>(st.last_output_bytes.data());
        double max_abs_err = 0.0;
        std::size_t worst_idx = 0U;
        for (std::uint32_t i = 0U; i < elements; ++i) {
            const float out_v = fp16_bits_to_float32(out_h[i]);
            if (!std::isfinite(out_v)) {
                return ValidationReport{true, false, "finite", "non-finite",
                                        "Non-finite FP16 output at index " + std::to_string(i)};
            }
            if ((i < 64U) || ((i & 511U) == 0U) || (i + 1U == elements)) {
                const float in_v = fp16_bits_to_float32(in_h[i]);
                const float exp_v = reference_fma_fp16_element(in_v, iterations, kScale, kBias);
                const double err = std::abs(static_cast<double>(out_v) - static_cast<double>(exp_v));
                if (err > max_abs_err) {
                    max_abs_err = err;
                    worst_idx = i;
                }
            }
        }
        const bool ok = max_abs_err <= 0.05;
        return ValidationReport{
            true,
            ok,
            format_fp_value(reference_fma_fp16_element(
                fp16_bits_to_float32(in_h[worst_idx]), iterations, kScale, kBias)),
            format_fp_value(fp16_bits_to_float32(out_h[worst_idx])),
            ok ? ("FP16 FMA verified (max_err=" + format_fp_value(max_abs_err) + ")")
               : ("FP16 FMA mismatch at idx=" + std::to_string(worst_idx) +
                  " err=" + format_fp_value(max_abs_err)),
        };
    };

    return op;
}

CpuWorkloadOps make_buffer_bandwidth_workload(RunProfile profile,
                                              std::shared_ptr<IGpuComputeBackend> backend) {
    // 16 MiB (Quick) or 32 MiB (Standard) per buffer; 2 device-local + 1 staging = 48 MiB / 96 MiB required.
    const std::uint32_t vec4_count = (profile == RunProfile::Quick) ? 1048576U : 2097152U;
    const std::uint32_t passes = (profile == RunProfile::Quick) ? 4U : 8U;
    constexpr float kBias = 0.25f;
    const std::uint64_t buffer_bytes = static_cast<std::uint64_t>(vec4_count) * 16ULL;
    // Each pass reads buffer_bytes and writes buffer_bytes across device-local memory.
    const std::uint64_t work_bytes = buffer_bytes * 2ULL * static_cast<std::uint64_t>(passes);

    CpuWorkloadOps op{};
    op.spec = WorkloadSpec{
        "gpu.bandwidth.buffer",
        "GPU Buffer Bandwidth",
        "1.0",
        format_digest_with_spv(shaders::kBufferBwSpvSha256, profile == RunProfile::Quick ? "q1" : "s1"),
        "fp32_vec4",
        "vulkan_ouncevk",
        "offscreen_compute",
        "MiB/s",
        "bytes",
        1U,
        profile == RunProfile::Quick ? 1U : 2U,
        profile == RunProfile::Quick ? 3U : 5U,
        buffer_bytes * 3ULL,
        work_bytes,
        "",
        "gpu",
    };

    op.prepare = [backend, spec = op.spec, vec4_count, passes, buffer_bytes, work_bytes](std::string&) {
        auto st = std::make_unique<GpuPreparedState>();
        st->backend = backend;
        st->work_count = work_bytes;
        st->dispatch = GpuDispatchParams{
            GpuKernelKind::BufferBandwidth,
            spec.test_id,
            shaders::kBufferBwSpvWords.data(),
            shaders::kBufferBwSpvWords.size(),
            std::string(shaders::kBufferBwSpvSha256),
            64U,
            vec4_count,
            0U,
            0.0f,
            kBias,
            passes,
            500'000'000ULL,
        };
        const auto& caps = backend->capabilities();
        if (!caps.available) {
            st->unavailable = true;
            st->unsupported_error = caps.fatal_error.has_value()
                                        ? to_structured_error(*caps.fatal_error, spec.test_id)
                                        : StructuredError{
                                              "vulkan",
                                              format_vk_result(caps.init_result != 0 ? caps.init_result : -3),
                                              "Vulkan context unavailable (no CPU fallback)",
                                              spec.test_id,
                                          };
            return st;
        }
        st->input_bytes.resize(static_cast<std::size_t>(buffer_bytes));
        auto* in_f = reinterpret_cast<float*>(st->input_bytes.data());
        const std::size_t float_count = static_cast<std::size_t>(vec4_count) * 4U;
        for (std::size_t i = 0U; i < float_count; ++i) {
            in_f[i] = static_cast<float>(i & 255U) * 0.125f;
        }
        return st;
    };

    op.run_slice = [](PreparedWorkload& base,
                      const std::vector<std::int32_t>&,
                      const std::function<void(std::int32_t, std::uint32_t&, std::uint32_t&, bool&, StructuredError&)>&,
                      const std::atomic<bool>& cancel_flag) {
        return run_gpu_dispatch_slice(base, cancel_flag);
    };

    op.validate = [vec4_count, passes, buffer_bytes](const PreparedWorkload& base,
                                                      const SliceExecution&) -> ValidationReport {
        const auto& st = static_cast<const GpuPreparedState&>(base);
        if (st.last_output_bytes.size() != static_cast<std::size_t>(buffer_bytes)) {
            return ValidationReport{true, false, "len=" + std::to_string(buffer_bytes),
                                    "len=" + std::to_string(st.last_output_bytes.size()),
                                    "Buffer bandwidth output size mismatch"};
        }
        const auto* in_f = reinterpret_cast<const float*>(st.input_bytes.data());
        const auto* out_f = reinterpret_cast<const float*>(st.last_output_bytes.data());
        const std::size_t float_count = static_cast<std::size_t>(vec4_count) * 4U;
        const float expected_delta = kBias * static_cast<float>(passes);
        double max_err = 0.0;
        std::size_t worst_idx = 0U;
        for (std::size_t i = 0U; i < float_count; ++i) {
            const float exp_v = in_f[i] + expected_delta;
            const float out_v = out_f[i];
            if (!std::isfinite(out_v)) {
                return ValidationReport{true, false, "finite", "non-finite",
                                        "Non-finite bandwidth buffer element"};
            }
            const double err = std::abs(static_cast<double>(out_v) - static_cast<double>(exp_v));
            if (err > max_err) {
                max_err = err;
                worst_idx = i;
            }
        }
        const bool ok = max_err <= 1e-4;
        return ValidationReport{
            true,
            ok,
            format_fp_value(in_f[worst_idx] + expected_delta),
            format_fp_value(out_f[worst_idx]),
            ok ? ("Buffer bandwidth verified (" + std::to_string(passes) + " passes)")
               : ("Buffer mismatch at float idx=" + std::to_string(worst_idx)),
        };
    };

    return op;
}

}  // namespace

std::vector<CpuWorkloadOps> build_p0_gpu_suite(RunProfile profile,
                                               std::shared_ptr<gpu::IGpuComputeBackend> backend) {
    if (!backend) {
        backend = create_default_gpu_backend(probe_default_vulkan_capabilities());
    }
    std::vector<CpuWorkloadOps> suite;
    suite.reserve(3U);
    suite.push_back(make_fp32_workload(profile, backend));
    suite.push_back(make_fp16_workload(profile, backend));
    suite.push_back(make_buffer_bandwidth_workload(profile, backend));
    return suite;
}

std::string comparability_group_key(const WorkloadResult& r) {
    return r.test_id + "|" +
           r.workload_version + "|" +
           r.dataset_digest + "|" +
           r.resolution.value_or("none") + "|" +
           r.precision + "|" +
           r.backend + "|" +
           r.timing_method + "|" +
           run_profile_id(r.profile) + "|" +
           r.workload_mode;
}

bool are_workloads_comparable(const WorkloadResult& a, const WorkloadResult& b) {
    if (!a.comparable || !b.comparable) {
        return false;
    }
    if (a.status != SubtestStatus::Completed || b.status != SubtestStatus::Completed) {
        return false;
    }
    return comparability_group_key(a) == comparability_group_key(b);
}

float reference_fma_fp32_element(float a,
                                 std::uint32_t iterations,
                                 float scale,
                                 float bias) {
    float v[4] = {a, a + 0.125f, a + 0.25f, a + 0.375f};
    const float b1[4] = {bias, bias + 0.0009765625f, bias + 0.001953125f, bias + 0.0029296875f};
    const float b2[4] = {
        bias * 1.5f,
        bias * 1.5f + 0.0009765625f,
        bias * 1.5f + 0.001953125f,
        bias * 1.5f + 0.0029296875f,
    };
    const float neg_scale = -scale;
    for (std::uint32_t i = 0U; i < iterations; ++i) {
        for (int k = 0; k < 4; ++k) {
            v[k] = std::fmaf(v[k], scale, b1[k]);
            v[k] = std::fmaf(v[k], neg_scale, b2[k]);
        }
    }
    return (v[0] + v[1]) + (v[2] + v[3]);
}

std::uint16_t float32_to_fp16_bits(float v) noexcept {
    std::uint32_t bits = 0U;
    std::memcpy(&bits, &v, sizeof(bits));
    const std::uint32_t sign = (bits >> 16U) & 0x8000U;
    const std::int32_t exp = static_cast<std::int32_t>((bits >> 23U) & 0xFFU) - 127;
    std::uint32_t mant = bits & 0x7FFFFFU;

    if (exp == 128) {  // Inf / NaN
        return static_cast<std::uint16_t>(sign | 0x7C00U | (mant != 0U ? 0x0200U : 0U));
    }
    if (exp > 15) {  // Overflow -> Inf
        return static_cast<std::uint16_t>(sign | 0x7C00U);
    }
    if (exp >= -14) {  // Normal binary16
        const std::uint32_t half_exp = static_cast<std::uint32_t>(exp + 15) << 10U;
        const std::uint32_t round_bit = (mant >> 12U) & 1U;
        const std::uint32_t sticky = (mant & 0xFFFU) != 0U ? 1U : 0U;
        std::uint32_t res = sign | half_exp | (mant >> 13U);
        if (round_bit != 0U && (sticky != 0U || (res & 1U) != 0U)) {
            ++res;
        }
        return static_cast<std::uint16_t>(res);
    }
    if (exp >= -24) {  // Subnormal binary16
        mant |= 0x800000U;
        const std::uint32_t shift = static_cast<std::uint32_t>(-14 - exp + 13);
        const std::uint32_t sub = mant >> shift;
        return static_cast<std::uint16_t>(sign | sub);
    }
    return static_cast<std::uint16_t>(sign);
}

float fp16_bits_to_float32(std::uint16_t h) noexcept {
    const std::uint32_t sign = static_cast<std::uint32_t>(h & 0x8000U) << 16U;
    const std::uint32_t exp = (h >> 10U) & 0x1FU;
    const std::uint32_t mant = h & 0x03FFU;
    std::uint32_t out = 0U;
    if (exp == 0U) {
        if (mant == 0U) {
            out = sign;
        } else {
            // Normalize subnormal
            std::uint32_t m = mant;
            std::uint32_t e = 127U - 14U;
            while ((m & 0x0400U) == 0U) {
                m <<= 1U;
                --e;
            }
            m &= 0x03FFU;
            out = sign | (e << 23U) | (m << 13U);
        }
    } else if (exp == 0x1FU) {
        out = sign | 0x7F800000U | (mant << 13U);
    } else {
        out = sign | ((exp + (127U - 15U)) << 23U) | (mant << 13U);
    }
    float f = 0.0f;
    std::memcpy(&f, &out, sizeof(f));
    return f;
}

float reference_fma_fp16_element(float a,
                                 std::uint32_t iterations,
                                 float scale,
                                 float bias) {
    auto to_f16 = [](float x) { return fp16_bits_to_float32(float32_to_fp16_bits(x)); };
    const float ah = to_f16(a);
    const float s = to_f16(scale);
    const float ns = to_f16(-s);
    const float b = to_f16(bias);
    float v[4] = {ah, to_f16(ah + 0.125f), to_f16(ah + 0.25f), to_f16(ah + 0.375f)};
    const float b1[4] = {b, to_f16(b + 0.0625f), to_f16(b + 0.125f), to_f16(b + 0.1875f)};
    const float b2[4] = {
        to_f16(b * 1.5f),
        to_f16(b * 1.5f + 0.0625f),
        to_f16(b * 1.5f + 0.125f),
        to_f16(b * 1.5f + 0.1875f),
    };
    for (std::uint32_t i = 0U; i < iterations; ++i) {
        for (int k = 0; k < 4; ++k) {
            v[k] = to_f16(std::fmaf(v[k], s, b1[k]));
            v[k] = to_f16(std::fmaf(v[k], ns, b2[k]));
        }
    }
    return to_f16(to_f16(v[0] + v[1]) + to_f16(v[2] + v[3]));
}

}  // namespace kaibench::bench
