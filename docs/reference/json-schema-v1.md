# JSON Schema v1.0 Reference

KaiBench persists one immutable JSON document per benchmark run atomically (`<run_id>.json.tmp` → `<run_id>.json`) under `sdmc:/config/KaiBench/` (or `./kaibench-reports/` on host).

## Top-Level Contract

Every valid report contains these required top-level keys (`src/report/json_v1.cpp`):

| Field | Type | Description |
|---|---|---|
| `schema_version` | string | Fixed `"1.0"` |
| `run_id` | string | Unique report ID (`kb-<utc>-<seq>` for app runs, `fixture-*` for synthetic fixtures) |
| `suite` | string | `"cpu"`, `"memory"`, `"gpu"`, `"storage"`, `"storage_sweep"`, `"stress"`, or `"full"` (legacy ID for the Overview performance benchmark: CPU + memory + GPU only, never Storage/Stress Test) |
| `profile` | string | `"quick"` or `"standard"` |
| `status` | string | `"completed"`, `"partial"`, `"cancelled"`, or `"failed"` |
| `created_at_utc` | string | ISO-8601 UTC timestamp |
| `created_at_epoch_s` | uint64 | Unix epoch seconds |
| `started_at_ns` / `finished_at_ns` | uint64 | Monotonic timestamps in `ns` |
| `build_info` | object | App version, target, compiler, flags, `zstd_version`, shader compiler/flags/catalog SHA-256 |
| `environment` | object | `operation_mode`, `performance_mode`, numeric `hos_version` from libnx, `firmware_version` display string from `set:sys`, `allowed_core_mask`, `permitted_cores`, `environment_changed` |
| `launch_context` | object | `kind` (`"ns2_native"` \| `"ns1_compat"` \| `"unknown"`), `program_id`, `hos_is_kaihen`, `evidence[]` |
| `probes` | object | Guarded read-only probe values (`value`, `unit`, `status`, `source`, `raw_result`, `error`) + `vulkan_capabilities` |
| `results` | array | Per-subtest measurements, comparability keys, `metrics`, `raw_samples`, `validation`, `affinity`, `memory_meta`, `graphics_meta`, `storage_meta`, `stress_meta` |
| `inferences` | array | Derived inferences (e.g. cache-regime transitions), strictly separated from raw observations |
| `errors` | array | Structured errors (`domain`, `code`, `reason`, `context`) |

## Canonical Units & Missing Values

- **Units:** `ns` (latency/durations), `MiB/s` (bandwidth), `IOPS` (random 4 KiB storage ops, paired with `storage_meta.throughput_mib_s`), `files/s` (small-file metadata throughput), `GFLOP/s` (FP compute), `GOPS` (integer ops), `MTris/s` / `MPix/s` / `MTex/s` / `FPS` / `KDraws/s` (offscreen graphics & draw submission), `Hz` (clocks), `mC` (millicelsius temperature), `bytes` (memory/storage sizes).
- **Missing / Non-Finite Rule:** Non-finite numbers (`NaN`, `Infinity`) are **never** serialized. Missing or skipped numeric fields serialize as `null` paired with an explicit status (`SKIPPED_INSUFFICIENT_MEMORY`, `SKIPPED_INSUFFICIENT_STORAGE`, `SKIPPED_THERMAL_SENSOR_UNAVAILABLE`, `UNSUPPORTED`, `FAILED`, `CANCELLED`).
- `created_at_utc`, `created_at_epoch_s`, and the timestamp in `run_id` use the console system clock. KaiBench does not synchronize time; set the console date and time before benchmarking if these values are wrong.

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

Sample fixtures conforming to this schema are stored in [`../verification/fixtures/`](../verification/fixtures/).
