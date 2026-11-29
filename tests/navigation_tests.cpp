#include "test_runner.hpp"
#include "ui/app_state.hpp"

namespace {

using kaibench::ui::AppState;
using kaibench::ui::FocusZone;
namespace NavButton = kaibench::ui::NavButton;
using kaibench::ui::OverviewFocusItem;
using kaibench::ui::PageId;
using kaibench::ui::TouchInput;
using kaibench::ui::footer_hints;
using kaibench::ui::kSidebarItemCount;
using kaibench::ui::page_label;
using kaibench::ui::translate_left_stick;

KB_TEST(sidebar_order_and_initial_focus_match_spec) {
    KB_EXPECT_EQ(kSidebarItemCount, 9U);
    KB_EXPECT_EQ(std::string(page_label(PageId::Overview)), "Overview");
    KB_EXPECT_EQ(std::string(page_label(PageId::Cpu)), "CPU");
    KB_EXPECT_EQ(std::string(page_label(PageId::Gpu)), "GPU");
    KB_EXPECT_EQ(std::string(page_label(PageId::Memory)), "Memory");
    KB_EXPECT_EQ(std::string(page_label(PageId::Storage)), "Storage");
    KB_EXPECT_EQ(std::string(page_label(PageId::StressTest)), "Stress Test");
    KB_EXPECT_EQ(std::string(page_label(PageId::History)), "History");
    KB_EXPECT_EQ(std::string(page_label(PageId::SystemInfo)), "System Info");
    KB_EXPECT_EQ(std::string(page_label(PageId::HostProfile)), "Host Profile");

    AppState state;
    KB_EXPECT_EQ(state.active_page, PageId::Overview);
    KB_EXPECT_EQ(state.focus_zone, FocusZone::Content);
    KB_EXPECT_EQ(state.overview_focus, OverviewFocusItem::BenchmarkCta);
    KB_EXPECT_EQ(state.focused_nav_index, 0U);
    KB_EXPECT_FALSE(state.should_exit);
}

KB_TEST(active_tab_and_sidebar_focus_stay_distinct_until_a_pressed) {
    AppState state;

    // Move focus from Overview CTA to Sidebar
    state.apply_buttons(NavButton::Left);
    KB_EXPECT_EQ(state.focus_zone, FocusZone::Sidebar);
    KB_EXPECT_EQ(state.focused_nav_index, 0U);
    KB_EXPECT_EQ(state.active_page, PageId::Overview);

    // Move focus down to System Info (index 7) without changing active_page
    for (int i = 0; i < 7; ++i) {
        state.apply_buttons(NavButton::Down);
    }
    KB_EXPECT_EQ(state.focused_nav_index, 7U);
    KB_EXPECT_EQ(state.active_page, PageId::Overview);
    const auto hints = footer_hints(state);
    KB_EXPECT_TRUE(!hints.empty() && hints.front().key == kaibench::ui::HintKey::A &&
                   hints.front().label == "Open");

    // Press A to activate System Info
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.active_page, PageId::SystemInfo);
    KB_EXPECT_EQ(state.focused_nav_index, 7U);

    // Right moves focus into Content; B returns to Sidebar; second B returns to Overview
    state.apply_buttons(NavButton::Right);
    KB_EXPECT_EQ(state.focus_zone, FocusZone::Content);
    state.apply_buttons(NavButton::B);
    KB_EXPECT_EQ(state.focus_zone, FocusZone::Sidebar);
    KB_EXPECT_EQ(state.active_page, PageId::SystemInfo);

    state.apply_buttons(NavButton::B);
    KB_EXPECT_EQ(state.active_page, PageId::Overview);
    KB_EXPECT_EQ(state.focused_nav_index, 0U);
}

KB_TEST(host_profile_scan_starts_immediately_and_map_test_confirms) {
    AppState state;
    state.apply_buttons(NavButton::Left);
    for (int i = 0; i < 8; ++i) {
        state.apply_buttons(NavButton::Down);
    }
    KB_EXPECT_EQ(state.focused_nav_index, 8U);
    KB_EXPECT_EQ(state.active_page, PageId::Overview);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.active_page, PageId::HostProfile);
    state.apply_buttons(NavButton::Right);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.pending_run_suite, "host_profile");
    KB_EXPECT_TRUE(state.pending_run_request.has_value());
    KB_EXPECT_FALSE(state.benchmark_confirmation.has_value());
    KB_EXPECT_FALSE(state.pending_host_allocation.has_value());

    state.pending_run_request.reset();
    state.apply_buttons(NavButton::Right);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_TRUE(state.benchmark_confirmation.has_value());
    KB_EXPECT_TRUE(state.benchmark_confirmation->host_allocation.has_value());
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
    state.apply_buttons(NavButton::X);
    state.apply_buttons(NavButton::Y);
    state.apply_touch({true, 220, kaibench::ui::kHostAllocationOptionsY + 5});
    state.apply_touch({false});
    state.apply_touch({true, 450, kaibench::ui::kHostAllocationOptionsY + 5});
    state.apply_touch({false});
    state.apply_buttons(NavButton::Right);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_TRUE(state.pending_host_allocation.has_value());
    KB_EXPECT_EQ(state.pending_host_allocation->ceiling_bytes, 512ULL * 1024ULL * 1024ULL);
    KB_EXPECT_EQ(state.pending_host_allocation->alignment_bytes, 4096ULL);
    KB_EXPECT_EQ(state.pending_run_suite, "host_profile");
}

KB_TEST(overview_cta_and_plus_exit_behave_honestly) {
    AppState state;
    KB_EXPECT_TRUE(state.cta_notice.empty());

    // The warning opens before any run is queued.
    state.apply_buttons(NavButton::A);
    KB_EXPECT_FALSE(state.cta_notice.empty());
    KB_EXPECT_TRUE(state.benchmark_confirmation.has_value());
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
    KB_EXPECT_FALSE(state.should_exit);
    state.apply_buttons(NavButton::B);

    // Up moves focus to Launch Context strip; A jumps to System Info
    state.apply_buttons(NavButton::Up);
    KB_EXPECT_EQ(state.overview_focus, OverviewFocusItem::ContextStrip);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.active_page, PageId::SystemInfo);

    // Plus exits cleanly from idle
    state.apply_buttons(NavButton::Plus);
    KB_EXPECT_TRUE(state.should_exit);
}

KB_TEST(touch_navigation_activates_tabs_and_cta_without_double_trigger) {
    AppState state;

    // Tap System Info row in sidebar: x=60, y = 60 + 7*28 + 10 = 266
    state.apply_touch(TouchInput{true, 60, 266});
    KB_EXPECT_EQ(state.active_page, PageId::SystemInfo);
    KB_EXPECT_EQ(state.focused_nav_index, 7U);

    // Holding touch inside Overview row while moving shouldn't re-trigger until released
    state.apply_touch(TouchInput{true, 60, 70});
    KB_EXPECT_EQ(state.active_page, PageId::SystemInfo);

    // Release and tap Overview row (y = 70)
    state.apply_touch(TouchInput{false, 0, 0});
    state.apply_touch(TouchInput{true, 60, 70});
    KB_EXPECT_EQ(state.active_page, PageId::Overview);
    KB_EXPECT_EQ(state.focused_nav_index, 0U);

    // Release and tap the performance benchmark CTA.
    state.apply_touch(TouchInput{false, 0, 0});
    state.apply_touch(TouchInput{true, 300, 260});
    KB_EXPECT_EQ(state.focus_zone, FocusZone::Content);
    KB_EXPECT_EQ(state.overview_focus, OverviewFocusItem::BenchmarkCta);
    KB_EXPECT_FALSE(state.cta_notice.empty());
    KB_EXPECT_TRUE(state.benchmark_confirmation.has_value());
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
}

KB_TEST(left_stick_deadzone_maps_cleanly_to_directions) {
    KB_EXPECT_EQ(translate_left_stick(0, 0), 0U);
    KB_EXPECT_EQ(translate_left_stick(10000, -10000), 0U);
    KB_EXPECT_EQ(translate_left_stick(-25000, 0), NavButton::Left);
    KB_EXPECT_EQ(translate_left_stick(25000, 0), NavButton::Right);
    KB_EXPECT_EQ(translate_left_stick(0, 25000), NavButton::Up);
    KB_EXPECT_EQ(translate_left_stick(0, -25000), NavButton::Down);
}

KB_TEST(performance_benchmark_requires_explicit_confirmation_before_any_run_request) {
    AppState state;
    state.apply_buttons(NavButton::A);
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
    state.apply_buttons(NavButton::Right);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.pending_run_request, kaibench::bench::RunProfile::Standard);
    KB_EXPECT_EQ(state.pending_run_suite, "full");
}

KB_TEST(black_screen_warning_defaults_to_cancel_and_blocks_underlying_navigation) {
    AppState state;
    state.apply_buttons(NavButton::A);
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
    state.apply_touch(TouchInput{true, 60, 266});
    KB_EXPECT_EQ(state.active_page, PageId::Overview);
    state.apply_buttons(NavButton::Plus | NavButton::X);
    KB_EXPECT_FALSE(state.should_exit);
    KB_EXPECT_EQ(state.overview_profile, kaibench::bench::RunProfile::Standard);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
    state.apply_buttons(NavButton::A);
    state.apply_buttons(NavButton::Right);
    state.apply_buttons(NavButton::B | NavButton::A);
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
}

KB_TEST(black_screen_warning_requires_a_fresh_touch_to_start) {
    AppState state;
    state.apply_touch(TouchInput{true, 300, 260});
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
    state.apply_touch(TouchInput{true, 450, 280});
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
    state.apply_touch(TouchInput{false, 0, 0});
    state.apply_touch(TouchInput{true, 450, 280});
    KB_EXPECT_EQ(state.pending_run_request, kaibench::bench::RunProfile::Standard);
    KB_EXPECT_EQ(state.pending_run_suite, "full");
}

KB_TEST(confirmation_preserves_quick_profile_and_each_run_warns_again) {
    AppState state;
    state.apply_buttons(NavButton::X);
    state.apply_buttons(NavButton::A);
    state.apply_buttons(NavButton::X);
    KB_EXPECT_EQ(state.benchmark_confirmation->profile, kaibench::bench::RunProfile::Quick);
    const auto hints = footer_hints(state);
    KB_EXPECT_EQ(hints.size(), 3U);
    state.apply_buttons(NavButton::Right);
    state.apply_buttons(NavButton::A);
    KB_EXPECT_EQ(state.pending_run_request, kaibench::bench::RunProfile::Quick);
    state.pending_run_request.reset();
    state.apply_buttons(NavButton::A);
    KB_EXPECT_TRUE(state.benchmark_confirmation.has_value());
    KB_EXPECT_FALSE(state.benchmark_confirmation->start_focused);
    state.apply_touch(TouchInput{true, 250, 280});
    KB_EXPECT_FALSE(state.benchmark_confirmation.has_value());
    KB_EXPECT_FALSE(state.pending_run_request.has_value());
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
