#pragma once

#include <cstdint>
#include <string>

namespace kaibench::ui {

struct Color {
    std::uint8_t r{0};
    std::uint8_t g{0};
    std::uint8_t b{0};
    std::uint8_t a{255};

    static constexpr Color from_rgb(std::uint8_t red,
                                    std::uint8_t green,
                                    std::uint8_t blue,
                                    std::uint8_t alpha = 255) noexcept {
        return Color{red, green, blue, alpha};
    }

    /// Packs RGBA byte order [R, G, B, A] into little-endian uint32_t for PIXEL_FORMAT_RGBA_8888.
    [[nodiscard]] constexpr std::uint32_t to_abgr8888() const noexcept {
        return (static_cast<std::uint32_t>(a) << 24U) |
               (static_cast<std::uint32_t>(b) << 16U) |
               (static_cast<std::uint32_t>(g) << 8U) |
               static_cast<std::uint32_t>(r);
    }
};

/// Normative KaiBench dark palette from SPEC.md and design/overview.svg.
namespace palette {
inline constexpr Color kCanvasBg = Color::from_rgb(0x10, 0x11, 0x14);
inline constexpr Color kHeaderBg = Color::from_rgb(0x19, 0x1b, 0x20);
inline constexpr Color kDivider = Color::from_rgb(0x30, 0x32, 0x39);
inline constexpr Color kNavSelected = Color::from_rgb(0x34, 0x38, 0x42);
inline constexpr Color kNavFocusBorder = Color::from_rgb(0xa9, 0xae, 0xb9);
inline constexpr Color kContextStrip = Color::from_rgb(0x26, 0x2a, 0x32);
inline constexpr Color kContextText = Color::from_rgb(0xdc, 0xe4, 0xed);
inline constexpr Color kCardBg = Color::from_rgb(0x1d, 0x20, 0x26);
inline constexpr Color kCardBorder = Color::from_rgb(0x30, 0x34, 0x3b);
inline constexpr Color kTextPrimary = Color::from_rgb(0xf7, 0xf7, 0xf7);
inline constexpr Color kTextSecondary = Color::from_rgb(0xa9, 0xae, 0xb9);
inline constexpr Color kTextTertiary = Color::from_rgb(0x96, 0x9e, 0xaa);
inline constexpr Color kTextMuted = Color::from_rgb(0x8c, 0x95, 0xa2);
inline constexpr Color kFooterHint = Color::from_rgb(0xe4, 0xe7, 0xec);
inline constexpr Color kCtaBg = Color::from_rgb(0xf1, 0xf3, 0xf5);
inline constexpr Color kCtaText = Color::from_rgb(0x15, 0x17, 0x1a);
inline constexpr Color kCtaFocusOutline = Color::from_rgb(0xa9, 0xae, 0xb9);
inline constexpr Color kContextDotGreen = Color::from_rgb(0x79, 0xdd, 0xa9);
inline constexpr Color kContextDotWarn = Color::from_rgb(0xe0, 0xa9, 0x56);
}  // namespace palette

/// Distinguishes native integer framebuffer scaling from upscaled 720p output.
enum class FramebufferScalingKind {
    Unknown,
    Native720p,
    Native1080p,
    Upscaled720pTo1080p,
    Custom,
};

/// Logical 640x360 -> physical framebuffer RGBA8888 software surface.
class Canvas {
public:
    static constexpr std::int32_t kLogicalWidth = 640;
    static constexpr std::int32_t kLogicalHeight = 360;

    Canvas(std::uint32_t* pixels,
           std::int32_t width_px,
           std::int32_t height_px,
           std::int32_t stride_pixels) noexcept;

    void set_display_dimensions_px(std::int32_t disp_width_px,
                                   std::int32_t disp_height_px) noexcept;

    void clear(Color color) noexcept;
    void put_pixel_px(std::int32_t x, std::int32_t y, Color color) noexcept;
    void blend_pixel_px(std::int32_t x,
                        std::int32_t y,
                        Color color,
                        std::uint8_t coverage) noexcept;
    void fill_rect_px(std::int32_t x,
                      std::int32_t y,
                      std::int32_t w,
                      std::int32_t h,
                      Color color) noexcept;
    void fill_logical_rect(std::int32_t x,
                           std::int32_t y,
                           std::int32_t w,
                           std::int32_t h,
                           Color color) noexcept;
    void draw_logical_border(std::int32_t x,
                             std::int32_t y,
                             std::int32_t w,
                             std::int32_t h,
                             Color color) noexcept;
    void fill_logical_rounded_rect(std::int32_t x,
                                   std::int32_t y,
                                   std::int32_t w,
                                   std::int32_t h,
                                   std::int32_t radius,
                                   Color color) noexcept;
    void draw_logical_rounded_border(std::int32_t x,
                                     std::int32_t y,
                                     std::int32_t w,
                                     std::int32_t h,
                                     std::int32_t radius,
                                     Color color) noexcept;
    void fill_logical_circle(std::int32_t cx,
                             std::int32_t cy,
                             std::int32_t radius,
                             Color color) noexcept;
    void draw_logical_circle(std::int32_t cx,
                             std::int32_t cy,
                             std::int32_t radius,
                             Color color) noexcept;

    [[nodiscard]] std::int32_t scale_x(std::int32_t logical_x) const noexcept;
    [[nodiscard]] std::int32_t scale_y(std::int32_t logical_y) const noexcept;
    [[nodiscard]] std::int32_t width_px() const noexcept { return width_px_; }
    [[nodiscard]] std::int32_t height_px() const noexcept { return height_px_; }
    [[nodiscard]] std::int32_t display_width_px() const noexcept { return display_width_px_; }
    [[nodiscard]] std::int32_t display_height_px() const noexcept { return display_height_px_; }
    [[nodiscard]] bool is_integer_scale() const noexcept;
    [[nodiscard]] std::int32_t integer_scale_factor() const noexcept;
    [[nodiscard]] FramebufferScalingKind scaling_kind() const noexcept;
    [[nodiscard]] std::string scaling_label() const;

private:
    std::uint32_t* pixels_{nullptr};
    std::int32_t width_px_{0};
    std::int32_t height_px_{0};
    std::int32_t stride_pixels_{0};
    std::int32_t display_width_px_{0};
    std::int32_t display_height_px_{0};
};

}  // namespace kaibench::ui
