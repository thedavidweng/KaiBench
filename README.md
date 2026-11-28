# KaiBench

Offline, standalone, controller-first performance benchmark and hardware diagnostics NRO for Nintendo Switch 2.

> **Verification Status:** Host unit tests, ASan+UBSan, JSON Schema v1.0 checks, SPIR-V compilation checks, `1280×720`/`1920×1080` host UI parity captures, and `KaiBench.nro` cross-compilation (`kaibench-ns2:latest`) are **verified**. Real Nintendo Switch 2 console execution and dual-context qualification (`ns2_native` vs. `ns1_compat`) are **Pending Console Access** (see [`docs/verification/hardware-acceptance.md`](docs/verification/hardware-acceptance.md) and [`provenance/release-status.json`](provenance/release-status.json)).

## Installation & Storage Layout (`hbmenu`)

- **Binary path:** `sdmc:/switch/KaiBench/KaiBench.nro`
- **App-owned config & reports:** `sdmc:/config/KaiBench/` (atomic JSON v1 writes; zero network calls, zero writes outside app-owned paths)

See [`docs/user-guide.md`](docs/user-guide.md) for controls, workflows, and report comparison instructions.

## Supported Launch Contexts (P0)

KaiBench runs the same `KaiBench.nro` binary across launch contexts and classifies `launch_context.kind` using multi-signal probe evidence (`svcGetInfo(InfoType_ProgramId)` + loader/HEN flags + observed memory/core/Vulkan probes):

| Context | Meaning | P0 Behavior |
|---|---|---|
| `ns2_native` | Switch 2 native title context (`0x04...` + consistent runtime probes) | Full CPU, Memory, and offscreen `OunceVK` GPU suites (pending console validation) |
| `ns1_compat` | 64-bit Switch 1 compatibility title context (`0x01...` + consistent runtime probes) | Runs supported CPU/Memory suites; reports exact `Result`/`VkResult` if GPU/sensors are restricted without faking scores |
| `unknown` | Unavailable, ambiguous, or conflicting context signals | Clearly labeled `Unknown (unverified policy)` with raw probe evidence preserved |

## P0 vs. P1 Scope

- **P0 (Implemented on Host & Cross-Built):** Approved `640×360` dark two-pane UI, controller + touch navigation, read-only system & Vulkan capability probes, `Quick` / `Standard` / suite runners, `<= 1 s` cancellation, `SKIPPED_INSUFFICIENT_MEMORY` preflight, CPU (Int/FP32/FP64/NEON/SHA-256/Zstd/Matmul/MT), Memory (Seq Read/Write/Copy + Sattolo pointer chase `16 KiB..64 MiB`), offscreen Vulkan compute & graphics (`1280×720` / `1920×1080`, `vk_timestamp` vs `wall_clock_fence`), atomic JSON v1 persistence, History, and A/B comparison.
- **P1 (Planned, Unavailable in P0):** Storage (`KB-014`), Stress Test (`KB-015`), reference baseline scoring (`KB-013`), `libjpeg-turbo` decode (`US-13`), onscreen frame pacing (`KB-021`), CLI/`hbloader` arguments & desktop diff utility (`KB-017`), and JIT/video probes (`KB-016`). Storage and Stress Test tabs render honest unavailable/planned views with zero fake metrics.

See [`docs/architecture/p0-p1-boundary.md`](docs/architecture/p0-p1-boundary.md).

## Building, Testing & Packaging

### Host Build & Tests (C++20)

```bash
cmake -B build-host -G Ninja -DKAIBENCH_BUILD_TESTS=ON -DKAIBENCH_WARNINGS_AS_ERRORS=ON
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

With AddressSanitizer and UndefinedBehaviorSanitizer:

```bash
cmake -B build-host-san -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DKAIBENCH_BUILD_TESTS=ON -DKAIBENCH_ENABLE_SANITIZERS=ON -DKAIBENCH_WARNINGS_AS_ERRORS=ON
cmake --build build-host-san
ctest --test-dir build-host-san --output-on-failure
```

Validate JSON v1 fixtures, SPIR-V digests, provenance, and verification docs:

```bash
python3 scripts/verify-ci.py
```

### Cross-Building & Packaging `KaiBench.nro`

Build the Linux x86-64 image used by CI, then build and package the NRO. The image uses the official devkitA64 base and pinned SDK and shader compiler releases. To use a local SDK instead, set `DEVKITPRO` and make glslang 16.6.0 and zstd 1.6.0 available to the build.

```bash
docker build --platform linux/amd64 -f scripts/ns2.Dockerfile -t kaibench-ns2:latest scripts
./scripts/build-nro.sh
./scripts/package-release.sh
```

Outputs `build-ns2/KaiBench.nro` and verified release archive `dist/KaiBench-v0.1.0-ns2.tar.gz`.

## Documentation Index (Diátaxis)

- **User Guide:** [`docs/user-guide.md`](docs/user-guide.md)
- **Methodology:** [`docs/explanation/benchmark-methodology.md`](docs/explanation/benchmark-methodology.md)
- **JSON Schema v1 Reference:** [`docs/reference/json-schema-v1.md`](docs/reference/json-schema-v1.md)
- **Architecture & Provenance:** [`docs/architecture/ui-ouncevk-coexistence.md`](docs/architecture/ui-ouncevk-coexistence.md), [`docs/architecture/p0-p1-boundary.md`](docs/architecture/p0-p1-boundary.md), [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md), [`provenance/dependencies.json`](provenance/dependencies.json)
- **Verification & Acceptance:** [`docs/verification/visual-parity.md`](docs/verification/visual-parity.md), [`docs/verification/hardware-acceptance.md`](docs/verification/hardware-acceptance.md), [`docs/verification/fixtures/README.md`](docs/verification/fixtures/README.md)
