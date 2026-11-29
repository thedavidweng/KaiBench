# KaiBench P0 vs. P1 Scope Boundary

This boundary note records the authoritative P0 release contract from `SPEC.md` and prevents P1 scope from blocking P0 delivery.

## P0 (Initial Release Scope)

- Build, toolchain bring-up, `KaiBench.nro` packaging (`sdmc:/switch/KaiBench/KaiBench.nro`), and UI + `OunceVK` coexistence (`KB-001`, `KB-002`).
- Read-only hardware, memory, core-mask, Program ID, and `launch_context` probes (`ns2_native`, `ns1_compat`, `unknown`) (`KB-003`).
- Deterministic benchmark runner with `Quick` / `Standard` / individual-suite profiles, `<= 1 s` cancellation, and `SKIPPED_INSUFFICIENT_MEMORY` contract (`KB-004`).
- CPU workloads (integer, scalar FP32/FP64, NEON, SHA-256, Zstandard, matrix multiply, thread scaling) (`KB-005`).
- Memory bandwidth and batched pointer-chase latency sweeps (`KB-006`).
- Vulkan capability probe, compute/buffer bandwidth, and fixed-resolution **offscreen** graphics benchmarks (`KB-007`, `KB-008`, `KB-009`).
- JSON Schema v1 atomic local persistence under `sdmc:/config/KaiBench/`, on-device History, and compatible A/B comparison (`KB-010`).
- Approved 640×360-logical dark two-pane UI with controller + touch navigation (`KB-012`), plus real dual-context hardware qualification (`KB-011`).

## Deferred to P1 (Explicitly Out of P0 Scope)

| Feature | Spec Reference | Status in P0 |
|---|---|---|
| Image decoding workload (`libjpeg-turbo`) | US-13 | **P1** (P0 compression/decompression uses Zstandard in `KB-005`) |
| Onscreen Vulkan frame-pacing & presentation benchmark | US-21 (`KB-021`) | **P1** (P0 GPU tests render offscreen only; coexistence protocol reserved) |
| CLI / `hbloader` argument-driven execution | US-41 (`KB-017`) | **P1** (contingent on verified `hbloader` argument support) |
| Desktop JSON diff / regression comparison tool | US-40 (`KB-017`) | **Implemented (P1)** — Zero-dependency `scripts/kaibench_compare.py` (`text`/`markdown`/`json`, strict comparability guards, `--fail-on-regression-pct`) |
| Reference baseline scoring & category weights | US-36, US-37 (`KB-013`) | **P1** (P0 displays `—` / measured raw units with score pending) |
| Non-destructive SD storage benchmark | US-42, US-43 (`KB-014`) | **Implemented (P1 opt-in)** — Non-destructive SD suite & Write Sweep under `sdmc:/config/KaiBench/tmp/` with `statvfs` + 512 MiB reserve, RAII cleanup, read-back digest verification, and `[hos_fs_cached_possible]` comparability tag |
| Opt-in bounded sustained / thermal stress test | US-44, US-45 (`KB-015`) | **Implemented (P1 opt-in)** — Sensor-gated `5 min` / `10 min` / `20 min` CPU & GPU presets with read-only telemetry (`stress_meta` + `time_series`), GPU gating when `soc_temp_mc` is unavailable (`SKIPPED_THERMAL_SENSOR_UNAVAILABLE`), and `<= 1 s` `(B) Stop` cancellation |
| JIT and hardware video-decoder capability probes | US-46 (`KB-016`) | **P1** |

## Deferred to P2

- Shareable PNG result export (`KB-018`, US-50), separate NS1-native build (`KB-019`), and optional opt-in public results database (`KB-020`).
