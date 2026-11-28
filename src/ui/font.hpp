#pragma once

#include "ui/canvas.hpp"

#include <cstdint>
#include <string_view>

namespace kaibench::ui {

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

/// Measures rendered text width in logical units.
[[nodiscard]] std::int32_t measure_text_width(std::string_view text,
                                              std::int32_t font_height_logical,
                                              bool bold = false) noexcept;

}  // namespace kaibench::ui
