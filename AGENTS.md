## Agent skills

### Issue tracker

Issues and specs live in this repo's GitHub Issues (uses the `gh` CLI). See `docs/agents/issue-tracker.md`.

### Triage labels

Canonical triage roles map to GitHub labels `needs-triage`, `needs-info`, `ready-for-agent`, `ready-for-human`, `wontfix`. See `docs/agents/triage-labels.md`.

### Domain docs

Single-context layout: one `GLOSSARY.md` and `docs/adr/` at the repo root. See `docs/agents/domain.md`.

## KaiBench Invariants

- **Non-destructive & offline:** Never make network calls, modify system/NAND/save/game files, force clock/fan/thermal overrides, or bundle exploit/donor/CFW code. Write only under `sdmc:/config/KaiBench/` using atomic `.tmp` + rename.
- **Measurement integrity:** Never fabricate hardware results, never serialize `NaN`/`Infinity`, never emit scores without a real baseline (`—` / `Not tested` or `Measured` with `Score pending`), and never silently substitute CPU or another graphics API when Vulkan fails.
- **Low-memory & cancellation contracts:** Skip oversized fixed datasets/render targets with `SKIPPED_INSUFFICIENT_MEMORY` (never downsize). Keep timed slices `<= 500 ms` so `(B) Cancel` unwinds within `<= 1 s` and persists partial JSON.
- **Isolation rules:** Isolate `vk_timestamp` from `wall_clock_fence` comparability groups; store `inferences` separately from raw `results`; pause UI redraw/telemetry during timed slices; keep `640×360` dark two-pane layout faithful to `design/overview.png`.
- **Licensing:** Do not statically link GPL-2.0-only `kaihen` components (`bootstrap/`, `hen/`, `ro/`) or LGPL-2.1 (`vkmark`) sources into `KaiBench.nro` (only ISC `libkaihen/` headers `kaihen.h` + `kaihen/protocol.h` are used).

## Build, Test & CI Commands

- **Host CMake + CTest:** `cmake -B build-host -G Ninja -DKAIBENCH_BUILD_TESTS=ON -DKAIBENCH_WARNINGS_AS_ERRORS=ON && cmake --build build-host && ctest --test-dir build-host --output-on-failure`
- **Sanitizers (ASan + UBSan):** `cmake -B build-host-san -G Ninja -DKAIBENCH_BUILD_TESTS=ON -DKAIBENCH_ENABLE_SANITIZERS=ON -DKAIBENCH_WARNINGS_AS_ERRORS=ON && cmake --build build-host-san && ctest --test-dir build-host-san --output-on-failure`
- **SPIR-V check:** `./scripts/compile-shaders.sh --check` (`KAIBENCH_STRICT_SPIRV_CHECK=1` inside `ounce-devkit`)
- **NRO cross-build & release package:** `./scripts/build-nro.sh && ./scripts/package-release.sh`
- **Provenance & fixture check:** `python3 scripts/verify-ci.py`
