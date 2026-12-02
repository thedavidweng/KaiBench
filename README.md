<p align="center">
  <img src="docs/images/icon.png" width="112" alt="KaiBench" />
</p>

# KaiBench

KaiBench is an offline, controller-first performance benchmark and hardware diagnostics NRO for Nintendo Switch 2 consoles running kaiHEN. It measures CPU, memory, and Vulkan (OunceVK) GPU subsystems with a Horizon-styled interface, and persists every run as an atomic JSON v1 report for local history and A/B comparison.

The project is still experimental. The KaiBench app runs offline, writes only under `sdmc:/config/kaibench/`, and never touches system files, clocks, fan curves, saves, or the network. This runtime constraint does not restrict development, CI, or maintainer-authorized artifact transfers.

> **Verification Status:** Host unit tests, ASan+UBSan, JSON Schema v1.0 checks, SPIR-V compilation checks, `1280×720`/`1920×1080` host UI parity captures, and `kaibench.nro` cross-compilation are **verified**. Real NS2 native console qualification is **Pending Console Access**. NS1 compatibility-context qualification is an unvalidated roadmap item, not a release gate (see [`docs/verification/hardware-acceptance.md`](docs/verification/hardware-acceptance.md) and [`provenance/release-status.json`](provenance/release-status.json)).

## Screenshots

| Overview (Dark) | CPU Detail (Dark) | Memory Detail (Dark) |
|---|---|---|
| ![Overview in dark theme](docs/images/overview-dark.png) | ![CPU benchmark detail in dark theme](docs/images/cpu-detail-dark.png) | ![Memory benchmark detail in dark theme](docs/images/memory-detail-dark.png) |

## Features

- **Single `hbmenu` entry:** Installs as one standalone Switch 2 NRO (`switch/kaibench/kaibench.nro`, NACP name `KaiBench`).
- **Horizon-styled UI:** Follows the Horizon OS (System Settings) Basic Black palette and layout shared with [KaiLocale](https://github.com/thedavidweng/kailocale), rendered on a `640×360` logical canvas and rasterized by FreeType.
- **Console language:** The interface follows the console language (English, 简体中文, 繁體中文, 日本語, 한국어, Français, Deutsch, Italiano, Español, Nederlands, Português, Русский, Polski, ไทย) and falls back to English. Text is drawn with the Horizon shared system fonts; units, workload names and the saved JSON stay in English. See [ADR 0001](docs/adr/0001-console-language-ui-and-shared-fonts.md).
- **Launch-context classification:** Reports `ns2_native`, `ns1_compat`, or `unknown` using multi-signal probe evidence (`svcGetInfo(InfoType_ProgramId)` + loader/HEN flags + memory/core/Vulkan probes), preserving raw evidence. NS2 native is the validated target; NS1 compatibility behavior remains unqualified and on the roadmap.
- **Honest measurement:** Quick and Standard profiles for CPU (Int/FP32/FP64/NEON/SHA-256/Zstd/Matmul/MT), Memory (sequential bandwidth + Sattolo pointer-chase latency `16 KiB..64 MiB`), and offscreen Vulkan compute & graphics (`1280×720` / `1920×1080`, `vk_timestamp` vs `wall_clock_fence`). Overview shows actual CPU ALU throughput (`GOPS`, single/max-permitted cores) and GPU FP32 throughput (`GFLOP/s`) for the current host Program ID and mode. Compare saved runs by host, raw values, deltas and sample variation. No fabricated normalized scores; unmeasured workloads show `—` / `Not tested`, and `SKIPPED_INSUFFICIENT_MEMORY` skips never downsize datasets.
- **Safe operation:** Read-only system & Vulkan probes, `<= 1 s` cancellation with partial JSON persistence, frozen redraw/telemetry during timed slices, opt-in non-destructive SD Storage benchmarking under a run-scoped `sdmc:/config/kaibench/tmp/run-<run_id>/` (`statvfs` + 512 MiB reserve, ownership-marker cleanup of only benchmark-created files, read-back digest verification), and opt-in `5/10/20 min` CPU stress with live thermal stops at SoC 80 °C or PCB 65 °C (conservative software defaults, not official hardware limits). Long GPU stress is disabled (`disabled_pending_live_display_lifecycle`) because the UI framebuffer is suspended. Clocks, voltages, fan curves, and system thermal limits are never changed.
- **History & comparison:** Saved JSON v1 runs listed newest-first with on-device A/B comparison plus zero-dependency desktop CLI comparison and CI regression gating (`scripts/kaibench_compare.py`).
- **Host Profile:** A read-only scan saves a JSON v1 report (`profile_version` `"2"`) without running CPU, GPU, Memory, Storage, or Stress. It records host identity, process memory (the budget is not installed RAM), CPU and kernel limits, and virtual address space inside the stack, alias, heap, ASLR, and whole-process regions. The opt-in Allocation Test checks pages at increasing sizes under a ceiling and alignment you select. The report retains verified steps if a later attempt fails or you cancel. Known numeric resource values compare across titles and generations in History. A resource difference is not a benchmark regression and not an overall host score. Chromium-NX remains reference-only prior art (`docs/explanation/chromium-nx-prior-art.md`) and is not linked.

## Requirements

- Nintendo Switch 2 kaiHEN (console verification pending; see [`docs/verification/hardware-acceptance.md`](docs/verification/hardware-acceptance.md))

## Installation

1. Download `KaiBench-v0.1.0-ns2.tar.gz` and its `.sha256` from the [latest release](https://github.com/thedavidweng/KaiBench/releases), and optionally verify with `sha256sum -c`.
2. Extract the archive to the root of your SD card so the binary sits at `sdmc:/switch/kaibench/kaibench.nro`.
3. Start kaiHEN, open `hbmenu`, and launch KaiBench.

Reports and config are written only under `sdmc:/config/kaibench/` (atomic JSON v1 writes; existing uppercase `sdmc:/config/KaiBench/` folders remain readable on case-insensitive SD filesystems without migration). To uninstall, delete `sdmc:/switch/kaibench/` and optionally `sdmc:/config/kaibench/`.

## Controls & Behavior

| Input | Action |
|---|---|
| **D-pad / Left Stick** | Move focus, scroll detail lists |
| **A** | Open page / start focused benchmark / toggle History selection |
| **B** | Back / cancel active benchmark (`<= 1 s` unwind) |
| **X** | Toggle Quick / Standard profile (Overview); assign Run A (History) |
| **Y** | Assign Run B (History) |
| **Plus (`+`)** | Exit to `hbmenu` (while idle) |
| **Touch** *(Handheld)* | Tap to focus/confirm; drag vertically to scroll |

- **Risk notice:** Experimental homebrew carries platform and account risks with no claims of undetectability or ban safety.

## Building

Host tests run without Docker, and the Switch 2 NRO builds reproducibly via the pinned `scripts/ns2.Dockerfile` (`devkitpro/devkita64:20260219` + verified `libounce` / `OunceVK` / `glslang` releases):

```sh
# Host unit tests
cmake -B build-host -G Ninja -DKAIBENCH_BUILD_TESTS=ON -DKAIBENCH_WARNINGS_AS_ERRORS=ON
cmake --build build-host && ctest --test-dir build-host --output-on-failure

# ASan + UBSan
cmake -B build-host-san -G Ninja -DKAIBENCH_BUILD_TESTS=ON -DKAIBENCH_ENABLE_SANITIZERS=ON -DKAIBENCH_WARNINGS_AS_ERRORS=ON
cmake --build build-host-san && ctest --test-dir build-host-san --output-on-failure

# SPIR-V, fixtures, provenance & asset checks
./scripts/compile-shaders.sh --check
python3 scripts/verify-ci.py

# Switch 2 NRO + release archive
docker build --platform linux/amd64 -f scripts/ns2.Dockerfile -t kaibench-ns2:latest scripts
./scripts/build-nro.sh
./scripts/package-release.sh
```

### Desktop JSON Comparison & Regression Gate

Compare two saved JSON Schema v1.0 reports offline with `scripts/kaibench_compare.py` (Python 3 standard library only; exit codes `0` OK, `1` regression threshold exceeded, `2` invalid input/schema):

```sh
python3 scripts/kaibench_compare.py baseline.json candidate.json --format markdown --fail-on-regression-pct 5.0
```

See [`docs/user-guide.md`](docs/user-guide.md) for on-console workflows, [`docs/explanation/benchmark-methodology.md`](docs/explanation/benchmark-methodology.md) for measurement methodology, [`docs/reference/json-schema-v1.md`](docs/reference/json-schema-v1.md) for the report schema, and [`docs/architecture/p0-p1-boundary.md`](docs/architecture/p0-p1-boundary.md) for the P0/P1 scope split.

## Credits & License

Licensed under the MIT License ([`LICENSE`](LICENSE)); third-party licenses, bundled font notices, and reference provenance are in [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md) and [`provenance/dependencies.json`](provenance/dependencies.json).

Thanks to the `ouncebrew` (`kaihen`, `libounce`, `OunceVK`, `ounce-devkit`, `ounce-hbmenu`, `ounce-hbloader`), `devkitPro`, and [`KaiLocale`](https://github.com/thedavidweng/kailocale) communities and projects.
