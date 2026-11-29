# Third-Party Licenses & Reference Provenance Audit (KB-002)

KaiBench-owned source code is licensed under the **MIT License** ([`LICENSE`](LICENSE)).

This document records the license, pinned revision, ownership, and reuse/reimplementation decision for every toolchain package, statically linked library, and reference repository listed in `SPEC.md`.

- Machine-readable dependency & shader provenance: [`provenance/dependencies.json`](provenance/dependencies.json)
- Verbatim third-party license texts bundled in release archives: [`provenance/licenses/`](provenance/licenses/)

## Active P0 Toolchain & Linked/Distributed Components (`KaiBench.nro`)

| Component | Source / Package | Pinned Revision / Version | License | P0 Role & Distribution Status |
|---|---|---|---|---|
| devkitA64 | [Official devkitPro image](https://hub.docker.com/r/devkitpro/devkita64/tags) | `20260219`, devkitA64 `r29.2-1` (GCC 15.2.0) | GCC GPL-3.0-or-later with Runtime Library Exception | NS2 cross-compiler and packaging tools. The image digest is recorded in the provenance manifest. |
| `libounce` | `ouncebrew/libounce` | `20261127-1` (`00c83479fa023404d71736eaa9afe95fbfc303e8`) | ISC (bundles `mimalloc` under MIT) | **Runtime & platform library (Active).** Linked statically (`-lnx`); supplies SVC, HID, `NWindow`, linear `Framebuffer`, `vi2`, timers, and `fs`. |
| `OunceVK` | `ouncebrew/ouncevk` (`portlibs/switch2/lib/libvulkan.a`) | `20261123.1-1` (`97d70925dcd8ccab07f308e9dfd0ee5812e4a01c`) (Mesa `26.2.2` in `vulkan.pc`) | MIT (Mesa core) + Zlib | **Vulkan 1.0–1.4 driver (Active).** Linked statically via `-lvulkan` (`libouncevk.a`) for P0 Vulkan probes and offscreen GPU workloads. `libouncevk-gl.a` / EGL / Zink is **not** used. |
| kaiHEN client headers | [ouncebrew/kaihen](https://github.com/ouncebrew/kaihen) | `20261127.1-1` | ISC | Inline client API for the guarded, read-only HEN status probe. |
| `zstd` (P0 `KB-005`) | [meta/zstd](https://github.com/meta/zstd) | `1.6.0` (`916e8e70b33317d469a41ee837e47317807815c8`) | BSD-3-Clause (elected under dual BSD-3-Clause / GPL-2.0) | Built and linked statically in CI for CPU compression and decompression with lossless round-trip verification. |
| FreeType | `switch-freetype` (host: Homebrew `freetype`) | `2.13.3-1` | FreeType License (FTL), elected under dual FTL / GPL-2.0 ([`LICENSES/FTL.TXT`](LICENSES/FTL.TXT)) | **UI text rasterizer (Active).** Rasterizes the Horizon shared fonts on NS2 and the embedded Noto Sans subsets on host; used on host and NS2. Portions of this software are copyright © The FreeType Project (www.freetype.org). All rights reserved. |
| HarfBuzz | `switch-harfbuzz` | `10.0.1-1` | Old MIT ([`LICENSES/harfbuzz-Old-MIT.txt`](LICENSES/harfbuzz-Old-MIT.txt)) | Linked transitively via FreeType's pkg-config dependency chain. |
| libpng | `switch-libpng` | `1.6.48-1` | libpng License ([`LICENSES/libpng-LICENSE.txt`](LICENSES/libpng-LICENSE.txt)) | Linked transitively via FreeType. |
| zlib | `switch-zlib` | `1.3.1-1` | zlib License ([`LICENSES/zlib-LICENSE.txt`](LICENSES/zlib-LICENSE.txt)) | Linked transitively via FreeType. |
| bzip2 | `switch-bzip2` | `1.0.8-1` | bzip2 BSD-style ([`LICENSES/bzip2-LICENSE.txt`](LICENSES/bzip2-LICENSE.txt)) | Linked transitively via FreeType. |
| Noto Sans Regular (Latin, Cyrillic subset) | [notofonts/latin-greek-cyrillic](https://github.com/notofonts/latin-greek-cyrillic) | `d14cc173a70dc57962ed2d4ad278fc9df83bf9f3` | SIL Open Font License 1.1 ([`assets/fonts/OFL-1.1.txt`](assets/fonts/OFL-1.1.txt)) | **Host-only UI font ([`assets/fonts/NotoSans-Latin-Subset.ttf`](assets/fonts/NotoSans-Latin-Subset.ttf)).** Embedded in host builds and tests, which have no Horizon shared fonts. Not linked into `KaiBench.nro`. Copyright 2022 The Noto Project Authors. |
| Noto Sans Thai Regular (subset) | [notofonts/thai](https://github.com/notofonts/thai) | `d14cc173a70dc57962ed2d4ad278fc9df83bf9f3` | SIL Open Font License 1.1 ([`assets/fonts/OFL-1.1.txt`](assets/fonts/OFL-1.1.txt)) | **Thai UI font ([`assets/fonts/NotoSansThai-Subset.ttf`](assets/fonts/NotoSansThai-Subset.ttf)).** Embedded in host builds and `KaiBench.nro`. Copyright 2022 The Noto Project Authors. |
| Horizon shared fonts | `plGetSharedFontByType` | console firmware | Nintendo system fonts | **Runtime only.** Loaded from the console for Latin, Cyrillic, Japanese, Chinese and Korean UI text; never bundled or redistributed. |
| `glslang` | [KhronosGroup/glslang](https://github.com/KhronosGroup/glslang) | `16.6.0` | BSD-3-Clause AND Apache-2.0 AND MIT | Build-time compiler for embedded SPIR-V. |

## Reference Repositories (Inspected for Methodology & Selective Reuse)

| Reference | Source | Pinned Revision | License | Audit Finding & Reuse Decision |
|---|---|---|---|---|
| `nxdiag` | `GGLinnk/nxdiag` | `0d49333d010314084d6f68f72c878a839a26ead8` | MIT | **Selective reference / compatible.** Prior art for SVC probe verdict structure, JSON report structure, and CPU/memory kernel ideas. Its `deko3d` GPU backend and `libnx` NS1 assumptions are **not** portable to NS2/OunceVK. |
| `kaihen` (non-`libkaihen/` components) | `ouncebrew/kaihen` | `8f76252273dd6b60d53c77d9b2a9e602ed2415e9` | **GPL-2.0-only** (`bootstrap/`, `common/`, `hen/`, `ro/`, root `Makefile`, with `0BSD` exemption for Nintendo-authored code); **`libkaihen/` & `release/Makefile` are ISC** | **Per-directory audit corrected:** Only `libkaihen/` ISC client headers (`kaihen.h`, `kaihen/protocol.h`) are used in `KaiBench.nro`. The GPL-2.0-only `hen/`, `ro/`, `bootstrap/`, and `common/` components are **not** included or linked. |
| `okaihen` | `HerXayah/okaihen` | `30ba908d976c79223f7dae2ea2ecdd04fd588718` | **GPL-2.0** | **Reference only — do not bundle.** Explains NS1 compatibility-title launch policy (`main.npdm` / Program ID retention); never bundle CFW code. |
| `libnx`, `nx-hbmenu`, `nx-hbloader` | `switchbrew/*` | `b156b477`, `089fdf85`, `82b95122` | ISC | **Reference only.** `libounce` supersedes `libnx` for NS2; `nx-hbmenu`/`nx-hbloader` define `sdmc:/switch/<App>/<App>.nro` convention. |
| `vkpeak` | `nihui/vkpeak` | `f37dab4c421781bf047face221dbaf6ae112a5e7` | MIT | **Methodology & permissive shader reference.** Useful for FP32/FP16 Vulkan compute operation counting and feature gating in `KB-009`. |
| `tinymembench` | `ssvb/tinymembench` | `a2cf6d7e382e3aea1eb39173174d9fa28cad15f3` | MIT | **Methodology & permissive pattern reference.** Useful for dependent pointer-chase latency and bandwidth separation in `KB-006`. |
| `vkmark` | `vkmark/vkmark` | `83a128d65b1adddfacb4fa2e555a7e90817a7266` | **LGPL-2.1** | **Methodology reference only.** Static linking of LGPL-2.1 code inside a monolithic NRO triggers relinking/source-object obligations; elementary offscreen Vulkan scenes are implemented independently in `KB-008`. |
| `TegraBurn-NX` | `NaGaa95/TegraBurn-NX` | `2c71b185975eeb58e1a14165e6f96ac10253fec5` | **None / Unlicensed** | **Methodology reference only — do NOT copy code.** Repository has no LICENSE file; excludes `sys-clk`, forwarders, and HBL thread swapper. |
| `STREAM` | `cs.virginia.edu/stream` | Standard specification | STREAM Custom / Attribution | **Methodology reference only.** Respect STREAM naming/publication rules; do not claim official STREAM compliance unless all rules are satisfied. |
| `coremark-pro` | `eembc/coremark-pro` | `4832cc67b0926c7a80a4b7ce0ce00f4640ea6bec` | Apache-2.0 + EEMBC Acceptable Use / Trademark Agreement | **Methodology reference only — do NOT reuse code or trademark.** Strict trademark and indemnification terms forbid claiming CoreMark-PRO results on derived code. |
| `libjpeg-turbo` | `libjpeg-turbo/libjpeg-turbo` (`switch-libjpeg-turbo`) | `5b2e0e9269f1fff760d867be97b7ba5f79188227` | IJG + BSD-3-Clause | **Deferred to P1 (US-13).** Not linked in P0. |
| `Plutonium` | `XorTroll/Plutonium` | `c98c7e1837c76824b27284709c48429d1407e9c0` | MIT | **Not used.** Depends on SDL2/EGL/Zink; rejected in favor of native `libounce` linear `Framebuffer` (`KB-001`). |
| `sdbench-nx2` | [`OverkillLabs3/sdbench-nx2`](https://github.com/OverkillLabs3/sdbench-nx2) | `f3b76575384f52ce085c7483ec9ffb229cf262c4` (`v1.0.0`) | MIT (`Copyright (c) 2026 OverkillLabs3`) | **Selective methodology & workload adaptation (`KB-014`).** Adapted the 4 KiB-aligned incompressible byte pattern, sequential/random 4 KiB/small-file workload matrix, and block-size write sweep (`64 KiB`–`16 MiB` `fsync`, `no-fsync`, `ftruncate` pre-sized) into `src/bench/storage_workloads.cpp` with KaiBench `statvfs` + 512 MiB reserve preflight, RAII cleanup under `sdmc:/config/KaiBench/tmp/`, read-back digest verification, and JSON Schema v1 comparability metadata. |

## Project License

KaiBench is licensed under the MIT License ([`LICENSE`](LICENSE)). The linked stack (`libounce` ISC, `mimalloc` MIT, `OunceVK` MIT/Zlib, `kaihen` `libkaihen/` ISC headers, `zstd` BSD-3-Clause, FreeType FTL, HarfBuzz Old MIT, libpng, zlib, bzip2, Noto Sans and Noto Sans Thai OFL-1.1) is compatible with that choice. KaiBench does **not** statically link GPL-2.0-only `kaihen` components (`bootstrap/`, `hen/`, `ro/`) or LGPL-2.1 `vkmark` sources, and it avoids copying unlicensed (`TegraBurn-NX`) or trademark-restricted (`coremark-pro`) code. Notice texts for distributed components are in [`provenance/licenses/`](provenance/licenses/) and bundled in every release archive.
