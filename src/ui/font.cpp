#include "ui/font.hpp"

#include <algorithm>
#include <array>
#include <string>

namespace kaibench::ui {

namespace {

// Base glyph cell: up to 7 pixels wide (bit 6 = leftmost pixel, bit 0 = rightmost), 10 rows tall.
// Cap height sits on rows 1..7, baseline is row 7, descenders use rows 8..9.
struct Glyph {
    std::uint8_t advance;
    std::uint8_t rows[10];
};

constexpr std::uint32_t kCodeEmDash = 0x2014U;
constexpr std::uint32_t kCodeMidDot = 0x00B7U;
constexpr std::uint32_t kCodeDegree = 0x00B0U;

// Readable 7-column row literal helper: '#' = lit, '.' = off.
constexpr std::uint8_t R(const char (&s)[8]) {
    std::uint8_t v = 0;
    for (int i = 0; i < 7; ++i) {
        if (s[i] == '#') {
            v |= static_cast<std::uint8_t>(1U << (6 - i));
        }
    }
    return v;
}

consteval Glyph make_glyph(std::uint8_t adv,
                           const char (&r0)[8],
                           const char (&r1)[8],
                           const char (&r2)[8],
                           const char (&r3)[8],
                           const char (&r4)[8],
                           const char (&r5)[8],
                           const char (&r6)[8],
                           const char (&r7)[8],
                           const char (&r8)[8],
                           const char (&r9)[8]) {
    return Glyph{adv, {R(r0), R(r1), R(r2), R(r3), R(r4), R(r5), R(r6), R(r7), R(r8), R(r9)}};
}

// clang-format off
constexpr std::array<Glyph, 95> kAsciiGlyphs = {{
    // 0x20 ' '
    make_glyph(4, ".......", ".......", ".......", ".......", ".......", ".......", ".......", ".......", ".......", "......."),
    // 0x21 '!'
    make_glyph(3, ".......", ".#.....", ".#.....", ".#.....", ".#.....", ".#.....", ".......", ".#.....", ".......", "......."),
    // 0x22 '"'
    make_glyph(5, ".......", ".#.#...", ".#.#...", ".......", ".......", ".......", ".......", ".......", ".......", "......."),
    // 0x23 '#'
    make_glyph(7, ".......", "..#.#..", "..#.#..", "######.", "..#.#..", "######.", "..#.#..", "..#.#..", ".......", "......."),
    // 0x24 '$'
    make_glyph(7, "...#...", ".####..", "#..#...", ".###...", "...#.#.", "####...", "...#...", ".......", ".......", "......."),
    // 0x25 '%'
    make_glyph(7, ".......", "#...#..", "....#..", "...#...", "..#....", ".#.....", "#...#..", ".......", ".......", "......."),
    // 0x26 '&'
    make_glyph(7, ".......", ".##....", "#..#...", ".##....", "#..#.#.", "#...#..", ".###.#.", ".......", ".......", "......."),
    // 0x27 '\''
    make_glyph(3, ".......", ".#.....", ".#.....", ".......", ".......", ".......", ".......", ".......", ".......", "......."),
    // 0x28 '('
    make_glyph(4, ".......", "..#....", ".#.....", ".#.....", ".#.....", ".#.....", ".#.....", "..#....", ".......", "......."),
    // 0x29 ')'
    make_glyph(4, ".......", ".#.....", "..#....", "..#....", "..#....", "..#....", "..#....", ".#.....", ".......", "......."),
    // 0x2A '*'
    make_glyph(6, ".......", ".......", ".#.#...", "..#....", "#####..", "..#....", ".#.#...", ".......", ".......", "......."),
    // 0x2B '+'
    make_glyph(6, ".......", ".......", "..#....", "..#....", "#####..", "..#....", "..#....", ".......", ".......", "......."),
    // 0x2C ','
    make_glyph(3, ".......", ".......", ".......", ".......", ".......", ".......", ".#.....", ".#.....", "#......", "......."),
    // 0x2D '-'
    make_glyph(5, ".......", ".......", ".......", ".......", "####...", ".......", ".......", ".......", ".......", "......."),
    // 0x2E '.'
    make_glyph(3, ".......", ".......", ".......", ".......", ".......", ".......", ".......", ".#.....", ".......", "......."),
    // 0x2F '/'
    make_glyph(6, ".......", "....#..", "...#...", "...#...", "..#....", ".#.....", ".#.....", "#......", ".......", "......."),
    // 0x30 '0'
    make_glyph(6, ".......", ".###...", "#...#..", "#..##..", "#.#.#..", "##..#..", "#...#..", ".###...", ".......", "......."),
    // 0x31 '1'
    make_glyph(5, ".......", "..#....", ".##....", "..#....", "..#....", "..#....", "..#....", ".###...", ".......", "......."),
    // 0x32 '2'
    make_glyph(6, ".......", ".###...", "#...#..", "....#..", "..##...", ".#.....", "#......", "#####..", ".......", "......."),
    // 0x33 '3'
    make_glyph(6, ".......", ".###...", "#...#..", "....#..", "..##...", "....#..", "#...#..", ".###...", ".......", "......."),
    // 0x34 '4'
    make_glyph(6, ".......", "...#...", "..##...", ".#.#...", "#..#...", "#####..", "...#...", "...#...", ".......", "......."),
    // 0x35 '5'
    make_glyph(6, ".......", "#####..", "#......", "####...", "....#..", "....#..", "#...#..", ".###...", ".......", "......."),
    // 0x36 '6'
    make_glyph(6, ".......", ".###...", "#......", "#......", "####...", "#...#..", "#...#..", ".###...", ".......", "......."),
    // 0x37 '7'
    make_glyph(6, ".......", "#####..", "....#..", "...#...", "..#....", "..#....", ".#.....", ".#.....", ".......", "......."),
    // 0x38 '8'
    make_glyph(6, ".......", ".###...", "#...#..", "#...#..", ".###...", "#...#..", "#...#..", ".###...", ".......", "......."),
    // 0x39 '9'
    make_glyph(6, ".......", ".###...", "#...#..", "#...#..", ".####..", "....#..", "....#..", ".###...", ".......", "......."),
    // 0x3A ':'
    make_glyph(3, ".......", ".......", ".......", ".#.....", ".......", ".......", ".#.....", ".......", ".......", "......."),
    // 0x3B ';'
    make_glyph(3, ".......", ".......", ".......", ".#.....", ".......", ".......", ".#.....", ".#.....", "#......", "......."),
    // 0x3C '<'
    make_glyph(5, ".......", ".......", "...#...", "..#....", ".#.....", "..#....", "...#...", ".......", ".......", "......."),
    // 0x3D '='
    make_glyph(6, ".......", ".......", ".......", "#####..", ".......", "#####..", ".......", ".......", ".......", "......."),
    // 0x3E '>'
    make_glyph(5, ".......", ".......", ".#.....", "..#....", "...#...", "..#....", ".#.....", ".......", ".......", "......."),
    // 0x3F '?'
    make_glyph(6, ".......", ".###...", "#...#..", "....#..", "..##...", "..#....", ".......", "..#....", ".......", "......."),
    // 0x40 '@'
    make_glyph(7, ".......", ".####..", "#....#.", "#.##.#.", "#.#..#.", "#.###..", "#......", ".####..", ".......", "......."),
    // 0x41 'A'
    make_glyph(7, ".......", "..#....", ".#.#...", "#...#..", "#...#..", "#####..", "#...#..", "#...#..", ".......", "......."),
    // 0x42 'B'
    make_glyph(6, ".......", "####...", "#...#..", "#...#..", "####...", "#...#..", "#...#..", "####...", ".......", "......."),
    // 0x43 'C'
    make_glyph(6, ".......", ".###...", "#...#..", "#......", "#......", "#......", "#...#..", ".###...", ".......", "......."),
    // 0x44 'D'
    make_glyph(6, ".......", "####...", "#...#..", "#...#..", "#...#..", "#...#..", "#...#..", "####...", ".......", "......."),
    // 0x45 'E'
    make_glyph(6, ".......", "#####..", "#......", "#......", "####...", "#......", "#......", "#####..", ".......", "......."),
    // 0x46 'F'
    make_glyph(6, ".......", "#####..", "#......", "#......", "####...", "#......", "#......", "#......", ".......", "......."),
    // 0x47 'G'
    make_glyph(6, ".......", ".###...", "#...#..", "#......", "#.###..", "#...#..", "#...#..", ".####..", ".......", "......."),
    // 0x48 'H'
    make_glyph(6, ".......", "#...#..", "#...#..", "#...#..", "#####..", "#...#..", "#...#..", "#...#..", ".......", "......."),
    // 0x49 'I'
    make_glyph(4, ".......", "###....", ".#.....", ".#.....", ".#.....", ".#.....", ".#.....", "###....", ".......", "......."),
    // 0x4A 'J'
    make_glyph(6, ".......", "..###..", "....#..", "....#..", "....#..", "#...#..", "#...#..", ".###...", ".......", "......."),
    // 0x4B 'K'
    make_glyph(6, ".......", "#...#..", "#..#...", "#.#....", "##.....", "#.#....", "#..#...", "#...#..", ".......", "......."),
    // 0x4C 'L'
    make_glyph(5, ".......", "#......", "#......", "#......", "#......", "#......", "#......", "####...", ".......", "......."),
    // 0x4D 'M'
    make_glyph(8, ".......", "#.....#", "##...##", "#.#.#.#", "#..#..#", "#.....#", "#.....#", "#.....#", ".......", "......."),
    // 0x4E 'N'
    make_glyph(6, ".......", "#...#..", "##..#..", "#.#.#..", "#..##..", "#...#..", "#...#..", "#...#..", ".......", "......."),
    // 0x4F 'O'
    make_glyph(6, ".......", ".###...", "#...#..", "#...#..", "#...#..", "#...#..", "#...#..", ".###...", ".......", "......."),
    // 0x50 'P'
    make_glyph(6, ".......", "####...", "#...#..", "#...#..", "####...", "#......", "#......", "#......", ".......", "......."),
    // 0x51 'Q'
    make_glyph(6, ".......", ".###...", "#...#..", "#...#..", "#...#..", "#.#.#..", "#..#...", ".##.#..", ".......", "......."),
    // 0x52 'R'
    make_glyph(6, ".......", "####...", "#...#..", "#...#..", "####...", "#.#....", "#..#...", "#...#..", ".......", "......."),
    // 0x53 'S'
    make_glyph(6, ".......", ".###...", "#...#..", "#......", ".###...", "....#..", "#...#..", ".###...", ".......", "......."),
    // 0x54 'T'
    make_glyph(6, ".......", "#####..", "..#....", "..#....", "..#....", "..#....", "..#....", "..#....", ".......", "......."),
    // 0x55 'U'
    make_glyph(6, ".......", "#...#..", "#...#..", "#...#..", "#...#..", "#...#..", "#...#..", ".###...", ".......", "......."),
    // 0x56 'V'
    make_glyph(6, ".......", "#...#..", "#...#..", "#...#..", "#...#..", ".#.#...", ".#.#...", "..#....", ".......", "......."),
    // 0x57 'W'
    make_glyph(8, ".......", "#.....#", "#.....#", "#.....#", "#..#..#", "#.#.#.#", "##...##", "#.....#", ".......", "......."),
    // 0x58 'X'
    make_glyph(6, ".......", "#...#..", "#...#..", ".#.#...", "..#....", ".#.#...", "#...#..", "#...#..", ".......", "......."),
    // 0x59 'Y'
    make_glyph(6, ".......", "#...#..", "#...#..", ".#.#...", "..#....", "..#....", "..#....", "..#....", ".......", "......."),
    // 0x5A 'Z'
    make_glyph(6, ".......", "#####..", "....#..", "...#...", "..#....", ".#.....", "#......", "#####..", ".......", "......."),
    // 0x5B '['
    make_glyph(4, ".......", "###....", "#......", "#......", "#......", "#......", "#......", "###....", ".......", "......."),
    // 0x5C '\\'
    make_glyph(6, ".......", "#......", ".#.....", ".#.....", "..#....", "...#...", "...#...", "....#..", ".......", "......."),
    // 0x5D ']'
    make_glyph(4, ".......", "###....", "..#....", "..#....", "..#....", "..#....", "..#....", "###....", ".......", "......."),
    // 0x5E '^'
    make_glyph(5, ".......", "..#....", ".#.#...", "#...#..", ".......", ".......", ".......", ".......", ".......", "......."),
    // 0x5F '_'
    make_glyph(6, ".......", ".......", ".......", ".......", ".......", ".......", ".......", ".......", "#####..", "......."),
    // 0x60 '`'
    make_glyph(4, ".......", ".#.....", "..#....", ".......", ".......", ".......", ".......", ".......", ".......", "......."),
    // 0x61 'a'
    make_glyph(6, ".......", ".......", ".......", ".###...", "....#..", ".####..", "#...#..", ".####..", ".......", "......."),
    // 0x62 'b'
    make_glyph(6, ".......", "#......", "#......", "####...", "#...#..", "#...#..", "#...#..", "####...", ".......", "......."),
    // 0x63 'c'
    make_glyph(5, ".......", ".......", ".......", ".###...", "#......", "#......", "#......", ".###...", ".......", "......."),
    // 0x64 'd'
    make_glyph(6, ".......", "....#..", "....#..", ".####..", "#...#..", "#...#..", "#...#..", ".####..", ".......", "......."),
    // 0x65 'e'
    make_glyph(6, ".......", ".......", ".......", ".###...", "#...#..", "#####..", "#......", ".###...", ".......", "......."),
    // 0x66 'f'
    make_glyph(4, ".......", "..##...", ".#.....", "###....", ".#.....", ".#.....", ".#.....", ".#.....", ".......", "......."),
    // 0x67 'g'
    make_glyph(6, ".......", ".......", ".......", ".####..", "#...#..", "#...#..", ".####..", "....#..", ".###...", "......."),
    // 0x68 'h'
    make_glyph(6, ".......", "#......", "#......", "####...", "#...#..", "#...#..", "#...#..", "#...#..", ".......", "......."),
    // 0x69 'i'
    make_glyph(3, ".......", ".#.....", ".......", ".#.....", ".#.....", ".#.....", ".#.....", ".#.....", ".......", "......."),
    // 0x6A 'j'
    make_glyph(4, ".......", "..#....", ".......", "..#....", "..#....", "..#....", "..#....", "..#....", ".#.....", "......."),
    // 0x6B 'k'
    make_glyph(5, ".......", "#......", "#......", "#..#...", "#.#....", "##.....", "#.#....", "#..#...", ".......", "......."),
    // 0x6C 'l'
    make_glyph(3, ".......", ".#.....", ".#.....", ".#.....", ".#.....", ".#.....", ".#.....", ".#.....", ".......", "......."),
    // 0x6D 'm'
    make_glyph(6, ".......", ".......", ".......", "##.##..", "#.#.#..", "#.#.#..", "#...#..", "#...#..", ".......", "......."),
    // 0x6E 'n'
    make_glyph(6, ".......", ".......", ".......", "####...", "#...#..", "#...#..", "#...#..", "#...#..", ".......", "......."),
    // 0x6F 'o'
    make_glyph(6, ".......", ".......", ".......", ".###...", "#...#..", "#...#..", "#...#..", ".###...", ".......", "......."),
    // 0x70 'p'
    make_glyph(6, ".......", ".......", ".......", "####...", "#...#..", "#...#..", "####...", "#......", "#......", "......."),
    // 0x71 'q'
    make_glyph(6, ".......", ".......", ".......", ".####..", "#...#..", "#...#..", ".####..", "....#..", "....#..", "......."),
    // 0x72 'r'
    make_glyph(5, ".......", ".......", ".......", "#.##...", "##..#..", "#......", "#......", "#......", ".......", "......."),
    // 0x73 's'
    make_glyph(5, ".......", ".......", ".......", ".###...", "#......", ".##....", "...#...", "###....", ".......", "......."),
    // 0x74 't'
    make_glyph(4, ".......", ".#.....", ".#.....", "###....", ".#.....", ".#.....", ".#.....", "..#....", ".......", "......."),
    // 0x75 'u'
    make_glyph(6, ".......", ".......", ".......", "#...#..", "#...#..", "#...#..", "#...#..", ".####..", ".......", "......."),
    // 0x76 'v'
    make_glyph(6, ".......", ".......", ".......", "#...#..", "#...#..", ".#.#...", ".#.#...", "..#....", ".......", "......."),
    // 0x77 'w'
    make_glyph(8, ".......", ".......", ".......", "#.....#", "#.....#", "#..#..#", ".#.#.#.", ".#...#.", ".......", "......."),
    // 0x78 'x'
    make_glyph(6, ".......", ".......", ".......", "#...#..", ".#.#...", "..#....", ".#.#...", "#...#..", ".......", "......."),
    // 0x79 'y'
    make_glyph(6, ".......", ".......", ".......", "#...#..", "#...#..", ".####..", "....#..", "....#..", ".###...", "......."),
    // 0x7A 'z'
    make_glyph(5, ".......", ".......", ".......", "####...", "...#...", "..#....", ".#.....", "####...", ".......", "......."),
    // 0x7B '{'
    make_glyph(4, ".......", "..#....", ".#.....", ".#.....", "#......", ".#.....", ".#.....", "..#....", ".......", "......."),
    // 0x7C '|'
    make_glyph(3, ".......", ".#.....", ".#.....", ".#.....", ".#.....", ".#.....", ".#.....", ".#.....", ".......", "......."),
    // 0x7D '}'
    make_glyph(4, ".......", ".#.....", "..#....", "..#....", "...#...", "..#....", "..#....", ".#.....", ".......", "......."),
    // 0x7E '~'
    make_glyph(6, ".......", ".......", ".......", ".#.#...", "#.#.#..", ".......", ".......", ".......", ".......", "......."),
}};

constexpr Glyph kEmDashGlyph = make_glyph(
    8, ".......", ".......", ".......", ".......", "#######", ".......", ".......", ".......", ".......", ".......");

constexpr Glyph kMidDotGlyph = make_glyph(
    4, ".......", ".......", ".......", ".......", ".#.....", ".......", ".......", ".......", ".......", ".......");

constexpr Glyph kDegreeGlyph = make_glyph(
    5, ".......", ".##....", "#..#...", ".##....", ".......", ".......", ".......", ".......", ".......", ".......");
// clang-format on

std::uint32_t next_utf8(std::string_view text, std::size_t& pos) noexcept {
    const unsigned char c0 = static_cast<unsigned char>(text[pos]);
    if (c0 < 0x80U) {
        ++pos;
        return c0;
    }
    if ((c0 & 0xE0U) == 0xC0U && pos + 1U < text.size()) {
        const unsigned char c1 = static_cast<unsigned char>(text[pos + 1U]);
        pos += 2U;
        return (static_cast<std::uint32_t>(c0 & 0x1FU) << 6U) |
               static_cast<std::uint32_t>(c1 & 0x3FU);
    }
    if ((c0 & 0xF0U) == 0xE0U && pos + 2U < text.size()) {
        const unsigned char c1 = static_cast<unsigned char>(text[pos + 1U]);
        const unsigned char c2 = static_cast<unsigned char>(text[pos + 2U]);
        pos += 3U;
        return (static_cast<std::uint32_t>(c0 & 0x0FU) << 12U) |
               (static_cast<std::uint32_t>(c1 & 0x3FU) << 6U) |
               static_cast<std::uint32_t>(c2 & 0x3FU);
    }
    ++pos;
    return '?';
}

const Glyph& lookup_glyph(std::uint32_t cp) noexcept {
    if (cp >= 0x20U && cp <= 0x7EU) {
        return kAsciiGlyphs[cp - 0x20U];
    }
    if (cp == kCodeEmDash) {
        return kEmDashGlyph;
    }
    if (cp == kCodeMidDot) {
        return kMidDotGlyph;
    }
    if (cp == kCodeDegree) {
        return kDegreeGlyph;
    }
    return kAsciiGlyphs['?' - 0x20U];
}

std::int32_t glyph_advance_px(const Glyph& g, std::int32_t target_h_px, bool bold) noexcept {
    const std::int32_t adv = (static_cast<std::int32_t>(g.advance) * target_h_px + 5) / 10;
    return adv + (bold ? std::max<std::int32_t>(1, target_h_px / 18) : 0);
}

void draw_glyph_px(Canvas& canvas,
                   std::int32_t px0,
                   std::int32_t py0,
                   std::int32_t target_h_px,
                   const Glyph& g,
                   Color color,
                   bool bold) noexcept {
    const std::int32_t bold_extra = bold ? std::max<std::int32_t>(1, target_h_px / 14) : 0;
    for (std::int32_t row = 0; row < 10; ++row) {
        const std::uint8_t bits = g.rows[row];
        if (bits == 0U) {
            continue;
        }
        const std::int32_t y_start = py0 + (row * target_h_px) / 10;
        const std::int32_t y_end = py0 + ((row + 1) * target_h_px) / 10;
        const std::int32_t h = std::max<std::int32_t>(1, y_end - y_start);

        for (std::int32_t col = 0; col < 7; ++col) {
            if ((bits & static_cast<std::uint8_t>(1U << (6 - col))) == 0U) {
                continue;
            }
            const std::int32_t x_start = px0 + (col * target_h_px) / 10;
            const std::int32_t x_end = px0 + ((col + 1) * target_h_px) / 10;
            const std::int32_t w = std::max<std::int32_t>(1, x_end - x_start) + bold_extra;
            canvas.fill_rect_px(x_start, y_start, w, h, color);
        }
    }
}

std::int32_t measure_text_pixels(std::string_view text, std::int32_t height_px, bool bold) noexcept {
    std::int32_t width = 0;
    std::size_t pos = 0;
    while (pos < text.size()) {
        width += glyph_advance_px(lookup_glyph(next_utf8(text, pos)), height_px, bold);
    }
    return width;
}

std::int32_t text_height_pixels(const Canvas& canvas, std::int32_t y, std::int32_t height) noexcept {
    return std::max(10, canvas.scale_y(y + height) - canvas.scale_y(y));
}

}  // namespace

std::int32_t measure_text_width(std::string_view text,
                                  std::int32_t font_height_logical,
                                  bool bold) noexcept {
    if (text.empty() || font_height_logical <= 0) {
        return 0;
    }
    // Compute in reference 2x (720p) pixels then convert back to logical units so measurement matches draw.
    return (measure_text_pixels(text, std::max(10, font_height_logical * 2), bold) + 1) / 2;
}

void draw_text(Canvas& canvas,
               std::int32_t logical_x,
               std::int32_t logical_y,
               std::string_view text,
               std::int32_t font_height_logical,
               Color color,
               bool bold) noexcept {
    if (text.empty() || font_height_logical <= 0 || canvas.width_px() <= 0 ||
        canvas.height_px() <= 0) {
        return;
    }

    std::int32_t cursor_x = canvas.scale_x(logical_x);
    const std::int32_t py0 = canvas.scale_y(logical_y);
    const std::int32_t target_h_px =
        text_height_pixels(canvas, logical_y, font_height_logical);

    std::size_t pos = 0U;
    while (pos < text.size()) {
        const std::uint32_t cp = next_utf8(text, pos);
        const Glyph& g = lookup_glyph(cp);
        draw_glyph_px(canvas, cursor_x, py0, target_h_px, g, color, bold);
        cursor_x += glyph_advance_px(g, target_h_px, bold);
    }
}

void draw_text_clipped(Canvas& canvas,
                       std::int32_t logical_x,
                       std::int32_t logical_y,
                       std::int32_t max_width_logical,
                       std::string_view text,
                       std::int32_t font_height_logical,
                       Color color,
                       bool bold) {
    if (max_width_logical <= 0 || font_height_logical <= 0 || text.empty()) {
        return;
    }
    const auto available_px = canvas.scale_x(logical_x + max_width_logical) - canvas.scale_x(logical_x);
    const auto height_px = text_height_pixels(canvas, logical_y, font_height_logical);
    if (measure_text_pixels(text, height_px, bold) <= available_px) {
        draw_text(canvas, logical_x, logical_y, text, font_height_logical, color, bold);
        return;
    }

    const std::int32_t ellipsis_w = measure_text_pixels("...", height_px, bold);
    if (ellipsis_w >= available_px) {
        return;
    }

    std::size_t pos = 0U;
    std::size_t fitting_bytes = 0U;
    auto width = ellipsis_w;
    while (pos < text.size()) {
        width += glyph_advance_px(lookup_glyph(next_utf8(text, pos)), height_px, bold);
        if (width > available_px) break;
        fitting_bytes = pos;
    }
    const std::string truncated = std::string(text.substr(0, fitting_bytes)) + "...";
    draw_text(canvas, logical_x, logical_y, truncated, font_height_logical, color, bold);
}

void draw_text_centered(Canvas& canvas,
                        std::int32_t logical_x,
                        std::int32_t logical_y,
                        std::int32_t width_logical,
                        std::string_view text,
                        std::int32_t font_height_logical,
                        Color color,
                        bool bold) noexcept {
    if (font_height_logical <= 0 || canvas.width_px() <= 0 || canvas.height_px() <= 0) return;
    const auto left_px = canvas.scale_x(logical_x);
    const auto width_px = canvas.scale_x(logical_x + width_logical) - left_px;
    const auto height_px = text_height_pixels(canvas, logical_y, font_height_logical);
    const auto text_px = measure_text_pixels(text, height_px, bold);
    auto cursor_x = left_px + std::max(0, (width_px - text_px) / 2);
    const auto y_px = canvas.scale_y(logical_y);
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto& glyph = lookup_glyph(next_utf8(text, pos));
        draw_glyph_px(canvas, cursor_x, y_px, height_px, glyph, color, bold);
        cursor_x += glyph_advance_px(glyph, height_px, bold);
    }
}

}  // namespace kaibench::ui
