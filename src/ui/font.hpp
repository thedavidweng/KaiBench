#pragma once

#include "ui/canvas.hpp"
#include "ui/font_select.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace kaibench::ui {

struct FontBlob {
    const void* data{nullptr};
    std::size_t size{0};
};

using FontSet = std::array<FontBlob, kFontSlotCount>;

/// Supplies the font faces for the platform: Horizon shared fonts on the console
/// (platform/ns2_fonts.cpp), embedded subsets on the host (ui/host_fonts.cpp). The returned
/// memory must stay valid for the life of the process. Throws std::runtime_error on failure.
[[nodiscard]] FontSet load_platform_fonts();

/// Loads the platform fonts now so a failure surfaces at startup instead of on first draw.
void init_fonts();

// Each glyph is drawn from the first face in the UI language's priority order that has it
// (see font_select.hpp). font_size_logical is the em size in logical units; logical_y is the
// top of the line box and the baseline sits at 0.8 em.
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
