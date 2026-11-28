#pragma once

#include "ui/canvas.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace kaibench::ui {

struct FontBackendStatus {
    bool freetype_active{false};
    bool shared_font_loaded{false};
    std::uint32_t pl_init_result{0};
    std::uint32_t pl_font_result{0};
    std::string backend_name{"bitmap_7x10"};
    std::string face_name{};
};

/// Initializes platform font services (pl:u + switch-freetype on Switch 2, or host FreeType).
/// Safe to call multiple times; falls back cleanly to built-in bitmap glyphs if unavailable.
bool init_platform_fonts() noexcept;

/// Releases platform font resources (FreeType faces/library and pl:u service if initialized).
void shutdown_platform_fonts() noexcept;

/// Returns active font backend metadata for System Info diagnostics and tests.
[[nodiscard]] FontBackendStatus font_backend_status() noexcept;

/// Draws UTF-8 text at logical coordinates (x, y = top of glyph box) scaled to canvas resolution.
void draw_text(Canvas& canvas,
               std::int32_t logical_x,
               std::int32_t logical_y,
               std::string_view text,
               std::int32_t font_height_logical,
               Color color,
               bool bold = false) noexcept;

/// Draws UTF-8 text truncated with "..." if it exceeds max_width_logical.
void draw_text_clipped(Canvas& canvas,
                       std::int32_t logical_x,
                       std::int32_t logical_y,
                       std::int32_t max_width_logical,
                       std::string_view text,
                       std::int32_t font_height_logical,
                       Color color,
                       bool bold = false);

/// Draws UTF-8 text horizontally centered inside [logical_x, logical_x + width_logical].
void draw_text_centered(Canvas& canvas,
                        std::int32_t logical_x,
                        std::int32_t logical_y,
                        std::int32_t width_logical,
                        std::string_view text,
                        std::int32_t font_height_logical,
                        Color color,
                        bool bold = false) noexcept;

/// Draws UTF-8 text right-aligned to logical_right_x in exact canvas pixel coordinates.
void draw_text_right(Canvas& canvas,
                     std::int32_t logical_right_x,
                     std::int32_t logical_y,
                     std::string_view text,
                     std::int32_t font_height_logical,
                     Color color,
                     bool bold = false) noexcept;

/// Measures rendered text width in logical units using canvas scaling.
[[nodiscard]] std::int32_t measure_text_width(const Canvas& canvas,
                                              std::string_view text,
                                              std::int32_t font_height_logical,
                                              bool bold = false) noexcept;

/// Measures rendered text width in logical units at reference 2x (720p) scale.
[[nodiscard]] std::int32_t measure_text_width(std::string_view text,
                                              std::int32_t font_height_logical,
                                              bool bold = false) noexcept;

}  // namespace kaibench::ui
