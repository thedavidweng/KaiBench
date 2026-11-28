# JSON Schema v1.0 Reference

Formal machine-readable schema: [`report-v1.schema.json`](report-v1.schema.json) (JSON Schema Draft 2020-12).

KaiBench persists one immutable JSON document per benchmark run atomically (`<run_id>.json.tmp` → `<run_id>.json`) under `sdmc:/config/KaiBench/` (or `./kaibench-reports/` on host) via `open(..., O_WRONLY | O_CREAT | O_EXCL)` + full write loop + `fsync()` + `close()` + non-overwriting rename (`fsFsRenameFile` on Switch 2 `libounce` `fs_dev`, `renamex_np(RENAME_EXCL)` on macOS, `renameat2(RENAME_NOREPLACE)` on Linux).

## Top-Level Contract

Every valid report contains all 16 required top-level keys (`src/report/json_v1.cpp`, `report-v1.schema.json`):

| Field | Type | Description |
|---|---|---|
| `schema_version` | string | Fixed `"1.0"` |
| `run_id` | string | Unique report ID (`kb-<utc>-<seq>` for real app runs, `fixture-*` for synthetic fixtures) |
| `suite` | string | `"cpu"`, `"memory"`, `"gpu"`, or `"full"` |
| `profile` | string | `"quick"` or `"standard"` |
| `status` | string | `"completed"`, `"partial"`, `"cancelled"`, or `"failed"` |
| `created_at_utc` | string | ISO-8601 UTC timestamp (`YYYY-MM-DDTHH:MM:SSZ`) |
| `created_at_epoch_s` | uint64 | Unix epoch seconds |
| `started_at_ns` / `finished_at_ns` | uint64 | Monotonic timestamps in `ns` (`finished_at_ns >= started_at_ns`) |
| `build_info` | object | App version, target, compiler, flags, `zstd_version`, shader compiler/flags/catalog SHA-256 (optional v1.0: `libounce_version`, `ouncevk_version`) |
| `environment` | object | `operation_mode`, `performance_mode`, `hos_version`, `firmware_version`, `allowed_core_mask`, `permitted_cores`, `environment_changed`, `environment_change_notes` (optional v1.0: `performance_config`) |
| `launch_context` | object | `kind` (`"ns2_native"` \| `"ns1_compat"` \| `"unknown"`), `program_id`, `hos_is_kaihen`, `hos_is_atmosphere`, `loader_info`, `evidence[]` (optional v1.0: `program_id_classification`, `hardware_limits_inferred_from_program_id`, `kaihen_hen`, `runtime_policy`) |
| `probes` | object | Guarded read-only probe values (`value`, `unit`, `status`, `source`, `raw_result`, `error`) + `vulkan_capabilities` (optional v1.0: `remaining_memory_bytes`, `allocator_used_bytes`, `allocator_largest_free_block_bytes`, `display_scaling`) |
| `results` | array | Per-subtest measurements (unique `test_id`), comparability keys, `metrics`, `raw_samples`, `validation`, `affinity`, `error`, `memory_meta`, `graphics_meta` |
| `inferences` | array | Derived inferences (e.g. cache-regime transitions), strictly separated from raw observations |
| `errors` | array | Structured errors (`domain`, `code`, `reason`, `context`) |

## Canonical Units & Missing Values

- **Result Metric Units:** `ns` (latency/durations), `MiB/s` (bandwidth), `GFLOP/s` (FP compute), `GOPS` (integer ops), `MTris/s` / `MPix/s` / `MTex/s` / `FPS` / `KDraws/s` (offscreen graphics & draw submission).
- **Probe Units:** `id`, `bool`, `string`, `bytes`, `bitmask`, `core_id`, `Hz`, `mC`.
- **Missing / Non-Finite Rule:** Non-finite numbers (`NaN`, `Infinity`) are **never** serialized. Missing or skipped numeric fields serialize as `null` paired with an explicit status (`SKIPPED_INSUFFICIENT_MEMORY`, `UNSUPPORTED`, `FAILED`, `CANCELLED`).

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

## Comparability Keys (`results[]`)

In-app comparison (`src/report/comparison.cpp`) requires exact matches on:

`test_id`, `workload_version`, `dataset_digest`, `resolution`, `precision`, `backend`, `timing_method`, `profile`, `workload_mode`, and `thread_count`. Both runs may use different thread counts when `workload_mode` is `max_permitted_cores`.

Sample synthetic fixtures conforming to this schema are stored in [`../verification/fixtures/`](../verification/fixtures/).
