#include "test_runner.hpp"
#include "ui/canvas.hpp"

#include <vector>

namespace {

using kaibench::ui::Canvas;
using kaibench::ui::Color;
using kaibench::ui::palette::kCanvasBg;
using kaibench::ui::palette::kContextDotGreen;
using kaibench::ui::palette::kHeaderBg;

KB_TEST(canvas_clears_and_draws_clamped_rectangles_in_rgba8888) {
    std::vector<std::uint32_t> pixels(1280U * 720U, 0U);
    Canvas canvas(pixels.data(), 1280, 720, 1280);

    canvas.clear(kCanvasBg);
    KB_EXPECT_EQ(pixels[0], kCanvasBg.to_abgr8888());
    KB_EXPECT_EQ(pixels[1280U * 720U - 1U], kCanvasBg.to_abgr8888());

    // Logical 640x360 header bar (48 units tall -> 96 physical pixels at 2x scale).
    canvas.fill_logical_rect(0, 0, 640, 48, kHeaderBg);
    KB_EXPECT_EQ(pixels[0], kHeaderBg.to_abgr8888());
    KB_EXPECT_EQ(pixels[95U * 1280U + 100U], kHeaderBg.to_abgr8888());
    KB_EXPECT_EQ(pixels[96U * 1280U + 100U], kCanvasBg.to_abgr8888());

    // Out-of-bounds negative/oversized rectangles clamp safely without UB.
    canvas.fill_logical_rect(-10, -10, 20, 20, kContextDotGreen);
    KB_EXPECT_EQ(pixels[0], kContextDotGreen.to_abgr8888());
    KB_EXPECT_EQ(pixels[19U * 1280U + 19U], kContextDotGreen.to_abgr8888());
    KB_EXPECT_EQ(pixels[20U * 1280U + 19U], kHeaderBg.to_abgr8888());
}

KB_TEST(canvas_handles_zero_dimensions_or_null_buffer_without_crashing) {
    Canvas empty(nullptr, 0, 0, 0);
    empty.clear(kCanvasBg);
    empty.fill_logical_rect(0, 0, 100, 100, kHeaderBg);
    KB_EXPECT_EQ(Color::from_rgb(0x10, 0x11, 0x14).to_abgr8888(), 0xFF141110U);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
