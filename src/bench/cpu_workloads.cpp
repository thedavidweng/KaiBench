#include "bench/cpu_workloads.hpp"

#include <zstd.h>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace kaibench::bench {

namespace {

// Reusable C++20 thread barrier compatible with both AppleClang and devkitA64 GCC 15.2.0.
class ReusableBarrier {
public:
    explicit ReusableBarrier(std::size_t count) noexcept : threshold_(count), count_(count) {}

    void arrive_and_wait() {
        std::unique_lock<std::mutex> lock(mtx_);
        const std::size_t gen = generation_;
        if (--count_ == 0U) {
            ++generation_;
            count_ = threshold_;
            cv_.notify_all();
        } else {
            cv_.wait(lock, [this, gen] { return gen != generation_; });
        }
    }

private:
    std::mutex mtx_{};
    std::condition_variable cv_{};
    std::size_t threshold_{1};
    std::size_t count_{1};
    std::size_t generation_{0};
};

// --- FIPS 180-4 SHA-256 implementation ---
constexpr std::array<std::uint32_t, 64> kSha256K = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U,
    0xab1c5ed5U, 0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU,
    0x9bdc06a7U, 0xc19bf174U, 0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU,
    0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU, 0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU,
    0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U, 0xa2bfe8a1U, 0xa81a664bU,
    0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U, 0x19a4c116U,
    0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U,
    0xc67178f2U,
};

inline std::uint32_t rotr32(std::uint32_t x, unsigned n) noexcept {
    return (x >> n) | (x << (32U - n));
}

inline std::uint64_t rotl64(std::uint64_t x, unsigned n) noexcept {
    return (x << n) | (x >> (64U - n));
}

std::array<std::uint8_t, 32> sha256_raw(const std::uint8_t* data, std::size_t len) {
    std::array<std::uint32_t, 8> h = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
    };

    auto process_block = [&](const std::uint8_t* block) {
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16; ++i) {
            w[i] = (static_cast<std::uint32_t>(block[i * 4U]) << 24U) |
                   (static_cast<std::uint32_t>(block[i * 4U + 1U]) << 16U) |
                   (static_cast<std::uint32_t>(block[i * 4U + 2U]) << 8U) |
                   static_cast<std::uint32_t>(block[i * 4U + 3U]);
        }
        for (std::size_t i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr32(w[i - 15U], 7U) ^ rotr32(w[i - 15U], 18U) ^ (w[i - 15U] >> 3U);
            const std::uint32_t s1 = rotr32(w[i - 2U], 17U) ^ rotr32(w[i - 2U], 19U) ^ (w[i - 2U] >> 10U);
            w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (std::size_t i = 0; i < 64; ++i) {
            const std::uint32_t S1 = rotr32(e, 6U) ^ rotr32(e, 11U) ^ rotr32(e, 25U);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = hh + S1 + ch + kSha256K[i] + w[i];
            const std::uint32_t S0 = rotr32(a, 2U) ^ rotr32(a, 13U) ^ rotr32(a, 22U);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = S0 + maj;
            hh = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    };

    const std::size_t full_blocks = len / 64U;
    for (std::size_t b = 0; b < full_blocks; ++b) {
        process_block(data + b * 64U);
    }

    std::array<std::uint8_t, 128> tail{};
    const std::size_t rem = len % 64U;
    if (rem > 0U && data != nullptr) {
        std::memcpy(tail.data(), data + full_blocks * 64U, rem);
    }
    tail[rem] = 0x80U;
    const std::size_t padded_len = (rem < 56U) ? 64U : 128U;
    const std::uint64_t bit_len = static_cast<std::uint64_t>(len) * 8ULL;
    for (std::size_t i = 0; i < 8; ++i) {
        tail[padded_len - 8U + i] = static_cast<std::uint8_t>((bit_len >> ((7U - i) * 8U)) & 0xFFU);
    }
    process_block(tail.data());
    if (padded_len == 128U) {
        process_block(tail.data() + 64U);
    }

    std::array<std::uint8_t, 32> digest{};
    for (std::size_t i = 0; i < 8; ++i) {
        digest[i * 4U] = static_cast<std::uint8_t>((h[i] >> 24U) & 0xFFU);
        digest[i * 4U + 1U] = static_cast<std::uint8_t>((h[i] >> 16U) & 0xFFU);
        digest[i * 4U + 2U] = static_cast<std::uint8_t>((h[i] >> 8U) & 0xFFU);
        digest[i * 4U + 3U] = static_cast<std::uint8_t>(h[i] & 0xFFU);
    }
    return digest;
}

std::string bytes_to_hex(const std::uint8_t* data, std::size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(len * 2U);
    for (std::size_t i = 0; i < len; ++i) {
        out[i * 2U] = kHex[(data[i] >> 4U) & 0x0FU];
        out[i * 2U + 1U] = kHex[data[i] & 0x0FU];
    }
    return out;
}

std::string u64_to_hex(std::uint64_t v) {
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(v));
    return std::string(buf);
}

// --- Workload kernels (noinline to preserve loop structure & defeat DCE) ---

[[gnu::noinline]] std::uint64_t kernel_integer_alu(std::uint64_t seed,
                                                   std::uint32_t iterations) noexcept {
    std::uint64_t a = seed ^ 0x9e3779b97f4a7c15ULL;
    std::uint64_t b = seed ^ 0xbf58476d1ce4e5b9ULL;
    std::uint64_t c = seed ^ 0x94d049bb133111ebULL;
    std::uint64_t d = seed ^ 0x2545f4914f6cdd1dULL;

    for (std::uint32_t i = 0; i < iterations; ++i) {
        a = rotl64(a + 0x9e3779b97f4a7c15ULL, 13U) * 0xbf58476d1ce4e5b9ULL;
        b = rotl64(b ^ a, 27U) + 0x94d049bb133111ebULL;
        c = (c * 0x2545f4914f6cdd1dULL) ^ rotl64(b, 19U);
        d = rotl64(d + c, 31U) ^ (a >> 7U);
        a ^= d;
    }
    return a ^ b ^ c ^ d;
}

[[gnu::noinline]] double kernel_fp32_scalar(std::uint32_t iterations, float seed_offset) noexcept {
    std::array<float, 8> acc = {
        1.01f + seed_offset, 1.03f, 1.05f, 1.07f, 1.09f, 1.11f, 1.13f, 1.15f,
    };
    const std::array<float, 8> add = {
        0.00011f, 0.00013f, 0.00017f, 0.00019f, 0.00023f, 0.00029f, 0.00031f, 0.00037f,
    };
    constexpr float kMul = 0.9999000f;

    for (std::uint32_t i = 0; i < iterations; ++i) {
        for (std::size_t k = 0; k < 8; ++k) {
            acc[k] = acc[k] * kMul + add[k];
        }
    }
    double sum = 0.0;
    for (float v : acc) {
        sum += static_cast<double>(v);
    }
    return sum;
}

[[gnu::noinline]] double kernel_fp64_scalar(std::uint32_t iterations, double seed_offset) noexcept {
    std::array<double, 8> acc = {
        1.01 + seed_offset, 1.03, 1.05, 1.07, 1.09, 1.11, 1.13, 1.15,
    };
    const std::array<double, 8> add = {
        0.00011, 0.00013, 0.00017, 0.00019, 0.00023, 0.00029, 0.00031, 0.00037,
    };
    constexpr double kMul = 0.9999000;

    for (std::uint32_t i = 0; i < iterations; ++i) {
        for (std::size_t k = 0; k < 8; ++k) {
            acc[k] = acc[k] * kMul + add[k];
        }
    }
    double sum = 0.0;
    for (double v : acc) {
        sum += v;
    }
    return sum;
}

[[gnu::noinline]] double kernel_neon_fp32(std::uint32_t iterations, float seed_offset) noexcept {
#if defined(__aarch64__)
    float32x4_t v0 = {1.01f + seed_offset, 1.02f, 1.03f, 1.04f};
    float32x4_t v1 = {1.05f, 1.06f, 1.07f, 1.08f};
    float32x4_t v2 = {1.09f, 1.10f, 1.11f, 1.12f};
    float32x4_t v3 = {1.13f, 1.14f, 1.15f, 1.16f};
    const float32x4_t mul = vdupq_n_f32(0.9999000f);
    const float32x4_t a0 = {0.00011f, 0.00012f, 0.00013f, 0.00014f};
    const float32x4_t a1 = {0.00015f, 0.00016f, 0.00017f, 0.00018f};
    const float32x4_t a2 = {0.00019f, 0.00020f, 0.00021f, 0.00022f};
    const float32x4_t a3 = {0.00023f, 0.00024f, 0.00025f, 0.00026f};

    for (std::uint32_t i = 0; i < iterations; ++i) {
        v0 = vfmaq_f32(a0, v0, mul);
        v1 = vfmaq_f32(a1, v1, mul);
        v2 = vfmaq_f32(a2, v2, mul);
        v3 = vfmaq_f32(a3, v3, mul);
    }
    const float32x4_t sum01 = vaddq_f32(v0, v1);
    const float32x4_t sum23 = vaddq_f32(v2, v3);
    const float32x4_t tot = vaddq_f32(sum01, sum23);
    float lanes[4]{};
    vst1q_f32(lanes, tot);
    return static_cast<double>(lanes[0]) + static_cast<double>(lanes[1]) +
           static_cast<double>(lanes[2]) + static_cast<double>(lanes[3]);
#else
    std::array<float, 16> v = {
        1.01f + seed_offset, 1.02f, 1.03f, 1.04f,
        1.05f, 1.06f, 1.07f, 1.08f,
        1.09f, 1.10f, 1.11f, 1.12f,
        1.13f, 1.14f, 1.15f, 1.16f,
    };
    const std::array<float, 16> a = {
        0.00011f, 0.00012f, 0.00013f, 0.00014f,
        0.00015f, 0.00016f, 0.00017f, 0.00018f,
        0.00019f, 0.00020f, 0.00021f, 0.00022f,
        0.00023f, 0.00024f, 0.00025f, 0.00026f,
    };
    constexpr float kMul = 0.9999000f;
    for (std::uint32_t i = 0; i < iterations; ++i) {
        for (std::size_t k = 0; k < 16; ++k) {
            v[k] = v[k] * kMul + a[k];
        }
    }
    double sum = 0.0;
    for (float x : v) sum += static_cast<double>(x);
    return sum;
#endif
}

[[gnu::noinline]] void kernel_matmul_fp32(const float* a,
                                          const float* b,
                                          float* c,
                                          std::size_t n) noexcept {
    constexpr std::size_t kBlock = 16U;
    std::fill(c, c + n * n, 0.0f);
    for (std::size_t ii = 0; ii < n; ii += kBlock) {
        for (std::size_t kk = 0; kk < n; kk += kBlock) {
            for (std::size_t jj = 0; jj < n; jj += kBlock) {
                const std::size_t i_end = std::min(ii + kBlock, n);
                const std::size_t k_end = std::min(kk + kBlock, n);
                const std::size_t j_end = std::min(jj + kBlock, n);
                for (std::size_t i = ii; i < i_end; ++i) {
                    for (std::size_t k = kk; k < k_end; ++k) {
                        const float aik = a[i * n + k];
                        for (std::size_t j = jj; j < j_end; ++j) {
                            c[i * n + j] += aik * b[k * n + j];
                        }
                    }
                }
            }
        }
    }
}

// --- Prepared state types ---

struct IntegerPrepared : PreparedWorkload {
    std::uint32_t rounds{0};
    std::uint32_t inner_iters{0};
    std::uint64_t expected_xor{0};
};

struct FpPrepared : PreparedWorkload {
    std::uint32_t rounds{0};
    std::uint32_t inner_iters{0};
    double expected_sum{0.0};
    double tolerance{1e-4};
};

struct Sha256Prepared : PreparedWorkload {
    std::vector<std::uint8_t> payload{};
    std::uint32_t rounds{0};
    std::string expected_digest{};
};

struct ZstdPrepared : PreparedWorkload {
    std::vector<std::uint8_t> raw_payload{};
    std::vector<std::uint8_t> ref_compressed{};
    std::vector<std::uint8_t> scratch_out{};
    std::vector<std::uint8_t> verify_buf{};
    std::string expected_sha256{};
    std::uint32_t rounds{0};
    std::size_t last_compressed_size{0};
    std::size_t last_decompressed_size{0};
    ZSTD_CCtx* cctx{nullptr};
    ZSTD_DCtx* dctx{nullptr};

    ~ZstdPrepared() override {
        if (cctx != nullptr) ZSTD_freeCCtx(cctx);
        if (dctx != nullptr) ZSTD_freeDCtx(dctx);
    }
};

struct MatmulPrepared : PreparedWorkload {
    std::size_t n{96};
    std::uint32_t rounds{0};
    std::vector<float> a{};
    std::vector<float> b{};
    std::vector<float> c{};
    std::vector<float> c_ref{};
    double expected_sum{0.0};
};

struct MultiCorePrepared : PreparedWorkload {
    std::uint32_t threads{1};
    std::uint32_t rounds{0};
    std::uint32_t inner_iters{0};
    std::vector<double> expected_worker_sums{};
    double expected_total{0.0};
    std::vector<std::uint64_t> expected_worker_int{};
    std::vector<std::uint8_t> sha_payload{};
    std::string expected_sha_digest{};
};

std::vector<std::uint8_t> build_deterministic_compressible_payload(std::size_t bytes) {
    std::vector<std::uint8_t> buf(bytes);
    static constexpr const char kPattern[] =
        "{\"kaibench\":\"cpu.zstd\",\"node\":0,\"status\":\"OK\",\"sample\":";
    constexpr std::size_t kPatLen = sizeof(kPattern) - 1U;
    std::uint64_t rng = 0x123456789abcdef0ULL;
    std::size_t pos = 0;
    while (pos < bytes) {
        const std::size_t chunk = std::min(kPatLen, bytes - pos);
        std::memcpy(buf.data() + pos, kPattern, chunk);
        pos += chunk;
        for (int k = 0; k < 8 && pos < bytes; ++k) {
            rng ^= rng >> 12U;
            rng ^= rng << 25U;
            rng ^= rng >> 27U;
            buf[pos++] = static_cast<std::uint8_t>('0' + ((rng * 0x2545f4914f6cdd1dULL) % 10ULL));
        }
        if (pos < bytes) buf[pos++] = '}';
        if (pos < bytes) buf[pos++] = '\n';
    }
    return buf;
}

std::vector<std::uint32_t> build_scaling_thread_counts(std::size_t max_cores) {
    std::vector<std::uint32_t> counts;
    if (max_cores == 0U) {
        counts.push_back(1U);
        return counts;
    }
    if (max_cores <= 8U) {
        for (std::size_t c = 1; c <= max_cores; ++c) {
            counts.push_back(static_cast<std::uint32_t>(c));
        }
    } else {
        for (std::size_t c = 1; c < max_cores; c *= 2U) {
            counts.push_back(static_cast<std::uint32_t>(c));
        }
        counts.push_back(static_cast<std::uint32_t>(max_cores));
    }
    return counts;
}

std::string neon_backend_id() {
#if defined(__aarch64__)
    return "neon_aarch64";
#else
    return "portable_simd_fallback";
#endif
}

std::string format_fp_digest(double v) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.9f", v);
    return std::string(buf);
}

using PinFn = std::function<void(std::int32_t, std::uint32_t&, std::uint32_t&, bool&, StructuredError&)>;

}  // namespace

std::string compiled_zstd_version() {
    return ZSTD_versionString();
}

std::string sha256_hex(const std::uint8_t* data, std::size_t len) {
    const auto d = sha256_raw(data, len);
    return bytes_to_hex(d.data(), d.size());
}

ValidationReport validate_digest_match(const std::string& expected,
                                       const std::string& actual,
                                       const std::string& detail) {
    ValidationReport rep{};
    rep.checked = true;
    rep.expected_digest = expected;
    rep.actual_digest = actual;
    rep.passed = (!expected.empty() && expected == actual);
    rep.detail = rep.passed ? detail : ("Mismatch: " + detail);
    return rep;
}

std::vector<CpuWorkloadOps> build_p0_cpu_suite(RunProfile profile,
                                               const std::vector<std::int32_t>& permitted_cores) {
    const std::uint32_t warmups = (profile == RunProfile::Quick) ? 1U : 2U;
    const std::uint32_t samples = (profile == RunProfile::Quick) ? 3U : 5U;
    const std::uint32_t scale = (profile == RunProfile::Quick) ? 1U : 2U;

    const std::size_t max_cores = permitted_cores.empty() ? 1U : permitted_cores.size();
    std::vector<CpuWorkloadOps> suite;

    // 1. Integer ALU (Single-Core)
    {
        constexpr std::uint32_t kRounds = 4U;
        const std::uint32_t inner = 250000U * scale;
        const std::uint64_t ops = static_cast<std::uint64_t>(kRounds) * inner * 12ULL;

        CpuWorkloadOps w{};
        w.spec = WorkloadSpec{
            "cpu.int.single",
            "Integer ALU (1T)",
            "1.0",
            "seed:0x10203040",
            "int64",
            "scalar",
            "single_core",
            "GIOP/s",
            "iops",
            1U,
            warmups,
            samples,
            4096ULL,
            ops,
            "",
        };
        w.prepare = [inner](std::string&) -> std::unique_ptr<PreparedWorkload> {
            auto p = std::make_unique<IntegerPrepared>();
            p->rounds = kRounds;
            p->inner_iters = inner;
            std::uint64_t acc = 0ULL;
            for (std::uint32_t r = 0; r < kRounds; ++r) {
                acc ^= kernel_integer_alu(0x10203040ULL + r, inner);
            }
            p->expected_xor = acc;
            return p;
        };
        w.run_slice = [](PreparedWorkload& base,
                         const std::vector<std::int32_t>&,
                         const PinFn&,
                         const std::atomic<bool>& cancel) -> SliceExecution {
            auto& p = static_cast<IntegerPrepared&>(base);
            SliceExecution ex{};
            std::uint64_t acc = 0ULL;
            for (std::uint32_t r = 0; r < p.rounds; ++r) {
                if (cancel.load(std::memory_order_relaxed)) {
                    ex.error_reason = "Cancelled";
                    return ex;
                }
                acc ^= kernel_integer_alu(0x10203040ULL + r, p.inner_iters);
            }
            ex.ok = true;
            ex.work_completed = static_cast<std::uint64_t>(p.rounds) * p.inner_iters * 12ULL;
            ex.actual_digest = u64_to_hex(acc);
            return ex;
        };
        w.validate = [](const PreparedWorkload& base, const SliceExecution& ex) -> ValidationReport {
            const auto& p = static_cast<const IntegerPrepared&>(base);
            return validate_digest_match(u64_to_hex(p.expected_xor), ex.actual_digest, "64-bit integer checksum");
        };
        suite.push_back(std::move(w));
    }

    // 2. Scalar FP32 (Single-Core)
    {
        constexpr std::uint32_t kRounds = 4U;
        const std::uint32_t inner = 250000U * scale;
        const std::uint64_t flops = static_cast<std::uint64_t>(kRounds) * inner * 16ULL;

        CpuWorkloadOps w{};
        w.spec = WorkloadSpec{
            "cpu.fp32.single",
            "Scalar FP32 FMA (1T)",
            "1.0",
            "fp32-fma-v1",
            "fp32",
            "scalar",
            "single_core",
            "GFLOP/s",
            "flops",
            1U,
            warmups,
            samples,
            4096ULL,
            flops,
            "",
        };
        w.prepare = [inner](std::string&) -> std::unique_ptr<PreparedWorkload> {
            auto p = std::make_unique<FpPrepared>();
            p->rounds = kRounds;
            p->inner_iters = inner;
            p->tolerance = 1e-3;
            double sum = 0.0;
            for (std::uint32_t r = 0; r < kRounds; ++r) {
                sum += kernel_fp32_scalar(inner, static_cast<float>(r) * 0.01f);
            }
            p->expected_sum = sum;
            return p;
        };
        w.run_slice = [](PreparedWorkload& base,
                         const std::vector<std::int32_t>&,
                         const PinFn&,
                         const std::atomic<bool>& cancel) -> SliceExecution {
            auto& p = static_cast<FpPrepared&>(base);
            SliceExecution ex{};
            double sum = 0.0;
            for (std::uint32_t r = 0; r < p.rounds; ++r) {
                if (cancel.load(std::memory_order_relaxed)) {
                    ex.error_reason = "Cancelled";
                    return ex;
                }
                sum += kernel_fp32_scalar(p.inner_iters, static_cast<float>(r) * 0.01f);
            }
            ex.ok = true;
            ex.work_completed = static_cast<std::uint64_t>(p.rounds) * p.inner_iters * 16ULL;
            ex.actual_digest = format_fp_digest(sum);
            return ex;
        };
        w.validate = [](const PreparedWorkload& base, const SliceExecution& ex) -> ValidationReport {
            const auto& p = static_cast<const FpPrepared&>(base);
            ValidationReport rep{};
            rep.checked = true;
            rep.expected_digest = format_fp_digest(p.expected_sum);
            rep.actual_digest = ex.actual_digest;
            char* endp = nullptr;
            const double actual = std::strtod(ex.actual_digest.c_str(), &endp);
            const bool parsed = (endp == ex.actual_digest.c_str() + ex.actual_digest.size()) &&
                                std::isfinite(actual);
            rep.passed = parsed && std::abs(actual - p.expected_sum) <= p.tolerance;
            rep.detail = rep.passed ? "FP32 within tolerance" : "FP32 validation mismatch";
            return rep;
        };
        suite.push_back(std::move(w));
    }

    // 3. Scalar FP64 (Single-Core)
    {
        constexpr std::uint32_t kRounds = 4U;
        const std::uint32_t inner = 250000U * scale;
        const std::uint64_t flops = static_cast<std::uint64_t>(kRounds) * inner * 16ULL;

        CpuWorkloadOps w{};
        w.spec = WorkloadSpec{
            "cpu.fp64.single",
            "Scalar FP64 FMA (1T)",
            "1.0",
            "fp64-fma-v1",
            "fp64",
            "scalar",
            "single_core",
            "GFLOP/s",
            "flops",
            1U,
            warmups,
            samples,
            4096ULL,
            flops,
            "",
        };
        w.prepare = [inner](std::string&) -> std::unique_ptr<PreparedWorkload> {
            auto p = std::make_unique<FpPrepared>();
            p->rounds = kRounds;
            p->inner_iters = inner;
            p->tolerance = 1e-8;
            double sum = 0.0;
            for (std::uint32_t r = 0; r < kRounds; ++r) {
                sum += kernel_fp64_scalar(inner, static_cast<double>(r) * 0.01);
            }
            p->expected_sum = sum;
            return p;
        };
        w.run_slice = [](PreparedWorkload& base,
                         const std::vector<std::int32_t>&,
                         const PinFn&,
                         const std::atomic<bool>& cancel) -> SliceExecution {
            auto& p = static_cast<FpPrepared&>(base);
            SliceExecution ex{};
            double sum = 0.0;
            for (std::uint32_t r = 0; r < p.rounds; ++r) {
                if (cancel.load(std::memory_order_relaxed)) {
                    ex.error_reason = "Cancelled";
                    return ex;
                }
                sum += kernel_fp64_scalar(p.inner_iters, static_cast<double>(r) * 0.01);
            }
            ex.ok = true;
            ex.work_completed = static_cast<std::uint64_t>(p.rounds) * p.inner_iters * 16ULL;
            ex.actual_digest = format_fp_digest(sum);
            return ex;
        };
        w.validate = [](const PreparedWorkload& base, const SliceExecution& ex) -> ValidationReport {
            const auto& p = static_cast<const FpPrepared&>(base);
            ValidationReport rep{};
            rep.checked = true;
            rep.expected_digest = format_fp_digest(p.expected_sum);
            rep.actual_digest = ex.actual_digest;
            char* endp = nullptr;
            const double actual = std::strtod(ex.actual_digest.c_str(), &endp);
            const bool parsed = (endp == ex.actual_digest.c_str() + ex.actual_digest.size()) &&
                                std::isfinite(actual);
            rep.passed = parsed && std::abs(actual - p.expected_sum) <= p.tolerance;
            rep.detail = rep.passed ? "FP64 within tolerance" : "FP64 validation mismatch";
            return rep;
        };
        suite.push_back(std::move(w));
    }

    // 4. NEON SIMD FP32 (Single-Core)
    {
        constexpr std::uint32_t kRounds = 4U;
        const std::uint32_t inner = 250000U * scale;
        const std::uint64_t flops = static_cast<std::uint64_t>(kRounds) * inner * 32ULL;

        CpuWorkloadOps w{};
        w.spec = WorkloadSpec{
            "cpu.neon.single",
            "NEON SIMD FP32 (1T)",
            "1.0",
            "neon-fp32-v1",
            "fp32",
            neon_backend_id(),
            "single_core",
            "GFLOP/s",
            "flops",
            1U,
            warmups,
            samples,
            4096ULL,
            flops,
            "",
        };
        w.prepare = [inner](std::string&) -> std::unique_ptr<PreparedWorkload> {
            auto p = std::make_unique<FpPrepared>();
            p->rounds = kRounds;
            p->inner_iters = inner;
            p->tolerance = 1e-3;
            double sum = 0.0;
            for (std::uint32_t r = 0; r < kRounds; ++r) {
                sum += kernel_neon_fp32(inner, static_cast<float>(r) * 0.01f);
            }
            p->expected_sum = sum;
            return p;
        };
        w.run_slice = [](PreparedWorkload& base,
                         const std::vector<std::int32_t>&,
                         const PinFn&,
                         const std::atomic<bool>& cancel) -> SliceExecution {
            auto& p = static_cast<FpPrepared&>(base);
            SliceExecution ex{};
            double sum = 0.0;
            for (std::uint32_t r = 0; r < p.rounds; ++r) {
                if (cancel.load(std::memory_order_relaxed)) {
                    ex.error_reason = "Cancelled";
                    return ex;
                }
                sum += kernel_neon_fp32(p.inner_iters, static_cast<float>(r) * 0.01f);
            }
            ex.ok = true;
            ex.work_completed = static_cast<std::uint64_t>(p.rounds) * p.inner_iters * 32ULL;
            ex.actual_digest = format_fp_digest(sum);
            return ex;
        };
        w.validate = [](const PreparedWorkload& base, const SliceExecution& ex) -> ValidationReport {
            const auto& p = static_cast<const FpPrepared&>(base);
            ValidationReport rep{};
            rep.checked = true;
            rep.expected_digest = format_fp_digest(p.expected_sum);
            rep.actual_digest = ex.actual_digest;
            char* endp = nullptr;
            const double actual = std::strtod(ex.actual_digest.c_str(), &endp);
            const bool parsed = (endp == ex.actual_digest.c_str() + ex.actual_digest.size()) &&
                                std::isfinite(actual);
            rep.passed = parsed && std::abs(actual - p.expected_sum) <= p.tolerance;
            rep.detail = rep.passed ? "NEON FP32 within tolerance" : "NEON FP32 validation mismatch";
            return rep;
        };
        suite.push_back(std::move(w));
    }

    // 5. SHA-256 (Single-Core)
    {
        constexpr std::size_t kPayloadBytes = 256U * 1024U;
        const std::uint32_t rounds = 4U * scale;
        const std::uint64_t total_bytes = static_cast<std::uint64_t>(kPayloadBytes) * rounds;

        CpuWorkloadOps w{};
        w.spec = WorkloadSpec{
            "cpu.sha256.single",
            "SHA-256 Hash (1T)",
            "1.0",
            "sha256-256k-v1",
            "bytes",
            "scalar_fips180_4",
            "single_core",
            "MiB/s",
            "bytes",
            1U,
            warmups,
            samples,
            kPayloadBytes + 4096ULL,
            total_bytes,
            "",
        };
        w.prepare = [rounds](std::string&) -> std::unique_ptr<PreparedWorkload> {
            auto p = std::make_unique<Sha256Prepared>();
            p->rounds = rounds;
            p->payload = build_deterministic_compressible_payload(256U * 1024U);
            p->expected_digest = sha256_hex(p->payload.data(), p->payload.size());
            return p;
        };
        w.run_slice = [](PreparedWorkload& base,
                         const std::vector<std::int32_t>&,
                         const PinFn&,
                         const std::atomic<bool>& cancel) -> SliceExecution {
            auto& p = static_cast<Sha256Prepared&>(base);
            SliceExecution ex{};
            std::string last;
            bool all_same = true;
            for (std::uint32_t r = 0; r < p.rounds; ++r) {
                if (cancel.load(std::memory_order_relaxed)) {
                    ex.error_reason = "Cancelled";
                    return ex;
                }
                const std::string d = sha256_hex(p.payload.data(), p.payload.size());
                if (r == 0) {
                    last = d;
                } else if (d != last) {
                    all_same = false;
                }
            }
            ex.ok = all_same;
            ex.work_completed = static_cast<std::uint64_t>(p.payload.size()) * p.rounds;
            ex.actual_digest = all_same ? last : "round_mismatch";
            return ex;
        };
        w.validate = [](const PreparedWorkload& base, const SliceExecution& ex) -> ValidationReport {
            const auto& p = static_cast<const Sha256Prepared&>(base);
            return validate_digest_match(p.expected_digest, ex.actual_digest, "SHA-256 reference digest");
        };
        suite.push_back(std::move(w));
    }

    // 6. Zstd Compress (Single-Core)
    {
        constexpr std::size_t kPayloadBytes = 512U * 1024U;
        const std::uint32_t rounds = 2U * scale;
        const std::size_t comp_bound = ZSTD_compressBound(kPayloadBytes);
        const std::uint64_t req_bytes = static_cast<std::uint64_t>(kPayloadBytes * 2U + comp_bound * 2U + 256U * 1024U);

        CpuWorkloadOps w{};
        w.spec = WorkloadSpec{
            "cpu.zstd.compress.single",
            "Zstd Compress L3 (1T)",
            "1.0",
            "zstd-512k-l3-v1",
            "bytes",
            "libzstd",
            "single_core",
            "MiB/s",
            "bytes",
            1U,
            warmups,
            samples,
            req_bytes,
            static_cast<std::uint64_t>(kPayloadBytes) * rounds,
            "",
        };
        w.prepare = [rounds](std::string& err) -> std::unique_ptr<PreparedWorkload> {
            auto p = std::make_unique<ZstdPrepared>();
            p->rounds = rounds;
            p->raw_payload = build_deterministic_compressible_payload(kPayloadBytes);
            p->expected_sha256 = sha256_hex(p->raw_payload.data(), p->raw_payload.size());
            p->cctx = ZSTD_createCCtx();
            p->dctx = ZSTD_createDCtx();
            if (p->cctx == nullptr || p->dctx == nullptr) {
                err = "Failed to allocate ZSTD context";
                return nullptr;
            }
            p->scratch_out.resize(ZSTD_compressBound(kPayloadBytes));
            p->verify_buf.resize(kPayloadBytes);
            return p;
        };
        w.run_slice = [](PreparedWorkload& base,
                         const std::vector<std::int32_t>&,
                         const PinFn&,
                         const std::atomic<bool>& cancel) -> SliceExecution {
            auto& p = static_cast<ZstdPrepared&>(base);
            SliceExecution ex{};
            std::size_t last_csize = 0;
            for (std::uint32_t r = 0; r < p.rounds; ++r) {
                if (cancel.load(std::memory_order_relaxed)) {
                    ex.error_reason = "Cancelled";
                    return ex;
                }
                const std::size_t csz = ZSTD_compressCCtx(p.cctx,
                                                          p.scratch_out.data(),
                                                          p.scratch_out.size(),
                                                          p.raw_payload.data(),
                                                          p.raw_payload.size(),
                                                          3);
                if (ZSTD_isError(csz)) {
                    ex.error_reason = ZSTD_getErrorName(csz);
                    return ex;
                }
                last_csize = csz;
            }
            p.last_compressed_size = last_csize;
            ex.ok = true;
            ex.work_completed = static_cast<std::uint64_t>(p.raw_payload.size()) * p.rounds;
            ex.actual_digest = "compressed_bytes:" + std::to_string(last_csize);
            return ex;
        };
        w.validate = [](const PreparedWorkload& base, const SliceExecution& ex) -> ValidationReport {
            const auto& p = static_cast<const ZstdPrepared&>(base);
            const std::string expected_tag =
                "compressed_bytes:" + std::to_string(p.last_compressed_size);
            if (ex.actual_digest != expected_tag || p.last_compressed_size == 0U) {
                return validate_digest_match(
                    p.expected_sha256, ex.actual_digest, "Zstd lossless round-trip SHA-256");
            }
            // Lossless round-trip validation runs strictly outside the timed slice.
            auto& mut_p = const_cast<ZstdPrepared&>(p);
            const std::size_t dsz = ZSTD_decompressDCtx(mut_p.dctx,
                                                        mut_p.verify_buf.data(),
                                                        mut_p.verify_buf.size(),
                                                        p.scratch_out.data(),
                                                        p.last_compressed_size);
            if (ZSTD_isError(dsz) || dsz != p.raw_payload.size() ||
                std::memcmp(p.verify_buf.data(), p.raw_payload.data(), p.raw_payload.size()) != 0) {
                return validate_digest_match(
                    p.expected_sha256, "roundtrip_mismatch", "Zstd lossless round-trip mismatch");
            }
            const std::string actual_sha =
                sha256_hex(p.verify_buf.data(), p.verify_buf.size());
            return validate_digest_match(
                p.expected_sha256, actual_sha, "Zstd lossless round-trip SHA-256");
        };
        suite.push_back(std::move(w));
    }

    // 7. Zstd Decompress (Single-Core)
    {
        constexpr std::size_t kPayloadBytes = 512U * 1024U;
        const std::uint32_t rounds = 6U * scale;
        const std::size_t comp_bound = ZSTD_compressBound(kPayloadBytes);
        const std::uint64_t req_bytes = static_cast<std::uint64_t>(kPayloadBytes * 2U + comp_bound + 256U * 1024U);

        CpuWorkloadOps w{};
        w.spec = WorkloadSpec{
            "cpu.zstd.decompress.single",
            "Zstd Decompress (1T)",
            "1.0",
            "zstd-512k-l3-v1",
            "bytes",
            "libzstd",
            "single_core",
            "MiB/s",
            "bytes",
            1U,
            warmups,
            samples,
            req_bytes,
            static_cast<std::uint64_t>(kPayloadBytes) * rounds,
            "",
        };
        w.prepare = [rounds](std::string& err) -> std::unique_ptr<PreparedWorkload> {
            auto p = std::make_unique<ZstdPrepared>();
            p->rounds = rounds;
            p->raw_payload = build_deterministic_compressible_payload(kPayloadBytes);
            p->expected_sha256 = sha256_hex(p->raw_payload.data(), p->raw_payload.size());
            p->cctx = ZSTD_createCCtx();
            p->dctx = ZSTD_createDCtx();
            if (p->cctx == nullptr || p->dctx == nullptr) {
                err = "Failed to allocate ZSTD context";
                return nullptr;
            }
            p->ref_compressed.resize(ZSTD_compressBound(kPayloadBytes));
            const std::size_t csz = ZSTD_compressCCtx(p->cctx,
                                                      p->ref_compressed.data(),
                                                      p->ref_compressed.size(),
                                                      p->raw_payload.data(),
                                                      p->raw_payload.size(),
                                                      3);
            if (ZSTD_isError(csz)) {
                err = ZSTD_getErrorName(csz);
                return nullptr;
            }
            p->ref_compressed.resize(csz);
            p->scratch_out.resize(kPayloadBytes);
            return p;
        };
        w.run_slice = [](PreparedWorkload& base,
                         const std::vector<std::int32_t>&,
                         const PinFn&,
                         const std::atomic<bool>& cancel) -> SliceExecution {
            auto& p = static_cast<ZstdPrepared&>(base);
            SliceExecution ex{};
            std::size_t last_dsize = 0;
            for (std::uint32_t r = 0; r < p.rounds; ++r) {
                if (cancel.load(std::memory_order_relaxed)) {
                    ex.error_reason = "Cancelled";
                    return ex;
                }
                const std::size_t dsz = ZSTD_decompressDCtx(p.dctx,
                                                            p.scratch_out.data(),
                                                            p.scratch_out.size(),
                                                            p.ref_compressed.data(),
                                                            p.ref_compressed.size());
                if (ZSTD_isError(dsz) || dsz != p.raw_payload.size()) {
                    ex.error_reason = ZSTD_isError(dsz) ? ZSTD_getErrorName(dsz) : "Unexpected decompressed size";
                    return ex;
                }
                last_dsize = dsz;
            }
            p.last_decompressed_size = last_dsize;
            ex.ok = true;
            ex.work_completed = static_cast<std::uint64_t>(p.raw_payload.size()) * p.rounds;
            ex.actual_digest = "decompressed_bytes:" + std::to_string(last_dsize);
            return ex;
        };
        w.validate = [](const PreparedWorkload& base, const SliceExecution& ex) -> ValidationReport {
            const auto& p = static_cast<const ZstdPrepared&>(base);
            const std::string expected_tag =
                "decompressed_bytes:" + std::to_string(p.raw_payload.size());
            if (ex.actual_digest != expected_tag || p.last_decompressed_size != p.raw_payload.size()) {
                return validate_digest_match(
                    p.expected_sha256, ex.actual_digest, "Zstd decompress lossless SHA-256");
            }
            if (std::memcmp(p.scratch_out.data(), p.raw_payload.data(), p.raw_payload.size()) != 0) {
                return validate_digest_match(
                    p.expected_sha256, "byte_mismatch", "Zstd decompressed bytes differ from source");
            }
            const std::string actual_sha =
                sha256_hex(p.scratch_out.data(), p.scratch_out.size());
            return validate_digest_match(
                p.expected_sha256, actual_sha, "Zstd decompress lossless SHA-256");
        };
        suite.push_back(std::move(w));
    }

    // 8. Blocked FP32 Matmul (Single-Core)
    {
        constexpr std::size_t kN = 96U;
        const std::uint32_t rounds = 4U * scale;
        const std::uint64_t flops_per_mul = 2ULL * kN * kN * kN;
        const std::uint64_t total_flops = flops_per_mul * rounds;
        const std::uint64_t req_bytes = static_cast<std::uint64_t>(kN * kN * sizeof(float) * 4U + 4096U);

        CpuWorkloadOps w{};
        w.spec = WorkloadSpec{
            "cpu.matmul.single",
            "Blocked Matmul FP32 (1T)",
            "1.0",
            "matmul-96x96-v1",
            "fp32",
            "blocked_scalar",
            "single_core",
            "GFLOP/s",
            "flops",
            1U,
            warmups,
            samples,
            req_bytes,
            total_flops,
            "",
        };
        w.prepare = [rounds](std::string&) -> std::unique_ptr<PreparedWorkload> {
            auto p = std::make_unique<MatmulPrepared>();
            p->n = kN;
            p->rounds = rounds;
            p->a.resize(kN * kN);
            p->b.resize(kN * kN);
            p->c.resize(kN * kN, 0.0f);
            p->c_ref.resize(kN * kN, 0.0f);
            for (std::size_t i = 0; i < kN * kN; ++i) {
                p->a[i] = static_cast<float>((i % 17U) + 1U) * 0.01f;
                p->b[i] = static_cast<float>((i % 13U) + 1U) * 0.01f;
            }
            kernel_matmul_fp32(p->a.data(), p->b.data(), p->c_ref.data(), kN);
            double s = 0.0;
            for (float v : p->c_ref) s += static_cast<double>(v);
            p->expected_sum = s;
            return p;
        };
        w.run_slice = [](PreparedWorkload& base,
                         const std::vector<std::int32_t>&,
                         const PinFn&,
                         const std::atomic<bool>& cancel) -> SliceExecution {
            auto& p = static_cast<MatmulPrepared&>(base);
            SliceExecution ex{};
            for (std::uint32_t r = 0; r < p.rounds; ++r) {
                if (cancel.load(std::memory_order_relaxed)) {
                    ex.error_reason = "Cancelled";
                    return ex;
                }
                kernel_matmul_fp32(p.a.data(), p.b.data(), p.c.data(), p.n);
            }
            ex.ok = true;
            ex.work_completed = 2ULL * p.n * p.n * p.n * p.rounds;
            ex.actual_digest = "matmul_ready:" + std::to_string(p.n);
            return ex;
        };
        w.validate = [](const PreparedWorkload& base, const SliceExecution& ex) -> ValidationReport {
            const auto& p = static_cast<const MatmulPrepared&>(base);
            ValidationReport rep{};
            rep.checked = true;
            rep.expected_digest = format_fp_digest(p.expected_sum);
            if (ex.actual_digest != "matmul_ready:" + std::to_string(p.n)) {
                rep.actual_digest = ex.actual_digest;
                rep.passed = false;
                rep.detail = "Matmul execution digest mismatch";
                return rep;
            }
            double max_err = 0.0;
            double sum = 0.0;
            for (std::size_t i = 0; i < p.c.size(); ++i) {
                sum += static_cast<double>(p.c[i]);
                max_err = std::max(max_err, static_cast<double>(std::abs(p.c[i] - p.c_ref[i])));
            }
            rep.actual_digest = format_fp_digest(sum);
            rep.passed = (max_err <= 1e-2) && std::isfinite(sum) &&
                         (std::abs(sum - p.expected_sum) <= 1.0);
            rep.detail = rep.passed ? "Matmul checksum within tolerance" : "Matmul validation mismatch";
            return rep;
        };
        suite.push_back(std::move(w));
    }

    // 9. Multi-Core NEON Scaling across permitted cores (fixed_per_worker)
    const auto scaling_counts = build_scaling_thread_counts(max_cores);
    for (std::uint32_t tc : scaling_counts) {
        constexpr std::uint32_t kRounds = 2U;
        const std::uint32_t inner = 200000U * scale;
        const std::uint64_t flops_per_worker = static_cast<std::uint64_t>(kRounds) * inner * 32ULL;
        const std::uint64_t total_flops = flops_per_worker * tc;

        CpuWorkloadOps w{};
        w.spec = WorkloadSpec{
            "cpu.neon.mt." + std::to_string(tc) + "t",
            "NEON SIMD Scaling (" + std::to_string(tc) + "T)",
            "1.0",
            "neon-fp32-mt-v1",
            "fp32",
            neon_backend_id(),
            "fixed_per_worker",
            "GFLOP/s",
            "flops",
            tc,
            warmups,
            samples,
            static_cast<std::uint64_t>(tc) * 64U * 1024U,
            total_flops,
            "cpu.neon.mt.fixed_per_worker",
        };
        w.prepare = [tc, inner](std::string&) -> std::unique_ptr<PreparedWorkload> {
            auto p = std::make_unique<MultiCorePrepared>();
            p->threads = tc;
            p->rounds = kRounds;
            p->inner_iters = inner;
            p->expected_worker_sums.resize(tc);
            double tot = 0.0;
            for (std::uint32_t t = 0; t < tc; ++t) {
                double ws = 0.0;
                for (std::uint32_t r = 0; r < kRounds; ++r) {
                    ws += kernel_neon_fp32(inner, static_cast<float>(t * kRounds + r) * 0.01f);
                }
                p->expected_worker_sums[t] = ws;
                tot += ws;
            }
            p->expected_total = tot;
            return p;
        };
        w.run_slice = [](PreparedWorkload& base,
                         const std::vector<std::int32_t>& target_cores,
                         const PinFn& pin_fn,
                         const std::atomic<bool>& cancel) -> SliceExecution {
            auto& p = static_cast<MultiCorePrepared&>(base);
            SliceExecution ex{};
            std::vector<double> worker_out(p.threads, 0.0);
            ReusableBarrier barrier(p.threads);
            std::vector<std::thread> workers;
            workers.reserve(p.threads);

            for (std::uint32_t t = 0; t < p.threads; ++t) {
                const std::int32_t core = target_cores.empty()
                                              ? static_cast<std::int32_t>(t)
                                              : target_cores[t % target_cores.size()];
                workers.emplace_back([&, t, core]() {
                    std::uint32_t cpu_b = 0, cpu_a = 0;
                    bool pin_ok = false;
                    StructuredError err{};
                    if (pin_fn) {
                        pin_fn(core, cpu_b, cpu_a, pin_ok, err);
                    }
                    barrier.arrive_and_wait();
                    double ws = 0.0;
                    for (std::uint32_t r = 0; r < p.rounds; ++r) {
                        if (cancel.load(std::memory_order_relaxed)) {
                            return;
                        }
                        ws += kernel_neon_fp32(p.inner_iters,
                                               static_cast<float>(t * p.rounds + r) * 0.01f);
                    }
                    worker_out[t] = ws;
                    barrier.arrive_and_wait();
                });
            }
            for (auto& th : workers) {
                th.join();
            }
            if (cancel.load(std::memory_order_relaxed)) {
                ex.error_reason = "Cancelled";
                return ex;
            }
            double total = 0.0;
            for (double v : worker_out) {
                total += v;
            }
            ex.ok = true;
            ex.work_completed = static_cast<std::uint64_t>(p.threads) * p.rounds * p.inner_iters * 32ULL;
            ex.actual_digest = format_fp_digest(total);
            return ex;
        };
        w.validate = [](const PreparedWorkload& base, const SliceExecution& ex) -> ValidationReport {
            const auto& p = static_cast<const MultiCorePrepared&>(base);
            ValidationReport rep{};
            rep.checked = true;
            rep.expected_digest = format_fp_digest(p.expected_total);
            rep.actual_digest = ex.actual_digest;
            char* endp = nullptr;
            const double actual = std::strtod(ex.actual_digest.c_str(), &endp);
            const bool parsed = (endp == ex.actual_digest.c_str() + ex.actual_digest.size()) &&
                                std::isfinite(actual);
            rep.passed = parsed && std::abs(actual - p.expected_total) <= (1e-2 * p.threads);
            rep.detail = rep.passed ? "Multi-core reduction within tolerance" : "Multi-core reduction mismatch";
            return rep;
        };
        suite.push_back(std::move(w));
    }

    // 10. Multi-Core Integer at max permitted cores
    {
        const std::uint32_t tc = static_cast<std::uint32_t>(max_cores);
        constexpr std::uint32_t kRounds = 2U;
        const std::uint32_t inner = 200000U * scale;
        const std::uint64_t ops = static_cast<std::uint64_t>(tc) * kRounds * inner * 12ULL;

        CpuWorkloadOps w{};
        w.spec = WorkloadSpec{
            "cpu.int.mt.max",
            "Integer ALU (" + std::to_string(tc) + "T Max)",
            "1.0",
            "int-mt-v1",
            "int64",
            "scalar",
            "max_permitted_cores",
            "GIOP/s",
            "iops",
            tc,
            warmups,
            samples,
            static_cast<std::uint64_t>(tc) * 64U * 1024U,
            ops,
            "",
        };
        w.prepare = [tc, inner](std::string&) -> std::unique_ptr<PreparedWorkload> {
            auto p = std::make_unique<MultiCorePrepared>();
            p->threads = tc;
            p->rounds = kRounds;
            p->inner_iters = inner;
            std::uint64_t red = 0ULL;
            for (std::uint32_t t = 0; t < tc; ++t) {
                std::uint64_t wacc = 0ULL;
                for (std::uint32_t r = 0; r < kRounds; ++r) {
                    wacc ^= kernel_integer_alu(0x55AA0000ULL + t * 100ULL + r, inner);
                }
                red ^= rotl64(wacc, t & 63U);
            }
            p->expected_worker_int.push_back(red);
            return p;
        };
        w.run_slice = [](PreparedWorkload& base,
                         const std::vector<std::int32_t>& target_cores,
                         const PinFn& pin_fn,
                         const std::atomic<bool>& cancel) -> SliceExecution {
            auto& p = static_cast<MultiCorePrepared&>(base);
            SliceExecution ex{};
            std::vector<std::uint64_t> out(p.threads, 0ULL);
            ReusableBarrier barrier(p.threads);
            std::vector<std::thread> workers;
            workers.reserve(p.threads);
            for (std::uint32_t t = 0; t < p.threads; ++t) {
                const std::int32_t core = target_cores.empty()
                                              ? static_cast<std::int32_t>(t)
                                              : target_cores[t % target_cores.size()];
                workers.emplace_back([&, t, core]() {
                    std::uint32_t b = 0, a = 0;
                    bool ok = false;
                    StructuredError err{};
                    if (pin_fn) pin_fn(core, b, a, ok, err);
                    barrier.arrive_and_wait();
                    std::uint64_t wacc = 0ULL;
                    for (std::uint32_t r = 0; r < p.rounds; ++r) {
                        if (cancel.load(std::memory_order_relaxed)) return;
                        wacc ^= kernel_integer_alu(0x55AA0000ULL + t * 100ULL + r, p.inner_iters);
                    }
                    out[t] = wacc;
                    barrier.arrive_and_wait();
                });
            }
            for (auto& th : workers) th.join();
            if (cancel.load(std::memory_order_relaxed)) {
                ex.error_reason = "Cancelled";
                return ex;
            }
            std::uint64_t red = 0ULL;
            for (std::uint32_t t = 0; t < p.threads; ++t) {
                red ^= rotl64(out[t], t & 63U);
            }
            ex.ok = true;
            ex.work_completed = static_cast<std::uint64_t>(p.threads) * p.rounds * p.inner_iters * 12ULL;
            ex.actual_digest = u64_to_hex(red);
            return ex;
        };
        w.validate = [](const PreparedWorkload& base, const SliceExecution& ex) -> ValidationReport {
            const auto& p = static_cast<const MultiCorePrepared&>(base);
            return validate_digest_match(u64_to_hex(p.expected_worker_int[0]),
                                         ex.actual_digest,
                                         "Multi-core integer reduction");
        };
        suite.push_back(std::move(w));
    }

    return suite;
}

}  // namespace kaibench::bench
