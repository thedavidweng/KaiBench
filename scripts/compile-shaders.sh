#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SHADER_DIR="${ROOT_DIR}/shaders"
OUT_DIR="${SHADER_DIR}/generated"
DOCKER_IMAGE="${KAIBENCH_DEVKIT_IMAGE:-ounce-devkit:latest}"
FLAGS=("-V" "--target-env" "vulkan1.2")

run_compile() {
    mkdir -p "${OUT_DIR}"
    local compiler_ver
    compiler_ver="$(glslangValidator --version | head -n 1 | tr -d '\r')"

    for name in fma_fp32 fma_fp16 buffer_bw; do
        glslangValidator "${FLAGS[@]}" "${SHADER_DIR}/${name}.comp" -o "${OUT_DIR}/${name}.spv"
    done

    python3 - "${OUT_DIR}" "${compiler_ver}" << 'PY'
import hashlib
import pathlib
import struct
import sys

out_dir = pathlib.Path(sys.argv[1])
compiler_ver = sys.argv[2]

shaders = [
    ("fma_fp32", "kFmaFp32Spv"),
    ("fma_fp16", "kFmaFp16Spv"),
    ("buffer_bw", "kBufferBwSpv"),
]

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

for filename, sym in shaders:
    spv_bytes = (out_dir / f"{filename}.spv").read_bytes()
    assert len(spv_bytes) % 4 == 0, f"{filename}.spv size is not 4-byte aligned"
    digest = hashlib.sha256(spv_bytes).hexdigest()
    catalog_hasher.update(f"{filename}:{digest};".encode("utf-8"))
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
        echo "glslangValidator not found locally; skipping live SPIR-V check"
        exit 0
    fi
    TMP_DIR="$(mktemp -d)"
    trap 'rm -rf "${TMP_DIR}"' EXIT
    for name in fma_fp32 fma_fp16 buffer_bw; do
        glslangValidator "${FLAGS[@]}" "${SHADER_DIR}/${name}.comp" -o "${TMP_DIR}/${name}.spv"
        cmp -s "${TMP_DIR}/${name}.spv" "${OUT_DIR}/${name}.spv"
    done
    echo "SPIR-V check passed: precompiled .spv matches glslangValidator output."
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
