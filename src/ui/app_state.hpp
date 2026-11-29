#pragma once

#include "bench/stress_workloads.hpp"
#include "bench/types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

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
    HostProfile = 8,
};

inline constexpr std::size_t kSidebarItemCount = 9U;

enum class FocusZone {
    Sidebar,
    Content,
};

enum class OverviewFocusItem {
    ContextStrip = 0,
    BenchmarkCta = 1,
    Compare = 2,
};

enum class SuiteFocusItem {
    RunQuick = 0,
    RunStandard = 1,
    ResultsList = 2,
};

using CpuFocusItem = SuiteFocusItem;
using GpuFocusItem = SuiteFocusItem;
using MemoryFocusItem = SuiteFocusItem;

enum class StorageFocusItem {
    RunQuick = 0,
    RunStandard = 1,
    RunSweep = 2,
    ResultsList = 3,
};

enum class StressFocusItem {
    Preset = 0,
    RunCpu = 1,
    RunGpu = 2,
    ResultsList = 3,
};

enum class HostProfileFocusItem {
    Scan = 0,
    AllocationTest = 1,
    ResultsList = 2,
};

enum class HistoryViewMode {
    List = 0,
    Compare = 1,
};

enum class HistoryFocusItem {
    CompareBtn = 0,
    ClearBtn = 1,
    RunsList = 2,
};

namespace NavButton {
inline constexpr std::uint32_t Up = 1U << 0U;
inline constexpr std::uint32_t Down = 1U << 1U;
inline constexpr std::uint32_t Left = 1U << 2U;
inline constexpr std::uint32_t Right = 1U << 3U;
inline constexpr std::uint32_t A = 1U << 4U;
inline constexpr std::uint32_t B = 1U << 5U;
inline constexpr std::uint32_t Plus = 1U << 6U;
inline constexpr std::uint32_t X = 1U << 7U;
inline constexpr std::uint32_t Y = 1U << 8U;
}  // namespace NavButton

struct TouchInput {
    bool active{false};
    std::int32_t x_logical{0};
    std::int32_t y_logical{0};
};

struct HostAllocationOptions {
    std::uint64_t ceiling_bytes{platform::kHostAllocationDefaultCapBytes};
    std::uint64_t alignment_bytes{platform::kHostAllocationDefaultAlignment};
};

inline constexpr std::int32_t kHostAllocationOptionsY = 176;

struct BenchmarkConfirmation {
    std::string suite;
    bench::RunProfile profile;
    bool start_focused{false};
    std::optional<HostAllocationOptions> host_allocation{};
};

struct GpuHandoffNotice {
    double remaining_seconds{1.5};
};

struct AppState {
    PageId active_page{PageId::Overview};
    FocusZone focus_zone{FocusZone::Content};
    std::size_t focused_nav_index{0U};
    OverviewFocusItem overview_focus{OverviewFocusItem::BenchmarkCta};
    bench::RunProfile overview_profile{bench::RunProfile::Standard};
    CpuFocusItem cpu_focus{CpuFocusItem::RunQuick};
    GpuFocusItem gpu_focus{GpuFocusItem::RunQuick};
    MemoryFocusItem memory_focus{MemoryFocusItem::RunQuick};
    StorageFocusItem storage_focus{StorageFocusItem::RunQuick};
    StressFocusItem stress_focus{StressFocusItem::RunCpu};
    HostProfileFocusItem host_profile_focus{HostProfileFocusItem::Scan};
    bench::StressPreset stress_preset{bench::StressPreset::Min5};
    bool thermal_sensor_available{false};
    std::size_t content_scroll{0U};
    std::size_t max_content_scroll{0U};
    std::string cta_notice{};
    bool should_exit{false};

    // Benchmark runner UI bridge
    bool benchmark_running{false};
    std::optional<BenchmarkConfirmation> benchmark_confirmation{};
    std::optional<GpuHandoffNotice> gpu_handoff_notice{};
    bool pending_gpu_handoff_start_now{false};
    std::optional<bench::RunProfile> pending_run_request{};
    std::string pending_run_suite{"cpu"};
    std::string active_run_suite{"cpu"};
    std::optional<HostAllocationOptions> pending_host_allocation{};
    bool pending_cancel_request{false};

    // History & Comparison UI state
    HistoryViewMode history_view_mode{HistoryViewMode::List};
    HistoryFocusItem history_focus{HistoryFocusItem::RunsList};
    std::size_t history_cursor{0U};
    std::vector<std::string> history_run_ids{};
    std::string selected_run_a_id{};
    std::string selected_run_b_id{};
    bool confirm_clear_history{false};
    bool pending_clear_history{false};

    // Touch gesture tracking
    bool prev_touch_active{false};
    std::int32_t touch_drag_last_y{0};

    void set_history_run_ids(std::vector<std::string> ids);
    void apply_buttons(std::uint32_t buttons_pressed);
    void apply_touch(const TouchInput& touch);
};

[[nodiscard]] const char* page_label(PageId page) noexcept;
[[nodiscard]] std::uint32_t translate_left_stick(std::int32_t stick_x,
                                                 std::int32_t stick_y) noexcept;
enum class HintKey { A, B, X, Y, Plus, Dpad };

struct FooterHint {
    HintKey key;
    std::string label;
};

/// Controller hints for the footer, ordered left to right.
[[nodiscard]] std::vector<FooterHint> footer_hints(const AppState& state);

}  // namespace kaibench::ui
