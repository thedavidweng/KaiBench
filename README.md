# KaiBench

Offline, standalone, controller-first performance benchmark and hardware diagnostics NRO for Nintendo Switch 2.

> **Current Status (Phase 0 / P0-01):** Host unit tests and `KaiBench.nro` cross-compilation against `ounce-devkit` (`libounce` + `OunceVK`) are verified. Real Nintendo Switch 2 hardware execution and dual-context qualification (`ns2_native` / `ns1_compat`) are **pending hardware testing**.

## Installation & Storage Layout (`hbmenu`)

- Binary path: `sdmc:/switch/KaiBench/KaiBench.nro`
- App-owned config & reports: `sdmc:/config/KaiBench/` (no network calls, no writes outside app-owned paths)

## Building & Testing

### Host Build & Tests (C++20)

```bash
cmake -B build-host -G Ninja -DKAIBENCH_BUILD_TESTS=ON
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

With AddressSanitizer and UndefinedBehaviorSanitizer:

```bash
cmake -B build-host-san -G Ninja -DKAIBENCH_BUILD_TESTS=ON -DKAIBENCH_ENABLE_SANITIZERS=ON
cmake --build build-host-san
ctest --test-dir build-host-san --output-on-failure
```

### Cross-Building `KaiBench.nro` (Switch 2 / `ounce-devkit`)

Using the documented script (auto-detects local `$DEVKITPRO/libounce/cmake/Switch2.cmake` or falls back to Docker image `ounce-devkit:latest`):

```bash
./scripts/build-nro.sh
```

Output artifact: `build-ns2/KaiBench.nro`.

## Architecture & Scope Docs

- Visual references: [`design/overview.svg`](design/overview.svg), [`design/overview.png`](design/overview.png)
- UI + `OunceVK` coexistence decision: [`docs/architecture/ui-ouncevk-coexistence.md`](docs/architecture/ui-ouncevk-coexistence.md)
- P0 vs. P1 scope boundary: [`docs/architecture/p0-p1-boundary.md`](docs/architecture/p0-p1-boundary.md)
- Third-party license & provenance audit: [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md), [`provenance/dependencies.json`](provenance/dependencies.json)
