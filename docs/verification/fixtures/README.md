# Synthetic JSON Schema v1.0 Fixtures

> **Important:** Every file in this directory is a **synthetic host test fixture** (`run_id` prefixed with `fixture-`), **not** a measurement from real Nintendo Switch 2 hardware. Real console reports are pending hardware access (see [`../hardware-acceptance.md`](../hardware-acceptance.md)).

## Included Fixtures

- [`sample_ns2_native_standard.fixture.json`](sample_ns2_native_standard.fixture.json): Completed `standard` profile fixture in simulated `ns2_native` (`0x04...`) launch context with CPU, Memory (including `control_loop_ns` calibration and `inferences`), and offscreen Vulkan GPU (`vk_timestamp` + `graphics_meta`) results.
- [`sample_ns1_compat_partial.fixture.json`](sample_ns1_compat_partial.fixture.json): Partial `standard` profile fixture in simulated `ns1_compat` (`0x01...`) launch context showing `SKIPPED_INSUFFICIENT_MEMORY` without dataset downsizing, `UNSUPPORTED` Vulkan (`VK_ERROR_INITIALIZATION_FAILED` `-3`) with zero CPU fallback, and structured `errors` entries.

## Validation

These fixtures are validated by both `python3 scripts/verify-ci.py` and the C++ `json_v1_tests` CTest round-trip suite.
