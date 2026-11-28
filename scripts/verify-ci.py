#!/usr/bin/env python3
"""Deterministic CI artifact, JSON Schema Draft 2020-12, semantic invariant, shader digest, and provenance verifier."""

from __future__ import annotations

import copy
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

VALID_PROFILES = {"quick", "standard"}
VALID_RUN_STATUSES = {"completed", "partial", "cancelled", "failed"}
VALID_LAUNCH_CONTEXTS = {"ns2_native", "ns1_compat", "unknown"}
VALID_SUBTEST_STATUSES = {
    "COMPLETED",
    "SKIPPED_INSUFFICIENT_MEMORY",
    "UNSUPPORTED",
    "FAILED",
    "CANCELLED",
}
CANONICAL_RESULT_UNITS = {
    "ns",
    "MiB/s",
    "GFLOP/s",
    "GOPS",
    "MTris/s",
    "MPix/s",
    "MTex/s",
    "FPS",
    "KDraws/s",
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


def parse_json_strict(raw_text: str, source_name: str) -> object:
    if any(tok in raw_text for tok in ("NaN", "Infinity", "-Infinity")):
        raise ValueError(f"Disallowed non-finite literal in {source_name}")

    def no_dup_pairs(pairs: list[tuple[str, object]]) -> dict[str, object]:
        out: dict[str, object] = {}
        for k, v in pairs:
            if k in out:
                raise ValueError(f"Duplicate JSON key {k!r} in {source_name}")
            out[k] = v
        return out

    doc = json.loads(raw_text, object_pairs_hook=no_dup_pairs)
    reject_nonfinite(doc)
    return doc


def _json_type_matches(value: object, expected: str) -> bool:
    if expected == "object":
        return isinstance(value, dict)
    if expected == "array":
        return isinstance(value, list)
    if expected == "string":
        return isinstance(value, str)
    if expected == "boolean":
        return isinstance(value, bool)
    if expected == "null":
        return value is None
    if expected == "integer":
        return isinstance(value, int) and not isinstance(value, bool)
    if expected == "number":
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    return False


def _resolve_ref(ref: str, root_schema: dict[str, object]) -> dict[str, object]:
    if not ref.startswith("#/"):
        raise ValueError(f"Unsupported external $ref: {ref}")
    cur: object = root_schema
    for part in ref[2:].split("/"):
        if not isinstance(cur, dict) or part not in cur:
            raise ValueError(f"Unresolvable $ref {ref} at {part}")
        cur = cur[part]
    if not isinstance(cur, dict):
        raise ValueError(f"$ref target is not an object: {ref}")
    return cur


def validate_against_schema(
    instance: object,
    schema: dict[str, object],
    root_schema: dict[str, object],
    path: str = "$",
) -> None:
    if "$ref" in schema:
        target = _resolve_ref(str(schema["$ref"]), root_schema)
        validate_against_schema(instance, target, root_schema, path)

    if "const" in schema:
        expected = schema["const"]
        if instance != expected or type(instance) is not type(expected):
            raise ValueError(f"{path}: expected const {expected!r}, got {instance!r}")

    if "enum" in schema:
        allowed = schema["enum"]
        assert isinstance(allowed, list)
        if not any(instance == opt and type(instance) is type(opt) for opt in allowed):
            raise ValueError(f"{path}: value {instance!r} not in enum {allowed!r}")

    if "type" in schema:
        t = schema["type"]
        types = [t] if isinstance(t, str) else list(t)  # type: ignore[arg-type]
        if not any(_json_type_matches(instance, tp) for tp in types):
            raise ValueError(f"{path}: expected type {t!r}, got {type(instance).__name__}")

    if isinstance(instance, str):
        if "minLength" in schema and len(instance) < int(schema["minLength"]):  # type: ignore[arg-type]
            raise ValueError(f"{path}: string shorter than minLength {schema['minLength']}")
        if "pattern" in schema and re.search(str(schema["pattern"]), instance) is None:
            raise ValueError(f"{path}: string {instance!r} does not match pattern {schema['pattern']!r}")

    if isinstance(instance, (int, float)) and not isinstance(instance, bool):
        if "minimum" in schema and instance < float(schema["minimum"]):  # type: ignore[arg-type]
            raise ValueError(f"{path}: {instance} < minimum {schema['minimum']}")
        if "exclusiveMinimum" in schema and instance <= float(schema["exclusiveMinimum"]):  # type: ignore[arg-type]
            raise ValueError(f"{path}: {instance} <= exclusiveMinimum {schema['exclusiveMinimum']}")
        if "maximum" in schema and instance > float(schema["maximum"]):  # type: ignore[arg-type]
            raise ValueError(f"{path}: {instance} > maximum {schema['maximum']}")

    if isinstance(instance, list):
        if "minItems" in schema and len(instance) < int(schema["minItems"]):  # type: ignore[arg-type]
            raise ValueError(f"{path}: array length {len(instance)} < minItems {schema['minItems']}")
        if "maxItems" in schema and len(instance) > int(schema["maxItems"]):  # type: ignore[arg-type]
            raise ValueError(f"{path}: array length {len(instance)} > maxItems {schema['maxItems']}")
        if "items" in schema and isinstance(schema["items"], dict):
            item_schema = schema["items"]
            for idx, elem in enumerate(instance):
                validate_against_schema(elem, item_schema, root_schema, f"{path}[{idx}]")

    if isinstance(instance, dict):
        if "required" in schema:
            for req in schema["required"]:  # type: ignore[attr-defined]
                if req not in instance:
                    raise ValueError(f"{path}: missing required key {req!r}")
        props = schema.get("properties", {})
        assert isinstance(props, dict)
        addl = schema.get("additionalProperties", True)
        for k, v in instance.items():
            if k in props:
                validate_against_schema(v, props[k], root_schema, f"{path}.{k}")
            elif addl is False:
                raise ValueError(f"{path}: unexpected additional property {k!r}")
            elif isinstance(addl, dict):
                validate_against_schema(v, addl, root_schema, f"{path}.{k}")

    if "allOf" in schema:
        for sub in schema["allOf"]:  # type: ignore[attr-defined]
            validate_against_schema(instance, sub, root_schema, path)

    if "anyOf" in schema:
        errors: list[str] = []
        matched = False
        for sub in schema["anyOf"]:  # type: ignore[attr-defined]
            try:
                validate_against_schema(instance, sub, root_schema, path)
                matched = True
                break
            except ValueError as exc:
                errors.append(str(exc))
        if not matched:
            raise ValueError(f"{path}: failed anyOf: {'; '.join(errors)}")

    if "if" in schema:
        cond_ok = True
        try:
            validate_against_schema(instance, schema["if"], root_schema, path)  # type: ignore[arg-type]
        except ValueError:
            cond_ok = False
        if cond_ok and "then" in schema:
            validate_against_schema(instance, schema["then"], root_schema, path)  # type: ignore[arg-type]
        elif not cond_ok and "else" in schema:
            validate_against_schema(instance, schema["else"], root_schema, path)  # type: ignore[arg-type]


def validate_report_semantics_py(doc: dict[str, object], *, real_report: bool) -> None:
    if doc["finished_at_ns"] < doc["started_at_ns"]:  # type: ignore[operator]
        raise ValueError("finished_at_ns < started_at_ns")

    run_id = str(doc["run_id"])
    lc = doc["launch_context"]
    assert isinstance(lc, dict)
    probes = doc["probes"]
    assert isinstance(probes, dict)
    env = doc["environment"]
    assert isinstance(env, dict)
    build_info = doc["build_info"]
    assert isinstance(build_info, dict)

    if real_report:
        if not run_id.startswith("kb-"):
            raise ValueError(f"Real report run_id must start with 'kb-', got {run_id!r}")
        if not build_info.get("target") or not build_info.get("compiler"):
            raise ValueError("Real report missing build_info.target or build_info.compiler")
        if lc.get("loader_info") == "synthetic_host_fixture":
            raise ValueError("Real report cannot claim synthetic_host_fixture")
        for ev in lc.get("evidence", []):  # type: ignore[union-attr]
            if str(ev).startswith("synthetic_fixture"):
                raise ValueError("Real report cannot contain synthetic_fixture evidence")
        for pkey, pval in probes.items():
            if isinstance(pval, dict) and pval.get("source") == "fixture":
                raise ValueError(f"Real report probe {pkey} cannot have source='fixture'")
    else:
        if not run_id.startswith("fixture-"):
            raise ValueError(f"Fixture run_id must start with 'fixture-', got {run_id!r}")

    # Launch-context unknown invariant
    pid_ok = isinstance(probes.get("program_id"), dict) and probes["program_id"].get("status") == "OK"  # type: ignore[union-attr]
    mem_ok = (
        isinstance(probes.get("total_memory_bytes"), dict)
        and probes["total_memory_bytes"].get("status") == "OK"  # type: ignore[union-attr]
        and int(probes["total_memory_bytes"].get("value") or 0) > 0  # type: ignore[union-attr]
    )
    mask_ok = (
        isinstance(probes.get("allowed_core_mask"), dict)
        and probes["allowed_core_mask"].get("status") == "OK"  # type: ignore[union-attr]
        and int(probes["allowed_core_mask"].get("value") or 0) > 0  # type: ignore[union-attr]
    )
    if (not pid_ok or not mem_ok or not mask_ok) and lc.get("kind") != "unknown":
        raise ValueError("launch_context.kind must be 'unknown' when required probes are not OK")
    if lc.get("kind") != "unknown" and not lc.get("program_id"):
        raise ValueError("Non-unknown launch_context must include non-null program_id")

    # Vulkan capability timestamp invariants
    vc = probes.get("vulkan_capabilities")
    if isinstance(vc, dict):
        if vc.get("timestamps_supported"):
            if int(vc.get("timestamp_valid_bits", 0)) == 0 or float(vc.get("timestamp_period_ns", 0)) <= 0:
                raise ValueError("timestamps_supported=true requires positive valid bits and period")
            if vc.get("recommended_timing_method") != "vk_timestamp":
                raise ValueError("timestamps_supported=true must recommend vk_timestamp")
        elif vc.get("recommended_timing_method") != "wall_clock_fence":
            raise ValueError("timestamps_supported=false must recommend wall_clock_fence")

        if vc.get("graphics_timestamps_supported"):
            if int(vc.get("graphics_timestamp_valid_bits", 0)) == 0 or float(vc.get("timestamp_period_ns", 0)) <= 0:
                raise ValueError("graphics_timestamps_supported=true requires positive valid bits and period")
            if vc.get("graphics_recommended_timing_method") != "vk_timestamp":
                raise ValueError("graphics_timestamps_supported=true must recommend vk_timestamp")
        elif vc.get("graphics_recommended_timing_method") != "wall_clock_fence":
            raise ValueError("graphics_timestamps_supported=false must recommend wall_clock_fence")

    results = doc["results"]
    assert isinstance(results, list)
    seen_test_ids: set[str] = set()
    completed_count = 0
    non_completed_count = 0
    has_cancelled = False

    for i, res in enumerate(results):
        assert isinstance(res, dict)
        tid = str(res["test_id"])
        if tid in seen_test_ids:
            raise ValueError(f"Duplicate test_id in results[{i}]: {tid!r}")
        seen_test_ids.add(tid)

        st = str(res["status"])
        metrics = res["metrics"]
        assert isinstance(metrics, dict)
        raw_samples = res["raw_samples"]
        assert isinstance(raw_samples, list)

        if env.get("environment_changed") and res.get("comparable"):
            raise ValueError(f"results[{i}] cannot be comparable when environment_changed=true")

        if st == "COMPLETED":
            completed_count += 1
            if real_report:
                if len(raw_samples) != int(metrics["sample_count"]):
                    raise ValueError(
                        f"results[{i}] ({tid}) raw_samples length {len(raw_samples)} != sample_count {metrics['sample_count']}"
                    )
                min_w = 1 if res["profile"] == "quick" else 2
                min_s = 3 if res["profile"] == "quick" else 5
                if int(metrics["warmup_count"]) < min_w or int(metrics["sample_count"]) < min_s:
                    raise ValueError(f"results[{i}] ({tid}) violates profile warmup/sample floor")
        else:
            non_completed_count += 1
            if st == "CANCELLED":
                has_cancelled = True

        if res["suite"] == "gpu":
            if res["backend"] != "vulkan_ouncevk":
                raise ValueError(f"GPU subtest {tid} must use vulkan_ouncevk backend")
            if st == "COMPLETED":
                if res["workload_mode"] == "offscreen_draw_submission":
                    if res["timing_method"] != "cpu_submission":
                        raise ValueError(f"{tid} must use cpu_submission")
                elif res["timing_method"] not in {"vk_timestamp", "wall_clock_fence"}:
                    raise ValueError(f"{tid} invalid GPU timing_method {res['timing_method']!r}")
                if res["timing_method"] == "vk_timestamp":
                    if not isinstance(vc, dict):
                        raise ValueError(f"{tid} uses vk_timestamp without vulkan_capabilities")
                    ts_key = "graphics_timestamps_supported" if res["workload_mode"] == "offscreen_graphics" else "timestamps_supported"
                    if not vc.get(ts_key):
                        raise ValueError(f"{tid} uses vk_timestamp when {ts_key}=false")

    run_status = str(doc["status"])
    if run_status == "completed" and (completed_count == 0 or non_completed_count > 0):
        raise ValueError("completed run must have >= 1 COMPLETED subtest and zero non-completed subtests")
    if run_status == "partial" and (completed_count == 0 or (non_completed_count == 0 and not doc["errors"])):
        raise ValueError("partial run must have >= 1 COMPLETED subtest and a failure/skip/error")
    if run_status == "failed" and completed_count > 0:
        raise ValueError("failed run cannot have COMPLETED subtests")
    if run_status == "cancelled" and not has_cancelled and not any(
        isinstance(e, dict) and e.get("code") == "CANCELLED" for e in doc["errors"]  # type: ignore[union-attr]
    ):
        raise ValueError("cancelled run must record a CANCELLED subtest or error")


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
                raise ValueError("catalog_sha256 mismatch between dependencies.json and compiled_shaders.hpp")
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
        "hardware_ns1_compat_3x_standard",
        "hardware_ns2_native_3x_standard",
        "hardware_handheld_docked_comparison",
    ):
        if hw_gate not in gates:
            raise ValueError(f"release-status.json missing hardware gate: {hw_gate}")
        if not status.get("hardware_verified") and gates[hw_gate].get("status") != "pending_console_access":
            raise ValueError(f"Hardware gate {hw_gate} must remain pending_console_access until hardware verified")

    print(f"Provenance & SPIR-V digest verification OK ({len(digests) - 1} shaders verified)")


def load_report_schema() -> dict[str, object]:
    schema_path = ROOT / "docs" / "reference" / "report-v1.schema.json"
    schema = json.loads(schema_path.read_text(encoding="utf-8"))
    if schema.get("$schema") != "https://json-schema.org/draft/2020-12/schema":
        raise ValueError("report-v1.schema.json must declare Draft 2020-12 $schema")
    return schema


def verify_schema_negative_cases(schema: dict[str, object], valid_fixture: dict[str, object]) -> None:
    def expect_reject(label: str, mutator, *, real_report: bool = False) -> None:
        bad = copy.deepcopy(valid_fixture)
        mutator(bad)
        try:
            validate_against_schema(bad, schema, schema)
            validate_report_semantics_py(bad, real_report=real_report)
        except ValueError:
            return
        raise AssertionError(f"Negative schema/semantic test did NOT reject: {label}")

    expect_reject("missing required top-level key", lambda d: d.pop("errors"))
    expect_reject("invalid profile", lambda d: d.__setitem__("profile", "ultra"))
    expect_reject("non-canonical unit", lambda d: d["results"][0]["metrics"].__setitem__("unit", "bogus"))
    expect_reject("OK probe with null value", lambda d: d["probes"]["cpu_clock_hz"].__setitem__("value", None))
    expect_reject("COMPLETED with null median", lambda d: d["results"][0]["metrics"].__setitem__("median_value", None))
    expect_reject("duplicate test_id", lambda d: d["results"].append(copy.deepcopy(d["results"][0])))
    expect_reject("environment_changed=true with comparable=true", lambda d: d["environment"].__setitem__("environment_changed", True))
    expect_reject("unknown launch_context violation", lambda d: d["probes"]["program_id"].update({"status": "FAILED", "value": None}))
    expect_reject("fixture-* rejected as real report", lambda d: None, real_report=True)
    print("Schema & semantic negative tests OK (9/9 invalid cases rejected)")


def verify_fixtures_and_real_reports() -> None:
    schema = load_report_schema()
    fixtures_dir = ROOT / "docs" / "verification" / "fixtures"
    fixture_files = sorted(fixtures_dir.glob("*.json"))
    if not fixture_files:
        raise ValueError("No JSON v1 fixtures found in docs/verification/fixtures/")

    first_doc: dict[str, object] | None = None
    for path in fixture_files:
        doc = parse_json_strict(path.read_text(encoding="utf-8"), path.name)
        assert isinstance(doc, dict)
        validate_against_schema(doc, schema, schema)
        validate_report_semantics_py(doc, real_report=False)
        if first_doc is None:
            first_doc = doc
        print(f"JSON v1 fixture OK (Draft 2020-12 + semantics): {path.relative_to(ROOT)} ({len(doc['results'])} results)")  # type: ignore[arg-type]

    assert first_doc is not None
    verify_schema_negative_cases(schema, first_doc)

    # If host test binary is built, generate and validate a REAL serialized report end-to-end
    for build_dir in ("build-host", "build-host-san"):
        bin_path = ROOT / build_dir / "kaibench_json_v1_tests"
        if bin_path.is_file():
            with tempfile.NamedTemporaryFile(suffix=".json", delete=False) as tf:
                tmp_report = pathlib.Path(tf.name)
            try:
                subprocess.run(
                    [str(bin_path), "--dump-real-report", str(tmp_report)],
                    check=True,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                )
                real_doc = parse_json_strict(tmp_report.read_text(encoding="utf-8"), str(tmp_report))
                assert isinstance(real_doc, dict)
                validate_against_schema(real_doc, schema, schema)
                validate_report_semantics_py(real_doc, real_report=True)
                print(
                    f"Real serialized report OK (Draft 2020-12 + strict semantics via {build_dir}): "
                    f"{real_doc['run_id']} ({len(real_doc['results'])} results)"  # type: ignore[arg-type]
                )
            finally:
                tmp_report.unlink(missing_ok=True)
            break


def verify_screenshot_manifest_if_present() -> None:
    manifest_path = ROOT / "docs" / "verification" / "screenshots" / "manifest.json"
    if not manifest_path.is_file():
        return
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    expected_inputs_sha = manifest.get("renderer_inputs_sha256")
    if expected_inputs_sha:
        input_files: list[pathlib.Path] = []
        ui_dir = ROOT / "src" / "ui"
        if ui_dir.is_dir():
            input_files.extend(p for p in ui_dir.rglob("*") if p.is_file())
        for rel in ("design/overview.svg", "design/overview.png", "tests/visual_parity_tests.cpp"):
            p = ROOT / rel
            if p.is_file():
                input_files.append(p)
        h = hashlib.sha256()
        for p in sorted(set(input_files), key=lambda x: x.relative_to(ROOT).as_posix()):
            rel_posix = p.relative_to(ROOT).as_posix()
            data = p.read_bytes()
            h.update(f"{rel_posix}\n{len(data)}\n".encode("utf-8"))
            h.update(data)
        actual_inputs_sha = h.hexdigest()
        if actual_inputs_sha != expected_inputs_sha:
            raise ValueError(
                f"Stale screenshot manifest: renderer_inputs_sha256 {actual_inputs_sha} != {expected_inputs_sha}"
            )

    files_meta = manifest.get("files", manifest.get("screenshots", {}))
    if isinstance(files_meta, dict):
        for rel_name, info in files_meta.items():
            png_path = (ROOT / "docs" / "verification" / "screenshots" / rel_name)
            if not png_path.is_file():
                raise ValueError(f"Missing screenshot listed in manifest.json: {rel_name}")
            raw = png_path.read_bytes()
            if len(raw) < 24 or raw[:8] != b"\x89PNG\r\n\x1a\n" or raw[12:16] != b"IHDR":
                raise ValueError(f"Invalid PNG header in {rel_name}")
            width, height = struct.unpack(">II", raw[16:24])
            if isinstance(info, dict):
                if "sha256" in info and hashlib.sha256(raw).hexdigest() != info["sha256"]:
                    raise ValueError(f"Screenshot SHA-256 mismatch for {rel_name}")
                if "width" in info and width != info["width"]:
                    raise ValueError(f"Screenshot width mismatch for {rel_name}: {width} != {info['width']}")
                if "height" in info and height != info["height"]:
                    raise ValueError(f"Screenshot height mismatch for {rel_name}: {height} != {info['height']}")
    print("Screenshot manifest freshness OK")


def verify_docs_and_assets() -> None:
    required_files = [
        "design/overview.svg",
        "design/overview.png",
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
        "docs/reference/report-v1.schema.json",
    ]
    for rel in required_files:
        p = ROOT / rel
        if not p.is_file() or p.stat().st_size == 0:
            raise ValueError(f"Missing or empty required file: {rel}")
    verify_screenshot_manifest_if_present()
    print(f"Docs & reference assets OK ({len(required_files)} files verified)")


def main() -> int:
    verify_provenance()
    verify_fixtures_and_real_reports()
    verify_docs_and_assets()
    return 0


if __name__ == "__main__":
    sys.exit(main())
