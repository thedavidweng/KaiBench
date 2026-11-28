#pragma once

#include "bench/types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace kaibench::ui {

enum class PageId : std::size_t {
    Overview = 0,
    Cpu = 1,
    Gpu = 2,
    Memory = 3,
    Storage = 4,
    StressTest = 5,
    History = 6,
    SystemInfo = 7,
};

inline constexpr std::size_t kSidebarItemCount = 8U;

enum class FocusZone {
    Sidebar,
    Content,
};

enum class OverviewFocusItem {
    ContextStrip = 0,
    BenchmarkCta = 1,
};

enum class SuiteFocusItem {
    RunQuick = 0,
    RunStandard = 1,
    ResultsList = 2,
};

using CpuFocusItem = SuiteFocusItem;
using GpuFocusItem = SuiteFocusItem;
using MemoryFocusItem = SuiteFocusItem;

namespace NavButton {
inline constexpr std::uint32_t Up = 1U << 0U;
inline constexpr std::uint32_t Down = 1U << 1U;
inline constexpr std::uint32_t Left = 1U << 2U;
inline constexpr std::uint32_t Right = 1U << 3U;
inline constexpr std::uint32_t A = 1U << 4U;
inline constexpr std::uint32_t B = 1U << 5U;
inline constexpr std::uint32_t Plus = 1U << 6U;
}  // namespace NavButton

struct TouchInput {
    bool active{false};
    std::int32_t x_logical{0};
    std::int32_t y_logical{0};
};

struct AppState {
    PageId active_page{PageId::Overview};
    FocusZone focus_zone{FocusZone::Content};
    std::size_t focused_nav_index{0U};
    OverviewFocusItem overview_focus{OverviewFocusItem::BenchmarkCta};
    CpuFocusItem cpu_focus{CpuFocusItem::RunQuick};
    GpuFocusItem gpu_focus{GpuFocusItem::RunQuick};
    MemoryFocusItem memory_focus{MemoryFocusItem::RunQuick};
    std::size_t content_scroll{0U};
    std::size_t max_content_scroll{0U};
    std::string cta_notice{};
    bool should_exit{false};

    // Benchmark runner UI bridge
    bool benchmark_running{false};
    std::optional<bench::RunProfile> pending_run_request{};
    std::string pending_run_suite{"cpu"};
    std::string active_run_suite{"cpu"};
    bool pending_cancel_request{false};

    // Touch gesture tracking
    bool prev_touch_active{false};
    std::int32_t touch_drag_last_y{0};

    void apply_buttons(std::uint32_t buttons_pressed);
    void apply_touch(const TouchInput& touch);
};

[[nodiscard]] const char* page_label(PageId page) noexcept;
[[nodiscard]] std::uint32_t translate_left_stick(std::int32_t stick_x,
                                                 std::int32_t stick_y) noexcept;
[[nodiscard]] std::string footer_hints(const AppState& state);

}  // namespace kaibench::ui
