# KaiBench User Guide

This guide covers installing `KaiBench.nro`, navigating the dashboard on Nintendo Switch 2, running benchmarks, and comparing launch contexts locally.

> **Verification Notice:** Host tests and `KaiBench.nro` cross-compilation are verified. Real Nintendo Switch 2 console testing (`ns2_native` and `ns1_compat` qualification) is **Pending Console Access**.

## 1. Installation (`hbmenu`)

1. Copy `KaiBench.nro` to your SD card at:
   ```text
   sdmc:/switch/KaiBench/KaiBench.nro
   ```
   (If using a release archive `KaiBench-v*-ns2.tar.gz`, verify `sha256sum -c SHA256SUMS` and extract `sdmc/` onto the root of your SD card. The archive also includes `LICENSE` (MIT), `THIRD_PARTY_LICENSES.md`, and `provenance/licenses/` notices.)
2. Launch `KaiBench` from `hbmenu` inside your target homebrew launch context (Switch 2 native title or 64-bit Switch 1 compatibility title).
3. KaiBench writes saved JSON v1 reports **only** under:
   ```text
   sdmc:/config/KaiBench/
   ```
   KaiBench never connects to the internet, modifies system files/clocks/fan curves, or writes outside `sdmc:/config/KaiBench/`.

## 2. Controls (Controller & Touch)

- **D-Pad / Left Stick:** Move focus between sidebar items or content controls, and scroll detail lists.
- **A:** Open focused sidebar tab, toggle run selection `[A]`/`[B]` in History, or start the focused benchmark action.
- **B:** Return focus to sidebar, back out of Comparison view, or **Cancel** an active benchmark (`<= 1 s` unwind).
- **X:** On **Overview**, toggle Full Benchmark profile between `Standard (2w / 5s)` and `Quick (1w / 3s)`. In **History**, assign Run `A`.
- **Y:** In **History**, assign Run `B`.
- **+ (Plus):** Exit cleanly when idle (disabled while a benchmark is actively running).
- **Touchscreen:** Tap sidebar tabs, context strip, profile buttons, History rows, or drag vertically to scroll.

## 3. Pages & Workflows

- **Overview:** Shows device/operation mode (`Handheld` / `Docked`), inferred `Launch context` (`Switch 2 native title`, `Switch 1 compatibility title`, or `Unknown`), subsystem summary cards (`Single-Core`, `Multi-Core`, `GPU Vulkan`), and the **Run Full Benchmark** button.
- **CPU / Memory / GPU:** Run individual subsystem suites with either `Run Quick (1w / 3s)` or `Run Standard (2w / 5s)` and inspect canonical raw units (`GOPS`, `GFLOP/s`, `MiB/s`, `ns`, `MTris/s`, `MPix/s`, `MTex/s`, `FPS`, `KDraws/s`), CV%, and skipped/unsupported reasons.
- **Storage & Stress Test:** Listed in the approved navigation and clearly marked **Planned for P1 (unavailable in P0)** with zero fabricated metrics.
- **History & Comparison:** Lists saved JSON v1 runs newest-first. Select two distinct runs (`A` and `B`) and press **Compare A vs B** to inspect deltas, lower-is-better latency ratios, environment differences, and comparability guards.
- **System Info:** Inspects read-only probes (Program ID, HOS/firmware, process memory budget vs usage, NRO heap override vs allocator stats, allowed core mask vs observed CPU, clocks, temperatures, Vulkan availability, and launch-context evidence).

## 4. Known Scope & Limitations (P0)

- **Score Pending:** P0 reports raw measured units (`Measured` / `Partial`); normalized category scores (`1000`-scale) are deferred to P1 (`KB-013`) until a real NS2 native baseline is measured.
- **Unsupported Capabilities:** If Vulkan (`OunceVK`) or sensors (`clkrst`, `ts`) are unavailable in a launch context (such as an NS1 compatibility title), KaiBench records the raw `Result`/`VkResult` and disables affected workloads without silently substituting CPU or fake values.
