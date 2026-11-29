#!/usr/bin/env python3
"""Offline JSON Schema v1 comparison and CI regression gate for KaiBench reports."""

from __future__ import annotations

import argparse
import json
import math
import pathlib
import sys
from typing import Any

EXIT_OK = 0
EXIT_REGRESSION = 1
EXIT_ERROR = 2

REQUIRED_TOP_LEVEL_KEYS = {
    "schema_version",
    "run_id",
    "suite",
    "profile",
    "status",
    "created_at_utc",
    "created_at_epoch_s",
    "started_at_ns",
    "finished_at_ns",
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
    "THERMAL_ABORT",
    "disabled_pending_live_display_lifecycle",
}
CANONICAL_UNITS = {
    "ns",
    "us",
    "ms",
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
LOWER_IS_BETTER_UNITS = {"ns", "us", "ms"}


class SchemaValidationError(ValueError):
    """Raised when a report file violates KaiBench JSON Schema v1.0."""


def _reject_nonfinite_constant(token: str) -> Any:
    raise SchemaValidationError(f"Disallowed non-finite JSON literal: {token}")


def _check_finite_numbers(obj: Any, path: str = "$") -> None:
    if isinstance(obj, float) and not math.isfinite(obj):
        raise SchemaValidationError(f"Non-finite float at {path}: {obj!r}")
    if isinstance(obj, dict):
        for k, v in obj.items():
            _check_finite_numbers(v, f"{path}.{k}")
    elif isinstance(obj, list):
        for idx, item in enumerate(obj):
            _check_finite_numbers(item, f"{path}[{idx}]")


def load_and_validate_report(path: pathlib.Path) -> dict[str, Any]:
    try:
        raw_text = path.read_text(encoding="utf-8")
    except OSError as exc:
        raise SchemaValidationError(f"Cannot read {path}: {exc}") from exc

    try:
        doc = json.loads(raw_text, parse_constant=_reject_nonfinite_constant)
    except SchemaValidationError:
        raise
    except json.JSONDecodeError as exc:
        raise SchemaValidationError(f"Malformed JSON in {path}: {exc}") from exc

    if not isinstance(doc, dict):
        raise SchemaValidationError(f"{path}: top-level JSON value must be an object")

    _check_finite_numbers(doc)

    ver = doc.get("schema_version")
    if ver != "1.0":
        raise SchemaValidationError(f"{path}: unsupported schema_version {ver!r} (expected '1.0')")

    missing = sorted(REQUIRED_TOP_LEVEL_KEYS - set(doc.keys()))
    if missing:
        raise SchemaValidationError(f"{path}: missing required top-level keys: {missing}")

    if not isinstance(doc["run_id"], str) or not doc["run_id"]:
        raise SchemaValidationError(f"{path}: run_id must be a non-empty string")
    if doc["profile"] not in VALID_PROFILES:
        raise SchemaValidationError(f"{path}: invalid profile {doc['profile']!r}")
    if doc["status"] not in VALID_RUN_STATUSES:
        raise SchemaValidationError(f"{path}: invalid run status {doc['status']!r}")

    for obj_key in ("build_info", "environment", "launch_context", "probes"):
        if not isinstance(doc[obj_key], dict):
            raise SchemaValidationError(f"{path}: '{obj_key}' must be an object")
    for arr_key in ("results", "errors"):
        if not isinstance(doc[arr_key], list):
            raise SchemaValidationError(f"{path}: '{arr_key}' must be an array")

    lc_kind = doc["launch_context"].get("kind")
    if lc_kind not in VALID_LAUNCH_CONTEXTS:
        raise SchemaValidationError(f"{path}: invalid launch_context.kind {lc_kind!r}")

    for i, res in enumerate(doc["results"]):
        if not isinstance(res, dict):
            raise SchemaValidationError(f"{path}: results[{i}] must be an object")
        if not isinstance(res.get("test_id"), str) or not res["test_id"]:
            raise SchemaValidationError(f"{path}: results[{i}].test_id must be a non-empty string")
        st = res.get("status")
        if st not in VALID_SUBTEST_STATUSES:
            raise SchemaValidationError(f"{path}: results[{i}] invalid status {st!r}")
        metrics = res.get("metrics")
        if not isinstance(metrics, dict):
            raise SchemaValidationError(f"{path}: results[{i}].metrics must be an object")
        unit = metrics.get("unit")
        if unit not in CANONICAL_UNITS:
            raise SchemaValidationError(f"{path}: results[{i}] non-canonical unit {unit!r}")

    return doc


def _probe_ok_val(probes: dict[str, Any], key: str) -> Any:
    entry = probes.get(key)
    if isinstance(entry, dict) and entry.get("status") == "OK":
        return entry.get("value")
    return None


def _fmt_hex64(val: Any) -> str:
    if isinstance(val, int) and val >= 0:
        return f"0x{val:016X}"
    return "Unknown"


def _fmt_mib(val: Any) -> str:
    if isinstance(val, int) and val >= 0:
        mib = val / (1024.0 * 1024.0)
        if mib >= 1024.0:
            return f"{mib / 1024.0:.2f} GiB ({mib:.0f} MiB)"
        return f"{mib:.1f} MiB"
    return "Unknown"


def _fmt_clocks(probes: dict[str, Any]) -> str:
    parts = []
    for tag, key in (("CPU", "cpu_clock_hz"), ("GPU", "gpu_clock_hz"), ("EMC", "emc_clock_hz")):
        hz = _probe_ok_val(probes, key)
        parts.append(f"{tag}:{hz / 1_000_000.0:.2f} MHz" if isinstance(hz, int) else f"{tag}:N/A")
    return " ".join(parts)


def _fmt_driver(probes: dict[str, Any]) -> str:
    if not probes.get("vulkan_available", False):
        return f"Vulkan unavailable ({probes.get('vk_init_result', 0)})"
    vc = probes.get("vulkan_capabilities")
    if isinstance(vc, dict):
        name = vc.get("driver_name") or "OunceVK"
        info = vc.get("driver_info") or ""
        ver = vc.get("driver_version", 0)
        dev = vc.get("device_name") or ""
        s = f"{name} {info}".strip() + f" v{ver}"
        if dev:
            s += f" ({dev})"
        return s
    return probes.get("vk_device_name") or "OunceVK active"


def _fmt_sdk(bi: dict[str, Any]) -> str:
    s = f"{bi.get('app_version', '')} / {bi.get('compiler', '')}"
    opt = bi.get("optimization_flags")
    if opt:
        s += f" / {opt}"
    shd = bi.get("shader_catalog_digest")
    if isinstance(shd, str) and shd:
        s += f" / shd:{shd[:8]}"
    return s


def _fmt_fw(env: dict[str, Any], probes: dict[str, Any]) -> str:
    fw = env.get("firmware_version") or _probe_ok_val(probes, "firmware_version") or "Unknown"
    hos = env.get("hos_version")
    if hos and hos != fw:
        fw = f"{fw} (HOS {hos})"
    return str(fw)


def _build_context(base: dict[str, Any], cand: dict[str, Any]) -> dict[str, Any]:
    env_items: list[dict[str, Any]] = []
    intentional: list[str] = []
    uncontrolled: list[str] = []

    def add_item(
        label: str,
        v_base: str,
        v_cand: str,
        is_intentional: bool,
        uncontrolled_if_diff: bool,
        recorded_diff: bool = False,
    ) -> None:
        differs = recorded_diff or (v_base != v_cand)
        item = {
            "label": label,
            "baseline": v_base,
            "candidate": v_cand,
            "differs": differs,
            "intentional_axis": differs and is_intentional,
            "uncontrolled_diff": differs and uncontrolled_if_diff,
        }
        env_items.append(item)
        if differs:
            if is_intentional:
                intentional.append(label)
            if uncontrolled_if_diff:
                uncontrolled.append(label)

    p_b, p_c = base["probes"], cand["probes"]
    e_b, e_c = base["environment"], cand["environment"]

    pid_b = _probe_ok_val(p_b, "program_id")
    pid_c = _probe_ok_val(p_c, "program_id")
    known_hosts = (pid_b is not None) and (pid_c is not None)
    add_item("Host Program ID", _fmt_hex64(pid_b), _fmt_hex64(pid_c), known_hosts, not known_hosts)
    add_item(
        "Launch Context",
        str(base["launch_context"].get("kind", "unknown")),
        str(cand["launch_context"].get("kind", "unknown")),
        True,
        False,
    )
    add_item(
        "Mode / Perf",
        f"{e_b.get('operation_mode', 'unknown')}/{e_b.get('performance_mode', 'unknown')}",
        f"{e_c.get('operation_mode', 'unknown')}/{e_c.get('performance_mode', 'unknown')}",
        True,
        False,
    )
    add_item("Firmware / HOS", _fmt_fw(e_b, p_b), _fmt_fw(e_c, p_c), False, True)

    vc_b = p_b.get("vulkan_capabilities")
    vc_c = p_c.get("vulkan_capabilities")
    diff_drv = (
        isinstance(vc_b, dict)
        and isinstance(vc_c, dict)
        and vc_b.get("driver_version") != vc_c.get("driver_version")
    )
    add_item("Driver / GPU", _fmt_driver(p_b), _fmt_driver(p_c), False, True, diff_drv)
    add_item(
        "SDK / Build",
        _fmt_sdk(base["build_info"]),
        _fmt_sdk(cand["build_info"]),
        False,
        True,
        base["build_info"] != cand["build_info"],
    )
    add_item("Clocks", _fmt_clocks(p_b), _fmt_clocks(p_c), False, True)
    add_item(
        "Allowed CPU mask",
        _fmt_hex64(_probe_ok_val(p_b, "allowed_core_mask")),
        _fmt_hex64(_probe_ok_val(p_c, "allowed_core_mask")),
        True,
        False,
    )
    add_item(
        "Process memory budget",
        _fmt_mib(_probe_ok_val(p_b, "total_memory_bytes")),
        _fmt_mib(_probe_ok_val(p_c, "total_memory_bytes")),
        True,
        False,
    )
    t_b = _probe_ok_val(p_b, "soc_temp_mc")
    t_c = _probe_ok_val(p_c, "soc_temp_mc")
    add_item(
        "SoC temperature",
        f"{t_b / 1000.0:.1f} C ({t_b} mC)" if isinstance(t_b, int) else "Unknown",
        f"{t_c / 1000.0:.1f} C ({t_c} mC)" if isinstance(t_c, int) else "Unknown",
        False,
        True,
    )
    add_item(
        "Profile / Status",
        f"{base['profile']} ({base['status']})",
        f"{cand['profile']} ({cand['status']})",
        False,
        False,
    )

    if e_b.get("environment_changed") or e_c.get("environment_changed"):
        uncontrolled.append("environment_changed")

    if intentional and uncontrolled:
        exp_class = "cross_context_with_uncontrolled_diffs"
    elif intentional:
        exp_class = "intentional_cross_context"
    elif uncontrolled:
        exp_class = "uncontrolled_differences"
    else:
        exp_class = "controlled"

    return {
        "experiment_class": exp_class,
        "has_partial_or_cancelled_run": base["status"] != "completed" or cand["status"] != "completed",
        "intentional_axes": intentional,
        "uncontrolled_diffs": uncontrolled,
        "env_items": env_items,
    }


def _collect_mismatch_reasons(
    base_rep: dict[str, Any],
    cand_rep: dict[str, Any],
    rb: dict[str, Any],
    rc: dict[str, Any],
) -> list[str]:
    reasons: list[str] = []
    if base_rep["environment"].get("environment_changed"):
        reasons.append("environment_changed in baseline")
    if cand_rep["environment"].get("environment_changed"):
        reasons.append("environment_changed in candidate")

    sb = rb.get("status", "FAILED")
    sc = rc.get("status", "FAILED")
    if sb != "COMPLETED":
        reasons.append(f"baseline status: {sb}")
    if sc != "COMPLETED":
        reasons.append(f"candidate status: {sc}")
    if sb == "COMPLETED" and rb.get("comparable") is not True:
        reasons.append("baseline marked non-comparable")
    if sc == "COMPLETED" and rc.get("comparable") is not True:
        reasons.append("candidate marked non-comparable")

    for field in (
        "workload_version",
        "dataset_digest",
        "resolution",
        "precision",
        "backend",
        "timing_method",
        "profile",
    ):
        vb = rb.get(field)
        vc = rc.get(field)
        if vb != vc:
            if field == "dataset_digest":
                reasons.append("dataset_digest")
            else:
                reasons.append(f"{field} ({vb if vb is not None else 'none'} vs {vc if vc is not None else 'none'})")

    wmb = rb.get("workload_mode", "")
    wmc = rc.get("workload_mode", "")
    tcb = rb.get("thread_count", 1)
    tcc = rc.get("thread_count", 1)
    if wmb != wmc:
        reasons.append(f"workload_mode ({wmb} vs {wmc})")
    elif wmb != "max_permitted_cores" and tcb != tcc:
        reasons.append(f"thread_count ({tcb}T vs {tcc}T)")

    mb = rb.get("metrics", {})
    mc = rc.get("metrics", {})
    ub, wub = mb.get("unit", ""), mb.get("work_unit", "")
    uc, wuc = mc.get("unit", ""), mc.get("work_unit", "")
    if ub != uc or wub != wuc:
        reasons.append(f"measurement_definition ({ub}/{wub} vs {uc}/{wuc})")

    mmb, mmc = rb.get("memory_meta"), rc.get("memory_meta")
    if isinstance(mmb, dict) != isinstance(mmc, dict):
        reasons.append("memory_meta presence")
    elif isinstance(mmb, dict) and isinstance(mmc, dict):
        if (
            mmb.get("working_set_bytes") != mmc.get("working_set_bytes")
            or mmb.get("access_pattern") != mmc.get("access_pattern")
        ):
            reasons.append("memory working_set/access_pattern")

    gmb, gmc = rb.get("graphics_meta"), rc.get("graphics_meta")
    if isinstance(gmb, dict) != isinstance(gmc, dict):
        reasons.append("graphics_meta presence")
    elif isinstance(gmb, dict) and isinstance(gmc, dict):
        for gf in (
            "width",
            "height",
            "sample_count_msaa",
            "color_format",
            "depth_format",
            "presentation_mode",
            "fps_basis",
            "vertex_shader_sha256",
            "fragment_shader_sha256",
        ):
            if gmb.get(gf) != gmc.get(gf):
                reasons.append("graphics target definition")
                break

    smb, smc = rb.get("storage_meta"), rc.get("storage_meta")
    if isinstance(smb, dict) != isinstance(smc, dict):
        reasons.append("storage_meta presence")
    elif isinstance(smb, dict) and isinstance(smc, dict):
        if smb.get("io_path") != smc.get("io_path"):
            reasons.append(f"storage io_path ({smb.get('io_path')} vs {smc.get('io_path')})")
        if bool(smb.get("fsync", False)) != bool(smc.get("fsync", False)) or bool(
            smb.get("presized", False)
        ) != bool(smc.get("presized", False)):
            reasons.append("storage fsync/presized semantics")
        if smb.get("block_size_bytes") != smc.get("block_size_bytes") or smb.get(
            "dataset_bytes"
        ) != smc.get("dataset_bytes"):
            reasons.append("storage block_size/dataset_bytes")

    stmb, stmc = rb.get("stress_meta"), rc.get("stress_meta")
    if isinstance(stmb, dict) != isinstance(stmc, dict):
        reasons.append("stress_meta presence")
    elif isinstance(stmb, dict) and isinstance(stmc, dict):
        if stmb.get("preset_seconds") != stmc.get("preset_seconds"):
            reasons.append("stress preset duration")
        if bool(stmb.get("thermal_sensor_monitored", False)) != bool(
            stmc.get("thermal_sensor_monitored", False)
        ):
            reasons.append("stress thermal sensor monitoring")

    def _invalid_affinity(result: dict[str, Any]) -> bool:
        affinity = result.get("affinity")
        if not isinstance(affinity, dict):
            return False
        if affinity.get("error"):
            return True
        return bool(affinity.get("pin_requested")) and not bool(affinity.get("pin_succeeded"))

    if _invalid_affinity(rb) or _invalid_affinity(rc):
        reasons.append("invalid affinity")

    return reasons


def _known_generation(generation: object) -> bool:
    return generation in {"ns1", "ns2"}


_KNOWN_CAPABILITY = {
    "ok",
    "not_tested",
    "unsupported",
    "unavailable",
    "failed",
    "cancelled",
    "integrity_failed",
}


def _as_int(value: object) -> int | None:
    if isinstance(value, bool) or not isinstance(value, int):
        return None
    return value


def _probe_int(probe: object) -> int | None:
    if not isinstance(probe, dict) or probe.get("status") != "OK":
        return None
    return _as_int(probe.get("value"))


def _post(profile: dict[str, Any]) -> dict[str, Any] | None:
    post = profile.get("post_init")
    return post if isinstance(post, dict) else None


def _post_probe(profile: dict[str, Any], key: str) -> int | None:
    post = _post(profile)
    if post is None:
        return None
    return _probe_int(post.get(key))


def _profile_probe(profile: dict[str, Any], key: str) -> int | None:
    return _probe_int(profile.get(key))


def _remaining_budget(profile: dict[str, Any]) -> int | None:
    post = _post(profile)
    if post is None:
        return None
    if "physical_memory_remaining_bytes" in post:
        return _probe_int(post.get("physical_memory_remaining_bytes"))
    total = _probe_int(post.get("physical_memory_bytes"))
    used = _probe_int(post.get("physical_memory_used_bytes"))
    if total is None or used is None or used > total:
        return None
    return total - used


def _core_count(profile: dict[str, Any]) -> int | None:
    post = _post(profile)
    if post is None:
        return None
    if "core_count" in post:
        return _probe_int(post.get("core_count"))
    mask = _probe_int(post.get("core_mask"))
    if mask is None:
        return None
    return bin(mask).count("1")


def _space_complete(space: dict[str, Any]) -> bool:
    if space.get("status") != "OK":
        return False
    if "probe_complete" in space:
        return space.get("probe_complete") is True
    return True


def _post_space(profile: dict[str, Any], key: str) -> int | None:
    post = _post(profile)
    if post is None:
        return None
    space = post.get("address_space")
    if not isinstance(space, dict) or not _space_complete(space):
        return None
    return _as_int(space.get(key))


def _region(profile: dict[str, Any], name: str) -> dict[str, Any] | None:
    post = _post(profile)
    if post is None:
        return None
    region = post.get(name)
    return region if isinstance(region, dict) else None


def _region_size(profile: dict[str, Any], name: str) -> int | None:
    region = _region(profile, name)
    if region is None:
        return None
    return _as_int(region.get("size"))


def _region_measure(profile: dict[str, Any], name: str, key: str) -> int | None:
    region = _region(profile, name)
    if region is None or not _space_complete(region):
        return None
    return _as_int(region.get(key))


def _limit_value(profile: dict[str, Any], name: str, which: str) -> int | None:
    post = _post(profile)
    if post is None:
        return None
    limit = post.get(name)
    if not isinstance(limit, dict):
        return None
    return _probe_int(limit.get(which))


def _text_status(profile: dict[str, Any], key: str, default: str) -> str:
    value = profile.get(key, default)
    return value if isinstance(value, str) else default


def _graphics_status(profile: dict[str, Any], key: str, default: str) -> str:
    graphics = profile.get("graphics")
    if not isinstance(graphics, dict):
        return default
    value = graphics.get(key, default)
    return value if isinstance(value, str) else default


def _allocation_status(profile: dict[str, Any]) -> str:
    cap = profile.get("allocation_capability")
    if not isinstance(cap, dict):
        return "not_tested"
    status = cap.get("status")
    return status if isinstance(status, str) else "unknown"


def _largest_tested_allocation(profile: dict[str, Any]) -> int | None:
    cap = profile.get("allocation_capability")
    if not isinstance(cap, dict) or cap.get("status") != "ok":
        return None
    verified = _as_int(cap.get("largest_verified_bytes"))
    if verified is not None:
        return verified
    return _as_int(cap.get("mapped_bytes"))


def _host_row(
    test_id: str,
    name: str,
    unit: str,
    status: str,
    reason: str | None,
    baseline: int | None = None,
    candidate: int | None = None,
) -> dict[str, Any]:
    return {
        "test_id": test_id,
        "display_name": name,
        "suite": "host_profile",
        "unit": unit,
        "direction": "higher_is_better",
        "status": status,
        "baseline_median": baseline,
        "candidate_median": candidate,
        "baseline_cv_percent": None,
        "candidate_cv_percent": None,
        "signed_delta": None,
        "speedup_ratio": None,
        "raw_percent_delta": None,
        "normalized_gain_percent": None,
        "regression_percent": None,
        "regressed": False,
        "mismatch_reasons": [reason] if reason else [],
    }


def _host_profile_items(
    base_rep: dict[str, Any], cand_rep: dict[str, Any]
) -> tuple[list[dict[str, Any]], int, int, int]:
    base = base_rep.get("host_profile")
    cand = cand_rep.get("host_profile")
    has_base = isinstance(base, dict)
    has_cand = isinstance(cand, dict)
    if not has_base and not has_cand:
        return [], 0, 0, 0
    if has_base != has_cand:
        status = "missing_in_candidate" if has_base else "missing_in_baseline"
        return [_host_row("host_profile", "Host Profile", "profile", status, "missing profile")], 0, 0, 1

    assert isinstance(base, dict) and isinstance(cand, dict)
    gen_a = str(base.get("console_generation", "unknown"))
    gen_b = str(cand.get("console_generation", "unknown"))
    known_a = _known_generation(gen_a)
    known_b = _known_generation(gen_b)
    same_generation = known_a and gen_a == gen_b
    generation_reason = "generation mismatch" if known_a and known_b else "generation unknown"
    rows: list[dict[str, Any]] = []
    comparable = 0
    incomparable = 0

    def add_identity(test_id: str, name: str, known: bool) -> None:
        nonlocal comparable, incomparable
        if known:
            comparable += 1
            rows.append(_host_row(test_id, name, "id", "comparable", None))
        else:
            incomparable += 1
            rows.append(_host_row(test_id, name, "id", "incomparable", "unknown probe"))

    def add_status(test_id: str, name: str, left: str, right: str, *, require_ok: bool) -> None:
        known = left == "ok" and right == "ok" if require_ok else (
            left in _KNOWN_CAPABILITY and right in _KNOWN_CAPABILITY
        )
        add_identity(test_id, name, known)

    add_identity(
        "host_profile.program_id",
        "Program ID",
        isinstance(base.get("program_id"), str) and isinstance(cand.get("program_id"), str),
    )
    add_identity(
        "host_profile.title_name",
        "Title",
        base.get("title_identity_status") == "ok" and cand.get("title_identity_status") == "ok",
    )
    add_status(
        "host_profile.application_version",
        "Application version",
        _text_status(base, "application_version_status", "unknown"),
        _text_status(cand, "application_version_status", "unknown"),
        require_ok=True,
    )
    add_status(
        "host_profile.launch_context",
        "Launch context",
        _text_status(base, "launch_context_status", "unknown"),
        _text_status(cand, "launch_context_status", "unknown"),
        require_ok=True,
    )
    add_status(
        "host_profile.hos_version",
        "HOS version",
        _text_status(base, "hos_version_status", "unknown"),
        _text_status(cand, "hos_version_status", "unknown"),
        require_ok=True,
    )
    add_status(
        "host_profile.hen_identity",
        "HEN identity",
        _text_status(base, "hen_identity_status", "unknown"),
        _text_status(cand, "hen_identity_status", "unknown"),
        require_ok=True,
    )
    add_status(
        "host_profile.loader_identity",
        "Loader identity",
        _text_status(base, "loader_identity_status", "unknown"),
        _text_status(cand, "loader_identity_status", "unknown"),
        require_ok=True,
    )
    add_status(
        "host_profile.kaibench_build",
        "KaiBench build",
        _text_status(base, "kaibench_build_status", "unknown"),
        _text_status(cand, "kaibench_build_status", "unknown"),
        require_ok=True,
    )
    add_status(
        "host_profile.donor_modules",
        "Donor modules",
        _text_status(base, "donor_modules_status", "not_tested"),
        _text_status(cand, "donor_modules_status", "not_tested"),
        require_ok=False,
    )
    add_status(
        "host_profile.bootstrap_entrypoint",
        "Bootstrap entrypoint",
        _text_status(base, "bootstrap_entrypoint_status", "not_tested"),
        _text_status(cand, "bootstrap_entrypoint_status", "not_tested"),
        require_ok=False,
    )
    if same_generation:
        comparable += 1
        rows.append(_host_row("host_profile.generation", "Generation", "id", "comparable", None))
    else:
        incomparable += 1
        rows.append(
            _host_row("host_profile.generation", "Generation", "id", "incomparable", generation_reason)
        )

    def add_measure(test_id: str, name: str, unit: str, left: int | None, right: int | None) -> None:
        nonlocal comparable, incomparable
        int64_max = 2**63 - 1
        int64_min = -(2**63)
        if left is not None and (left > int64_max or left < int64_min):
            left = None
        if right is not None and (right > int64_max or right < int64_min):
            right = None
        if left is None or right is None:
            incomparable += 1
            rows.append(_host_row(test_id, name, unit, "incomparable", "unknown probe", left, right))
            return
        comparable += 1
        rows.append(_host_row(test_id, name, unit, "comparable", None, left, right))

    def add_pair(test_id: str, name: str, unit: str, left: int | None, right: int | None) -> None:
        add_measure(test_id, name, unit, left, right)

    def add_region(prefix: str, label: str) -> None:
        add_pair(
            f"host_profile.{prefix}_size",
            f"{label} size",
            "bytes",
            _region_size(base, prefix),
            _region_size(cand, prefix),
        )
        for suffix, title, key in (
            ("mapped", "mapped", "mapped_bytes"),
            ("unmapped", "unmapped", "unmapped_bytes"),
            ("largest", "largest unmapped", "largest_contiguous_unmapped_bytes"),
            ("aligned", "aligned free", "aligned_free_span_bytes"),
        ):
            add_pair(
                f"host_profile.{prefix}_{suffix}",
                f"{label} {title}",
                "bytes",
                _region_measure(base, prefix, key),
                _region_measure(cand, prefix, key),
            )

    def add_limit(prefix: str, label: str) -> None:
        add_pair(
            f"host_profile.{prefix}_limit",
            f"{label} limit",
            "count",
            _limit_value(base, f"{prefix}_limit", "limit"),
            _limit_value(cand, f"{prefix}_limit", "limit"),
        )
        add_pair(
            f"host_profile.{prefix}_current",
            f"{label} current",
            "count",
            _limit_value(base, f"{prefix}_limit", "current"),
            _limit_value(cand, f"{prefix}_limit", "current"),
        )

    add_pair("host_profile.physical_total", "Process memory budget", "bytes", _post_probe(base, "physical_memory_bytes"), _post_probe(cand, "physical_memory_bytes"))
    add_pair("host_profile.physical_used", "Process memory used", "bytes", _post_probe(base, "physical_memory_used_bytes"), _post_probe(cand, "physical_memory_used_bytes"))
    add_pair("host_profile.physical_remaining", "Process memory remaining", "bytes", _remaining_budget(base), _remaining_budget(cand))
    add_pair("host_profile.non_system_total", "Non-system memory budget", "bytes", _post_probe(base, "non_system_memory_bytes"), _post_probe(cand, "non_system_memory_bytes"))
    add_pair("host_profile.non_system_used", "Non-system memory used", "bytes", _post_probe(base, "non_system_memory_used_bytes"), _post_probe(cand, "non_system_memory_used_bytes"))
    add_pair("host_profile.heap_override", "Heap override", "bytes", _post_probe(base, "heap_override_bytes"), _post_probe(cand, "heap_override_bytes"))
    add_pair("host_profile.allocator_total", "Allocator committed", "bytes", _post_probe(base, "allocator_total_bytes"), _post_probe(cand, "allocator_total_bytes"))
    add_pair("host_profile.allocator_free", "Allocator free", "bytes", _post_probe(base, "allocator_free_bytes"), _post_probe(cand, "allocator_free_bytes"))
    add_pair("host_profile.kaibench_footprint", "KaiBench footprint", "bytes", _profile_probe(base, "kaibench_footprint_bytes"), _profile_probe(cand, "kaibench_footprint_bytes"))
    add_pair("host_profile.core_count", "CPU core count", "count", _core_count(base), _core_count(cand))
    add_pair("host_profile.preferred_core", "Preferred core", "core_id", _post_probe(base, "preferred_core"), _post_probe(cand, "preferred_core"))
    add_pair("host_profile.core_mask", "CPU core mask", "bitmask", _post_probe(base, "core_mask"), _post_probe(cand, "core_mask"))
    add_pair("host_profile.affinity_mask", "Thread affinity mask", "bitmask", _post_probe(base, "affinity_mask"), _post_probe(cand, "affinity_mask"))
    add_pair("host_profile.priority_mask", "Priority mask", "bitmask", _post_probe(base, "priority_mask"), _post_probe(cand, "priority_mask"))
    add_pair("host_profile.free_threads", "Free threads", "count", _post_probe(base, "available_thread_count"), _post_probe(cand, "available_thread_count"))
    add_pair("host_profile.kernel_resource_limit", "Kernel system resource limit", "bytes", _post_probe(base, "kernel_resource_limit"), _post_probe(cand, "kernel_resource_limit"))
    add_pair("host_profile.kernel_resource_used", "Kernel system resource used", "bytes", _post_probe(base, "kernel_resource_used"), _post_probe(cand, "kernel_resource_used"))
    add_limit("thread", "Thread")
    add_limit("event", "Event")
    add_limit("transfer_memory", "Transfer memory")
    add_limit("session", "Session")
    add_limit("memory", "Memory")
    add_pair("host_profile.process_total", "Process address space", "bytes", _post_space(base, "total_bytes"), _post_space(cand, "total_bytes"))
    add_pair("host_profile.process_mapped", "Process mapped", "bytes", _post_space(base, "mapped_bytes"), _post_space(cand, "mapped_bytes"))
    add_pair("host_profile.process_unmapped", "Process unmapped", "bytes", _post_space(base, "unmapped_bytes"), _post_space(cand, "unmapped_bytes"))
    add_pair("host_profile.largest_unmapped", "Largest unmapped", "bytes", _post_space(base, "largest_contiguous_unmapped_bytes"), _post_space(cand, "largest_contiguous_unmapped_bytes"))
    add_pair("host_profile.aligned_free", "Aligned free", "bytes", _post_space(base, "aligned_free_span_bytes"), _post_space(cand, "aligned_free_span_bytes"))
    add_region("stack", "Stack region")
    add_region("alias", "Alias region")
    add_region("heap", "Heap region")
    add_region("aslr", "ASLR region")
    add_pair("host_profile.largest_tested_allocation", "Largest tested allocation", "bytes", _largest_tested_allocation(base), _largest_tested_allocation(cand))
    add_status("host_profile.allocation_status", "Allocation test", _allocation_status(base), _allocation_status(cand), require_ok=False)
    add_status("host_profile.vulkan", "Vulkan", _graphics_status(base, "vulkan_status", "not_tested"), _graphics_status(cand, "vulkan_status", "not_tested"), require_ok=False)
    add_status("host_profile.egl_gles", "EGL/OpenGL ES", _graphics_status(base, "egl_gles_status", "unsupported"), _graphics_status(cand, "egl_gles_status", "unsupported"), require_ok=False)
    add_status("host_profile.jit", "JIT", _graphics_status(base, "jit_status", "not_tested"), _graphics_status(cand, "jit_status", "not_tested"), require_ok=False)
    add_status("host_profile.video_decoder", "Hardware video decoder", _graphics_status(base, "video_decoder_status", "not_tested"), _graphics_status(cand, "video_decoder_status", "not_tested"), require_ok=False)
    return rows, comparable, incomparable, 0


def compare_reports(
    base_rep: dict[str, Any],
    cand_rep: dict[str, Any],
    fail_on_regression_pct: float | None = None,
) -> dict[str, Any]:
    context = _build_context(base_rep, cand_rep)
    cand_map: dict[str, dict[str, Any]] = {r["test_id"]: r for r in cand_rep["results"]}
    seen_ids: set[str] = set()

    items: list[dict[str, Any]] = []
    comparable_count = 0
    incomparable_count = 0
    missing_count = 0
    regressions: list[dict[str, Any]] = []

    for rb in base_rep["results"]:
        tid = rb["test_id"]
        seen_ids.add(tid)
        mb = rb.get("metrics", {})
        unit = mb.get("unit", "")
        direction = "lower_is_better" if unit in LOWER_IS_BETTER_UNITS else "higher_is_better"

        if tid not in cand_map:
            missing_count += 1
            items.append(
                {
                    "test_id": tid,
                    "display_name": rb.get("display_name") or tid,
                    "suite": rb.get("suite", "cpu"),
                    "unit": unit,
                    "direction": direction,
                    "status": "missing_in_candidate",
                    "baseline_median": mb.get("median_value"),
                    "candidate_median": None,
                    "baseline_cv_percent": mb.get("cv_percent"),
                    "candidate_cv_percent": None,
                    "signed_delta": None,
                    "speedup_ratio": None,
                    "raw_percent_delta": None,
                    "normalized_gain_percent": None,
                    "regression_percent": None,
                    "regressed": False,
                    "mismatch_reasons": ["Missing in candidate"],
                }
            )
            continue

        rc = cand_map[tid]
        mc = rc.get("metrics", {})
        vb = mb.get("median_value")
        vc = mc.get("median_value")
        reasons = _collect_mismatch_reasons(base_rep, cand_rep, rb, rc)

        if not reasons:
            if (
                not isinstance(vb, (int, float))
                or isinstance(vb, bool)
                or not isinstance(vc, (int, float))
                or isinstance(vc, bool)
                or not math.isfinite(float(vb))
                or not math.isfinite(float(vc))
            ):
                reasons.append("Missing or non-finite median value")
            elif float(vb) <= 0.0 or (direction == "lower_is_better" and float(vc) <= 0.0):
                reasons.append("Invalid denominator (zero or non-positive)")

        if reasons:
            incomparable_count += 1
            items.append(
                {
                    "test_id": tid,
                    "display_name": rc.get("display_name") or rb.get("display_name") or tid,
                    "suite": rc.get("suite") or rb.get("suite", "cpu"),
                    "unit": unit,
                    "direction": direction,
                    "status": "incomparable",
                    "baseline_median": vb,
                    "candidate_median": vc,
                    "baseline_cv_percent": mb.get("cv_percent"),
                    "candidate_cv_percent": mc.get("cv_percent"),
                    "signed_delta": None,
                    "speedup_ratio": None,
                    "raw_percent_delta": None,
                    "normalized_gain_percent": None,
                    "regression_percent": None,
                    "regressed": False,
                    "mismatch_reasons": reasons,
                }
            )
            continue

        fvb = float(vb)
        fvc = float(vc)
        signed_delta = fvc - fvb
        ratio = (fvb / fvc) if direction == "lower_is_better" else (fvc / fvb)
        raw_pct = ((fvc - fvb) / fvb) * 100.0
        gain_pct = (ratio - 1.0) * 100.0
        reg_pct = max(0.0, raw_pct) if direction == "lower_is_better" else max(0.0, -raw_pct)
        is_regressed = (
            fail_on_regression_pct is not None and reg_pct > fail_on_regression_pct
        )

        comparable_count += 1
        entry = {
            "test_id": tid,
            "display_name": rc.get("display_name") or rb.get("display_name") or tid,
            "suite": rc.get("suite") or rb.get("suite", "cpu"),
            "unit": unit,
            "direction": direction,
            "status": "comparable",
            "baseline_median": fvb,
            "candidate_median": fvc,
            "baseline_cv_percent": mb.get("cv_percent"),
            "candidate_cv_percent": mc.get("cv_percent"),
            "signed_delta": signed_delta,
            "speedup_ratio": ratio,
            "raw_percent_delta": raw_pct,
            "normalized_gain_percent": gain_pct,
            "regression_percent": reg_pct,
            "regressed": is_regressed,
            "mismatch_reasons": [],
        }
        if is_regressed:
            regressions.append(entry)
        items.append(entry)

    for rc in cand_rep["results"]:
        tid = rc["test_id"]
        if tid in seen_ids:
            continue
        mc = rc.get("metrics", {})
        unit = mc.get("unit", "")
        direction = "lower_is_better" if unit in LOWER_IS_BETTER_UNITS else "higher_is_better"
        missing_count += 1
        items.append(
            {
                "test_id": tid,
                "display_name": rc.get("display_name") or tid,
                "suite": rc.get("suite", "cpu"),
                "unit": unit,
                "direction": direction,
                "status": "missing_in_baseline",
                "baseline_median": None,
                "candidate_median": mc.get("median_value"),
                "baseline_cv_percent": None,
                "candidate_cv_percent": mc.get("cv_percent"),
                "signed_delta": None,
                "speedup_ratio": None,
                "raw_percent_delta": None,
                "normalized_gain_percent": None,
                "regression_percent": None,
                "regressed": False,
                "mismatch_reasons": ["Missing in baseline"],
            }
        )

    host_items, host_comparable, host_incomparable, host_missing = _host_profile_items(base_rep, cand_rep)
    items.extend(host_items)
    comparable_count += host_comparable
    incomparable_count += host_incomparable
    missing_count += host_missing

    return {
        "schema_version": "1.0",
        "baseline_run_id": base_rep["run_id"],
        "candidate_run_id": cand_rep["run_id"],
        "publishes_category_score": False,
        "category_score": None,
        "regression_threshold_pct": fail_on_regression_pct,
        "regression_failed": bool(regressions),
        "regression_count": len(regressions),
        "comparable_count": comparable_count,
        "incomparable_count": incomparable_count,
        "missing_count": missing_count,
        "context": context,
        "items": items,
    }


def _fmt_num(val: Any) -> str:
    if isinstance(val, (int, float)) and not isinstance(val, bool) and math.isfinite(float(val)):
        return f"{float(val):.2f}"
    return "—"


def format_text(summary: dict[str, Any]) -> str:
    ctx = summary["context"]
    lines = [
        f"KaiBench Report Comparison (schema {summary['schema_version']})",
        f"Baseline : {summary['baseline_run_id']}",
        f"Candidate: {summary['candidate_run_id']}",
        f"Class    : {ctx['experiment_class']} | Category Score: — (not published)",
        f"Counts   : {summary['comparable_count']} comparable, "
        f"{summary['incomparable_count']} incomparable, {summary['missing_count']} missing",
    ]
    if ctx["has_partial_or_cancelled_run"]:
        lines.append("Notice   : Partial or cancelled run present; comparing completed matching subtests only.")
    if summary["regression_threshold_pct"] is not None:
        gate_state = "FAILED" if summary["regression_failed"] else "PASSED"
        lines.append(
            f"Gate     : {gate_state} (--fail-on-regression-pct {summary['regression_threshold_pct']:.2f}%)"
        )

    diffs = [e for e in ctx["env_items"] if e["differs"]]
    if diffs:
        lines.append("")
        lines.append("Environment Differences:")
        for e in diffs:
            tag = "intentional" if e["intentional_axis"] and not e["uncontrolled_diff"] else "uncontrolled"
            lines.append(f"  - {e['label']} [{tag}]: {e['baseline']} -> {e['candidate']}")

    lines.append("")
    lines.append("Subtest Results:")
    for item in summary["items"]:
        head = f"  [{item['suite']}] {item['test_id']} ({item['display_name']})"
        if item["status"] == "comparable":
            dir_note = "lower is better" if item["direction"] == "lower_is_better" else "higher is better"
            flag = " [REGRESSION]" if item["regressed"] else ""
            lines.append(
                f"{head}: {_fmt_num(item['baseline_median'])} -> {_fmt_num(item['candidate_median'])} "
                f"{item['unit']} | {item['signed_delta']:+.2f} {item['unit']} | "
                f"{item['speedup_ratio']:.2f}x ({item['normalized_gain_percent']:+.1f}%, {dir_note}){flag}"
            )
        else:
            reasons = "; ".join(item["mismatch_reasons"])
            lines.append(f"{head}: INCOMPARABLE [{item['status']}] ({reasons})")

    return "\n".join(lines) + "\n"


def format_markdown(summary: dict[str, Any]) -> str:
    ctx = summary["context"]
    lines = [
        "## KaiBench Report Comparison",
        "",
        f"- **Baseline:** `{summary['baseline_run_id']}`",
        f"- **Candidate:** `{summary['candidate_run_id']}`",
        f"- **Experiment Class:** `{ctx['experiment_class']}`",
        f"- **Summary:** {summary['comparable_count']} comparable, "
        f"{summary['incomparable_count']} incomparable, {summary['missing_count']} missing "
        "(Category score: `—`)",
    ]
    if summary["regression_threshold_pct"] is not None:
        gate_state = "FAILED" if summary["regression_failed"] else "PASSED"
        lines.append(
            f"- **Regression Gate (`{summary['regression_threshold_pct']:.2f}%`):** **{gate_state}** "
            f"({summary['regression_count']} regressions)"
        )

    diffs = [e for e in ctx["env_items"] if e["differs"]]
    if diffs:
        lines.extend(
            [
                "",
                "### Environment Differences",
                "",
                "| Axis | Baseline | Candidate | Classification |",
                "|---|---|---|---|",
            ]
        )
        for e in diffs:
            cls = "intentional" if e["intentional_axis"] and not e["uncontrolled_diff"] else "uncontrolled"
            lines.append(f"| {e['label']} | `{e['baseline']}` | `{e['candidate']}` | `{cls}` |")

    lines.extend(
        [
            "",
            "### Subtests",
            "",
            "| Subtest | Unit | Baseline | Candidate | Delta | Speedup | Status / Notes |",
            "|---|---|---:|---:|---:|---:|---|",
        ]
    )
    for item in summary["items"]:
        if item["status"] == "comparable":
            note = "REGRESSION" if item["regressed"] else (
                "lower is better" if item["direction"] == "lower_is_better" else "higher is better"
            )
            lines.append(
                f"| `{item['test_id']}` | `{item['unit']}` | "
                f"{_fmt_num(item['baseline_median'])} | {_fmt_num(item['candidate_median'])} | "
                f"{item['signed_delta']:+.2f} | {item['speedup_ratio']:.2f}x "
                f"({item['normalized_gain_percent']:+.1f}%) | {note} |"
            )
        else:
            reasons = "; ".join(item["mismatch_reasons"])
            lines.append(
                f"| `{item['test_id']}` | `{item['unit']}` | "
                f"{_fmt_num(item['baseline_median'])} | {_fmt_num(item['candidate_median'])} | "
                f"— | — | `INCOMPARABLE`: {reasons} |"
            )

    return "\n".join(lines) + "\n"


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="kaibench_compare.py",
        description=(
            "Compare two KaiBench JSON Schema v1.0 reports with strict comparability guards. "
            "Exits 0 on success, 1 when --fail-on-regression-pct is exceeded, and 2 on invalid input."
        ),
    )
    parser.add_argument("baseline", type=pathlib.Path, help="Baseline KaiBench JSON v1 report")
    parser.add_argument("candidate", type=pathlib.Path, help="Candidate KaiBench JSON v1 report")
    parser.add_argument(
        "--format",
        choices=("text", "markdown", "json"),
        default="text",
        dest="output_format",
        help="Output format (default: text)",
    )
    parser.add_argument(
        "--fail-on-regression-pct",
        type=float,
        default=None,
        metavar="PCT",
        help=(
            "Exit with status 1 if any comparable subtest regresses relative to baseline by more than PCT%% "
            "(throughput drop %% for higher-is-better units, latency increase %% for ns/us/ms)"
        ),
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_arg_parser()
    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        code = exc.code if isinstance(exc.code, int) else EXIT_ERROR
        return EXIT_OK if code == 0 else EXIT_ERROR

    if args.fail_on_regression_pct is not None:
        if not math.isfinite(args.fail_on_regression_pct) or args.fail_on_regression_pct < 0.0:
            print(
                "Error: --fail-on-regression-pct must be a finite non-negative number",
                file=sys.stderr,
            )
            return EXIT_ERROR

    try:
        base_rep = load_and_validate_report(args.baseline)
        cand_rep = load_and_validate_report(args.candidate)
    except SchemaValidationError as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return EXIT_ERROR

    summary = compare_reports(base_rep, cand_rep, args.fail_on_regression_pct)
    if args.output_format == "json":
        sys.stdout.write(json.dumps(summary, indent=2, allow_nan=False) + "\n")
    elif args.output_format == "markdown":
        sys.stdout.write(format_markdown(summary))
    else:
        sys.stdout.write(format_text(summary))

    return EXIT_REGRESSION if summary["regression_failed"] else EXIT_OK


if __name__ == "__main__":
    sys.exit(main())
