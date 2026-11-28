# Third-Party Licenses & Reference Provenance Audit (KB-002)

KaiBench-owned source code is licensed under the **MIT License** ([`LICENSE`](LICENSE)).

This document records the license, pinned revision, ownership, and reuse/reimplementation decision for every toolchain package, statically linked library, and reference repository listed in `SPEC.md`.

- Machine-readable dependency & shader provenance: [`provenance/dependencies.json`](provenance/dependencies.json)
- Verbatim third-party license texts bundled in release archives: [`provenance/licenses/`](provenance/licenses/)

## Active P0 Toolchain & Linked/Distributed Components (`KaiBench.nro`)

| Component | Source / Package | Pinned Revision / Version | License | P0 Role & Distribution Status |
|---|---|---|---|---|
| devkitA64 | [Official devkitPro image](https://hub.docker.com/r/devkitpro/devkita64/tags) | `20260219`, devkitA64 `r29.2-1` (GCC 15.2.0) | `GPL-3.0-or-later WITH GCC-exception-3.1` (`libstdc++`, `libgcc`) + Newlib permissive licenses | NS2 cross-compiler, runtime libraries, and packaging tools. Container digest recorded in `provenance/dependencies.json`. |
| `libounce` | `ouncebrew/libounce` | `20261127-1` (`00c83479fa023404d71736eaa9afe95fbfc303e8`) | ISC (bundles `mimalloc` under MIT; `libnx` heritage under ISC) | **Active static library (`-lnx`).** Supplies SVC, HID, `NWindow`, linear `Framebuffer`, `vi2`, `pl:u`, `applet`, timers, and `fs`. Notices: `libounce-ISC.txt`, `libnx-ISC.txt`, `mimalloc-MIT.txt`. |
| `OunceVK` | `ouncebrew/ouncevk` (`portlibs/switch2/lib/libvulkan.a`) | `20261123.1-1` (`97d70925dcd8ccab07f308e9dfd0ee5812e4a01c`) (Mesa `26.2.2` in `vulkan.pc`) | MIT (Mesa core) AND Zlib | **Active static library (`-lvulkan` → `libouncevk.a`).** Used for P0 Vulkan probes and offscreen GPU workloads. `libouncevk-gl.a` / EGL / Zink is **not** used. Notices: `ouncevk-mesa-license.rst`, `ouncevk-zlib-license.txt`. |
| `kaihen` client headers (`libkaihen/`) | [ouncebrew/kaihen](https://github.com/ouncebrew/kaihen) | `20261127.1-1` (`8f76252273dd6b60d53c77d9b2a9e602ed2415e9`) | **ISC** (`libkaihen/LICENSE` & `SPDX-License-Identifier: ISC`) | **Active inline headers only (`kaihen.h`, `kaihen/protocol.h`).** Used for the guarded, read-only HEN status probe. `libkaihen.a` (`kaihen-jit.o`) and `libkaihen_plugin.a` are not linked; GPL-2.0 `hen/`/`ro/`/`bootstrap/`/`common/` code is never included or linked. Notice: `kaihen-ISC.txt`. |
| `zstd` (P0 `KB-005`) | [meta/zstd](https://github.com/meta/zstd) | `1.6.0` (`916e8e70b33317d469a41ee837e47317807815c8`) | BSD-3-Clause (elected under dual BSD-3-Clause / GPL-2.0) | **Active static library (`libzstd.a`).** Built from pinned source for CPU compression/decompression with lossless round-trip verification. Notice: `zstd-BSD-3-Clause.txt`. |
| `switch-freetype` | devkitPro `switch-portlibs` | `2.13.3-1` (`freetype2.pc` `26.2.20`) | **FTL** (FreeType License, elected over GPL-2.0-or-later) | **Active static library (`-lfreetype`).** Renders `pl:u` system shared fonts on Switch 2 (with built-in `7×10` bitmap fallback when unavailable). Notice: `switch-freetype-FTL.txt`. Portions of this software are copyright © 2025 The FreeType Project (www.freetype.org). All rights reserved. |
| `switch-harfbuzz` | devkitPro `switch-portlibs` | `10.0.1-1` | **Old-MIT** (upstream `COPYING`; note devkitPro `.PKGINFO` tags `LGPL`) | **Active transitive static dependency of `switch-freetype` (`-lharfbuzz`).** Notice: `switch-harfbuzz-Old-MIT.txt`. |
| `switch-libpng` | devkitPro `switch-portlibs` | `1.6.48-1` | libpng-2.0 (`PNG Reference Library License v2`) | **Active transitive static dependency of `switch-freetype` (`-lpng16`).** Notice: `switch-libpng-LICENSE.txt`. |
| `switch-bzip2` | devkitPro `switch-portlibs` | `1.0.8-1` | bzip2-1.0.6 | **Active transitive static dependency of `switch-freetype` (`-lbz2`).** Notice: `switch-bzip2-LICENSE.txt`. |
| `switch-zlib` | devkitPro `switch-portlibs` | `1.3.1-1` | Zlib | **Active transitive static dependency of `switch-freetype` / `switch-libpng` (`-lz`).** Notice: `switch-zlib-LICENSE.txt`. |
| `glslang` | [KhronosGroup/glslang](https://github.com/KhronosGroup/glslang) | `16.6.0` (`e1b562a8bed273a02f30b59b66a5d499793cede5`) | BSD-3-Clause AND Apache-2.0 AND MIT | **Build-time tool only** (`glslangValidator -V --target-env vulkan1.2`) for precompiled SPIR-V in `shaders/generated/`. Not linked into `KaiBench.nro`. |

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

## License Compatibility Summary

KaiBench's entire linked P0 stack (`libounce` ISC, `mimalloc` MIT, `OunceVK` MIT AND Zlib, `kaihen` `libkaihen/` ISC headers, `zstd` BSD-3-Clause, `switch-freetype` FTL elected over GPL-2.0-or-later, `switch-harfbuzz` Old-MIT, `switch-libpng` libpng-2.0, `switch-bzip2` bzip2-1.0.6, `switch-zlib` Zlib, and `devkitA64` GCC runtime under `GPL-3.0-or-later WITH GCC-exception-3.1`) is permissive and compatible with KaiBench's root **MIT License** ([`LICENSE`](LICENSE)). Notice texts for all distributed components are preserved in [`provenance/licenses/`](provenance/licenses/) and bundled in every release archive.
