#!/usr/bin/env python3
"""Evaluate the pinned Chromium-NX requirement profile against a Host Profile.

Python 3 standard library only. Numbers come from
docs/reference/chromium-nx-requirements-v1.json so they are not copied here.
A satisfied prerequisite is not an application compatibility claim.
"""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
from typing import Optional

ROOT = Path(__file__).resolve().parents[1]
REQUIREMENTS_PATH = ROOT / "docs" / "reference" / "chromium-nx-requirements-v1.json"
FIXTURE_DIR = ROOT / "docs" / "verification" / "fixtures" / "chromium_nx"

IDS = (
    "physical_total_exceeds_host_heap",
    "physical_remaining_above_physical_low",
    "allocator_free_covers_image_pool_minimum",
    "image_pool_memalign",
    "opt_in_allocation_api",
    "alias_region_contiguous_run",
    "stack_region_image_window",
    "guest_svc_map_physical_memory",
    "egl_zink_window_surface",
    "thread_stack_allocation",
)
CAPACITIES = (
    "physical_memory",
    "physical_memory",
    "allocator",
    "allocator",
    "allocator",
    "virtual_address_space",
    "virtual_address_space",
    "api_mapping",
    "api_mapping",
    "api_mapping",
)
NOT_APPLIED = (
    "Switch 2 chromium-nx source constants are not applied when console_generation is not ns2."
)
OPT_IN_APIS = "aligned_alloc or mmap"


def load_requirements(path: Path = REQUIREMENTS_PATH) -> dict:
    doc = json.loads(path.read_text(encoding="utf-8"))
    if doc.get("profile_version") != "1":
        raise ValueError("chromium-nx requirements profile_version must be 1")
    if doc.get("overall_compatibility") != "not_claimed":
        raise ValueError("chromium-nx requirements must keep overall_compatibility not_claimed")
    if doc.get("kernel_blocks_max_evaluated") is not False:
        raise ValueError("KERNEL_BLOCKS_MAX must stay unevaluated")
    return doc


def _constants(req: dict) -> dict:
    return req["constants"]


def _coerce_launch(launch: object) -> str:
    if launch in {"launched", "failed", "untested"}:
        return str(launch)
    return "untested"


def _ok_value(probe: object) -> Optional[int]:
    if not isinstance(probe, dict) or probe.get("status") != "OK":
        return None
    value = probe.get("value")
    if isinstance(value, bool) or not isinstance(value, int):
        return None
    return value


def _row(index: int, status: str, detail: str) -> dict:
    return {
        "id": IDS[index],
        "capacity": CAPACITIES[index],
        "status": status,
        "detail": detail,
    }


def _with_source(row: dict, symbol: str, source_bytes: Optional[int], observed: Optional[int]) -> dict:
    row["source_symbol"] = symbol
    if source_bytes is not None:
        row["source_bytes"] = source_bytes
    if observed is not None:
        row["observed_bytes"] = observed
    return row


def _base(req: dict, launch: object) -> dict:
    upstream = req["upstream"]
    return {
        "profile_version": "1",
        "upstream_repository": upstream["repository"],
        "upstream_path": upstream["path"],
        "upstream_commit": upstream["commit"],
        "source_sha256": upstream["source_sha256"],
        "applies_to": "ns2",
        "overall_compatibility": "not_claimed",
        "launch_outcome": _coerce_launch(launch),
        "prerequisites": [],
        "diagnostic_log": None,
    }


def _not_applied(req: dict, launch: object) -> dict:
    evaln = _base(req, launch)
    evaln["prerequisites"] = [_row(i, "not_tested", NOT_APPLIED) for i in range(len(IDS))]
    return evaln


def _space_largest(snap: dict) -> Optional[int]:
    space = snap.get("address_space")
    if not isinstance(space, dict) or space.get("status") != "OK":
        return None
    largest = space.get("largest_contiguous_unmapped_bytes")
    if isinstance(largest, bool) or not isinstance(largest, int):
        return None
    return largest


def evaluate_profile(
    profile: dict,
    launch_outcome: object = "untested",
    diagnostic_log: Optional[dict] = None,
    requirements: Optional[dict] = None,
) -> dict:
    """Evaluate post_init only. Launch outcome and a log do not change statuses."""
    req = requirements if requirements is not None else load_requirements()
    constants = _constants(req)
    if profile.get("console_generation") != "ns2":
        evaln = _not_applied(req, launch_outcome)
    else:
        snap = profile.get("post_init")
        if not isinstance(snap, dict):
            snap = {}
        evaln = _base(req, launch_outcome)
        host_heap = int(constants["host_heap_bytes"])
        physical_low = int(constants["physical_low_bytes"])
        floor = int(constants["image_pool_floor_bytes"])
        image_pool = int(constants["image_pool_bytes"])
        alias_min = int(constants["alias_run_minimum_bytes"])
        stack_negative = int(constants["stack_image_negative_bytes"])
        thread_stack = int(constants["thread_stack_bytes"])

        total = _ok_value(snap.get("physical_memory_bytes"))
        total_row = _row(
            0,
            "unknown",
            "HOST_HEAP is the upstream heap-override size. This probe is physical memory capacity, "
            "which that override does not measure. A passing check is not a guest mapping.",
        )
        if total is not None:
            total_row["status"] = "satisfied" if total > host_heap else "not_satisfied"
        evaln["prerequisites"].append(_with_source(total_row, "HOST_HEAP", host_heap, total))

        used = _ok_value(snap.get("physical_memory_used_bytes"))
        remaining = total - used if total is not None and used is not None and used <= total else None
        remaining_row = _row(
            1,
            "unknown",
            "PHYSICAL_LOW is an upstream source threshold on remaining physical memory from svcGetInfo. "
            "It is not an official hardware limit.",
        )
        if remaining is not None:
            remaining_row["status"] = "satisfied" if remaining >= physical_low else "not_satisfied"
        evaln["prerequisites"].append(
            _with_source(remaining_row, "PHYSICAL_LOW", physical_low, remaining)
        )

        free = _ok_value(snap.get("allocator_free_bytes"))
        free_row = _row(
            2,
            "unknown",
            "This check uses the allocator free-byte observation only. The upstream source calls memalign. "
            "This check does not call memalign.",
        )
        if free is not None:
            free_row["status"] = "satisfied" if free >= floor else "not_satisfied"
        evaln["prerequisites"].append(_with_source(free_row, "IMAGE_POOL_FLOOR", floor, free))

        pool_row = _row(
            3,
            "not_tested",
            "KaiBench does not call memalign(GX_PAGE, IMAGE_POOL). The opt-in test is a different API "
            "and is capped at 16 MiB, below the 256 MiB floor.",
        )
        evaln["prerequisites"].append(_with_source(pool_row, "memalign", image_pool, None))

        cap = profile.get("allocation_capability")
        separate = (
            " This is a different API from the upstream image-pool allocation and from guest physical mapping."
        )
        if (
            not isinstance(cap, dict)
            or not cap.get("tested")
            or cap.get("status") in {None, "not_tested"}
        ):
            opt = _row(4, "not_tested", f"The read-only scan did not call {OPT_IN_APIS}.")
            opt["source_symbol"] = OPT_IN_APIS
        else:
            status = cap.get("status")
            if status == "ok":
                opt = _row(
                    4,
                    "satisfied",
                    "Satisfied only for the requested byte count of the opt-in aligned_alloc or mmap attempt."
                    + separate,
                )
            elif status == "failed":
                opt = _row(
                    4,
                    "not_satisfied",
                    "The opt-in aligned_alloc or mmap attempt failed for the requested byte count." + separate,
                )
            else:
                opt = _row(
                    4,
                    "unknown",
                    "The opt-in aligned_alloc or mmap attempt was unavailable." + separate,
                )
            requested = cap.get("requested_bytes")
            observed = requested if isinstance(requested, int) and not isinstance(requested, bool) else None
            opt = _with_source(opt, OPT_IN_APIS, None, observed)
        evaln["prerequisites"].append(opt)

        largest = _space_largest(snap)
        if largest is None:
            alias = _row(
                5,
                "unknown",
                "Address-space status is not OK or the largest unmapped span is missing, so the alias run cannot be decided.",
            )
            alias = _with_source(alias, "host_reserve", alias_min, None)
            stack = _row(
                6,
                "unknown",
                "Address-space status is not OK or the largest unmapped span is missing, so the stack image window cannot be decided.",
            )
            stack = _with_source(stack, "images_reserve", stack_negative, None)
        else:
            if largest < alias_min:
                alias = _row(
                    5,
                    "not_satisfied",
                    "The whole-space largest unmapped span is smaller than the 4 GiB alias run host_reserve refuses below. "
                    "The span is not attributed to the alias region.",
                )
            else:
                alias = _row(
                    5,
                    "unknown",
                    "The whole-space largest unmapped span is at least 4 GiB. That does not show the run is inside the alias region. "
                    "SPAN_MARGIN and 2 MiB alignment can shrink a per-region largest_free result. This check is not satisfied.",
                )
            alias = _with_source(alias, "host_reserve", alias_min, largest)
            if largest < stack_negative:
                stack = _row(
                    6,
                    "not_satisfied",
                    "The whole-space largest unmapped span is below 896 MiB (STACKS_LEFT plus the 256 MiB image floor). "
                    "No stack-region images_reserve of that size can exist inside this span.",
                )
            else:
                stack = _row(
                    6,
                    "not_tested",
                    "The scan did not call largest_free on the stack region. A whole-space span of at least 896 MiB "
                    "does not prove images_reserve. 2 MiB alignment can drop a 256 MiB remainder.",
                )
            stack = _with_source(stack, "images_reserve", stack_negative, largest)
        evaln["prerequisites"].append(alias)
        evaln["prerequisites"].append(stack)

        guest = _row(
            7,
            "not_tested",
            "KaiBench does not call svcMapPhysicalMemory. IsSvcPermitted observations are not interpreted as permission to map.",
        )
        guest["source_symbol"] = "svcMapPhysicalMemory"
        evaln["prerequisites"].append(guest)
        egl = _row(
            8,
            "not_tested",
            "KaiBench does not create an EGL display or window surface and does not parse an attached log into a pass or a root cause.",
        )
        egl["source_symbol"] = "eglCreateWindowSurface"
        evaln["prerequisites"].append(egl)
        thread = _row(
            9,
            "not_tested",
            "THREAD_STACK is 2 MiB and MAIN_STACK is 4 MiB in the pinned Switch 2 source. KaiBench does not create those threads. "
            "Available thread count is a separate observation and is not a hardware limit.",
        )
        evaln["prerequisites"].append(_with_source(thread, "THREAD_STACK", thread_stack, None))

    evaln["overall_compatibility"] = "not_claimed"
    if isinstance(diagnostic_log, dict):
        sha = diagnostic_log.get("sha256")
        name = diagnostic_log.get("filename")
        size = diagnostic_log.get("byte_size")
        if (
            isinstance(sha, str)
            and len(sha) == 64
            and all(ch in "0123456789abcdef" for ch in sha)
            and isinstance(name, str)
            and name not in {"", ".", ".."}
            and "/" not in name
            and "\\" not in name
            and isinstance(size, int)
            and not isinstance(size, bool)
            and size >= 0
        ):
            evaln["diagnostic_log"] = {
                "sha256": sha,
                "byte_size": size,
                "filename": name,
            }
    return evaln


def _probe(status: str, value: Optional[int]) -> dict:
    ok = status == "OK"
    return {
        "value": value if ok else None,
        "unit": "bytes",
        "status": status,
        "source": "fixture",
        "raw_result": 0,
        "error": None,
    }


def fixture_to_profile(doc: dict) -> dict:
    largest = doc.get("largest_unmapped_bytes")
    space_ok = doc.get("address_space_status") == "OK"
    cap_status = doc.get("allocation_status", "not_tested")
    cap = {
        "tested": cap_status != "not_tested",
        "status": cap_status,
        "requested_bytes": doc.get("allocation_requested_bytes"),
        "mapped_bytes": doc.get("allocation_mapped_bytes"),
        "raw_result": 0,
    }
    return {
        "profile_version": "1",
        "program_id": doc.get("program_id"),
        "title_name": doc.get("title_name", "unknown"),
        "title_identity_status": doc.get("title_identity_status", "unknown"),
        "console_generation": doc.get("console_generation", "unknown"),
        "is_real_hardware": bool(doc.get("is_real_hardware")),
        "startup": {},
        "post_init": {
            "physical_memory_bytes": _probe(str(doc["physical_total_status"]), doc.get("physical_total_bytes")),
            "physical_memory_used_bytes": _probe(str(doc["physical_used_status"]), doc.get("physical_used_bytes")),
            "allocator_free_bytes": _probe(str(doc["allocator_free_status"]), doc.get("allocator_free_bytes")),
            "address_space": {
                "status": doc.get("address_space_status"),
                "largest_contiguous_unmapped_bytes": largest if space_ok else None,
            },
        },
        "allocation_capability": cap,
    }


def evaluate_fixture(doc: dict, diagnostic_log: Optional[dict] = None, requirements: Optional[dict] = None) -> dict:
    launch = doc.get("expected", {}).get("launch_outcome", "untested")
    return evaluate_profile(fixture_to_profile(doc), launch, diagnostic_log, requirements)


def _statuses(evaluation: dict) -> list[tuple[str, str]]:
    return [(row["id"], row["status"]) for row in evaluation["prerequisites"]]


def check_fixture(doc: dict, evaluation: dict) -> None:
    if doc.get("is_real_hardware") is not False:
        raise ValueError("chromium-nx acceptance fixtures must set is_real_hardware false")
    expected = doc["expected"]
    if evaluation["overall_compatibility"] != "not_claimed":
        raise ValueError("overall_compatibility must stay not_claimed")
    if evaluation["launch_outcome"] != expected["launch_outcome"]:
        raise ValueError("launch_outcome mismatch")
    got = _statuses(evaluation)
    exp = list(expected["statuses"].items())
    if got != exp:
        raise ValueError(f"prerequisite statuses {got} != {exp}")
    by_id = {row["id"]: row for row in evaluation["prerequisites"]}
    if by_id["alias_region_contiguous_run"]["status"] == "satisfied":
        raise ValueError("alias run must not be satisfied from a whole-space span")
    if by_id["stack_region_image_window"]["status"] == "satisfied":
        raise ValueError("stack image window must not be satisfied from a whole-space span")
    if by_id["image_pool_memalign"]["status"] != "not_tested":
        raise ValueError("image_pool_memalign stays not_tested")
    if by_id["guest_svc_map_physical_memory"]["status"] != "not_tested":
        raise ValueError("guest mapping stays not_tested")
    if by_id["egl_zink_window_surface"]["status"] != "not_tested":
        raise ValueError("EGL window surface stays not_tested")


def describe_log(path: Path, requirements: Optional[dict] = None) -> dict:
    req = requirements if requirements is not None else load_requirements()
    cap = int(req["constants"]["log_attach_max_bytes"])
    if not path.is_file():
        raise OSError("Chromium-NX diagnostic log is not readable")
    data = path.read_bytes()
    if len(data) > cap:
        raise OSError("Chromium-NX diagnostic log exceeds 8 MiB")
    name = path.name
    if name in {"", ".", ".."} or "/" in name or "\\" in name:
        raise OSError("Chromium-NX diagnostic log filename must be a basename")
    return {
        "sha256": hashlib.sha256(data).hexdigest(),
        "byte_size": len(data),
        "filename": name,
    }


def _synthetic_profile(generation: str, **overrides: object) -> dict:
    total = int(overrides.get("total", 5 * 1024 * 1024 * 1024))
    used = int(overrides.get("used", 512 * 1024 * 1024))
    free = int(overrides.get("free", 512 * 1024 * 1024))
    largest = int(overrides.get("largest", 64 * 1024 * 1024))
    total_status = str(overrides.get("total_status", "OK"))
    used_status = str(overrides.get("used_status", "OK"))
    free_status = str(overrides.get("free_status", "OK"))
    space_status = str(overrides.get("space_status", "OK"))
    alloc_status = str(overrides.get("alloc_status", "not_tested"))
    return fixture_to_profile(
        {
            "is_real_hardware": bool(overrides.get("real", False)),
            "console_generation": generation,
            "program_id": "0x0400000000010000",
            "title_name": "synthetic",
            "title_identity_status": "ok",
            "physical_total_bytes": total,
            "physical_total_status": total_status,
            "physical_used_bytes": used,
            "physical_used_status": used_status,
            "allocator_free_bytes": free,
            "allocator_free_status": free_status,
            "address_space_status": space_status,
            "largest_unmapped_bytes": largest,
            "allocation_status": alloc_status,
            "allocation_requested_bytes": overrides.get("requested", 1048576),
            "allocation_mapped_bytes": overrides.get("mapped", 1048576 if alloc_status == "ok" else None),
        }
    )


def self_check(root: Optional[Path] = None) -> list[dict]:
    base = root if root is not None else ROOT
    req = load_requirements(base / "docs" / "reference" / "chromium-nx-requirements-v1.json")
    constants = req["constants"]
    if int(constants["host_heap_bytes"]) != (3072 << 20):
        raise ValueError("HOST_HEAP bytes drifted from 3072UL << 20")
    if int(constants["stack_image_negative_bytes"]) != int(constants["stacks_left_bytes"]) + int(
        constants["image_pool_floor_bytes"]
    ):
        raise ValueError("stack image negative threshold must be STACKS_LEFT plus the 256 MiB floor")
    evaluations: list[dict] = []
    fixture_dir = base / "docs" / "verification" / "fixtures" / "chromium_nx"
    for path in sorted(fixture_dir.glob("*.json")):
        doc = json.loads(path.read_text(encoding="utf-8"))
        evaluation = evaluate_fixture(doc, requirements=req)
        check_fixture(doc, evaluation)
        logged = evaluate_fixture(
            doc,
            diagnostic_log={
                "sha256": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
                "byte_size": 0,
                "filename": "chromium-nx.log",
            },
            requirements=req,
        )
        if _statuses(logged) != _statuses(evaluation):
            raise ValueError(f"{path.name}: a diagnostic log changed prerequisite statuses")
        if logged["overall_compatibility"] != "not_claimed":
            raise ValueError("a diagnostic log must not create a compatibility claim")
        evaluations.append(evaluation)
        evaluations.append(logged)

    for generation in ("ns1", "unknown"):
        evaluation = evaluate_profile(_synthetic_profile(generation, total=8 << 30), requirements=req)
        if any(status != "not_tested" for _, status in _statuses(evaluation)):
            raise ValueError(f"{generation} must not apply Switch 2 constants")
        evaluations.append(evaluation)

    crashed = evaluate_profile(_synthetic_profile("ns2"), "crashed", requirements=req)
    if crashed["launch_outcome"] != "untested":
        raise ValueError("invalid launch outcome must be stored as untested")
    evaluations.append(crashed)

    failed_probe = evaluate_profile(
        _synthetic_profile("ns2", total_status="FAILED", used_status="FAILED", free_status="FAILED", space_status="FAILED"),
        requirements=req,
    )
    failed_status = dict(_statuses(failed_probe))
    if failed_status["physical_total_exceeds_host_heap"] != "unknown":
        raise ValueError("failed physical probe must be unknown")
    if failed_status["physical_remaining_above_physical_low"] != "unknown":
        raise ValueError("failed remaining probe must be unknown")
    if failed_status["alias_region_contiguous_run"] != "unknown":
        raise ValueError("failed address space must leave the alias run unknown")
    evaluations.append(failed_probe)

    opted = evaluate_profile(
        _synthetic_profile("ns2", alloc_status="ok", largest=5 << 30, free=512 << 20),
        requirements=req,
    )
    opted_status = dict(_statuses(opted))
    if opted_status["opt_in_allocation_api"] != "satisfied":
        raise ValueError("opt-in ok is satisfied only for that API")
    if opted_status["image_pool_memalign"] != "not_tested":
        raise ValueError("opt-in ok must not satisfy memalign")
    if opted_status["guest_svc_map_physical_memory"] != "not_tested":
        raise ValueError("opt-in ok must not satisfy guest mapping")
    if opted_status["alias_region_contiguous_run"] != "unknown":
        raise ValueError("a large whole-space span does not satisfy the alias run")
    if opted_status["stack_region_image_window"] != "not_tested":
        raise ValueError("a large whole-space span does not satisfy the stack window")
    if opted["overall_compatibility"] != "not_claimed":
        raise ValueError("passing checks must stay not_claimed")
    opt_detail = next(row["detail"] for row in opted["prerequisites"] if row["id"] == "opt_in_allocation_api")
    if "aligned_alloc" not in opt_detail or "mmap" not in opt_detail:
        raise ValueError("opt-in detail must name aligned_alloc or mmap")
    if "svcMapPhysicalMemory" in opt_detail or "memalign" in opt_detail:
        raise ValueError("opt-in detail must not claim memalign or svcMapPhysicalMemory")
    evaluations.append(opted)

    real = evaluate_profile(_synthetic_profile("ns2", real=True), requirements=req)
    host = evaluate_profile(_synthetic_profile("ns2", real=False), requirements=req)
    if _statuses(real) != _statuses(host):
        raise ValueError("is_real_hardware must not change prerequisite statuses")
    return evaluations


def main() -> int:
    self_check()
    print("Chromium-NX requirement profile OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
