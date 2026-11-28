#include "ui/canvas.hpp"

#include <algorithm>

namespace kaibench::ui {

namespace {

std::int32_t scale_coord(std::int32_t logical,
                         std::int32_t physical_extent,
                         std::int32_t logical_extent) noexcept {
    return (logical * physical_extent) / logical_extent;
}

bool inside_rounded_rect_px(std::int32_t px,
                            std::int32_t py,
                            std::int32_t x0,
                            std::int32_t y0,
                            std::int32_t x1,
                            std::int32_t y1,
                            std::int32_t r) noexcept {
    if (px < x0 || px >= x1 || py < y0 || py >= y1) {
        return false;
    }
    if (r <= 0) {
        return true;
    }
    const std::int32_t r2 = r * r;
    if (px < x0 + r && py < y0 + r) {
        const std::int32_t dx = (x0 + r - 1) - px;
        const std::int32_t dy = (y0 + r - 1) - py;
        return dx * dx + dy * dy <= r2;
    }
    if (px >= x1 - r && py < y0 + r) {
        const std::int32_t dx = px - (x1 - r);
        const std::int32_t dy = (y0 + r - 1) - py;
        return dx * dx + dy * dy <= r2;
    }
    if (px < x0 + r && py >= y1 - r) {
        const std::int32_t dx = (x0 + r - 1) - px;
        const std::int32_t dy = py - (y1 - r);
        return dx * dx + dy * dy <= r2;
    }
    if (px >= x1 - r && py >= y1 - r) {
        const std::int32_t dx = px - (x1 - r);
        const std::int32_t dy = py - (y1 - r);
        return dx * dx + dy * dy <= r2;
    }
    return true;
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

std::int32_t Canvas::scale_x(std::int32_t logical_x) const noexcept {
    return scale_coord(logical_x, width_px_, kLogicalWidth);
}

std::int32_t Canvas::scale_y(std::int32_t logical_y) const noexcept {
    return scale_coord(logical_y, height_px_, kLogicalHeight);
}

void Canvas::clear(Color color) noexcept {
    fill_rect_px(0, 0, width_px_, height_px_, color);
}

void Canvas::put_pixel_px(std::int32_t x, std::int32_t y, Color color) noexcept {
    if (pixels_ == nullptr || x < 0 || y < 0 || x >= width_px_ || y >= height_px_ ||
        stride_pixels_ < width_px_) {
        return;
    }
    pixels_[static_cast<std::size_t>(y) * static_cast<std::size_t>(stride_pixels_) +
            static_cast<std::size_t>(x)] = color.to_abgr8888();
}

void Canvas::blend_pixel_px(std::int32_t x,
                            std::int32_t y,
                            Color color,
                            std::uint8_t coverage) noexcept {
    if (pixels_ == nullptr || x < 0 || y < 0 || x >= width_px_ || y >= height_px_ ||
        stride_pixels_ < width_px_ || coverage == 0U) {
        return;
    }
    std::uint32_t& dst = pixels_[static_cast<std::size_t>(y) * static_cast<std::size_t>(stride_pixels_) +
                                 static_cast<std::size_t>(x)];
    if (coverage == 255U) {
        dst = color.to_abgr8888();
        return;
    }
    const auto mix = [coverage](std::uint32_t back, std::uint32_t front) {
        return (front * coverage + back * (255U - coverage) + 127U) / 255U;
    };
    const std::uint32_t r = mix(dst & 0xFFU, color.r);
    const std::uint32_t g = mix((dst >> 8U) & 0xFFU, color.g);
    const std::uint32_t b = mix((dst >> 16U) & 0xFFU, color.b);
    dst = 0xFF000000U | (b << 16U) | (g << 8U) | r;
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
        std::uint32_t* row =
            pixels_ + static_cast<std::size_t>(py) * static_cast<std::size_t>(stride_pixels_);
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
    const std::int32_t px0 = scale_x(x);
    const std::int32_t py0 = scale_y(y);
    const std::int32_t px1 = scale_x(x + w);
    const std::int32_t py1 = scale_y(y + h);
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
    const std::int32_t px0 = scale_x(x);
    const std::int32_t py0 = scale_y(y);
    const std::int32_t px1 = scale_x(x + w);
    const std::int32_t py1 = scale_y(y + h);
    const std::int32_t pw = px1 - px0;
    const std::int32_t ph = py1 - py0;
    const std::int32_t thickness = std::max<std::int32_t>(1, width_px_ / kLogicalWidth);
    fill_rect_px(px0, py0, pw, thickness, color);
    fill_rect_px(px0, py1 - thickness, pw, thickness, color);
    fill_rect_px(px0, py0, thickness, ph, color);
    fill_rect_px(px1 - thickness, py0, thickness, ph, color);
}

void Canvas::fill_logical_rounded_rect(std::int32_t x,
                                       std::int32_t y,
                                       std::int32_t w,
                                       std::int32_t h,
                                       std::int32_t radius,
                                       Color color) noexcept {
    if (pixels_ == nullptr || width_px_ <= 0 || height_px_ <= 0 || stride_pixels_ < width_px_ ||
        w <= 0 || h <= 0) {
        return;
    }
    const std::int32_t x0 = scale_x(x);
    const std::int32_t y0 = scale_y(y);
    const std::int32_t x1 = scale_x(x + w);
    const std::int32_t y1 = scale_y(y + h);
    const std::int32_t r = std::min({scale_x(radius), (x1 - x0) / 2, (y1 - y0) / 2});

    const std::int32_t cx0 = std::max<std::int32_t>(0, x0);
    const std::int32_t cy0 = std::max<std::int32_t>(0, y0);
    const std::int32_t cx1 = std::min<std::int32_t>(width_px_, x1);
    const std::int32_t cy1 = std::min<std::int32_t>(height_px_, y1);
    const std::uint32_t packed = color.to_abgr8888();

    for (std::int32_t py = cy0; py < cy1; ++py) {
        std::uint32_t* row =
            pixels_ + static_cast<std::size_t>(py) * static_cast<std::size_t>(stride_pixels_);
        for (std::int32_t px = cx0; px < cx1; ++px) {
            if (inside_rounded_rect_px(px, py, x0, y0, x1, y1, r)) {
                row[px] = packed;
            }
        }
    }
}

void Canvas::draw_logical_rounded_border(std::int32_t x,
                                         std::int32_t y,
                                         std::int32_t w,
                                         std::int32_t h,
                                         std::int32_t radius,
                                         Color color) noexcept {
    if (pixels_ == nullptr || width_px_ <= 0 || height_px_ <= 0 || stride_pixels_ < width_px_ ||
        w <= 0 || h <= 0) {
        return;
    }
    const std::int32_t x0 = scale_x(x);
    const std::int32_t y0 = scale_y(y);
    const std::int32_t x1 = scale_x(x + w);
    const std::int32_t y1 = scale_y(y + h);
    const std::int32_t r = std::min({scale_x(radius), (x1 - x0) / 2, (y1 - y0) / 2});
    const std::int32_t t = std::max<std::int32_t>(1, width_px_ / kLogicalWidth);
    const std::int32_t r_inner = std::max<std::int32_t>(0, r - t);

    const std::int32_t cx0 = std::max<std::int32_t>(0, x0);
    const std::int32_t cy0 = std::max<std::int32_t>(0, y0);
    const std::int32_t cx1 = std::min<std::int32_t>(width_px_, x1);
    const std::int32_t cy1 = std::min<std::int32_t>(height_px_, y1);
    const std::uint32_t packed = color.to_abgr8888();

    for (std::int32_t py = cy0; py < cy1; ++py) {
        std::uint32_t* row =
            pixels_ + static_cast<std::size_t>(py) * static_cast<std::size_t>(stride_pixels_);
        for (std::int32_t px = cx0; px < cx1; ++px) {
            if (inside_rounded_rect_px(px, py, x0, y0, x1, y1, r) &&
                !inside_rounded_rect_px(px, py, x0 + t, y0 + t, x1 - t, y1 - t, r_inner)) {
                row[px] = packed;
            }
        }
    }
}

void Canvas::fill_logical_circle(std::int32_t cx,
                                 std::int32_t cy,
                                 std::int32_t radius,
                                 Color color) noexcept {
    if (pixels_ == nullptr || width_px_ <= 0 || height_px_ <= 0 || radius <= 0) {
        return;
    }
    const std::int32_t pcx = scale_x(cx);
    const std::int32_t pcy = scale_y(cy);
    const std::int32_t pr = std::max<std::int32_t>(1, scale_x(radius));
    const std::int32_t r2 = pr * pr;

    for (std::int32_t dy = -pr; dy <= pr; ++dy) {
        for (std::int32_t dx = -pr; dx <= pr; ++dx) {
            if (dx * dx + dy * dy <= r2) {
                put_pixel_px(pcx + dx, pcy + dy, color);
            }
        }
    }
}

void Canvas::draw_logical_circle(std::int32_t cx,
                                 std::int32_t cy,
                                 std::int32_t radius,
                                 Color color) noexcept {
    if (pixels_ == nullptr || width_px_ <= 0 || height_px_ <= 0 || radius <= 0) {
        return;
    }
    const std::int32_t pcx = scale_x(cx);
    const std::int32_t pcy = scale_y(cy);
    const std::int32_t pr = std::max<std::int32_t>(2, scale_x(radius));
    const std::int32_t t = std::max<std::int32_t>(1, width_px_ / kLogicalWidth);
    const std::int32_t r_outer2 = pr * pr;
    const std::int32_t r_inner = std::max<std::int32_t>(0, pr - t);
    const std::int32_t r_inner2 = r_inner * r_inner;

    for (std::int32_t dy = -pr; dy <= pr; ++dy) {
        for (std::int32_t dx = -pr; dx <= pr; ++dx) {
            const std::int32_t d2 = dx * dx + dy * dy;
            if (d2 <= r_outer2 && d2 >= r_inner2) {
                put_pixel_px(pcx + dx, pcy + dy, color);
            }
        }
    }
}

}  // namespace kaibench::ui
