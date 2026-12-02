# JSON Schema v1.0 Reference

Formal machine-readable schema: [`report-v1.schema.json`](report-v1.schema.json) (JSON Schema Draft 2020-12).

KaiBench persists one immutable JSON document per benchmark run atomically (`<run_id>.json.tmp` → `<run_id>.json`) under `sdmc:/config/kaibench/` (or `./kaibench-reports/` on host) via `open(..., O_WRONLY | O_CREAT | O_EXCL)` + full write loop + `fsync()` + `close()` + non-overwriting rename (`fsFsRenameFile` on Switch 2 `libounce` `fs_dev`, `renamex_np(RENAME_EXCL)` on macOS, `renameat2(RENAME_NOREPLACE)` on Linux).

## Top-Level Contract

Every valid report contains the required top-level keys (`src/report/json_v1.cpp`, `report-v1.schema.json`). `host_profile` is optional:

| Field | Type | Description |
|---|---|---|
| `schema_version` | string | Fixed `"1.0"` |
| `run_id` | string | Unique report ID (`kb-<utc>-<seq>` for app runs, `fixture-*` for synthetic fixtures) |
| `suite` | string | `"cpu"`, `"memory"`, `"gpu"`, `"storage"`, `"storage_sweep"`, `"stress"`, `"host_profile"`, or `"full"` (legacy ID for the Overview performance benchmark: CPU + memory + GPU only, never Storage/Stress Test) |
| `profile` | string | `"quick"` or `"standard"` |
| `status` | string | `"completed"`, `"partial"`, `"cancelled"`, or `"failed"` |
| `created_at_utc` | string | ISO-8601 UTC timestamp (`YYYY-MM-DDTHH:MM:SSZ`) |
| `created_at_epoch_s` | uint64 | Unix epoch seconds |
| `started_at_ns` / `finished_at_ns` | uint64 | Monotonic timestamps in `ns` (`finished_at_ns >= started_at_ns`) |
| `build_info` | object | App version, target, compiler, flags, `zstd_version`, shader compiler/flags/catalog SHA-256 (optional v1.0: `libounce_version`, `ouncevk_version`) |
| `environment` | object | `operation_mode`, `performance_mode`, numeric `hos_version` from libnx, `firmware_version` display string from `set:sys`, `allowed_core_mask`, `permitted_cores`, `environment_changed`, `environment_change_notes` (optional v1.0: `performance_config`) |
| `launch_context` | object | `kind` (`"ns2_native"` \| `"ns1_compat"` \| `"unknown"`), `program_id`, `hos_is_kaihen`, `hos_is_atmosphere`, `loader_info`, `evidence[]` (optional v1.0: `program_id_classification`, `hardware_limits_inferred_from_program_id`, `kaihen_hen`, `runtime_policy`) |
| `probes` | object | Guarded read-only probe values (`value`, `unit`, `status`, `source`, `raw_result`, `error`) + `vulkan_capabilities` (optional v1.0: `remaining_memory_bytes`, `allocator_used_bytes`, `allocator_largest_free_block_bytes`, `display_scaling`, `sd_total_bytes`, `sd_free_bytes`) |
| `host_profile` | object or null | Optional. Omitted on benchmark-only reports. Current scans write `profile_version` `"2"`; `"1"` stays readable. The object records host identity, process memory, allocator capacity, kernel limits, virtual address space for the stack, alias, heap, ASLR, and whole process, graphics and runtime capability statuses, and an opt-in allocation test. A saved profile is a resource observation, not an application compatibility claim. |
| `results` | array | Per-subtest measurements (unique `test_id`), comparability keys, `metrics`, `raw_samples`, `validation`, `affinity`, `error`, `memory_meta`, `graphics_meta`, `storage_meta`, `stress_meta` |
| `inferences` | array | Derived inferences (e.g. cache-regime transitions), strictly separated from raw observations |
| `errors` | array | Structured errors (`domain`, `code`, `reason`, `context`) |

## Canonical Units & Missing Values

- **Result Metric Units:** `ns` (latency/durations), `MiB/s` (bandwidth), `IOPS` (random 4 KiB storage ops, paired with `storage_meta.throughput_mib_s`), `files/s` (small-file metadata throughput), `GFLOP/s` (FP compute), `GOPS` (integer ops), `MTris/s` / `MPix/s` / `MTex/s` / `FPS` / `KDraws/s` (offscreen graphics and draw submission).
- **Probe Units:** `id`, `bool`, `string`, `bytes`, `bitmask`, `core_id`, `Hz`, `mC`.
- **Missing / Non-Finite Rule:** Non-finite numbers (`NaN`, `Infinity`) are **never** serialized. Missing or skipped numeric fields serialize as `null` paired with an explicit status (`SKIPPED_INSUFFICIENT_MEMORY`, `SKIPPED_INSUFFICIENT_STORAGE`, `SKIPPED_THERMAL_SENSOR_UNAVAILABLE`, `UNSUPPORTED`, `FAILED`, `CANCELLED`, `THERMAL_ABORT`, `disabled_pending_live_display_lifecycle`). `THERMAL_ABORT` may keep the samples collected before the stop. `disabled_pending_live_display_lifecycle` has a null median and zero samples.
- `created_at_utc`, `created_at_epoch_s`, and the timestamp in `run_id` use the console system clock. KaiBench does not synchronize time; set the console date and time before benchmarking if these values are wrong.

## Semantic Invariants

`deserialize_report_json_v1` enforces structural JSON grammar (no duplicate keys, strict types/enums, unique `test_id`s, non-empty `errors[].domain/code/reason`). `validate_report_semantics` and `scripts/verify-ci.py` additionally enforce:

- **Probes:** `status == "OK"` requires non-null typed `value` and `error: null`; non-`OK` probes require `value: null`.
- **Unknown Launch Context:** If `program_id`, `total_memory_bytes`, or `allowed_core_mask` is non-`OK` or conflicting, `launch_context.kind` must be `"unknown"`.
- **Status-Dependent Result Fields:**
  - `COMPLETED`: `metrics.median_value` non-null and finite, `validation.checked && validation.passed`, `error: null`, `raw_samples.length == metrics.sample_count >= 1` (and profile floors `1w/3s` for `quick`, `2w/5s` for `standard` on real runs).
  - `SKIPPED_INSUFFICIENT_MEMORY` / `UNSUPPORTED`: `comparable: false`, non-null `error`, `metrics.median_value: null`, `raw_samples: []`, `metrics.sample_count: 0`.
  - `CANCELLED` / `FAILED`: `comparable: false`, non-null `error`.
- **Comparability & Environment Changes:** `environment_changed: true` requires non-empty `environment_change_notes` and `comparable: false` on all subtests.
- **GPU Timing Isolation:** `gpu` subtests must use `backend: "vulkan_ouncevk"` (no CPU fallback). `vk_timestamp` results require `timestamps_supported` (or `graphics_timestamps_supported`) in `probes.vulkan_capabilities`; `offscreen_draw_submission` uses `timing_method: "cpu_submission"`.
- **Provenance:** Real app reports (`kb-*`) must not carry synthetic fixture markers (`fixture-*`, `source: "fixture"`, `synthetic_host_fixture`).
- **Host Profile scan:** `suite == "host_profile"` with a `host_profile` object, empty `results`, and empty `errors` may use `status: "completed"`. Other suites still need at least one `COMPLETED` subtest. `console_generation` is `unknown`, `ns1`, or `ns2`: the KaiBench build target or an explicit label, never inferred from Program ID. `unknown` is not evidence of a generation. `is_real_hardware: true` means the on-device process collected the snapshot. It is not a hardware qualification and not an application compatibility claim. `allocation_capability.status` is `not_tested` unless the scan explicitly ran the bounded allocation ladder. It reports the largest verified page-touch size, including earlier successes when a later step fails or is cancelled. The result applies to the configured test and allocator observations. Host Profile rows compare known numeric resource values independently of throughput benchmarks, including across console generations. `regressed` stays false on those rows. The generation identity row is incomparable when the two generations differ or either generation is `unknown`. Unknown, unsupported, failed, and untested observations stay distinct from a measured zero. `profile_version` `"2"` requires `probe_complete` and the region measurements when a region or the process address space has status `OK`. Version `"1"` remains valid without those measurements. Graphics statuses are `ok`, `not_tested`, `unsupported`, `unavailable`, or `failed`. This build reports EGL/OpenGL ES as `unsupported` and JIT and hardware video decode as `not_tested`. Reports written by an older build may contain `host_profile.chromium_nx`. Current KaiBench ignores that object and does not write it.

  Allocation records include `requested_bytes`, `alignment_bytes`, the latest `preflight_ceiling_bytes` and reserve fields, `last_attempted_bytes`, `largest_reserved_bytes`, `largest_verified_bytes`, and `stop_reason`. An integrity failure keeps the independently verified steps with a confidence warning. The new ladder leaves legacy `mapped_bytes` null. Physical mapping is untested.

  Native Switch 2 uses libounce's fixed, already committed heap, whether supplied by hbloader or allocated during SDK startup. `heapGetFreeSize` counts free arena slices and free non-arena heap pages. It neither measures contiguous capacity nor describes uncommitted process memory. Alignments over 64 KiB use the non-arena page pool, whose free count is read separately from the pinned SDK. The ladder rechecks the applicable counters before each allocation and leaves a reserve in both the committed heap and, when used, the page pool. [Pinned allocator source](https://github.com/ouncebrew/libounce/blob/00c83479fa023404d71736eaa9afe95fbfc303e8/nx/source/switch2/malloc/malloc.c)

  The Host Profile records loader syscall hints, a kernel permission query for `svcSynchronizePreemptionState`, and successful read-only observations separately. The limit and current-resource calls each require their own availability hint. Failed kernel calls retain their Result. [Pinned SVC declarations](https://github.com/ouncebrew/libounce/blob/00c83479fa023404d71736eaa9afe95fbfc303e8/nx/include/switch/kernel/svc.h)

  Program ID identifies the observed host process. Display version, HOS, loader text, and the KaiBench source revision are compared alongside their observation statuses. The HEN protocol is an interface observation and the build remains unverified. Aligned virtual spans require matching alignment and margin, and mask differences are displayed as bits added or removed.

## Comparability Keys (`results[]`)

In-app comparison (`src/report/comparison.cpp`) requires exact matches on:

`test_id`, `workload_version`, `dataset_digest`, `resolution`, `precision`, `backend`, `timing_method`, `profile`, `workload_mode`, and `thread_count` (plus `storage_meta` fields `io_path`, `fsync`, `presized`, `block_size_bytes`, and `dataset_bytes` for storage workloads, and `stress_meta` fields `preset_seconds` and `thermal_sensor_monitored` for sustained stress runs). Both runs may use different thread counts when `workload_mode` is `max_permitted_cores`.

## Desktop Comparison & Regression CLI (`scripts/kaibench_compare.py`)

`scripts/kaibench_compare.py` validates two JSON Schema v1.0 files and applies the same comparability and metric-direction rules offline:

```sh
python3 scripts/kaibench_compare.py baseline.json candidate.json [--format text|markdown|json] [--fail-on-regression-pct PCT]
```

- **Direction & regression percentage:** Throughput units (`GFLOP/s`, `GOPS`, `MiB/s`, `IOPS`, `files/s`, `FPS`, `MTris/s`, `MPix/s`, `MTex/s`, `KDraws/s`) are higher-is-better (`regression_pct = max(0, (baseline - candidate) / baseline * 100)`). Latency units (`ns`, `us`, `ms`) are lower-is-better (`regression_pct = max(0, (candidate - baseline) / baseline * 100)`).
- **Exit codes:** `0` success (within threshold), `1` comparable subtest exceeded `--fail-on-regression-pct`, `2` CLI/file/schema validation error.

Sample synthetic fixtures conforming to this schema are stored in [`../verification/fixtures/`](../verification/fixtures/).
