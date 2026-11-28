#include "ui/app_state.hpp"

#include <algorithm>
#include <array>

namespace kaibench::ui {

namespace {

constexpr std::array<const char*, kSidebarItemCount> kPageLabels = {
    "Overview",
    "CPU",
    "GPU",
    "Memory",
    "Storage",
    "Stress Test",
    "History",
    "System Info",
};

constexpr std::int32_t kStickDeadzone = 16384;
constexpr std::int32_t kSidebarX0 = 15;
constexpr std::int32_t kSidebarX1 = 144;
constexpr std::int32_t kSidebarY0 = 60;
constexpr std::int32_t kSidebarRowH = 27;
constexpr std::int32_t kSidebarRowStep = 28;

constexpr std::int32_t kContentX0 = 175;
constexpr std::int32_t kContentX1 = 618;
constexpr std::int32_t kContextStripY0 = 112;
constexpr std::int32_t kContextStripY1 = 146;
constexpr std::int32_t kCtaY0 = 246;
constexpr std::int32_t kCtaY1 = 285;

constexpr std::int32_t kCpuQuickX0 = 175;
constexpr std::int32_t kCpuQuickX1 = 391;
constexpr std::int32_t kCpuStandardX0 = 401;
constexpr std::int32_t kCpuStandardX1 = 618;
constexpr std::int32_t kCpuBtnY0 = 112;
constexpr std::int32_t kCpuBtnY1 = 146;

bool in_rect(std::int32_t x,
             std::int32_t y,
             std::int32_t x0,
             std::int32_t y0,
             std::int32_t x1,
             std::int32_t y1) noexcept {
    return x >= x0 && x <= x1 && y >= y0 && y <= y1;
}

void activate_page(AppState& state, PageId page) {
    state.active_page = page;
    state.focused_nav_index = static_cast<std::size_t>(page);
    state.content_scroll = 0U;
    state.cta_notice.clear();
}

void handle_suite_buttons(AppState& state,
                          SuiteFocusItem& focus_item,
                          const char* suite_id,
                          const char* suite_label,
                          std::uint32_t buttons_pressed) {
    if ((buttons_pressed & NavButton::B) != 0U) {
        state.focus_zone = FocusZone::Sidebar;
        state.focused_nav_index = static_cast<std::size_t>(state.active_page);
        return;
    }
    if ((buttons_pressed & NavButton::Left) != 0U) {
        if (focus_item == SuiteFocusItem::RunStandard) {
            focus_item = SuiteFocusItem::RunQuick;
        } else {
            state.focus_zone = FocusZone::Sidebar;
            state.focused_nav_index = static_cast<std::size_t>(state.active_page);
        }
        return;
    }
    if ((buttons_pressed & NavButton::Right) != 0U) {
        if (focus_item == SuiteFocusItem::RunQuick) {
            focus_item = SuiteFocusItem::RunStandard;
        }
        return;
    }
    if ((buttons_pressed & NavButton::Down) != 0U) {
        if (focus_item == SuiteFocusItem::RunQuick || focus_item == SuiteFocusItem::RunStandard) {
            if (state.max_content_scroll > 0U) {
                focus_item = SuiteFocusItem::ResultsList;
            }
        } else if (state.content_scroll < state.max_content_scroll) {
            ++state.content_scroll;
        }
        return;
    }
    if ((buttons_pressed & NavButton::Up) != 0U) {
        if (focus_item == SuiteFocusItem::ResultsList) {
            if (state.content_scroll > 0U) {
                --state.content_scroll;
            } else {
                focus_item = SuiteFocusItem::RunQuick;
            }
        }
        return;
    }
    if ((buttons_pressed & NavButton::A) != 0U) {
        if (focus_item == SuiteFocusItem::RunQuick) {
            state.pending_run_suite = suite_id;
            state.pending_run_request = bench::RunProfile::Quick;
            state.cta_notice = std::string("Starting ") + suite_label + " Quick benchmark...";
        } else if (focus_item == SuiteFocusItem::RunStandard) {
            state.pending_run_suite = suite_id;
            state.pending_run_request = bench::RunProfile::Standard;
            state.cta_notice = std::string("Starting ") + suite_label + " Standard benchmark...";
        }
    }
}

bool handle_suite_touch(AppState& state,
                        SuiteFocusItem& focus_item,
                        const char* suite_id,
                        const char* suite_label,
                        const TouchInput& touch) {
    if (in_rect(touch.x_logical, touch.y_logical, kCpuQuickX0, kCpuBtnY0, kCpuQuickX1, kCpuBtnY1)) {
        state.focus_zone = FocusZone::Content;
        focus_item = SuiteFocusItem::RunQuick;
        state.pending_run_suite = suite_id;
        state.pending_run_request = bench::RunProfile::Quick;
        state.cta_notice = std::string("Starting ") + suite_label + " Quick benchmark...";
        return true;
    }
    if (in_rect(touch.x_logical, touch.y_logical, kCpuStandardX0, kCpuBtnY0, kCpuStandardX1, kCpuBtnY1)) {
        state.focus_zone = FocusZone::Content;
        focus_item = SuiteFocusItem::RunStandard;
        state.pending_run_suite = suite_id;
        state.pending_run_request = bench::RunProfile::Standard;
        state.cta_notice = std::string("Starting ") + suite_label + " Standard benchmark...";
        return true;
    }
    return false;
}

}  // namespace

const char* page_label(PageId page) noexcept {
    const auto idx = static_cast<std::size_t>(page);
    if (idx >= kPageLabels.size()) {
        return "Overview";
    }
    return kPageLabels[idx];
}

std::uint32_t translate_left_stick(std::int32_t stick_x, std::int32_t stick_y) noexcept {
    std::uint32_t mask = 0U;
    if (stick_x <= -kStickDeadzone) {
        mask |= NavButton::Left;
    } else if (stick_x >= kStickDeadzone) {
        mask |= NavButton::Right;
    }
    if (stick_y >= kStickDeadzone) {
        mask |= NavButton::Up;
    } else if (stick_y <= -kStickDeadzone) {
        mask |= NavButton::Down;
    }
    return mask;
}

void AppState::apply_buttons(std::uint32_t buttons_pressed) {
    if (benchmark_running) {
        if ((buttons_pressed & NavButton::B) != 0U) {
            pending_cancel_request = true;
            cta_notice = "Cancelling benchmark...";
        }
        return;
    }

    if ((buttons_pressed & NavButton::Plus) != 0U) {
        should_exit = true;
        return;
    }

    if (focus_zone == FocusZone::Sidebar) {
        if ((buttons_pressed & NavButton::Up) != 0U && focused_nav_index > 0U) {
            --focused_nav_index;
        }
        if ((buttons_pressed & NavButton::Down) != 0U &&
            focused_nav_index + 1U < kSidebarItemCount) {
            ++focused_nav_index;
        }
        if ((buttons_pressed & NavButton::A) != 0U) {
            activate_page(*this, static_cast<PageId>(focused_nav_index));
        } else if ((buttons_pressed & NavButton::Right) != 0U) {
            focus_zone = FocusZone::Content;
        } else if ((buttons_pressed & NavButton::B) != 0U && active_page != PageId::Overview) {
            activate_page(*this, PageId::Overview);
        }
        return;
    }

    // FocusZone::Content
    if (active_page == PageId::Cpu) {
        handle_suite_buttons(*this, cpu_focus, "cpu", "CPU", buttons_pressed);
        return;
    }
    if (active_page == PageId::Gpu) {
        handle_suite_buttons(*this, gpu_focus, "gpu", "GPU", buttons_pressed);
        return;
    }
    if (active_page == PageId::Memory) {
        handle_suite_buttons(*this, memory_focus, "memory", "Memory", buttons_pressed);
        return;
    }

    if ((buttons_pressed & NavButton::Left) != 0U || (buttons_pressed & NavButton::B) != 0U) {
        focus_zone = FocusZone::Sidebar;
        focused_nav_index = static_cast<std::size_t>(active_page);
        return;
    }

    if (active_page == PageId::Overview) {
        if ((buttons_pressed & NavButton::Up) != 0U) {
            overview_focus = OverviewFocusItem::ContextStrip;
        }
        if ((buttons_pressed & NavButton::Down) != 0U) {
            overview_focus = OverviewFocusItem::BenchmarkCta;
        }
        if ((buttons_pressed & NavButton::A) != 0U) {
            if (overview_focus == OverviewFocusItem::ContextStrip) {
                activate_page(*this, PageId::SystemInfo);
            } else {
                pending_run_suite = "full";
                pending_run_request = bench::RunProfile::Standard;
                cta_notice = "Starting Standard CPU + Memory + GPU suites";
            }
        }
        return;
    }

    if (max_content_scroll > 0U) {
        if ((buttons_pressed & NavButton::Up) != 0U && content_scroll > 0U) {
            --content_scroll;
        }
        if ((buttons_pressed & NavButton::Down) != 0U && content_scroll < max_content_scroll) {
            ++content_scroll;
        }
    }
}

void AppState::apply_touch(const TouchInput& touch) {
    if (!touch.active) {
        prev_touch_active = false;
        return;
    }

    if (benchmark_running) {
        if (!prev_touch_active) {
            prev_touch_active = true;
            if (in_rect(touch.x_logical, touch.y_logical, kContentX0, kCtaY0, kContentX1, kCtaY1)) {
                pending_cancel_request = true;
                cta_notice = "Cancelling benchmark...";
            }
        }
        return;
    }

    if (prev_touch_active) {
        // Support vertical touch-drag scrolling on scrollable detail pages.
        if (max_content_scroll > 0U && touch.x_logical >= kContentX0) {
            const std::int32_t dy = touch.y_logical - touch_drag_last_y;
            if (dy <= -16 && content_scroll < max_content_scroll) {
                ++content_scroll;
                touch_drag_last_y = touch.y_logical;
            } else if (dy >= 16 && content_scroll > 0U) {
                --content_scroll;
                touch_drag_last_y = touch.y_logical;
            }
        }
        return;
    }

    prev_touch_active = true;
    touch_drag_last_y = touch.y_logical;

    if (touch.x_logical >= kSidebarX0 && touch.x_logical <= kSidebarX1) {
        for (std::size_t i = 0; i < kSidebarItemCount; ++i) {
            const std::int32_t y0 = kSidebarY0 + static_cast<std::int32_t>(i) * kSidebarRowStep;
            const std::int32_t y1 = y0 + kSidebarRowH;
            if (touch.y_logical >= y0 && touch.y_logical <= y1) {
                activate_page(*this, static_cast<PageId>(i));
                focus_zone = FocusZone::Sidebar;
                return;
            }
        }
    }

    if (active_page == PageId::Overview) {
        if (in_rect(touch.x_logical,
                    touch.y_logical,
                    kContentX0,
                    kContextStripY0,
                    kContentX1,
                    kContextStripY1)) {
            activate_page(*this, PageId::SystemInfo);
            focus_zone = FocusZone::Content;
            return;
        }
        if (in_rect(touch.x_logical,
                    touch.y_logical,
                    kContentX0,
                    kCtaY0,
                    kContentX1,
                    kCtaY1)) {
            focus_zone = FocusZone::Content;
            overview_focus = OverviewFocusItem::BenchmarkCta;
            pending_run_suite = "full";
            pending_run_request = bench::RunProfile::Standard;
            cta_notice = "Starting Standard CPU + Memory + GPU suites";
            return;
        }
    }

    if (active_page == PageId::Cpu) {
        if (handle_suite_touch(*this, cpu_focus, "cpu", "CPU", touch)) {
            return;
        }
    }
    if (active_page == PageId::Gpu) {
        if (handle_suite_touch(*this, gpu_focus, "gpu", "GPU", touch)) {
            return;
        }
    }
    if (active_page == PageId::Memory) {
        if (handle_suite_touch(*this, memory_focus, "memory", "Memory", touch)) {
            return;
        }
    }
}

std::string footer_hints(const AppState& state) {
    if (state.benchmark_running) {
        return "(B) Cancel Benchmark";
    }
    if (state.focus_zone == FocusZone::Sidebar) {
        if (state.focused_nav_index != static_cast<std::size_t>(state.active_page)) {
            return "(A) Open  (B) Back  (+) Exit";
        }
        if (state.active_page != PageId::Overview) {
            return "(Right) Content  (B) Overview  (+) Exit";
        }
        return "(A) Select  (Right) Benchmark  (+) Exit";
    }

    if (state.active_page == PageId::Overview) {
        if (state.overview_focus == OverviewFocusItem::ContextStrip) {
            return "(A) System Info  (B) Sidebar  (+) Exit";
        }
        return "(A) Run  (B) Sidebar  (+) Exit";
    }
    if (state.active_page == PageId::Cpu) {
        if (state.cpu_focus == CpuFocusItem::ResultsList) {
            return "(Up/Down) Scroll  (B) Sidebar  (+) Exit";
        }
        return "(A) Run CPU  (Left/Right) Profile  (B) Sidebar";
    }
    if (state.active_page == PageId::Gpu) {
        if (state.gpu_focus == GpuFocusItem::ResultsList) {
            return "(Up/Down) Scroll  (B) Sidebar  (+) Exit";
        }
        return "(A) Run GPU  (Left/Right) Profile  (B) Sidebar";
    }
    if (state.active_page == PageId::Memory) {
        if (state.memory_focus == MemoryFocusItem::ResultsList) {
            return "(Up/Down) Scroll  (B) Sidebar  (+) Exit";
        }
        return "(A) Run Memory  (Left/Right) Profile  (B) Sidebar";
    }
    if (state.max_content_scroll > 0U) {
        return "(Up/Down) Scroll  (B) Sidebar  (+) Exit";
    }
    return "(B) Sidebar  (+) Exit";
}

}  // namespace kaibench::ui
