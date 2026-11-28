# Dual-Context Hardware Acceptance Checklist (P0-08 / KB-011)

> **Current Verification Status: PENDING CONSOLE ACCESS**
> Host unit tests, ASan+UBSan, SPIR-V compilation checks, `1280×720`/`1920×1080` host UI parity captures, and `KaiBench.nro` cross-compilation have passed. **No real Nintendo Switch 2 hardware runs have been executed yet.** Do **not** mark P0 as `hardware verified` until all required gates below are completed with real console reports, NRO checksums, and capture evidence.

---

## 1. Manual NS2 Test Runbook & Pre-Flight Binary Identity

Because no physical Nintendo Switch 2 console is attached to CI/build hosts, execute these steps manually on console:

1. **Verify & install archive:**
   ```sh
   sha256sum -c KaiBench-v0.1.0-ns2.tar.gz.sha256
   tar -xzf KaiBench-v0.1.0-ns2.tar.gz
   sha256sum -c SHA256SUMS
   cp sdmc/switch/KaiBench/KaiBench.nro /Volumes/<SDCARD>/switch/KaiBench/KaiBench.nro
   ```
2. **Record exact artifact identity & environment:**
   - [ ] Binary installed at `sdmc:/switch/KaiBench/KaiBench.nro` (from `build-ns2/KaiBench.nro` or verified release archive).
   - [ ] Exact binary checksum recorded (`sha256sum KaiBench.nro`): `______________________________`
   - [ ] Release archive checksum recorded (`sha256sum KaiBench-v0.1.0-ns2.tar.gz`): `______________________________`
   - [ ] Console: `Nintendo Switch 2` | Firmware (`HOS`): `__________` | HEN / CFW build: `__________`
   - [ ] Clean environment confirmed: no `sys-clk`, fan overrides, thermal limit overrides, or background overlays; power source & battery level noted (`AC attached` / `Battery ___%`); `sdmc:/config/KaiBench/` initially empty or backed up.
3. **Run dual-context qualification:**
   - Launch `KaiBench.nro` in **Context B (`ns2_native`)** and **Context A (`ns1_compat`, e.g., Seedsow Demo)** using interleaved order `B1 -> A1 -> B2 -> A2 -> B3 -> A3` (`Standard` profile, 30–60 s cooldown between runs).
   - Exercise **Handheld (`1280×720`)** first, then **Docked** separately.
   - Verify `(B) Cancel` unwinds in `<= 1 s` and preserves partial JSON.
   - Copy `sdmc:/config/KaiBench/*.json` and console capture screenshots back for review before updating `provenance/release-status.json` or closing GitHub issue `#1`.

---

## 2. Thermal & Run-Order Hygiene Rules

1. **Identical binary & settings:** Use the **exact same `KaiBench.nro` binary**, firmware, HEN build, and `Standard` profile (`2 warmups / 5 timed samples`) across both Context A and Context B.
2. **Minimum 3 repeats per context:** Execute at least **3 complete `Standard` profile Full Benchmark runs** in Context A and at least **3 complete `Standard` profile Full Benchmark runs** in Context B.
3. **Cooldown between runs:** Allow **30–60 seconds of idle cooldown** (or verify SoC/PCB temperature returns within `<= 2 °C` of baseline where `ts` sensors are supported) between back-to-back runs.
4. **Interleaved order (where feasible):** Alternate Context A and Context B runs (e.g., `B1 -> A1 -> B2 -> A2 -> B3 -> A3`) to avoid thermal drift or battery-state bias.
5. **No cherry-picking:** Never discard runs or select a single best run to satisfy CV gates. Record every run ID and investigate outliers.
6. **Handheld vs. Docked:** Complete the primary 3+3 comparison in **Handheld** mode first, then repeat **Docked** mode separately in both contexts where supported.

---

## 3. Context A: Working 64-bit NS1 Compatibility Title (e.g., Seedsow Demo)

Launch `KaiBench.nro` via `hbmenu` inside an already-established 64-bit Switch 1 compatibility title context (e.g., Seedsow Demo; optionally test a second owned 64-bit NS1 title to detect title-specific policy variance without generalizing from one title).

### 3.1 Context A Probe Verification (`System Info` & `GPU` views)

- [ ] `Launch Context` classifies as `ns1_compat` (Program ID `0x01...` recorded, evidence array populated).
- [ ] `Allowed Core Mask` (`InfoType_CoreMask`) and `Observed CPU` recorded: `__________`
- [ ] `Process Memory` (`Used / Total`) and `NRO Heap Override` recorded: `__________`
- [ ] `CPU / GPU / EMC Clocks` (`clkrst`) and `SoC / PCB Temp` (`ts`) recorded (or explicit `Result` hex code if unsupported).
- [ ] `OunceVK` probe outcome recorded:
  - If available: device name, driver, heaps (`Cap / Budget / Used`), `vk_timestamp` vs `wall_clock_fence`.
  - If unavailable: exact `VkResult` code (`__________`) verified displayed in UI & JSON without CPU fallback or crash.

### 3.2 Context A Standard Runs (Minimum 3 Repeats — Handheld)

| Run # | `run_id` | Status | Single-Core Median (unit) | Multi-Core Median (unit) | Memory Seq/Chase | GPU Result / `VkResult` | Notes / Cooldown Temp |
|---|---|---|---|---|---|---|---|
| A1 | | | | | | | |
| A2 | | | | | | | |
| A3 | | | | | | | |

- [ ] Repeat **Docked** (Context A, 3× Standard or explicit unsupported note): Run IDs `______________________`

---

## 4. Context B: Nintendo Switch 2 Native Title

Launch the **exact same `KaiBench.nro` binary** inside an NS2 native title context on the same HEN/firmware.

### 4.1 Context B Probe Verification (`System Info` & `GPU` views)

- [ ] `Launch Context` classifies as `ns2_native` (Program ID `0x04...` + `kaiHEN` status recorded).
- [ ] `Allowed Core Mask` (`InfoType_CoreMask`) and `Observed CPU` recorded: `__________`
- [ ] `Process Memory` (`Used / Total`) and `NRO Heap Override` recorded: `__________`
- [ ] `OunceVK` device initialized; heap Capacity vs Budget vs Used recorded; timing method (`vk_timestamp` vs `wall_clock_fence`) recorded.

### 4.2 Context B Standard Runs (Minimum 3 Repeats — Handheld)

| Run # | `run_id` | Status | Single-Core Median (unit) | Multi-Core Median (unit) | Memory Seq/Chase | GPU Graphics (`FPS`) & Compute (`GFLOP/s`) | Notes / Cooldown Temp |
|---|---|---|---|---|---|---|---|
| B1 | | | | | | | |
| B2 | | | | | | | |
| B3 | | | | | | | |

- [ ] Confirm offscreen GPU `FPS` is not throttled by display refresh / VSync (`presentation_mode: "offscreen_only"`).
- [ ] Repeat **Docked** (Context B, 3× Standard): Run IDs `______________________`

---

## 5. Calibrated Repeatability (CV) Investigation Gates & Functional Checks

Compute CV across the 3+ `Standard` runs in each context/mode:

| Metric Category | CV Gate Target | Context A Observed CV | Context B Observed CV | Gate Status |
|---|---|---|---|---|
| **Single-Core CPU** workloads | **`<= 3.0%`** | `___%` | `___%` | `PENDING` |
| **Multi-Core CPU** workloads | **`<= 5.0%`** | `___%` | `___%` | `PENDING` |
| **GPU** workloads (Compute & Graphics) | **`<= 5.0%`** | `___%` (or N/A) | `___%` | `PENDING` |

> *Note:* CV targets are investigation gates, not excuses to drop runs. If hardware scheduling or thermal drift pushes CV above threshold, document the cause (clocks, core migration, thermal rise, background activity) and keep the full dataset.

### Functional & Integrity Checks on Real Console

- [ ] **In-app A/B Comparison (`History -> Compare A vs B`):** Compare a Context B (`ns2_native`) run vs Context A (`ns1_compat`) run; verify `Intentional cross-context/mode` classification, lower-is-better latency direction, and `INCOMPARABLE` guard if `timing_method` or `thread_count` differs.
- [ ] **Cancellation Latency:** Press `(B) Cancel` mid-benchmark; confirm transition to `cancelled` in **`<= 1 s`** and partial JSON persisted cleanly without corrupting prior reports.
- [ ] **Low-Memory Contract:** Verify any subtest exceeding available memory ceiling skips cleanly with `SKIPPED_INSUFFICIENT_MEMORY` (`available_bytes` & `required_bytes` recorded) rather than shrinking working sets or render targets.
- [ ] **Storage Hygiene:** Verify all saved files reside solely under `sdmc:/config/KaiBench/*.json` (zero `.tmp` leftovers, zero writes outside app-owned directory).
- [ ] **Controller & Touch + Scaling:** Verify D-pad/left-stick, `(A)/(B)/(X)/(Y)/(+)`, and touch navigation work cleanly in Handheld (`1280×720`) and Docked output without text clipping.
- [ ] **Screen Capture Evidence:** Attach real hardware screenshots (`Overview`, `System Info`, `GPU`, `History Compare`) alongside exported JSON v1 reports.

---

## 6. Release Gate Sign-Off

| Gate | Status | Evidence Required |
|---|---|---|
| Host Unit Tests + ASan/UBSan + SPIR-V + NRO Cross-Build | **PASSED** (CI / Host) | `ctest`, `compile-shaders.sh --check`, `package-release.sh` |
| Context A (`ns1_compat`) 3× Standard Runs | **PENDING CONSOLE ACCESS** | JSON reports + `VkResult` / probe evidence |
| Context B (`ns2_native`) 3× Standard Runs + Validated Vulkan | **PENDING CONSOLE ACCESS** | JSON reports + offscreen Vulkan evidence |
| Handheld vs Docked Repeats + CV Investigation Gates | **PENDING CONSOLE ACCESS** | Signed summary + capture screenshots |
