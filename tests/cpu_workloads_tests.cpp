#include "test_runner.hpp"
#include "bench/cpu_workloads.hpp"
#include "platform/system_probes.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace kaibench::bench;

std::uint64_t now_ns() {
    const auto tp = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(tp).count());
}

void noop_pin(std::int32_t target_core,
              std::uint32_t& before_cpu,
              std::uint32_t& after_cpu,
              bool& pin_ok,
              StructuredError& err) {
    (void)err;
    before_cpu = static_cast<std::uint32_t>(target_core >= 0 ? target_core : 0);
    after_cpu = before_cpu;
    pin_ok = true;
}

KB_TEST(sha256_matches_nist_abc_vector) {
    const std::string msg = "abc";
    const std::string digest =
        sha256_hex(reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size());
    KB_EXPECT_EQ(digest, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

KB_TEST(quick_and_standard_profiles_meet_warmup_sample_floors_and_bounded_slice) {
    const std::vector<std::int32_t> cores = {0, 1, 2, 3};
    const auto quick_suite = build_p0_cpu_suite(RunProfile::Quick, cores);
    const auto std_suite = build_p0_cpu_suite(RunProfile::Standard, cores);

    KB_EXPECT_TRUE(quick_suite.size() >= 9U);
    KB_EXPECT_EQ(quick_suite.size(), std_suite.size());

    bool saw_int = false;
    bool saw_fp32 = false;
    bool saw_fp64 = false;
    bool saw_neon = false;
    bool saw_sha256 = false;
    bool saw_zstd_c = false;
    bool saw_zstd_d = false;
    bool saw_matmul = false;
    bool saw_mt_4t = false;

    for (const auto& w : quick_suite) {
        KB_EXPECT_TRUE(w.spec.warmup_count >= 1U);
        KB_EXPECT_TRUE(w.spec.sample_count >= 3U);
        KB_EXPECT_TRUE(w.spec.work_count > 0ULL);
        KB_EXPECT_TRUE(w.spec.required_bytes > 0ULL);
        if (w.spec.test_id == "cpu.int.single") {
            saw_int = true;
            KB_EXPECT_EQ(w.spec.unit, "GOPS");
        }
        if (w.spec.test_id == "cpu.int.mt.max") {
            KB_EXPECT_EQ(w.spec.unit, "GOPS");
        }
        if (w.spec.test_id == "cpu.fp32.single") saw_fp32 = true;
        if (w.spec.test_id == "cpu.fp64.single") saw_fp64 = true;
        if (w.spec.test_id == "cpu.neon.single") saw_neon = true;
        if (w.spec.test_id == "cpu.sha256.single") saw_sha256 = true;
        if (w.spec.test_id == "cpu.zstd.compress.single") saw_zstd_c = true;
        if (w.spec.test_id == "cpu.zstd.decompress.single") saw_zstd_d = true;
        if (w.spec.test_id == "cpu.matmul.single") saw_matmul = true;
        if (w.spec.test_id == "cpu.neon.mt.4t") saw_mt_4t = true;
    }
    KB_EXPECT_TRUE(saw_int && saw_fp32 && saw_fp64 && saw_neon && saw_sha256 &&
                   saw_zstd_c && saw_zstd_d && saw_matmul && saw_mt_4t);

    for (const auto& w : std_suite) {
        KB_EXPECT_TRUE(w.spec.warmup_count >= 2U);
        KB_EXPECT_TRUE(w.spec.sample_count >= 5U);
    }

    // Run every Quick workload for 1 slice and verify deterministic output validation + <= 500ms bound
    std::atomic<bool> cancel{false};
    for (const auto& w : quick_suite) {
        std::string prep_err;
        auto prepared = w.prepare(prep_err);
        KB_EXPECT_TRUE(prepared != nullptr);

        std::vector<std::int32_t> target_cores;
        for (std::uint32_t i = 0; i < w.spec.thread_count; ++i) {
            target_cores.push_back(cores[i % cores.size()]);
        }

        const std::uint64_t t0 = now_ns();
        const SliceExecution exec = w.run_slice(*prepared, target_cores, noop_pin, cancel);
        const std::uint64_t dt_ns = now_ns() - t0;

        KB_EXPECT_TRUE(exec.ok);
        KB_EXPECT_EQ(exec.work_completed, w.spec.work_count);
        // Bounded slice duration contract: <= 500ms per slice
        KB_EXPECT_TRUE(dt_ns <= 500000000ULL);

        const ValidationReport val = w.validate(*prepared, exec);
        KB_EXPECT_TRUE(val.checked);
        KB_EXPECT_TRUE(val.passed);

        // Tamper with digest to verify output validation catches corruption (defeats DCE)
        SliceExecution corrupted = exec;
        corrupted.actual_digest = "00000000_corrupted";
        const ValidationReport bad_val = w.validate(*prepared, corrupted);
        KB_EXPECT_TRUE(bad_val.checked);
        KB_EXPECT_FALSE(bad_val.passed);
    }
}

KB_TEST(multithreaded_cancel_does_not_deadlock_on_barrier) {
    const std::vector<std::int32_t> cores = {0, 1, 2, 3};
    const auto std_suite = build_p0_cpu_suite(RunProfile::Standard, cores);

    std::vector<const CpuWorkloadOps*> mt_targets;
    for (const auto& w : std_suite) {
        if (w.spec.test_id == "cpu.neon.mt.4t" || w.spec.test_id == "cpu.int.mt.max") {
            mt_targets.push_back(&w);
        }
    }
    KB_EXPECT_EQ(mt_targets.size(), 2U);

    for (const CpuWorkloadOps* w : mt_targets) {
        std::string prep_err;
        auto prepared = w->prepare(prep_err);
        KB_EXPECT_TRUE(prepared != nullptr);

        // Repeat with staggered cancel delays so we hit both pre-round and mid-round cancel timings
        for (int attempt = 0; attempt < 30; ++attempt) {
            std::atomic<bool> cancel{false};
            std::atomic<std::uint32_t> pinned_count{0};
            std::mutex done_mtx;
            std::condition_variable done_cv;
            bool finished = false;
            SliceExecution exec{};

            auto counting_pin = [&](std::int32_t target_core,
                                    std::uint32_t& before_cpu,
                                    std::uint32_t& after_cpu,
                                    bool& pin_ok,
                                    StructuredError& err) {
                noop_pin(target_core, before_cpu, after_cpu, pin_ok, err);
                pinned_count.fetch_add(1U, std::memory_order_release);
            };

            std::thread runner_th([&]() {
                exec = w->run_slice(*prepared, cores, counting_pin, cancel);
                {
                    std::lock_guard<std::mutex> lk(done_mtx);
                    finished = true;
                }
                done_cv.notify_one();
            });

            while (pinned_count.load(std::memory_order_acquire) < w->spec.thread_count) {
                std::this_thread::yield();
            }
            if (attempt > 0) {
                std::this_thread::sleep_for(std::chrono::microseconds(10 * attempt));
            }
            cancel.store(true, std::memory_order_release);

            std::unique_lock<std::mutex> lk(done_mtx);
            const bool completed_in_time =
                done_cv.wait_for(lk, std::chrono::seconds(2), [&]() { return finished; });
            lk.unlock();

            if (!completed_in_time) {
                runner_th.detach();
                KB_EXPECT_TRUE(completed_in_time);
                return;
            }
            runner_th.join();
            KB_EXPECT_FALSE(exec.ok);
        }
    }
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
