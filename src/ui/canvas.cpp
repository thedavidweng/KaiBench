#include "ui/canvas.hpp"

#include <algorithm>
#include <cstdio>

namespace kaibench::ui {

namespace {

std::int32_t scale_coord(std::int32_t logical,
                         std::int32_t physical_extent,
                         std::int32_t logical_extent) noexcept {
    return (logical * physical_extent) / logical_extent;
}

// 4x4 subpixel coverage in 1/8th-pixel units (subpixel centers at px*8 + {1,3,5,7}).
bool inside_rounded_rect_sub8(std::int64_t sx8,
                                std::int64_t sy8,
                                std::int64_t x0_8,
                                std::int64_t y0_8,
                                std::int64_t x1_8,
                                std::int64_t y1_8,
                                std::int64_t r8) noexcept {
    if (sx8 < x0_8 || sx8 >= x1_8 || sy8 < y0_8 || sy8 >= y1_8) {
        return false;
    }
    if (r8 <= 0) {
        return true;
    }
    const std::int64_t r2 = r8 * r8;
    if (sx8 < x0_8 + r8 && sy8 < y0_8 + r8) {
        const std::int64_t dx = (x0_8 + r8) - sx8;
        const std::int64_t dy = (y0_8 + r8) - sy8;
        return dx * dx + dy * dy <= r2;
    }
    if (sx8 >= x1_8 - r8 && sy8 < y0_8 + r8) {
        const std::int64_t dx = sx8 - (x1_8 - r8);
        const std::int64_t dy = (y0_8 + r8) - sy8;
        return dx * dx + dy * dy <= r2;
    }
    if (sx8 < x0_8 + r8 && sy8 >= y1_8 - r8) {
        const std::int64_t dx = (x0_8 + r8) - sx8;
        const std::int64_t dy = sy8 - (y1_8 - r8);
        return dx * dx + dy * dy <= r2;
    }
    if (sx8 >= x1_8 - r8 && sy8 >= y1_8 - r8) {
        const std::int64_t dx = sx8 - (x1_8 - r8);
        const std::int64_t dy = sy8 - (y1_8 - r8);
        return dx * dx + dy * dy <= r2;
    }
    return true;
}

std::uint8_t coverage_from_hits_16(int hits) noexcept {
    if (hits <= 0) return 0U;
    if (hits >= 16) return 255U;
    return static_cast<std::uint8_t>((hits * 255 + 8) / 16);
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

void Canvas::set_display_dimensions_px(std::int32_t disp_width_px,
                                       std::int32_t disp_height_px) noexcept {
    display_width_px_ = disp_width_px > 0 ? disp_width_px : 0;
    display_height_px_ = disp_height_px > 0 ? disp_height_px : 0;
}

std::int32_t Canvas::scale_x(std::int32_t logical_x) const noexcept {
    return scale_coord(logical_x, width_px_, kLogicalWidth);
}

std::int32_t Canvas::scale_y(std::int32_t logical_y) const noexcept {
    return scale_coord(logical_y, height_px_, kLogicalHeight);
}

bool Canvas::is_integer_scale() const noexcept {
    if (width_px_ <= 0 || height_px_ <= 0) {
        return false;
    }
    return (width_px_ % kLogicalWidth) == 0 && (height_px_ % kLogicalHeight) == 0 &&
           (width_px_ / kLogicalWidth) == (height_px_ / kLogicalHeight);
}

std::int32_t Canvas::integer_scale_factor() const noexcept {
    return is_integer_scale() ? (width_px_ / kLogicalWidth) : 0;
}

FramebufferScalingKind Canvas::scaling_kind() const noexcept {
    if (width_px_ <= 0 || height_px_ <= 0) {
        return FramebufferScalingKind::Unknown;
    }
    if (display_width_px_ > 0 && display_height_px_ > 0) {
        if (width_px_ == 1280 && height_px_ == 720 &&
            display_width_px_ == 1920 && display_height_px_ == 1080) {
            return FramebufferScalingKind::Upscaled720pTo1080p;
        }
        if (width_px_ == 1920 && height_px_ == 1080 &&
            display_width_px_ == 1920 && display_height_px_ == 1080) {
            return FramebufferScalingKind::Native1080p;
        }
        if (width_px_ == 1280 && height_px_ == 720 &&
            display_width_px_ == 1280 && display_height_px_ == 720) {
            return FramebufferScalingKind::Native720p;
        }
        return FramebufferScalingKind::Custom;
    }
    if (width_px_ == 1920 && height_px_ == 1080) {
        return FramebufferScalingKind::Native1080p;
    }
    if (width_px_ == 1280 && height_px_ == 720) {
        return FramebufferScalingKind::Native720p;
    }
    return FramebufferScalingKind::Custom;
}

std::string Canvas::scaling_label() const {
    char buf[128];
    const auto kind = scaling_kind();
    const bool has_disp = (display_width_px_ > 0 && display_height_px_ > 0);
    switch (kind) {
        case FramebufferScalingKind::Native1080p:
            if (has_disp) {
                return "Native 1080p (3x) \xC2\xB7 1920x1080 FB / 1920x1080 Disp";
            }
            return "1080p FB (3x logical, display probe N/A)";
        case FramebufferScalingKind::Native720p:
            if (has_disp) {
                return "Native 720p (2x) \xC2\xB7 1280x720 FB / 1280x720 Disp";
            }
            return "720p FB (2x logical, display probe N/A)";
        case FramebufferScalingKind::Upscaled720pTo1080p:
            return "720p upscaled (1280x720 FB -> 1920x1080 Disp)";
        case FramebufferScalingKind::Custom:
            if (has_disp) {
                std::snprintf(buf, sizeof(buf), "%dx%d FB -> %dx%d Disp",
                              width_px_, height_px_, display_width_px_, display_height_px_);
            } else {
                std::snprintf(buf, sizeof(buf), "%dx%d FB (custom scale)", width_px_, height_px_);
            }
            return std::string(buf);
        case FramebufferScalingKind::Unknown:
            return "Unknown";
    }
    return "Unknown";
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
    const std::uint32_t eff_alpha =
        (static_cast<std::uint32_t>(coverage) * static_cast<std::uint32_t>(color.a) + 127U) / 255U;
    if (eff_alpha == 0U) {
        return;
    }
    std::uint32_t& dst_px =
        pixels_[static_cast<std::size_t>(y) * static_cast<std::size_t>(stride_pixels_) +
                static_cast<std::size_t>(x)];
    if (eff_alpha >= 255U) {
        dst_px = Color{color.r, color.g, color.b, 255}.to_abgr8888();
        return;
    }
    const std::uint32_t dst_r = dst_px & 0xFFU;
    const std::uint32_t dst_g = (dst_px >> 8U) & 0xFFU;
    const std::uint32_t dst_b = (dst_px >> 16U) & 0xFFU;
    const std::uint32_t inv = 255U - eff_alpha;
    const auto out_r =
        static_cast<std::uint8_t>((dst_r * inv + static_cast<std::uint32_t>(color.r) * eff_alpha + 127U) / 255U);
    const auto out_g =
        static_cast<std::uint8_t>((dst_g * inv + static_cast<std::uint32_t>(color.g) * eff_alpha + 127U) / 255U);
    const auto out_b =
        static_cast<std::uint8_t>((dst_b * inv + static_cast<std::uint32_t>(color.b) * eff_alpha + 127U) / 255U);
    dst_px = Color{out_r, out_g, out_b, 255}.to_abgr8888();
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
    const std::int32_t r = std::max<std::int32_t>(
        0, std::min({scale_x(radius), (x1 - x0) / 2, (y1 - y0) / 2}));

    if (r <= 0) {
        fill_rect_px(x0, y0, x1 - x0, y1 - y0, color);
        return;
    }

    // Fast-fill interior bands that have zero rounded corners.
    fill_rect_px(x0 + r, y0, (x1 - x0) - 2 * r, r, color);
    fill_rect_px(x0, y0 + r, x1 - x0, (y1 - y0) - 2 * r, color);
    fill_rect_px(x0 + r, y1 - r, (x1 - x0) - 2 * r, r, color);

    const std::int64_t x0_8 = static_cast<std::int64_t>(x0) * 8;
    const std::int64_t y0_8 = static_cast<std::int64_t>(y0) * 8;
    const std::int64_t x1_8 = static_cast<std::int64_t>(x1) * 8;
    const std::int64_t y1_8 = static_cast<std::int64_t>(y1) * 8;
    const std::int64_t r8 = static_cast<std::int64_t>(r) * 8;

    auto draw_corner_box = [&](std::int32_t bx0, std::int32_t by0, std::int32_t bx1, std::int32_t by1) {
        const std::int32_t cx0 = std::max<std::int32_t>(0, bx0);
        const std::int32_t cy0 = std::max<std::int32_t>(0, by0);
        const std::int32_t cx1 = std::min<std::int32_t>(width_px_, bx1);
        const std::int32_t cy1 = std::min<std::int32_t>(height_px_, by1);
        for (std::int32_t py = cy0; py < cy1; ++py) {
            for (std::int32_t px = cx0; px < cx1; ++px) {
                int hits = 0;
                for (int sy = 0; sy < 4; ++sy) {
                    const std::int64_t sy8 = static_cast<std::int64_t>(py) * 8 + sy * 2 + 1;
                    for (int sx = 0; sx < 4; ++sx) {
                        const std::int64_t sx8 = static_cast<std::int64_t>(px) * 8 + sx * 2 + 1;
                        if (inside_rounded_rect_sub8(sx8, sy8, x0_8, y0_8, x1_8, y1_8, r8)) {
                            ++hits;
                        }
                    }
                }
                if (hits > 0) {
                    blend_pixel_px(px, py, color, coverage_from_hits_16(hits));
                }
            }
        }
    };

    draw_corner_box(x0, y0, x0 + r, y0 + r);
    draw_corner_box(x1 - r, y0, x1, y0 + r);
    draw_corner_box(x0, y1 - r, x0 + r, y1);
    draw_corner_box(x1 - r, y1 - r, x1, y1);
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
    const std::int32_t r = std::max<std::int32_t>(
        0, std::min({scale_x(radius), (x1 - x0) / 2, (y1 - y0) / 2}));
    const std::int32_t t = std::max<std::int32_t>(1, width_px_ / kLogicalWidth);

    if (r <= 0) {
        draw_logical_border(x, y, w, h, color);
        return;
    }

    // Solid straight border segments between corners.
    fill_rect_px(x0 + r, y0, (x1 - x0) - 2 * r, t, color);
    fill_rect_px(x0 + r, y1 - t, (x1 - x0) - 2 * r, t, color);
    fill_rect_px(x0, y0 + r, t, (y1 - y0) - 2 * r, color);
    fill_rect_px(x1 - t, y0 + r, t, (y1 - y0) - 2 * r, color);

    const std::int32_t r_inner = std::max<std::int32_t>(0, r - t);
    const std::int64_t x0_8 = static_cast<std::int64_t>(x0) * 8;
    const std::int64_t y0_8 = static_cast<std::int64_t>(y0) * 8;
    const std::int64_t x1_8 = static_cast<std::int64_t>(x1) * 8;
    const std::int64_t y1_8 = static_cast<std::int64_t>(y1) * 8;
    const std::int64_t r8 = static_cast<std::int64_t>(r) * 8;
    const std::int64_t t8 = static_cast<std::int64_t>(t) * 8;
    const std::int64_t r_in_8 = static_cast<std::int64_t>(r_inner) * 8;

    auto draw_corner_box = [&](std::int32_t bx0, std::int32_t by0, std::int32_t bx1, std::int32_t by1) {
        const std::int32_t cx0 = std::max<std::int32_t>(0, bx0);
        const std::int32_t cy0 = std::max<std::int32_t>(0, by0);
        const std::int32_t cx1 = std::min<std::int32_t>(width_px_, bx1);
        const std::int32_t cy1 = std::min<std::int32_t>(height_px_, by1);
        for (std::int32_t py = cy0; py < cy1; ++py) {
            for (std::int32_t px = cx0; px < cx1; ++px) {
                int hits = 0;
                for (int sy = 0; sy < 4; ++sy) {
                    const std::int64_t sy8 = static_cast<std::int64_t>(py) * 8 + sy * 2 + 1;
                    for (int sx = 0; sx < 4; ++sx) {
                        const std::int64_t sx8 = static_cast<std::int64_t>(px) * 8 + sx * 2 + 1;
                        if (inside_rounded_rect_sub8(sx8, sy8, x0_8, y0_8, x1_8, y1_8, r8) &&
                            !inside_rounded_rect_sub8(
                                sx8, sy8, x0_8 + t8, y0_8 + t8, x1_8 - t8, y1_8 - t8, r_in_8)) {
                            ++hits;
                        }
                    }
                }
                if (hits > 0) {
                    blend_pixel_px(px, py, color, coverage_from_hits_16(hits));
                }
            }
        }
    };

    const std::int32_t span = std::max(r, t);
    draw_corner_box(x0, y0, x0 + span, y0 + span);
    draw_corner_box(x1 - span, y0, x1, y0 + span);
    draw_corner_box(x0, y1 - span, x0 + span, y1);
    draw_corner_box(x1 - span, y1 - span, x1, y1);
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
    const std::int64_t pr8 = static_cast<std::int64_t>(pr) * 8;
    const std::int64_t r2 = pr8 * pr8;
    const std::int64_t cx8 = static_cast<std::int64_t>(pcx) * 8 + 4;
    const std::int64_t cy8 = static_cast<std::int64_t>(pcy) * 8 + 4;

    for (std::int32_t dy = -pr - 1; dy <= pr + 1; ++dy) {
        for (std::int32_t dx = -pr - 1; dx <= pr + 1; ++dx) {
            const std::int32_t px = pcx + dx;
            const std::int32_t py = pcy + dy;
            int hits = 0;
            for (int sy = 0; sy < 4; ++sy) {
                const std::int64_t ddy = static_cast<std::int64_t>(py) * 8 + sy * 2 + 1 - cy8;
                for (int sx = 0; sx < 4; ++sx) {
                    const std::int64_t ddx = static_cast<std::int64_t>(px) * 8 + sx * 2 + 1 - cx8;
                    if (ddx * ddx + ddy * ddy <= r2) {
                        ++hits;
                    }
                }
            }
            if (hits > 0) {
                blend_pixel_px(px, py, color, coverage_from_hits_16(hits));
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
    const std::int64_t r_outer8 = static_cast<std::int64_t>(pr) * 8;
    const std::int64_t r_inner8 = static_cast<std::int64_t>(std::max<std::int32_t>(0, pr - t)) * 8;
    const std::int64_t r_out2 = r_outer8 * r_outer8;
    const std::int64_t r_in2 = r_inner8 * r_inner8;
    const std::int64_t cx8 = static_cast<std::int64_t>(pcx) * 8 + 4;
    const std::int64_t cy8 = static_cast<std::int64_t>(pcy) * 8 + 4;

    for (std::int32_t dy = -pr - 1; dy <= pr + 1; ++dy) {
        for (std::int32_t dx = -pr - 1; dx <= pr + 1; ++dx) {
            const std::int32_t px = pcx + dx;
            const std::int32_t py = pcy + dy;
            int hits = 0;
            for (int sy = 0; sy < 4; ++sy) {
                const std::int64_t ddy = static_cast<std::int64_t>(py) * 8 + sy * 2 + 1 - cy8;
                for (int sx = 0; sx < 4; ++sx) {
                    const std::int64_t ddx = static_cast<std::int64_t>(px) * 8 + sx * 2 + 1 - cx8;
                    const std::int64_t d2 = ddx * ddx + ddy * ddy;
                    if (d2 <= r_out2 && d2 >= r_in2) {
                        ++hits;
                    }
                }
            }
            if (hits > 0) {
                blend_pixel_px(px, py, color, coverage_from_hits_16(hits));
            }
        }
    }
}

}  // namespace kaibench::ui
