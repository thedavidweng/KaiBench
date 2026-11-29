#include "ui/font.hpp"

#include "i18n/language.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace kaibench::ui {

namespace {

constexpr std::string_view kEllipsis = "\xE2\x80\xA6";

struct Glyph {
    std::int32_t left{0};
    std::int32_t top{0};
    std::int32_t advance{0};
    std::int32_t width{0};
    std::int32_t rows{0};
    std::vector<std::uint8_t> coverage{};
};

class GlyphCache {
public:
    GlyphCache() {
        if (FT_Init_FreeType(&library_) != 0) {
            throw std::runtime_error("FreeType initialization failed");
        }
        try {
            const FontSet set = load_platform_fonts();
            for (std::size_t i = 0; i < kFontSlotCount; ++i) {
                if (set[i].data == nullptr) {
                    continue;
                }
                if (FT_New_Memory_Face(library_, static_cast<const FT_Byte*>(set[i].data),
                                       static_cast<FT_Long>(set[i].size), 0, &faces_[i]) != 0) {
                    throw std::runtime_error("UI font face " + std::to_string(i) + " failed to load");
                }
            }
            if (faces_[static_cast<std::size_t>(FontSlot::Standard)] == nullptr) {
                throw std::runtime_error("Standard UI font is missing");
            }
        } catch (...) {
            release();
            throw;
        }
    }

    ~GlyphCache() { release(); }

    GlyphCache(const GlyphCache&) = delete;
    GlyphCache& operator=(const GlyphCache&) = delete;

    const Glyph& get(std::uint32_t codepoint, std::int32_t size_px) {
        const i18n::Language lang = i18n::current_language();
        const std::uint64_t key = (static_cast<std::uint64_t>(size_px) << 32U) |
                                  (static_cast<std::uint64_t>(lang) << 24U) | codepoint;
        if (const auto it = glyphs_.find(key); it != glyphs_.end()) {
            return it->second;
        }
        // A codepoint no face covers renders the Standard face's missing-glyph box.
        const FontSlot slot =
            select_font_slot(codepoint, lang,
                             [this](FontSlot s, std::uint32_t cp) {
                                 FT_Face face = faces_[static_cast<std::size_t>(s)];
                                 return face != nullptr && FT_Get_Char_Index(face, cp) != 0;
                             })
                .value_or(FontSlot::Standard);
        const auto slot_index = static_cast<std::size_t>(slot);
        FT_Face face = faces_[slot_index];
        if (size_px != face_size_px_[slot_index]) {
            if (FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(size_px)) != 0) {
                throw std::runtime_error("FreeType rejected UI font size");
            }
            face_size_px_[slot_index] = size_px;
        }
        if (FT_Load_Char(face, codepoint, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0) {
            throw std::runtime_error("FreeType failed to render UI glyph");
        }
        const FT_GlyphSlot glyph_slot = face->glyph;
        const FT_Bitmap& bmp = glyph_slot->bitmap;
        Glyph g{};
        g.left = glyph_slot->bitmap_left;
        g.top = glyph_slot->bitmap_top;
        g.advance = static_cast<std::int32_t>((glyph_slot->advance.x + 32) >> 6);
        g.width = static_cast<std::int32_t>(bmp.width);
        g.rows = static_cast<std::int32_t>(bmp.rows);
        g.coverage.resize(static_cast<std::size_t>(g.width) * static_cast<std::size_t>(g.rows));
        for (std::int32_t row = 0; row < g.rows; ++row) {
            const unsigned char* src = bmp.buffer + static_cast<std::ptrdiff_t>(row) * bmp.pitch;
            std::copy(src, src + g.width, g.coverage.begin() + static_cast<std::ptrdiff_t>(row) * g.width);
        }
        return glyphs_.emplace(key, std::move(g)).first->second;
    }

private:
    void release() {
        for (FT_Face& face : faces_) {
            if (face != nullptr) {
                FT_Done_Face(face);
                face = nullptr;
            }
        }
        FT_Done_FreeType(library_);
        library_ = nullptr;
    }

    FT_Library library_{nullptr};
    std::array<FT_Face, kFontSlotCount> faces_{};
    std::array<std::int32_t, kFontSlotCount> face_size_px_{};
    std::unordered_map<std::uint64_t, Glyph> glyphs_{};
};

GlyphCache& glyph_cache() {
    static GlyphCache cache;
    return cache;
}
std::uint32_t next_utf8(std::string_view text, std::size_t& pos) noexcept {
    const auto byte = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(text[i])); };
    const std::uint32_t c0 = byte(pos);
    if (c0 < 0x80U) {
        ++pos;
        return c0;
    }
    if ((c0 & 0xE0U) == 0xC0U && pos + 1U < text.size()) {
        const std::uint32_t cp = ((c0 & 0x1FU) << 6U) | (byte(pos + 1U) & 0x3FU);
        pos += 2U;
        return cp;
    }
    if ((c0 & 0xF0U) == 0xE0U && pos + 2U < text.size()) {
        const std::uint32_t cp =
            ((c0 & 0x0FU) << 12U) | ((byte(pos + 1U) & 0x3FU) << 6U) | (byte(pos + 2U) & 0x3FU);
        pos += 3U;
        return cp;
    }
    if ((c0 & 0xF8U) == 0xF0U && pos + 3U < text.size()) {
        const std::uint32_t cp = ((c0 & 0x07U) << 18U) | ((byte(pos + 1U) & 0x3FU) << 12U) |
                                 ((byte(pos + 2U) & 0x3FU) << 6U) | (byte(pos + 3U) & 0x3FU);
        pos += 4U;
        return cp;
    }
    ++pos;
    return 0xFFFDU;
}

std::int32_t size_px_for(const Canvas& canvas, std::int32_t logical_y, std::int32_t size) {
    return std::max(1, canvas.scale_y(logical_y + size) - canvas.scale_y(logical_y));
}

std::int32_t measure_px(std::string_view text, std::int32_t size_px) {
    std::int32_t width = 0;
    std::size_t pos = 0U;
    while (pos < text.size()) {
        width += glyph_cache().get(next_utf8(text, pos), size_px).advance;
    }
    return width;
}

void draw_px(Canvas& canvas,
             std::int32_t pen_x,
             std::int32_t top_px,
             std::string_view text,
             std::int32_t size_px,
             Color color) {
    const std::int32_t baseline = top_px + (size_px * 4 + 2) / 5;
    std::size_t pos = 0U;
    while (pos < text.size()) {
        const Glyph& g = glyph_cache().get(next_utf8(text, pos), size_px);
        const std::int32_t x0 = pen_x + g.left;
        const std::int32_t y0 = baseline - g.top;
        for (std::int32_t row = 0; row < g.rows; ++row) {
            for (std::int32_t col = 0; col < g.width; ++col) {
                canvas.blend_pixel_px(
                    x0 + col, y0 + row, color,
                    g.coverage[static_cast<std::size_t>(row) * static_cast<std::size_t>(g.width) +
                               static_cast<std::size_t>(col)]);
            }
        }
        pen_x += g.advance;
    }
}

/// Returns text unchanged when it fits in max_px, otherwise the longest prefix plus an ellipsis.
std::string fit_px(std::string_view text, std::int32_t size_px, std::int32_t max_px) {
    if (measure_px(text, size_px) <= max_px) {
        return std::string(text);
    }
    std::int32_t width = measure_px(kEllipsis, size_px);
    if (width > max_px) {
        return {};
    }
    std::size_t pos = 0U;
    std::size_t fitting = 0U;
    while (pos < text.size()) {
        width += glyph_cache().get(next_utf8(text, pos), size_px).advance;
        if (width > max_px) break;
        fitting = pos;
    }
    return std::string(text.substr(0, fitting)) + std::string(kEllipsis);
}

}  // namespace

void init_fonts() {
    (void)glyph_cache();
}

std::int32_t measure_text_width(std::string_view text, std::int32_t font_size_logical) {
    if (text.empty() || font_size_logical <= 0) {
        return 0;
    }
    // Measured at the 720p (2x) reference so layout decisions match the default framebuffer.
    return (measure_px(text, font_size_logical * 2) + 1) / 2;
}

void draw_text(Canvas& canvas,
               std::int32_t logical_x,
               std::int32_t logical_y,
               std::string_view text,
               std::int32_t font_size_logical,
               Color color) {
    if (text.empty() || font_size_logical <= 0 || canvas.width_px() <= 0 || canvas.height_px() <= 0) {
        return;
    }
    draw_px(canvas, canvas.scale_x(logical_x), canvas.scale_y(logical_y), text,
            size_px_for(canvas, logical_y, font_size_logical), color);
}

void draw_text_clipped(Canvas& canvas,
                       std::int32_t logical_x,
                       std::int32_t logical_y,
                       std::int32_t max_width_logical,
                       std::string_view text,
                       std::int32_t font_size_logical,
                       Color color) {
    if (max_width_logical <= 0 || font_size_logical <= 0 || text.empty()) {
        return;
    }
    const std::int32_t size_px = size_px_for(canvas, logical_y, font_size_logical);
    const std::int32_t max_px = canvas.scale_x(logical_x + max_width_logical) - canvas.scale_x(logical_x);
    draw_px(canvas, canvas.scale_x(logical_x), canvas.scale_y(logical_y),
            fit_px(text, size_px, max_px), size_px, color);
}

void draw_text_right(Canvas& canvas,
                     std::int32_t logical_right,
                     std::int32_t logical_y,
                     std::int32_t max_width_logical,
                     std::string_view text,
                     std::int32_t font_size_logical,
                     Color color) {
    if (max_width_logical <= 0 || font_size_logical <= 0 || text.empty()) {
        return;
    }
    const std::int32_t size_px = size_px_for(canvas, logical_y, font_size_logical);
    const std::int32_t right_px = canvas.scale_x(logical_right);
    const std::int32_t max_px = right_px - canvas.scale_x(logical_right - max_width_logical);
    const std::string fitted = fit_px(text, size_px, max_px);
    draw_px(canvas, right_px - measure_px(fitted, size_px), canvas.scale_y(logical_y), fitted,
            size_px, color);
}

void draw_text_centered(Canvas& canvas,
                        std::int32_t logical_x,
                        std::int32_t logical_y,
                        std::int32_t width_logical,
                        std::string_view text,
                        std::int32_t font_size_logical,
                        Color color) {
    if (text.empty() || font_size_logical <= 0 || canvas.width_px() <= 0 || canvas.height_px() <= 0) {
        return;
    }
    const std::int32_t size_px = size_px_for(canvas, logical_y, font_size_logical);
    const std::int32_t left_px = canvas.scale_x(logical_x);
    const std::int32_t width_px = canvas.scale_x(logical_x + width_logical) - left_px;
    const std::string fitted = fit_px(text, size_px, width_px);
    const std::int32_t text_px = measure_px(fitted, size_px);
    draw_px(canvas, left_px + std::max(0, (width_px - text_px) / 2), canvas.scale_y(logical_y),
            fitted, size_px, color);
}

}  // namespace kaibench::ui
