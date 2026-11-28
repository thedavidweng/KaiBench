#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SHADER_DIR="${ROOT_DIR}/shaders"
OUT_DIR="${SHADER_DIR}/generated"
DOCKER_IMAGE="${KAIBENCH_DEVKIT_IMAGE:-kaibench-ns2:latest}"
FLAGS=("-V" "--target-env" "vulkan1.2")

# Source filename -> (output spv base, C++ symbol prefix)
SHADERS=(
    "fma_fp32.comp:fma_fp32:kFmaFp32Spv"
    "fma_fp16.comp:fma_fp16:kFmaFp16Spv"
    "buffer_bw.comp:buffer_bw:kBufferBwSpv"
    "gfx_geom.vert:gfx_geom_vert:kGfxGeomVertSpv"
    "gfx_geom.frag:gfx_geom_frag:kGfxGeomFragSpv"
    "gfx_quad.vert:gfx_quad_vert:kGfxQuadVertSpv"
    "gfx_fill.frag:gfx_fill_frag:kGfxFillFragSpv"
    "gfx_texture.frag:gfx_texture_frag:kGfxTextureFragSpv"
    "gfx_pbr.vert:gfx_pbr_vert:kGfxPbrVertSpv"
    "gfx_pbr.frag:gfx_pbr_frag:kGfxPbrFragSpv"
    "gfx_draw.vert:gfx_draw_vert:kGfxDrawVertSpv"
    "gfx_draw.frag:gfx_draw_frag:kGfxDrawFragSpv"
)

run_compile() {
    mkdir -p "${OUT_DIR}"
    local compiler_ver
    compiler_ver="$(glslangValidator --version | head -n 1 | tr -d '\r')"

    for entry in "${SHADERS[@]}"; do
        IFS=':' read -r src spv_base _sym <<< "${entry}"
        glslangValidator "${FLAGS[@]}" "${SHADER_DIR}/${src}" -o "${OUT_DIR}/${spv_base}.spv"
    done

    python3 - "${OUT_DIR}" "${compiler_ver}" "${SHADERS[@]}" << 'PY'
import hashlib
import pathlib
import struct
import sys

out_dir = pathlib.Path(sys.argv[1])
compiler_ver = sys.argv[2]
entries = [tuple(arg.split(":")) for arg in sys.argv[3:]]

lines = [
    "#pragma once",
    "",
    "#include <array>",
    "#include <cstdint>",
    "#include <string_view>",
    "",
    "namespace kaibench::gpu::shaders {",
    "",
    f'inline constexpr std::string_view kShaderCompiler = "{compiler_ver}";',
    'inline constexpr std::string_view kShaderCompilerFlags = "-V --target-env vulkan1.2";',
    "",
]

catalog_hasher = hashlib.sha256()

for _src, spv_base, sym in entries:
    spv_bytes = (out_dir / f"{spv_base}.spv").read_bytes()
    assert len(spv_bytes) % 4 == 0, f"{spv_base}.spv size is not 4-byte aligned"
    digest = hashlib.sha256(spv_bytes).hexdigest()
    catalog_hasher.update(f"{spv_base}:{digest};".encode("utf-8"))
    words = struct.unpack(f"<{len(spv_bytes) // 4}I", spv_bytes)

    lines.append(f'inline constexpr std::string_view {sym}Sha256 = "{digest}";')
    lines.append(f"inline constexpr std::array<std::uint32_t, {len(words)}> {sym}Words = {{")
    for i in range(0, len(words), 8):
        chunk = ", ".join(f"0x{w:08X}U" for w in words[i : i + 8])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append("")

lines.append(f'inline constexpr std::string_view kShaderCatalogSha256 = "{catalog_hasher.hexdigest()}";')
lines.append("")
lines.append("}  // namespace kaibench::gpu::shaders")
lines.append("")

(out_dir / "compiled_shaders.hpp").write_text("\n".join(lines), encoding="utf-8")
PY
}

if [[ "${1:-}" == "--check" ]]; then
    if ! command -v glslangValidator >/dev/null 2>&1; then
        if command -v docker >/dev/null 2>&1; then
            exec docker run --rm \
                --user "$(id -u):$(id -g)" \
                -e HOME=/tmp \
                -e KAIBENCH_STRICT_SPIRV_CHECK \
                -v "${ROOT_DIR}:/work" \
                -w /work \
                "${DOCKER_IMAGE}" \
                bash -lc "./scripts/compile-shaders.sh --check"
        fi
        if [[ "${KAIBENCH_STRICT_SPIRV_CHECK:-0}" == "1" ]]; then
            echo "Error: glslangValidator not found and strict SPIR-V check requested." >&2
            exit 1
        fi
        echo "glslangValidator not found locally and docker unavailable; skipping live SPIR-V check"
        exit 0
    fi
    TMP_DIR="$(mktemp -d)"
    trap 'rm -rf "${TMP_DIR}"' EXIT
    for entry in "${SHADERS[@]}"; do
        IFS=':' read -r src spv_base _sym <<< "${entry}"
        glslangValidator "${FLAGS[@]}" "${SHADER_DIR}/${src}" -o "${TMP_DIR}/${spv_base}.spv"
        if ! cmp -s "${TMP_DIR}/${spv_base}.spv" "${OUT_DIR}/${spv_base}.spv"; then
            echo "SPIR-V differs for ${src} ($(glslangValidator --version | head -n 1))" >&2
            exit 1
        fi
    done
    echo "SPIR-V check passed: all ${#SHADERS[@]} precompiled .spv files match glslangValidator output."
    exit 0
fi

if command -v glslangValidator >/dev/null 2>&1; then
    run_compile
else
    if ! command -v docker >/dev/null 2>&1; then
        echo "Error: neither glslangValidator nor docker is available." >&2
        exit 1
    fi
    docker run --rm \
        --user "$(id -u):$(id -g)" \
        -e HOME=/tmp \
        -v "${ROOT_DIR}:/work" \
        -w /work \
        "${DOCKER_IMAGE}" \
        bash -lc "./scripts/compile-shaders.sh"
fi

echo "Generated ${OUT_DIR}/compiled_shaders.hpp"
