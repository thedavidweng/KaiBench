# KaiBench User Guide

This guide covers installing `kaibench.nro`, navigating the dashboard on Nintendo Switch 2, running benchmarks, and comparing saved runs locally.

> **Verification Notice:** NS2 native Docked runs have produced complete reports. Full hardware acceptance, repeatability gates, and the new host-comparison UI still require console validation. Host report replay is not a new hardware run. NS1 compatibility-context qualification remains on the roadmap and is not required for the current release.

## 1. Installation (`hbmenu`)

1. Copy `kaibench.nro` to your SD card at:
   ```text
   sdmc:/switch/kaibench/kaibench.nro
   ```
   (If using a release archive `KaiBench-v*-ns2.tar.gz`, verify `sha256sum -c SHA256SUMS` and extract `sdmc/` onto the root of your SD card. The archive also includes `LICENSE` (MIT), `THIRD_PARTY_LICENSES.md`, and `provenance/licenses/` notices.)
2. Launch `KaiBench` from `hbmenu` inside your Switch 2 native title homebrew context. NS1 compatibility-context qualification remains on the roadmap.
3. KaiBench writes saved JSON v1 reports **only** under:
   ```text
   sdmc:/config/kaibench/
   ```
   KaiBench never connects to the internet, modifies system files/clocks/fan curves, or writes outside `sdmc:/config/kaibench/`.

## 2. Controls (Controller & Touch)

- **D-Pad / Left Stick:** Move focus between sidebar items or content controls, and scroll detail lists.
- **A:** Open focused sidebar tab, toggle run selection `[A]`/`[B]` in History, or start the focused benchmark action.
- **B:** Return focus to sidebar, back out of Comparison view, or **Cancel** an active benchmark (`<= 1 s` unwind).
- **X:** On **Overview**, toggle the performance benchmark profile between `Standard (2w / 5s)` and `Quick (1w / 3s)`. In **History**, assign Run `A`.
- **Y:** On **Overview**, open saved-run comparison. In **History**, assign Run `B` (the reference).
- **+ (Plus):** Exit cleanly when idle (disabled while a benchmark is actively running).
- **Touchscreen:** Tap sidebar tabs, context strip, profile buttons, History rows, or drag vertically to scroll.

## 3. Pages & Workflows

- **Overview:** Shows current host Program ID, operation mode, launch context, and actual median throughput: `CPU Single-Core` = Integer ALU `cpu.int.single` in GOPS, `CPU Multi-Core` = Integer ALU `cpu.int.mt.max` in GOPS with the measured thread count, and `GPU Compute` = FP32 FMA `gpu.compute.fp32.fma` in GFLOP/s. These are named measurements, not composite scores. Saved results must match the current host ID, launch context, and known operation/performance modes; launching under a different host does not relabel the previous host's results. Each suite's source profile/status appears below the cards. **Run Performance Benchmark** runs CPU, memory and GPU only. Storage and Stress Test remain separate opt-in suites.
- **CPU / Memory / GPU:** Run individual subsystem suites with either `Run Quick (1w / 3s)` or `Run Standard (2w / 5s)` and inspect canonical raw units (`GOPS`, `GFLOP/s`, `MiB/s`, `ns`, `MTris/s`, `MPix/s`, `MTex/s`, `FPS`, `KDraws/s`), CV%, and skipped/unsupported reasons.
- **Storage:** Opt-in non-destructive SD tests (sequential read/write, random 4 KiB, small files, and a block-size write sweep). Each run uses its own directory `sdmc:/config/kaibench/tmp/run-<run_id>/` with an ownership marker. Cleanup deletes only files that run created. A free-space check keeps a 512 MiB reserve and never shrinks the dataset. The I/O path label is `hos_fs_cached_possible` on the console.
- **Stress Test:** Bounded CPU presets of 5, 10, and 20 minutes with live SoC and PCB checks at each telemetry interval. The run stops with `THERMAL_ABORT` if SoC reaches 80 °C (80,000 mC) or PCB reaches 65 °C (65,000 mC), or if a required sensor becomes invalid (`THERMAL_SENSOR_LOST`). Those temperatures are conservative software protection defaults, not official hardware limits. Long GPU stress stays off with status `disabled_pending_live_display_lifecycle`, because OunceVK suspends the UI framebuffer. KaiBench does not change clocks, voltages, fan curves, or system thermal limits. Cancel with **B** still unwinds within 1 second and saves the report.
- **History & Comparison:** Open **Compare saved runs** (or press **Y**) from Overview. History shows each run's host Program ID, timestamp, suite, profile, context, mode and status. Select two distinct runs (`A` and reference `B`) and press **Compare A vs B**. The first rows show CPU, GPU and memory headline metrics, raw values, deltas, ratios and sample CV where available. Positive normalized gain means A is faster, including reversed ratios for lower-is-better latency. Scroll for the remaining metrics and environment differences. Different profiles, GPU timing methods, datasets or workload definitions do not receive a misleading percentage.
- **System Info:** Inspects read-only probes (Program ID, HOS/firmware, process memory budget vs usage, NRO heap override vs allocator stats, allowed core mask vs observed CPU, clocks, temperatures, Vulkan availability, and launch-context evidence).
- **Host Profile:** **Scan** saves a read-only profile of the host identity, memory, CPU, kernel limits, virtual regions, and graphics. **Allocation Test** opens a confirmation with **X** for the ceiling (256, 512, or 1024 MiB) and **Y** for alignment (4 KiB, 64 KiB, or 2 MiB). Touch either option to cycle it. The ladder starts at 2 MiB, rechecks the allocator budget before each step, and releases each block after writing and reading back one word per 4 KiB page. The report records the last attempted size, effective ceiling, largest allocator reservation, largest verified size, and stop reason. A later failure or cancellation retains earlier verification. The result describes the tested sizes under the observed conditions. Physical mapping, JIT, and hardware video decoding stay untested. EGL/OpenGL ES stays unsupported. History compares observations with their statuses and leaves them outside the benchmark regression gate.

### Comparing two title-swap hosts

1. Launch the same `kaibench.nro` under host A. Note its Program ID on Overview and run **Standard**.
2. Exit, switch to host B, check that Program ID changed, and run **Standard** again. Reports stay on the SD card across launches.
3. Open **Compare saved runs**. Select one result for each host, then **Compare A vs B**. B is the reference, not necessarily the earlier run.
4. Keep firmware, NRO, Handheld/Docked mode, power conditions and cooldown comparable. Repeat at least three times per host; compare the pattern across runs, not just the best result or a difference smaller than the observed variation.

Program ID is the current process identity reported by `svcGetInfo`, not a resolved game name or proof of a donor's resource policy. If both launches report the same ID, the app cannot distinguish those donors from this probe. Differences are observations, not proof that the host caused them. Core masks, memory budgets, clocks, performance configuration, temperature, firmware and build differences are shown when the saved probes provide them; unavailable probes remain unknown.

## 4. Language

KaiBench reads the console language (read-only) when it starts and shows the interface in English, Simplified or Traditional Chinese, Japanese, Korean, French, German, Italian, Spanish, Dutch, Portuguese, Russian, Polish or Thai. Other languages show English. Change the language in System Settings and relaunch KaiBench. Units, workload names, status identifiers and the saved JSON stay in English in every language, so reports compare across consoles.

## 5. Known Scope & Limitations (P0)

- **No composite score yet:** Raw measurements and two-run percentage comparisons work without a universal baseline. Normalized category scores (`1000`-scale) remain deferred to P1 (`KB-013`) until a real NS2 native baseline is measured.
- **Unsupported Capabilities:** If Vulkan (`OunceVK`) or sensors (`clkrst`, `ts`) are unavailable, KaiBench records the raw `Result`/`VkResult` and disables affected workloads without silently substituting CPU or fake values. NS1 compatibility-context behavior has not been qualified on hardware.
- **System Clock:** Run IDs and report timestamps use the console clock. KaiBench stays offline and does not synchronize or change system time; correct the console date and time in System Settings if they are inaccurate.
- **GPU Display Handoff:** Before each performance or GPU-only run, a confirmation page explains the temporary black screen and defaults to **Back**. Choose **Start benchmark** explicitly to continue. These runs close the software framebuffer so Vulkan can exclusively use the GSV GPU session. The screen may go blank until the run ends; wait without powering off or restarting. **B** still requests cancellation; wait for the screen to return. CPU/Memory-only runs retain their progress UI. Performance/GPU live progress is a known limitation of this handoff, not a completed visual acceptance gate.
- **Startup Diagnostics:** If KaiBench returns to `hbmenu` before showing its dashboard, retrieve `sdmc:/config/kaibench/lifecycle.log` along with any JSON reports. The log records graphics initialization stages and raw results.
