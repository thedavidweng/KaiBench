#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${KAIBENCH_NRO_BUILD_DIR:-build-ns2}"
if [[ "${BUILD_DIR}" != /* ]]; then
    BUILD_DIR="${ROOT_DIR}/${BUILD_DIR}"
fi
DIST_DIR="${KAIBENCH_DIST_DIR:-${ROOT_DIR}/dist}"
VERSION="${KAIBENCH_VERSION:-0.1.0}"
ARCHIVE_NAME="KaiBench-v${VERSION}-ns2.tar.gz"

verify_archive() {
    local archive="$1"
    test -f "${archive}"
    test -f "${archive}.sha256"

    local listing
    listing="$(tar -tzf "${archive}")"
    for required in \
        "sdmc/switch/kaibench/kaibench.nro" \
        "LICENSE" \
        "README.md" \
        "THIRD_PARTY_LICENSES.md" \
        "provenance/dependencies.json" \
        "provenance/release-status.json" \
        "SHA256SUMS"
    do
        if ! printf '%s\n' "${listing}" | grep -qx "${required}"; then
            echo "Error: missing required archive entry '${required}' in ${archive}" >&2
            exit 1
        fi
    done

    if ! printf '%s\n' "${listing}" | grep -q '^provenance/licenses/'; then
        echo "Error: missing bundled third-party license notices under provenance/licenses/ in ${archive}" >&2
        exit 1
    fi

    local tmp_verify
    tmp_verify="$(mktemp -d)"
    trap 'rm -rf "${tmp_verify}"' RETURN
    tar -xzf "${archive}" -C "${tmp_verify}"

    python3 - "${tmp_verify}" "${archive}" << 'PY'
import hashlib
import json
import pathlib
import struct
import sys

root = pathlib.Path(sys.argv[1])
archive = pathlib.Path(sys.argv[2])

nro = root / "sdmc" / "switch" / "kaibench" / "kaibench.nro"
nro_bytes = nro.read_bytes()
if len(nro_bytes) < 0x1C or nro_bytes[0x10:0x14] != b"NRO0":
    raise SystemExit(f"Invalid NRO magic in {nro}: expected NRO0 at offset 0x10")
nro_size = struct.unpack_from("<I", nro_bytes, 0x18)[0]
if nro_size + 0x28 > len(nro_bytes) or nro_bytes[nro_size:nro_size + 4] != b"ASET":
    raise SystemExit(f"Missing ASET section in {nro} at offset {nro_size:#x}")
icon_off, icon_size, nacp_off, nacp_size = struct.unpack_from("<QQQQ", nro_bytes, nro_size + 8)
if icon_size == 0 or nacp_size < 0x3070:
    raise SystemExit(f"Invalid ASET icon/NACP sizes in {nro}: icon={icon_size}, nacp={nacp_size}")
if nro_size + icon_off + icon_size > len(nro_bytes) or nro_size + nacp_off + nacp_size > len(nro_bytes):
    raise SystemExit(f"Truncated ASET payload in {nro}: file={len(nro_bytes)}, icon_end={nro_size + icon_off + icon_size}, nacp_end={nro_size + nacp_off + nacp_size}")
nacp_base = nro_size + nacp_off
nacp_name = nro_bytes[nacp_base:nacp_base + 0x200].split(b"\x00", 1)[0].decode("utf-8")
nacp_author = nro_bytes[nacp_base + 0x200:nacp_base + 0x300].split(b"\x00", 1)[0].decode("utf-8")
if nacp_name != "KaiBench" or nacp_author != "thedavidweng":
    raise SystemExit(f"Unexpected NACP metadata: name={nacp_name!r}, author={nacp_author!r}")

sums_path = root / "SHA256SUMS"
required_payloads = {
    "sdmc/switch/kaibench/kaibench.nro", "LICENSE", "README.md", "THIRD_PARTY_LICENSES.md",
    "provenance/dependencies.json", "provenance/release-status.json",
}
license_notices = {
    p.relative_to(root).as_posix()
    for p in sorted((root / "provenance" / "licenses").glob("*"))
    if p.is_file()
}
if not license_notices:
    raise SystemExit("No third-party license notice files found in provenance/licenses/")
required_payloads |= license_notices
verified = set()
for line in sums_path.read_text(encoding="utf-8").splitlines():
    if not line.strip():
        continue
    expected_hash, rel_path = line.split(None, 1)
    rel_path = rel_path.lstrip("./")
    if rel_path not in required_payloads or rel_path in verified:
        raise SystemExit(f"Unexpected or duplicate checksum entry: {rel_path}")
    verified.add(rel_path)
    actual_hash = hashlib.sha256((root / rel_path).read_bytes()).hexdigest()
    if actual_hash != expected_hash:
        raise SystemExit(f"SHA256 mismatch for {rel_path}: {actual_hash} != {expected_hash}")

if verified != required_payloads:
    raise SystemExit(f"Missing checksums: {sorted(required_payloads - verified)}")

json.loads((root / "provenance" / "dependencies.json").read_text(encoding="utf-8"))
rel_status = json.loads((root / "provenance" / "release-status.json").read_text(encoding="utf-8"))
if "hardware_verified" not in rel_status:
    raise SystemExit("provenance/release-status.json missing hardware_verified field")
if rel_status.get("release_artifact") != "sdmc:/switch/kaibench/kaibench.nro":
    raise SystemExit(f"Unexpected release_artifact: {rel_status.get('release_artifact')!r}")
if rel_status.get("writable_data_dir") != "sdmc:/config/kaibench/":
    raise SystemExit(f"Unexpected writable_data_dir: {rel_status.get('writable_data_dir')!r}")

build = rel_status.get("host_cross_build", {})
if build.get("nro_bytes") != len(nro_bytes) or build.get("nro_sha256") != hashlib.sha256(nro_bytes).hexdigest():
    raise SystemExit("Release status does not match the bundled NRO")

archive_sum_line = pathlib.Path(str(archive) + ".sha256").read_text(encoding="utf-8").strip()
expected_archive_hash = archive_sum_line.split()[0]
actual_archive_hash = hashlib.sha256(archive.read_bytes()).hexdigest()
if actual_archive_hash != expected_archive_hash:
    raise SystemExit(f"Archive SHA256 mismatch: {actual_archive_hash} != {expected_archive_hash}")

print(f"Verified release package {archive.name}: NRO0 ({len(nro_bytes)} bytes) + SHA256SUMS OK")
PY
}

if [[ "${1:-}" == "--verify" ]]; then
    verify_archive "${2:-${DIST_DIR}/${ARCHIVE_NAME}}"
    exit 0
fi

NRO_PATH="${BUILD_DIR}/kaibench.nro"
if [[ ! -f "${NRO_PATH}" ]]; then
    echo "Error: ${NRO_PATH} not found. Run ./scripts/build-nro.sh first." >&2
    exit 1
fi

mkdir -p "${DIST_DIR}"
DIST_DIR="$(cd "${DIST_DIR}" && pwd)"
ARCHIVE_PATH="${DIST_DIR}/${ARCHIVE_NAME}"

STAGE_DIR="$(mktemp -d)"
trap 'rm -rf "${STAGE_DIR}"' EXIT

mkdir -p "${STAGE_DIR}/sdmc/switch/kaibench" "${STAGE_DIR}/provenance/licenses"
cp "${NRO_PATH}" "${STAGE_DIR}/sdmc/switch/kaibench/kaibench.nro"
cp "${ROOT_DIR}/LICENSE" "${STAGE_DIR}/LICENSE"
cp "${ROOT_DIR}/README.md" "${STAGE_DIR}/README.md"
cp "${ROOT_DIR}/THIRD_PARTY_LICENSES.md" "${STAGE_DIR}/THIRD_PARTY_LICENSES.md"
cp "${ROOT_DIR}/provenance/dependencies.json" "${STAGE_DIR}/provenance/dependencies.json"
cp "${ROOT_DIR}/provenance/release-status.json" "${STAGE_DIR}/provenance/release-status.json"
cp "${ROOT_DIR}/provenance/licenses/"* "${STAGE_DIR}/provenance/licenses/"

(
    cd "${STAGE_DIR}"
    python3 - << 'PY'
import hashlib
import json
import pathlib

path = pathlib.Path("provenance/release-status.json")
status = json.loads(path.read_text(encoding="utf-8"))
nro = pathlib.Path("sdmc/switch/kaibench/kaibench.nro").read_bytes()
status["host_cross_build"].update(nro_bytes=len(nro), nro_sha256=hashlib.sha256(nro).hexdigest())
path.write_text(json.dumps(status, indent=2) + "\n", encoding="utf-8")
PY

    python3 - << 'PY' > SHA256SUMS
import hashlib
import pathlib

files = [
    "sdmc/switch/kaibench/kaibench.nro",
    "LICENSE",
    "README.md",
    "THIRD_PARTY_LICENSES.md",
    "provenance/dependencies.json",
    "provenance/release-status.json",
]
files.extend(
    sorted(
        p.as_posix()
        for p in pathlib.Path("provenance/licenses").glob("*")
        if p.is_file()
    )
)
for rel in files:
    digest = hashlib.sha256(pathlib.Path(rel).read_bytes()).hexdigest()
    print(f"{digest}  {rel}")
PY
    tar -czf "${ARCHIVE_PATH}" \
        sdmc/switch/kaibench/kaibench.nro \
        LICENSE \
        README.md \
        THIRD_PARTY_LICENSES.md \
        provenance/dependencies.json \
        provenance/release-status.json \
        provenance/licenses \
        SHA256SUMS
)

python3 - "${ARCHIVE_PATH}" << 'PY' > "${ARCHIVE_PATH}.sha256"
import hashlib
import pathlib
import sys

p = pathlib.Path(sys.argv[1])
print(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}")
PY

verify_archive "${ARCHIVE_PATH}"
echo "Packaged: ${ARCHIVE_PATH}"
