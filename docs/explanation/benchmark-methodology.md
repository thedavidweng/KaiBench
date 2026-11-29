# KaiBench Measurement Methodology

KaiBench is designed for transparent, reproducible performance diagnostics rather than opaque synthetic scores.

## 1. Execution Lifecycle & Profiles

Every run follows the deterministic runner state machine:

`idle → preflight → warmup → measure → validate → persist → completed` (with cooperative cancellation unwinding to `cancelled` and persisting partial results).

| Profile | Warmups | Timed Samples | Intended Use |
|---|---|---|---|
| `Quick` | >= 1 | >= 3 | Fast diagnostic check (~30–60 s target) |
| `Standard` | >= 2 | >= 5 | Reproducible cross-context baseline (~2–5 min target) |

- **Zero UI Contamination:** During active timed slices, UI framebuffer presentation and periodic telemetry polling are paused.
- **Responsive Cancellation:** CPU slices and GPU command-buffer submissions are bounded (`<= 500 ms` per slice) and poll an atomic cancel flag between slices (`<= 1 s` cancellation latency).
- **Low-Memory Contract:** Preflight checks available memory (`InfoType_TotalMemorySize - InfoType_UsedMemorySize` and `envGetHeapOverrideSize`, minus a 32 MiB safety margin). Oversized fixed datasets or render targets are **never** silently shrunk; instead the subtest is recorded as `SKIPPED_INSUFFICIENT_MEMORY` with `required_bytes` and `available_bytes`.

## 2. CPU Suite (`KB-005`)

- **Workloads:** Deterministic integer mix (`GOPS`), scalar FP32/FP64 (`GFLOP/s`), ARM NEON SIMD FP32 (`GFLOP/s`), SHA-256 (`MiB/s`), Zstandard L3 compress/decompress (`MiB/s` with lossless round-trip verification), and blocked FP32 matrix multiplication (`GFLOP/s`), plus multi-core scaling across permitted cores.
- **Core Affinity:** Single-core tests pin to the lowest set bit of `InfoType_CoreMask` via `svcSetThreadCoreMask` and verify `svcGetCurrentProcessorNumber` before and after each sample; any pinning error or core migration is recorded in `affinity`.
- **Multi-Core Accounting:** Parallel throughput is aggregate work divided by wall-clock elapsed time; scaling ratio is relative to the corresponding single-core workload. Fixed-thread and `max_permitted_cores` runs are tracked separately.

## 3. Memory Suite (`KB-006`)

- **Bandwidth (`MiB/s`):** 64-byte aligned Sequential Read, Write, and Copy (`32 MiB`) explicitly distinguish **payload bytes** from **logical R/W bytes** (`logical_rw_bytes`: e.g., copy = 1× payload read + 1× payload write = 2× logical R/W traffic, distinct from unmeasured physical DRAM write-allocate RFO traffic) and validate output checksums outside timed windows.
- **Pointer-Chase Latency (`ns`):** Working-set sweep (`16 KiB` to `64 MiB`) uses a single-cycle Sattolo permutation with odd step counts coprime to power-of-2 node counts so hardware prefetchers cannot predict dependent loads.
- **Control-Loop Overhead Calibration:** Batched pointer-chase loops run enough steps to exceed `armGetSystemTick` resolution by >= 100×, and a calibrated median empty control-loop slice (`control_loop_ns`) is subtracted from `raw_duration_ns`.
- **Observations vs. Inferences:** Cache regime jumps detected across the working-set sweep are emitted in `inferences[]` separately from raw `results[]` observations.

## 4. GPU Suite (`KB-007`, `KB-008`, `KB-009`)

- **Offscreen Fixed Resolution:** Graphics workloads (`Geometry`, `Fill-Rate`, `Texture Sampling`, `Technical PBR`, `Draw-Call Overhead`) render to fixed offscreen `1280×720` (`Quick`) or `1920×1080` (`Standard`) `R8G8B8A8_UNORM` + `D32_SFLOAT` targets (`presentation_mode: "offscreen_only"`), isolated from display refresh/VSync.
- **Pre-Compiled SPIR-V:** All 12 compute and graphics shaders are compiled offline with `glslangValidator -V --target-env vulkan1.2` and verified by SHA-256 catalog digest in `build_info`.
- **Compute Feature Gating:** FP32 FMA and buffer-bandwidth kernels validate output buffers outside timed windows; FP16 FMA runs **only** when `shaderFloat16` and `storageBuffer16BitAccess` are confirmed supported.
- **Vulkan Timing Rule:** `vk_timestamp` is used **only** when `timestampValidBits > 0` and `timestampPeriod > 0` on the selected queue family. Otherwise KaiBench falls back to submit-to-fence completion labeled `wall_clock_fence` in a separate comparability group.
- **No Silent Fallback:** Unavailable Vulkan contexts or `VK_ERROR_DEVICE_LOST` fail explicitly with raw `VkResult` and never substitute CPU execution.

## 5. Repeatability Gates & A/B Comparison

- **CV Investigation Gates:** Across 3+ `Standard` runs in controlled conditions, target coefficient of variation is **`<= 3%`** for single-core CPU and **`<= 5%`** for multi-core CPU and GPU workloads.
- **Comparability Keys:** Two subtests are comparable only when `test_id`, `workload_version`, `dataset_digest`, `resolution`, `precision`, `backend`, `timing_method`, `profile`, `workload_mode`, and `thread_count` all match. When both runs use `max_permitted_cores`, differing thread counts are allowed and shown in the comparison. Mismatches are marked `INCOMPARABLE` with explicit reasons.
- **Normalization Direction:** Latency (`ns`) uses lower-is-better ratios (`B / A`); throughput (`MiB/s`, `GFLOP/s`, `GOPS`, `MTris/s`, `MPix/s`, `MTex/s`, `FPS`, `KDraws/s`) uses higher-is-better ratios (`A / B`).

## 6. Host Profile and the Chromium-NX requirement profile

Host Profile is a read-only scan. It does not run the CPU, memory, GPU, storage, or stress workloads. The startup snapshot is taken before GPU initialization and worker-pool creation. The post-init snapshot is the one the requirement profile reads.

Four capacities stay separate:

- **Physical memory** is `svcGetInfo` total and used bytes. `HOST_HEAP` in the pinned Chromium-NX source is a heap-override size, so a larger physical total is not a guest mapping.
- **Allocator capacity** is the free-byte observation, plus an opt-in `aligned_alloc` or `mmap` attempt capped at 16 MiB. That attempt is not `memalign(GX_PAGE, IMAGE_POOL)` and not `svcMapPhysicalMemory`.
- **Virtual address space** is one whole-space `svcQueryMemory` walk. `largest_free` in Chromium-NX is per region (stack or alias). A whole-space span can show that a 4 GiB alias run or an 896 MiB stack image window cannot fit. It cannot show that the run sits in that region, so those two prerequisites are never `satisfied` from this walk.
- **API mapping** (`svcMapPhysicalMemory`, the image-pool `memalign`, the EGL/Zink window surface, and guest thread stacks) is `not_tested`. KaiBench does not call those APIs, and an `IsSvcPermitted` observation is not treated as permission to map.

The requirement profile is declarative and versioned. Constants are the pinned `gx/host_nx.c` source at commit `b76cc0ac638311e4b73c84c3e06bef0f3fac0eed`, not measured console limits and not official Nintendo limits. They are applied only when `console_generation` is `ns2`. `KERNEL_BLOCKS_MAX` (8500) is recorded and not probed, so it has no status. A manual launch outcome (`launched`, `failed`, or `untested`) and an optional log attachment (basename, byte size, SHA-256) do not change prerequisite statuses and are not a root-cause finding. `overall_compatibility` remains `not_claimed`.

Same-generation Host Profile reports can be compared, including two different titles, without a compatibility score. Comparison does not add Chromium-NX rows. The synthetic Brotato and It Takes Two fixtures under `docs/verification/fixtures/chromium_nx/` set `is_real_hardware` to false and use program IDs that are not real title IDs.
