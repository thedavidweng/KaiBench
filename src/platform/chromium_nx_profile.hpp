#pragma once

#include "platform/host_profile.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace kaibench::platform {

/// Pinned shodowlo/chromium-nx commit b76cc0ac638311e4b73c84c3e06bef0f3fac0eed.
/// These are upstream source requirements from gx/host_nx.c (and GX_PAGE from gx/gx.h).
/// They are not measured KaiBench hardware limits and not official Nintendo limits.
inline constexpr const char* kChromiumNxRepository = "https://github.com/shodowlo/chromium-nx";
inline constexpr const char* kChromiumNxPath = "gx/host_nx.c";
inline constexpr const char* kChromiumNxCommit = "b76cc0ac638311e4b73c84c3e06bef0f3fac0eed";
inline constexpr const char* kChromiumNxSourceSha256 =
    "4035244f704460ea02861ed8422d2e8fb5f04e3e01d715cc2ea3333eebcb84df";

inline constexpr std::uint64_t kChromiumNxHostHeapBytes = 3072ULL << 20;
inline constexpr std::uint64_t kChromiumNxPhysicalLowBytes = 768ULL << 20;
inline constexpr std::uint64_t kChromiumNxImagePoolBytes = 1024ULL << 20;
inline constexpr std::uint64_t kChromiumNxImagePoolFloorBytes = 256ULL << 20;
inline constexpr std::uint64_t kChromiumNxStacksLeftBytes = 640ULL << 20;
inline constexpr std::uint64_t kChromiumNxImageWindowBytes = 1280ULL << 20;
inline constexpr std::uint64_t kChromiumNxAliasRunMinimumBytes = 4ULL << 30;
inline constexpr std::uint64_t kChromiumNxSpanMarginBytes = 16ULL << 20;
inline constexpr std::uint64_t kChromiumNxGxPageBytes = 0x1000ULL;
inline constexpr std::uint64_t kChromiumNxMainStackBytes = 4ULL << 20;
inline constexpr std::uint64_t kChromiumNxThreadStackBytes = 2ULL << 20;
/// STACKS_LEFT + 256 MiB image floor. A whole-space span below this cannot hide a passing images_reserve.
inline constexpr std::uint64_t kChromiumNxStackImageNegativeBytes =
    kChromiumNxStacksLeftBytes + kChromiumNxImagePoolFloorBytes;
/// Recorded source constant. KaiBench has no kernel-block probe, so it is not a prerequisite status.
inline constexpr std::uint64_t kChromiumNxKernelBlocksMax = 8500ULL;
inline constexpr std::uint64_t kChromiumNxLogAttachMaxBytes = 8ULL * 1024ULL * 1024ULL;

inline constexpr std::size_t kChromiumNxPrerequisiteCount = 10;
inline constexpr std::array<const char*, kChromiumNxPrerequisiteCount> kChromiumNxPrerequisiteIds{{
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
}};

[[nodiscard]] const char* chromium_nx_status_id(ChromiumNxStatus status) noexcept;
[[nodiscard]] bool parse_chromium_nx_status(std::string_view text, ChromiumNxStatus& out) noexcept;
[[nodiscard]] const char* chromium_nx_capacity_id(ChromiumNxCapacity capacity) noexcept;
[[nodiscard]] bool parse_chromium_nx_capacity(std::string_view text, ChromiumNxCapacity& out) noexcept;
[[nodiscard]] ChromiumNxCapacity chromium_nx_capacity_at(std::size_t index) noexcept;

/// Evaluate post_init observations. Switch 2 constants apply only when console_generation is ns2.
/// Launch outcome and an attached log do not change prerequisite statuses.
/// overall_compatibility is always not_claimed.
[[nodiscard]] ChromiumNxEvaluation evaluate_chromium_nx_profile(
    const HostProfile& profile,
    const ChromiumNxManualRecord& manual = {});

/// Hash a diagnostic log. Stores the basename, byte size, and SHA-256. Does not parse the body.
/// An unreadable path returns false and does not invent a digest. Empty files are valid.
[[nodiscard]] bool read_chromium_nx_diagnostic_log(const std::string& path,
                                                   ChromiumNxDiagnosticLog& out,
                                                   std::string& error);

}  // namespace kaibench::platform
