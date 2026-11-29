#!/usr/bin/env python3
"""Deterministic CI artifact, schema, shader digest, and provenance verifier."""

from __future__ import annotations

import hashlib
import json
import math
import pathlib
import re
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent

REQUIRED_TOP_LEVEL_KEYS = {
    "schema_version",
    "run_id",
    "profile",
    "status",
    "build_info",
    "environment",
    "launch_context",
    "probes",
    "results",
    "errors",
}
VALID_PROFILES = {"quick", "standard"}
VALID_RUN_STATUSES = {"completed", "partial", "cancelled", "failed"}
VALID_LAUNCH_CONTEXTS = {"ns2_native", "ns1_compat", "unknown"}
VALID_SUBTEST_STATUSES = {
    "COMPLETED",
    "SKIPPED_INSUFFICIENT_MEMORY",
    "SKIPPED_INSUFFICIENT_STORAGE",
    "SKIPPED_THERMAL_SENSOR_UNAVAILABLE",
    "UNSUPPORTED",
    "FAILED",
    "CANCELLED",
}
CANONICAL_UNITS = {
    "ns",
    "MiB/s",
    "IOPS",
    "files/s",
    "GFLOP/s",
    "GOPS",
    "MTris/s",
    "MPix/s",
    "MTex/s",
    "FPS",
    "KDraws/s",
    "Hz",
    "mC",
    "bytes",
}


def reject_nonfinite(obj: object, path: str = "$") -> None:
    if isinstance(obj, float):
        if not math.isfinite(obj):
            raise ValueError(f"Non-finite float at {path}: {obj!r}")
    elif isinstance(obj, dict):
        for k, v in obj.items():
            reject_nonfinite(v, f"{path}.{k}")
    elif isinstance(obj, list):
        for i, v in enumerate(obj):
            reject_nonfinite(v, f"{path}[{i}]")


def verify_provenance() -> None:
    deps_path = ROOT / "provenance" / "dependencies.json"
    status_path = ROOT / "provenance" / "release-status.json"
    deps = json.loads(deps_path.read_text(encoding="utf-8"))
    status = json.loads(status_path.read_text(encoding="utf-8"))

    if deps.get("schema_version") != "1.0":
        raise ValueError("provenance/dependencies.json schema_version must be '1.0'")

    glslang_entry = next(
        (d for d in deps.get("dependencies", []) if d.get("name") == "glslang-tools"),
        None,
    )
    if glslang_entry is None:
        raise ValueError("provenance/dependencies.json missing glslang-tools entry")

    digests = glslang_entry.get("shader_digests", {})
    hpp_text = (ROOT / "shaders" / "generated" / "compiled_shaders.hpp").read_text(encoding="utf-8")

    for spv_name, expected_sha in digests.items():
        if spv_name == "catalog_sha256":
            m = re.search(r'kShaderCatalogSha256\s*=\s*"([0-9a-f]{64})"', hpp_text)
            if not m or m.group(1) != expected_sha:
                raise ValueError(f"catalog_sha256 mismatch between dependencies.json and compiled_shaders.hpp")
            continue
        spv_path = ROOT / "shaders" / "generated" / spv_name
        if not spv_path.is_file():
            raise ValueError(f"Missing precompiled shader: {spv_path}")
        actual_sha = hashlib.sha256(spv_path.read_bytes()).hexdigest()
        if actual_sha != expected_sha:
            raise ValueError(f"Shader digest mismatch for {spv_name}: {actual_sha} != {expected_sha}")
        match = re.search(
            rf'\b(k\w+)Sha256\s*=\s*"{expected_sha}";\s*'
            r'inline constexpr std::array<std::uint32_t, (\d+)> \1Words = \{([^}]+)\};',
            hpp_text,
        )
        if not match:
            raise ValueError(f"Missing shader array for {spv_name} in compiled_shaders.hpp")
        word_literal = r"0x[0-9A-Fa-f]{8}U"
        if not re.fullmatch(rf"\s*{word_literal}(?:\s*,\s*{word_literal})*\s*,?\s*", match[3]):
            raise ValueError(f"Invalid embedded SPIR-V initializer for {spv_name}")
        words = [int(word[:-1], 16) for word in re.findall(word_literal, match[3])]
        if len(words) != int(match[2]) or struct.pack(f"<{len(words)}I", *words) != spv_path.read_bytes():
            raise ValueError(f"Embedded SPIR-V words do not match {spv_name}")

    if status.get("schema_version") != "1.0":
        raise ValueError("provenance/release-status.json schema_version must be '1.0'")
    if status.get("hardware_verified") is not False and status.get("overall_status") == "pending_console_access":
        raise ValueError("Inconsistent release-status.json: pending_console_access cannot set hardware_verified=true")

    gates = status.get("verification_gates", {})
    for hw_gate in (
        "hardware_ns2_native_3x_standard",
        "hardware_handheld_docked_comparison",
    ):
        if hw_gate not in gates:
            raise ValueError(f"release-status.json missing hardware gate: {hw_gate}")
        if not status.get("hardware_verified") and gates[hw_gate].get("status") != "pending_console_access":
            raise ValueError(f"Hardware gate {hw_gate} must remain pending_console_access until hardware verified")

    ns1_roadmap = status.get("roadmap", {}).get("ns1_compat_hardware_qualification", {})
    if ns1_roadmap.get("status") != "roadmap" or ns1_roadmap.get("required_for_release") is not False:
        raise ValueError("NS1 compatibility hardware qualification must remain a non-release roadmap item")

    print(f"Provenance & SPIR-V digest verification OK ({len(digests) - 1} shaders verified)")


def verify_fixtures() -> None:
    fixtures_dir = ROOT / "docs" / "verification" / "fixtures"
    fixture_files = sorted(fixtures_dir.glob("*.json"))
    if not fixture_files:
        raise ValueError("No JSON v1 fixtures found in docs/verification/fixtures/")

    for path in fixture_files:
        raw_text = path.read_text(encoding="utf-8")
        if any(tok in raw_text for tok in ("NaN", "Infinity", "-Infinity")):
            raise ValueError(f"Disallowed non-finite literal in fixture {path.name}")

        doc = json.loads(raw_text)
        reject_nonfinite(doc)

        missing = REQUIRED_TOP_LEVEL_KEYS - set(doc.keys())
        if missing:
            raise ValueError(f"Fixture {path.name} missing top-level keys: {sorted(missing)}")
        if doc["schema_version"] != "1.0":
            raise ValueError(f"Fixture {path.name} schema_version != '1.0'")
        if not str(doc["run_id"]).startswith("fixture-"):
            raise ValueError(f"Fixture {path.name} run_id must start with 'fixture-' to distinguish synthetic fixtures")
        if doc["profile"] not in VALID_PROFILES:
            raise ValueError(f"Fixture {path.name} invalid profile: {doc['profile']}")
        if doc["status"] not in VALID_RUN_STATUSES:
            raise ValueError(f"Fixture {path.name} invalid status: {doc['status']}")
        if doc["launch_context"].get("kind") not in VALID_LAUNCH_CONTEXTS:
            raise ValueError(f"Fixture {path.name} invalid launch_context.kind")

        for i, res in enumerate(doc["results"]):
            st = res.get("status")
            if st not in VALID_SUBTEST_STATUSES:
                raise ValueError(f"Fixture {path.name} results[{i}] invalid status: {st}")
            unit = res.get("metrics", {}).get("unit", "")
            if unit not in CANONICAL_UNITS:
                raise ValueError(f"Fixture {path.name} results[{i}] non-canonical unit: {unit!r}")

        for i, err in enumerate(doc["errors"]):
            for k in ("domain", "code", "reason"):
                if not err.get(k):
                    raise ValueError(f"Fixture {path.name} errors[{i}] missing non-empty {k}")

        print(f"JSON v1 fixture OK: {path.relative_to(ROOT)} ({len(doc['results'])} results)")


def verify_docs_and_assets() -> None:
    required_files = [
        "design/overview.png",
        "LICENSE",
        "assets/icon.jpg",
        "assets/fonts/NotoSans-Latin-Subset.ttf",
        "assets/fonts/NotoSansThai-Subset.ttf",
        "assets/fonts/OFL-1.1.txt",
        "docs/images/icon.png",
        "docs/images/overview-dark.png",
        "THIRD_PARTY_LICENSES.md",
        "README.md",
        "AGENTS.md",
        "docs/verification/visual-parity.md",
        "docs/verification/hardware-acceptance.md",
        "docs/verification/screenshots/01_overview_idle_1280x720.png",
        "docs/verification/screenshots/02_overview_docked_1920x1080.png",
        "docs/user-guide.md",
        "docs/explanation/benchmark-methodology.md",
        "docs/reference/json-schema-v1.md",
        "scripts/kaibench_compare.py",
    ]
    for rel in required_files:
        p = ROOT / rel
        if not p.is_file() or p.stat().st_size == 0:
            raise ValueError(f"Missing or empty required file: {rel}")
    print(f"Docs & reference assets OK ({len(required_files)} files verified)")


def verify_compare_cli() -> None:
    cli = ROOT / "scripts" / "kaibench_compare.py"
    f_ns2 = ROOT / "docs" / "verification" / "fixtures" / "sample_ns2_native_standard.fixture.json"
    f_ns1 = ROOT / "docs" / "verification" / "fixtures" / "sample_ns1_compat_partial.fixture.json"
    f_sto = ROOT / "docs" / "verification" / "fixtures" / "sample_ns2_storage_standard.fixture.json"

    def run_cli(*args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, str(cli), *args],
            capture_output=True,
            text=True,
            check=False,
        )

    # 1. Cross-context partial vs standard comparison across text, markdown, and json
    for fmt in ("text", "markdown", "json"):
        proc = run_cli(str(f_ns1), str(f_ns2), "--format", fmt)
        if proc.returncode != 0:
            raise ValueError(f"kaibench_compare.py --format {fmt} failed: {proc.stderr}")
        if fmt == "json":
            out = json.loads(proc.stdout)
            if out["comparable_count"] != 1 or out["publishes_category_score"] is not False:
                raise ValueError(f"Unexpected JSON summary counts: {out}")
            by_id = {item["test_id"]: item for item in out["items"]}
            if by_id["cpu.neon.single"]["status"] != "comparable":
                raise ValueError("cpu.neon.single must be comparable across fixtures")
            if by_id["gpu.compute.fp32.fma"]["status"] != "missing_in_candidate":
                raise ValueError("gpu.compute.fp32.fma expected missing_in_candidate")
        else:
            if "cpu.neon.single" not in proc.stdout or "INCOMPARABLE" not in proc.stdout:
                raise ValueError(f"Missing expected output markers in {fmt} output")

    # 2. Regression gate (higher-is-better MiB/s + lower-is-better ns + storage_meta mismatch)
    with tempfile.TemporaryDirectory() as tmp:
        tmp_dir = pathlib.Path(tmp)
        sto_base = json.loads(f_sto.read_text(encoding="utf-8"))
        sto_cand = json.loads(f_sto.read_text(encoding="utf-8"))
        sto_cand["run_id"] = "fixture-synth-ns2-storage-0002"
        # Regress sequential read by 12.5% (640 -> 560 MiB/s)
        sto_cand["results"][0]["metrics"]["median_value"] = 560.0
        # Mismatch fsync on random 4K read -> must become INCOMPARABLE with null delta
        sto_cand["results"][1]["storage_meta"]["fsync"] = True

        p_base = tmp_dir / "base.json"
        p_cand = tmp_dir / "cand.json"
        p_base.write_text(json.dumps(sto_base), encoding="utf-8")
        p_cand.write_text(json.dumps(sto_cand), encoding="utf-8")

        fail_proc = run_cli(str(p_base), str(p_cand), "--format", "json", "--fail-on-regression-pct", "5.0")
        if fail_proc.returncode != 1:
            raise ValueError(f"Expected exit code 1 on 12.5% throughput regression, got {fail_proc.returncode}")
        fail_doc = json.loads(fail_proc.stdout)
        items = {item["test_id"]: item for item in fail_doc["items"]}
        if not items["storage.seq.read"]["regressed"]:
            raise ValueError("storage.seq.read should be flagged regressed")
        if items["storage.rand.read_4k"]["status"] != "incomparable" or items["storage.rand.read_4k"]["speedup_ratio"] is not None:
            raise ValueError("Mismatched storage_meta.fsync must be incomparable with null ratio")
        if items["storage.seq.write"]["status"] != "incomparable":
            raise ValueError("SKIPPED_INSUFFICIENT_STORAGE must be incomparable")

        pass_proc = run_cli(str(p_base), str(p_cand), "--fail-on-regression-pct", "15.0")
        if pass_proc.returncode != 0:
            raise ValueError(f"Expected exit code 0 within 15% threshold, got {pass_proc.returncode}")

        # Lower-is-better latency regression check (72.4 ns -> 90.5 ns = +25% regression)
        lat_base = json.loads(f_ns2.read_text(encoding="utf-8"))
        lat_cand = json.loads(f_ns2.read_text(encoding="utf-8"))
        lat_cand["run_id"] = "fixture-synth-ns2-native-0002"
        lat_cand["results"][1]["metrics"]["median_value"] = 90.5
        # Timing method mismatch on GPU -> incomparable
        lat_cand["results"][2]["timing_method"] = "wall_clock_fence"
        p_lb = tmp_dir / "lat_base.json"
        p_lc = tmp_dir / "lat_cand.json"
        p_lb.write_text(json.dumps(lat_base), encoding="utf-8")
        p_lc.write_text(json.dumps(lat_cand), encoding="utf-8")
        lat_proc = run_cli(str(p_lb), str(p_lc), "--format", "json", "--fail-on-regression-pct", "10.0")
        if lat_proc.returncode != 1:
            raise ValueError(f"Expected exit code 1 on latency regression, got {lat_proc.returncode}")
        lat_items = {item["test_id"]: item for item in json.loads(lat_proc.stdout)["items"]}
        if not lat_items["mem.latency.16m"]["regressed"]:
            raise ValueError("mem.latency.16m latency increase must trigger regression")
        if lat_items["gpu.graphics.pbr"]["status"] != "incomparable":
            raise ValueError("vk_timestamp vs wall_clock_fence must be incomparable")

        # Stress preset mismatch & SKIPPED_THERMAL_SENSOR_UNAVAILABLE comparability check
        st_base = json.loads(f_ns2.read_text(encoding="utf-8"))
        st_cand = json.loads(f_ns2.read_text(encoding="utf-8"))
        st_base["suite"] = "stress"
        st_cand["suite"] = "stress"
        st_cand["run_id"] = "fixture-synth-ns2-stress-0002"
        st_base["results"][0]["stress_meta"] = {"preset_seconds": 300, "thermal_sensor_monitored": True}
        st_cand["results"][0]["stress_meta"] = {"preset_seconds": 600, "thermal_sensor_monitored": True}
        st_cand["results"][2]["status"] = "SKIPPED_THERMAL_SENSOR_UNAVAILABLE"
        st_cand["results"][2]["comparable"] = False
        st_cand["results"][2]["metrics"]["median_value"] = None
        p_sb = tmp_dir / "stress_base.json"
        p_sc = tmp_dir / "stress_cand.json"
        p_sb.write_text(json.dumps(st_base), encoding="utf-8")
        p_sc.write_text(json.dumps(st_cand), encoding="utf-8")
        st_proc = run_cli(str(p_sb), str(p_sc), "--format", "json")
        if st_proc.returncode != 0:
            raise ValueError(f"Expected exit code 0 on stress comparison, got {st_proc.returncode}")
        st_items = {item["test_id"]: item for item in json.loads(st_proc.stdout)["items"]}
        if st_items["cpu.neon.single"]["status"] != "incomparable":
            raise ValueError("Mismatched stress_meta.preset_seconds must be incomparable")
        if st_items["gpu.graphics.pbr"]["status"] != "incomparable":
            raise ValueError("SKIPPED_THERMAL_SENSOR_UNAVAILABLE must be incomparable")

        # 3. Malformed / NaN / bad schema_version must exit with code 2
        bad_nan = tmp_dir / "bad_nan.json"
        bad_nan.write_text('{"schema_version": "1.0", "val": NaN}', encoding="utf-8")
        if run_cli(str(bad_nan), str(p_base)).returncode != 2:
            raise ValueError("NaN JSON literal must fail with exit code 2")

        bad_ver = json.loads(f_ns2.read_text(encoding="utf-8"))
        bad_ver["schema_version"] = "2.0"
        p_bad_ver = tmp_dir / "bad_ver.json"
        p_bad_ver.write_text(json.dumps(bad_ver), encoding="utf-8")
        if run_cli(str(p_bad_ver), str(f_ns2)).returncode != 2:
            raise ValueError("Unsupported schema_version must fail with exit code 2")

    print("kaibench_compare.py CLI & regression gate checks OK")


def main() -> int:
    verify_provenance()
    verify_fixtures()
    verify_docs_and_assets()
    verify_compare_cli()
    return 0


if __name__ == "__main__":
    sys.exit(main())
