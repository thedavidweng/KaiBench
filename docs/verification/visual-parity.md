# Visual Parity Review (`1280×720` & `1920×1080` Scaling)

**Verification Status:** Passed on host software renderer (`kaibench::ui::Canvas` + `render_app_frame`). Hardware console capture screenshots remain **Pending Console Access**.

## Normative Reference

- Editable source: [`design/overview.svg`](../../design/overview.svg)
- Approved target: [`design/overview.png`](../../design/overview.png)
- Logical canvas: `640 × 360` (16:9), scaled cleanly to `1280 × 720` (2×) and `1920 × 1080` (3×) without decorative 3D scenes, gradients, neon accents, or unapproved structural changes.

## Side-by-Side Comparison (`1280×720` Overview vs. `design/overview.png`)

| Element | Normative Spec (`SPEC.md` / `design/overview.png`) | Rendered Output (`01_overview_idle_1280x720.png`) | Status |
|---|---|---|---|
| Header (`y=0..48`) | `#191b20` fill, `#303239` divider at `y=48`, `KaiBench` left (`x=22`), `v0.1 · Switch 2` right (`x=618`) | Exact palette & alignment (`2x` scaled to `1280×720`) | Pass |
| Sidebar (`x=15..144`) | `Overview`, `CPU`, `GPU`, `Memory`, `Storage`, `Stress Test`, `History`, `System Info` at 28-unit spacing; divider at `x=157` | Exact item order, spacing, active `#343842` pill, and `#303239` divider | Pass |
| Overview Header & Context | `System overview`, `Nintendo Switch 2 · Handheld`, context strip (`x=175, y=112, 443×34`) with `#79dda9` dot | Exact coordinates, dot position `(188, 129)`, and `#262a32` strip | Pass |
| Summary Cards (`y=158`) | 3 equal `141×76` cards (`10`-unit gaps): `Single-Core`, `Multi-Core`, `GPU Vulkan` showing `—` and `Not tested` | Exact card geometry, `#1d2026` fill, `#30343b` border, `—` / `Not tested` | Pass |
| Primary CTA (`y=246`) | `Run Full Benchmark` (`443×39`, `#f1f3f5` fill, `#15171a` text) + profile subtitle | Exact geometry, contrast, focus outline, and `(X) Switch` profile hint | Pass |
| Footer (`y=323..360`) | `#303239` divider at `y=323`, `Local results only` left, dynamic controller hints right | Exact divider and dynamic action hints (`(A)`, `(B)`, `(X)`, `(+)`) | Pass |

*Acceptable renderer difference:* The bitmap renderer uses a self-contained crisp `7×10` pixel glyph rasterizer and renders controller hints as literal `(A)` / `(B)` / `(X)` / `(+)` labels rather than circular SVG badges, preserving readability at both `1280×720` and `1920×1080`.

## Captured States & Findings

Generated via `KAIBENCH_DUMP_SCREENSHOTS_DIR=... ./build-host/kaibench_visual_parity_tests`:

| Capture | State Covered | Key Findings |
|---|---|---|
| [`01_overview_idle_1280x720.png`](screenshots/01_overview_idle_1280x720.png) | Idle Overview (`1280×720`) | Matches `design/overview.png` hierarchy, spacing, and dark palette. |
| [`02_overview_docked_1920x1080.png`](screenshots/02_overview_docked_1920x1080.png) | Docked Overview (`1920×1080`, 3×) | Clean integer scaling (`Docked`), zero clipping or margin overflow. |
| [`03_overview_measured_sidebar_focus.png`](screenshots/03_overview_measured_sidebar_focus.png) | Measured/Partial cards + Sidebar focus | Active `Overview` (`#343842` fill) stays distinct from focused `History` (`#a9aeb9` border); no uncalibrated numeric scores shown. |
| [`04_progress_running.png`](screenshots/04_progress_running.png) | Active benchmark progress | Restrained progress card, percentage bar, frozen-redraw disclosure, `(B) Cancel Benchmark`. |
| [`05_progress_cancelling.png`](screenshots/05_progress_cancelling.png) | Cancel requested state | Warning indicator (`#e0a956`), `Cancelling...` CTA, slice unwind status. |
| [`06_cpu_detail.png`](screenshots/06_cpu_detail.png) | CPU detail (`Quick`/`Standard` + rows) | Canonical units (`GOPS`, `GFLOP/s`, `MiB/s`), CV%, scaling ratio, `SKIPPED_INSUFFICIENT_MEMORY`. |
| [`07_memory_detail_chart.png`](screenshots/07_memory_detail_chart.png) | Memory detail + 13-point latency chart | Log-scaled bars (`16K..32M`), `SKIP` marker on `64M`, inference summary stored separately, payload vs bus accounting. |
| [`08_gpu_detail_vulkan.png`](screenshots/08_gpu_detail_vulkan.png) | GPU detail (`OunceVK` active) | `[vk_timestamp]` badge, heap Capacity vs Budget vs Used, FP16/RT probe status. |
| [`09_gpu_detail_unavailable.png`](screenshots/09_gpu_detail_unavailable.png) | GPU detail (Vulkan unavailable) | Explicit `VK_ERROR_INITIALIZATION_FAILED (-3)` and no-CPU-fallback state. |
| [`10_storage_planned.png`](screenshots/10_storage_planned.png) | Storage (P1 planned) | Honest `— (Not implemented in P0)` state, zero fake IOPS/MiB/s. |
| [`11_stress_test_planned.png`](screenshots/11_stress_test_planned.png) | Stress Test (P1 planned) | Honest P1 planned status displaying only real thermal probe values. |
| [`12_system_info.png`](screenshots/12_system_info.png) | System Info probes | Launch context, Program ID, memory budget vs usage, NRO heap vs allocator, clocks, temps. |
| [`13_history_list.png`](screenshots/13_history_list.png) | History list (`[A]` / `[B]` selected) | Chronological JSON v1 entries with profile, context, mode, and status. |
| [`14_history_compare.png`](screenshots/14_history_compare.png) | Comparison (`A vs B`) | Intentional cross-context classification, partial-run warning, `Back (B)`, no cause auto-attribution. |
| [`15_edge_long_clipping.png`](screenshots/15_edge_long_clipping.png) | Long string / missing telemetry clipping | Scrolled `System Info` confirms `draw_text_clipped` truncates long device/evidence strings cleanly with `...` inside `kContentW`. |

### Fix Applied During Visual Audit

- Updated `draw_overview_page` in [`src/ui/renderer.cpp`](../../src/ui/renderer.cpp) to use `draw_text_clipped` for the Overview mode subtitle (`Nintendo Switch 2 · <mode>`) so unexpected/long mode strings cannot overflow `kContentW`.
