#pragma once

#include "ui/canvas.hpp"

#include <cstdint>
#include <string_view>

namespace kaibench::ui {

// Text is set in the embedded Noto Sans Regular face. font_size_logical is the em size in
// logical units; logical_y is the top of the line box and the baseline sits at 0.8 em.

void draw_text(Canvas& canvas,
               std::int32_t logical_x,
               std::int32_t logical_y,
               std::string_view text,
               std::int32_t font_size_logical,
               Color color);

/// Draws text truncated with an ellipsis if it exceeds max_width_logical.
void draw_text_clipped(Canvas& canvas,
                       std::int32_t logical_x,
                       std::int32_t logical_y,
                       std::int32_t max_width_logical,
                       std::string_view text,
                       std::int32_t font_size_logical,
                       Color color);

/// Draws text right-aligned to logical_right, truncated with an ellipsis beyond max_width_logical.
void draw_text_right(Canvas& canvas,
                     std::int32_t logical_right,
                     std::int32_t logical_y,
                     std::int32_t max_width_logical,
                     std::string_view text,
                     std::int32_t font_size_logical,
                     Color color);

/// Draws text horizontally centered inside [logical_x, logical_x + width_logical].
void draw_text_centered(Canvas& canvas,
                        std::int32_t logical_x,
                        std::int32_t logical_y,
                        std::int32_t width_logical,
                        std::string_view text,
                        std::int32_t font_size_logical,
                        Color color);

/// Measures rendered text width in logical units.
[[nodiscard]] std::int32_t measure_text_width(std::string_view text, std::int32_t font_size_logical);

}  // namespace kaibench::ui
