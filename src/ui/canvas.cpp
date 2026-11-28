#include "ui/canvas.hpp"

#include <algorithm>

namespace kaibench::ui {

namespace {

std::int32_t scale_coord(std::int32_t logical, std::int32_t physical_extent, std::int32_t logical_extent) noexcept {
    return (logical * physical_extent) / logical_extent;
}

}  // namespace

Canvas::Canvas(std::uint32_t* pixels,
               std::int32_t width_px,
               std::int32_t height_px,
               std::int32_t stride_pixels) noexcept
    : pixels_(pixels),
      width_px_(width_px > 0 ? width_px : 0),
      height_px_(height_px > 0 ? height_px : 0),
      stride_pixels_(stride_pixels > 0 ? stride_pixels : 0) {}

void Canvas::clear(Color color) noexcept {
    fill_rect_px(0, 0, width_px_, height_px_, color);
}

void Canvas::fill_rect_px(std::int32_t x,
                          std::int32_t y,
                          std::int32_t w,
                          std::int32_t h,
                          Color color) noexcept {
    if (pixels_ == nullptr || width_px_ <= 0 || height_px_ <= 0 || stride_pixels_ < width_px_ ||
        w <= 0 || h <= 0) {
        return;
    }

    const std::int32_t x0 = std::max<std::int32_t>(0, x);
    const std::int32_t y0 = std::max<std::int32_t>(0, y);
    const std::int32_t x1 = std::min<std::int32_t>(width_px_, x + w);
    const std::int32_t y1 = std::min<std::int32_t>(height_px_, y + h);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }

    const std::uint32_t packed = color.to_abgr8888();
    for (std::int32_t py = y0; py < y1; ++py) {
        std::uint32_t* row = pixels_ + static_cast<std::size_t>(py) * static_cast<std::size_t>(stride_pixels_);
        std::fill(row + x0, row + x1, packed);
    }
}

void Canvas::fill_logical_rect(std::int32_t x,
                               std::int32_t y,
                               std::int32_t w,
                               std::int32_t h,
                               Color color) noexcept {
    if (width_px_ <= 0 || height_px_ <= 0 || w <= 0 || h <= 0) {
        return;
    }
    const std::int32_t px0 = scale_coord(x, width_px_, kLogicalWidth);
    const std::int32_t py0 = scale_coord(y, height_px_, kLogicalHeight);
    const std::int32_t px1 = scale_coord(x + w, width_px_, kLogicalWidth);
    const std::int32_t py1 = scale_coord(y + h, height_px_, kLogicalHeight);
    fill_rect_px(px0, py0, px1 - px0, py1 - py0, color);
}

void Canvas::draw_logical_border(std::int32_t x,
                                 std::int32_t y,
                                 std::int32_t w,
                                 std::int32_t h,
                                 Color color) noexcept {
    if (width_px_ <= 0 || height_px_ <= 0 || w <= 0 || h <= 0) {
        return;
    }
    const std::int32_t px0 = scale_coord(x, width_px_, kLogicalWidth);
    const std::int32_t py0 = scale_coord(y, height_px_, kLogicalHeight);
    const std::int32_t px1 = scale_coord(x + w, width_px_, kLogicalWidth);
    const std::int32_t py1 = scale_coord(y + h, height_px_, kLogicalHeight);
    const std::int32_t pw = px1 - px0;
    const std::int32_t ph = py1 - py0;
    const std::int32_t thickness = std::max<std::int32_t>(1, width_px_ / kLogicalWidth);
    fill_rect_px(px0, py0, pw, thickness, color);
    fill_rect_px(px0, py1 - thickness, pw, thickness, color);
    fill_rect_px(px0, py0, thickness, ph, color);
    fill_rect_px(px1 - thickness, py0, thickness, ph, color);
}

}  // namespace kaibench::ui
