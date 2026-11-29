#!/usr/bin/env python3
"""Deterministic CI artifact, schema, shader digest, and provenance verifier."""

from __future__ import annotations

import hashlib
import json
import math
import pathlib
import re
import struct
import sys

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
    ]
    for rel in required_files:
        p = ROOT / rel
        if not p.is_file() or p.stat().st_size == 0:
            raise ValueError(f"Missing or empty required file: {rel}")
    print(f"Docs & reference assets OK ({len(required_files)} files verified)")


def main() -> int:
    verify_provenance()
    verify_fixtures()
    verify_docs_and_assets()
    return 0


if __name__ == "__main__":
    sys.exit(main())
