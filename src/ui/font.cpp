#include "ui/font.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(KAIBENCH_HAS_FREETYPE) && KAIBENCH_HAS_FREETYPE
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#endif

#if defined(__SWITCH2__)
#include <switch.h>
#endif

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
    if ((c0 & 0xF8U) == 0xF0U && pos + 3U < text.size()) {
        const unsigned char c1 = static_cast<unsigned char>(text[pos + 1U]);
        const unsigned char c2 = static_cast<unsigned char>(text[pos + 2U]);
        const unsigned char c3 = static_cast<unsigned char>(text[pos + 3U]);
        pos += 4U;
        return (static_cast<std::uint32_t>(c0 & 0x07U) << 18U) |
               (static_cast<std::uint32_t>(c1 & 0x3FU) << 12U) |
               (static_cast<std::uint32_t>(c2 & 0x3FU) << 6U) |
               static_cast<std::uint32_t>(c3 & 0x3FU);
    }
    ++pos;
    return '?';
}

const Glyph& lookup_bitmap_glyph(std::uint32_t cp) noexcept {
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

std::int32_t bitmap_glyph_advance_px(const Glyph& g, std::int32_t target_h_px, bool bold) noexcept {
    const std::int32_t adv = (static_cast<std::int32_t>(g.advance) * target_h_px + 5) / 10;
    return adv + (bold ? std::max<std::int32_t>(1, target_h_px / 18) : 0);
}

void draw_bitmap_glyph_px(Canvas& canvas,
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

#if defined(KAIBENCH_HAS_FREETYPE) && KAIBENCH_HAS_FREETYPE

struct CachedGlyph {
    std::int32_t left{0};
    std::int32_t top{0};
    std::int32_t width{0};
    std::int32_t height{0};
    std::int32_t advance_px{0};
    std::vector<std::uint8_t> alpha{};
};

struct GlyphKey {
    std::uint32_t cp;
    std::int32_t px_size;
    bool bold;
    bool operator==(const GlyphKey& o) const noexcept {
        return cp == o.cp && px_size == o.px_size && bold == o.bold;
    }
};

struct GlyphKeyHash {
    std::size_t operator()(const GlyphKey& k) const noexcept {
        return (static_cast<std::size_t>(k.cp) * 1315423911ULL) ^
               (static_cast<std::size_t>(k.px_size) << 1U) ^
               static_cast<std::size_t>(k.bold ? 1U : 0U);
    }
};

struct FreeTypeFontState {
    bool initialized{false};
    bool active{false};
    bool shared_font_loaded{false};
    bool pl_initialized{false};
    std::uint32_t pl_init_rc{0};
    std::uint32_t pl_font_rc{0};
    std::string backend_name{"bitmap_7x10"};
    std::string face_name{};

    FT_Library ft_lib{nullptr};
    FT_Face regular_face{nullptr};
    FT_Face bold_face{nullptr};
    FT_Face ext_face{nullptr};

    std::unordered_map<GlyphKey, CachedGlyph, GlyphKeyHash> cache{};
    std::unordered_map<std::uint64_t, std::int32_t> tabular_digit_adv{};

    ~FreeTypeFontState() { shutdown(); }

    void shutdown() noexcept {
        cache.clear();
        tabular_digit_adv.clear();
        if (ext_face != nullptr) {
            FT_Done_Face(ext_face);
            ext_face = nullptr;
        }
        if (bold_face != nullptr) {
            FT_Done_Face(bold_face);
            bold_face = nullptr;
        }
        if (regular_face != nullptr) {
            FT_Done_Face(regular_face);
            regular_face = nullptr;
        }
        if (ft_lib != nullptr) {
            FT_Done_FreeType(ft_lib);
            ft_lib = nullptr;
        }
#if defined(__SWITCH2__)
        if (pl_initialized) {
            plExit();
            pl_initialized = false;
        }
#endif
        active = false;
        shared_font_loaded = false;
        initialized = false;
        backend_name = "bitmap_7x10";
        face_name.clear();
    }

    bool init() noexcept {
        if (initialized) {
            return active;
        }
        initialized = true;

        if (const char* force_bmp = std::getenv("KAIBENCH_FORCE_BITMAP_FONT")) {
            if (force_bmp[0] == '1') {
                backend_name = "bitmap_7x10 (forced)";
                active = false;
                return false;
            }
        }

        if (FT_Init_FreeType(&ft_lib) != 0 || ft_lib == nullptr) {
            backend_name = "bitmap_7x10 (FT_Init failed)";
            active = false;
            return false;
        }

#if defined(__SWITCH2__)
        const Result pl_rc = plInitialize(PlServiceType_User);
        pl_init_rc = static_cast<std::uint32_t>(pl_rc);
        if (R_SUCCEEDED(pl_rc)) {
            pl_initialized = true;
            PlFontData std_data{};
            const Result font_rc = plGetSharedFontByType(&std_data, PlSharedFontType_Standard);
            pl_font_rc = static_cast<std::uint32_t>(font_rc);
            if (R_SUCCEEDED(font_rc) && std_data.address != nullptr && std_data.size > 0) {
                if (FT_New_Memory_Face(ft_lib,
                                       static_cast<const FT_Byte*>(std_data.address),
                                       static_cast<FT_Long>(std_data.size),
                                       0,
                                       &regular_face) == 0 &&
                    regular_face != nullptr) {
                    shared_font_loaded = true;
                    active = true;
                    backend_name = "pl:u + switch-freetype";
                    face_name = regular_face->family_name ? regular_face->family_name : "Standard";
                }
            }
            PlFontData ext_data{};
            if (R_SUCCEEDED(plGetSharedFontByType(&ext_data, PlSharedFontType_NintendoExt)) &&
                ext_data.address != nullptr && ext_data.size > 0) {
                FT_New_Memory_Face(ft_lib,
                                   static_cast<const FT_Byte*>(ext_data.address),
                                   static_cast<FT_Long>(ext_data.size),
                                   0,
                                   &ext_face);
            }
        }
#else
        struct HostFontCandidate {
            const char* regular;
            const char* bold;
        };
        static constexpr HostFontCandidate kCandidates[] = {
            {"/System/Library/Fonts/Supplemental/Arial.ttf",
             "/System/Library/Fonts/Supplemental/Arial Bold.ttf"},
            {"/System/Library/Fonts/Helvetica.ttc", nullptr},
            {"/System/Library/Fonts/SFNS.ttf", nullptr},
            {"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
             "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"},
            {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
             "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"},
            {"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
             "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf"},
        };

        auto try_load_path = [&](const char* reg_path, const char* bold_path) -> bool {
            if (reg_path == nullptr || reg_path[0] == '\0') {
                return false;
            }
            if (FT_New_Face(ft_lib, reg_path, 0, &regular_face) != 0 || regular_face == nullptr) {
                regular_face = nullptr;
                return false;
            }
            if (bold_path != nullptr) {
                if (FT_New_Face(ft_lib, bold_path, 0, &bold_face) != 0) {
                    bold_face = nullptr;
                }
            }
            active = true;
            face_name = regular_face->family_name ? regular_face->family_name : reg_path;
            backend_name = "freetype (host: " + face_name + ")";
            return true;
        };

        if (const char* env_font = std::getenv("KAIBENCH_FONT_PATH")) {
            try_load_path(env_font, nullptr);
        }
        if (!active) {
            for (const auto& c : kCandidates) {
                if (try_load_path(c.regular, c.bold)) {
                    break;
                }
            }
        }
#endif

        if (!active) {
            FT_Done_FreeType(ft_lib);
            ft_lib = nullptr;
#if defined(__SWITCH2__)
            if (pl_initialized) {
                plExit();
                pl_initialized = false;
            }
#endif
            backend_name = "bitmap_7x10 (no face)";
            return false;
        }
        return true;
    }

    std::int32_t get_tabular_digit_advance(std::int32_t px_size, bool bold) {
        const std::uint64_t key =
            (static_cast<std::uint64_t>(static_cast<std::uint32_t>(px_size)) << 1U) |
            static_cast<std::uint64_t>(bold ? 1U : 0U);
        auto it = tabular_digit_adv.find(key);
        if (it != tabular_digit_adv.end()) {
            return it->second;
        }
        std::int32_t max_adv = 0;
        for (std::uint32_t d = '0'; d <= '9'; ++d) {
            const CachedGlyph* g = get_glyph(d, px_size, bold, /*apply_tabular=*/false);
            if (g != nullptr) {
                max_adv = std::max(max_adv, g->advance_px);
            }
        }
        tabular_digit_adv.emplace(key, max_adv);
        return max_adv;
    }

    const CachedGlyph* get_glyph(std::uint32_t cp,
                                 std::int32_t px_size,
                                 bool bold,
                                 bool apply_tabular = true) {
        if (!active || regular_face == nullptr || px_size <= 0) {
            return nullptr;
        }
        const GlyphKey key{cp, px_size, bold};
        if (auto it = cache.find(key); it != cache.end()) {
            return &it->second;
        }
        if (cache.size() >= 2048U) {
            cache.clear();
        }

        FT_Face face = (bold && bold_face != nullptr) ? bold_face : regular_face;
        bool need_synth_bold = (bold && bold_face == nullptr);
        FT_UInt glyph_index = FT_Get_Char_Index(face, cp);
        if (glyph_index == 0U && ext_face != nullptr) {
            const FT_UInt ext_idx = FT_Get_Char_Index(ext_face, cp);
            if (ext_idx != 0U) {
                face = ext_face;
                glyph_index = ext_idx;
            }
        }
        if (glyph_index == 0U) {
            glyph_index = FT_Get_Char_Index(face, '?');
        }

        if (FT_Set_Pixel_Sizes(face, 0U, static_cast<FT_UInt>(px_size)) != 0) {
            return nullptr;
        }
        if (FT_Load_Glyph(face, glyph_index, FT_LOAD_DEFAULT | FT_LOAD_NO_BITMAP) != 0) {
            return nullptr;
        }
        if (need_synth_bold && face->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
            const FT_Pos strength = std::max<FT_Pos>(24, (static_cast<FT_Pos>(px_size) * 64) / 28);
            FT_Outline_Embolden(&face->glyph->outline, strength);
        }
        if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) != 0) {
            return nullptr;
        }

        const FT_GlyphSlot slot = face->glyph;
        CachedGlyph cg{};
        cg.left = slot->bitmap_left;
        cg.top = slot->bitmap_top;
        cg.width = static_cast<std::int32_t>(slot->bitmap.width);
        cg.height = static_cast<std::int32_t>(slot->bitmap.rows);
        cg.advance_px = static_cast<std::int32_t>((slot->advance.x + 32) >> 6);
        if (cg.width > 0 && cg.height > 0 && slot->bitmap.buffer != nullptr &&
            slot->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY) {
            cg.alpha.resize(static_cast<std::size_t>(cg.width) * static_cast<std::size_t>(cg.height));
            for (std::int32_t r = 0; r < cg.height; ++r) {
                const std::uint8_t* src_row =
                    slot->bitmap.buffer + static_cast<std::size_t>(r) * static_cast<std::size_t>(slot->bitmap.pitch);
                std::uint8_t* dst_row =
                    cg.alpha.data() + static_cast<std::size_t>(r) * static_cast<std::size_t>(cg.width);
                std::memcpy(dst_row, src_row, static_cast<std::size_t>(cg.width));
            }
        }

        if (apply_tabular && cp >= '0' && cp <= '9') {
            const std::int32_t tab_adv = get_tabular_digit_advance(px_size, bold);
            if (tab_adv > cg.advance_px) {
                cg.left += (tab_adv - cg.advance_px) / 2;
                cg.advance_px = tab_adv;
            }
        }

        auto [ins_it, ok] = cache.emplace(key, std::move(cg));
        (void)ok;
        return &ins_it->second;
    }
};

FreeTypeFontState& ft_state() noexcept {
    static FreeTypeFontState state;
    return state;
}

#endif  // KAIBENCH_HAS_FREETYPE

std::int32_t text_height_pixels(const Canvas& canvas, std::int32_t y, std::int32_t height) noexcept {
    return std::max(10, canvas.scale_y(y + height) - canvas.scale_y(y));
}

std::int32_t measure_text_pixels_impl(std::string_view text,
                                      std::int32_t height_px,
                                      bool bold) noexcept {
#if defined(KAIBENCH_HAS_FREETYPE) && KAIBENCH_HAS_FREETYPE
    auto& ft = ft_state();
    if (!ft.initialized) {
        ft.init();
    }
    if (ft.active) {
        std::int32_t width = 0;
        std::size_t pos = 0;
        while (pos < text.size()) {
            const std::uint32_t cp = next_utf8(text, pos);
            if (const CachedGlyph* g = ft.get_glyph(cp, height_px, bold)) {
                width += g->advance_px;
            }
        }
        return width;
    }
#endif
    std::int32_t width = 0;
    std::size_t pos = 0;
    while (pos < text.size()) {
        width += bitmap_glyph_advance_px(lookup_bitmap_glyph(next_utf8(text, pos)), height_px, bold);
    }
    return width;
}

void draw_text_pixels_impl(Canvas& canvas,
                           std::int32_t px_start,
                           std::int32_t py0,
                           std::int32_t target_h_px,
                           std::string_view text,
                           Color color,
                           bool bold) noexcept {
#if defined(KAIBENCH_HAS_FREETYPE) && KAIBENCH_HAS_FREETYPE
    auto& ft = ft_state();
    if (!ft.initialized) {
        ft.init();
    }
    if (ft.active) {
        const std::int32_t baseline_y = py0 + (target_h_px * 82 + 50) / 100;
        std::int32_t pen_x = px_start;
        std::size_t pos = 0U;
        while (pos < text.size()) {
            const std::uint32_t cp = next_utf8(text, pos);
            const CachedGlyph* g = ft.get_glyph(cp, target_h_px, bold);
            if (g == nullptr) {
                continue;
            }
            const std::int32_t gx0 = pen_x + g->left;
            const std::int32_t gy0 = baseline_y - g->top;
            for (std::int32_t r = 0; r < g->height; ++r) {
                const std::uint8_t* row =
                    g->alpha.data() + static_cast<std::size_t>(r) * static_cast<std::size_t>(g->width);
                for (std::int32_t c = 0; c < g->width; ++c) {
                    const std::uint8_t cov = row[c];
                    if (cov != 0U) {
                        canvas.blend_pixel_px(gx0 + c, gy0 + r, color, cov);
                    }
                }
            }
            pen_x += g->advance_px;
        }
        return;
    }
#endif
    std::int32_t cursor_x = px_start;
    std::size_t pos = 0U;
    while (pos < text.size()) {
        const Glyph& g = lookup_bitmap_glyph(next_utf8(text, pos));
        draw_bitmap_glyph_px(canvas, cursor_x, py0, target_h_px, g, color, bold);
        cursor_x += bitmap_glyph_advance_px(g, target_h_px, bold);
    }
}

}  // namespace

bool init_platform_fonts() noexcept {
#if defined(KAIBENCH_HAS_FREETYPE) && KAIBENCH_HAS_FREETYPE
    return ft_state().init();
#else
    return false;
#endif
}

void shutdown_platform_fonts() noexcept {
#if defined(KAIBENCH_HAS_FREETYPE) && KAIBENCH_HAS_FREETYPE
    ft_state().shutdown();
#endif
}

FontBackendStatus font_backend_status() noexcept {
#if defined(KAIBENCH_HAS_FREETYPE) && KAIBENCH_HAS_FREETYPE
    auto& ft = ft_state();
    if (!ft.initialized) {
        ft.init();
    }
    return FontBackendStatus{
        ft.active,
        ft.shared_font_loaded,
        ft.pl_init_rc,
        ft.pl_font_rc,
        ft.backend_name,
        ft.face_name,
    };
#else
    return FontBackendStatus{};
#endif
}

std::int32_t measure_text_width(const Canvas& canvas,
                                  std::string_view text,
                                  std::int32_t font_height_logical,
                                  bool bold) noexcept {
    if (text.empty() || font_height_logical <= 0 || canvas.width_px() <= 0 ||
        canvas.height_px() <= 0) {
        return 0;
    }
    const std::int32_t height_px = text_height_pixels(canvas, 0, font_height_logical);
    const std::int32_t px_w = measure_text_pixels_impl(text, height_px, bold);
    return (px_w * Canvas::kLogicalWidth + canvas.width_px() - 1) / canvas.width_px();
}

std::int32_t measure_text_width(std::string_view text,
                                  std::int32_t font_height_logical,
                                  bool bold) noexcept {
    if (text.empty() || font_height_logical <= 0) {
        return 0;
    }
    return (measure_text_pixels_impl(text, std::max(10, font_height_logical * 2), bold) + 1) / 2;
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
    const std::int32_t px0 = canvas.scale_x(logical_x);
    const std::int32_t py0 = canvas.scale_y(logical_y);
    const std::int32_t target_h_px = text_height_pixels(canvas, logical_y, font_height_logical);
    draw_text_pixels_impl(canvas, px0, py0, target_h_px, text, color, bold);
}

void draw_text_clipped(Canvas& canvas,
                       std::int32_t logical_x,
                       std::int32_t logical_y,
                       std::int32_t max_width_logical,
                       std::string_view text,
                       std::int32_t font_height_logical,
                       Color color,
                       bool bold) {
    if (max_width_logical <= 0 || font_height_logical <= 0 || text.empty() ||
        canvas.width_px() <= 0 || canvas.height_px() <= 0) {
        return;
    }
    const auto available_px =
        canvas.scale_x(logical_x + max_width_logical) - canvas.scale_x(logical_x);
    const auto height_px = text_height_pixels(canvas, logical_y, font_height_logical);
    if (measure_text_pixels_impl(text, height_px, bold) <= available_px) {
        draw_text(canvas, logical_x, logical_y, text, font_height_logical, color, bold);
        return;
    }

    const std::int32_t ellipsis_w = measure_text_pixels_impl("...", height_px, bold);
    if (ellipsis_w >= available_px) {
        return;
    }

    std::size_t pos = 0U;
    std::size_t fitting_bytes = 0U;
    std::string prefix;
    while (pos < text.size()) {
        next_utf8(text, pos);
        prefix.assign(text.data(), pos);
        const std::int32_t w = measure_text_pixels_impl(prefix, height_px, bold);
        if (w + ellipsis_w > available_px) {
            break;
        }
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
    if (text.empty() || font_height_logical <= 0 || canvas.width_px() <= 0 ||
        canvas.height_px() <= 0) {
        return;
    }
    const auto left_px = canvas.scale_x(logical_x);
    const auto width_px = canvas.scale_x(logical_x + width_logical) - left_px;
    const auto height_px = text_height_pixels(canvas, logical_y, font_height_logical);
    const auto text_px = measure_text_pixels_impl(text, height_px, bold);
    const auto px0 = left_px + std::max<std::int32_t>(0, (width_px - text_px) / 2);
    const auto py0 = canvas.scale_y(logical_y);
    draw_text_pixels_impl(canvas, px0, py0, height_px, text, color, bold);
}

void draw_text_right(Canvas& canvas,
                     std::int32_t logical_right_x,
                     std::int32_t logical_y,
                     std::string_view text,
                     std::int32_t font_height_logical,
                     Color color,
                     bool bold) noexcept {
    if (text.empty() || font_height_logical <= 0 || canvas.width_px() <= 0 ||
        canvas.height_px() <= 0) {
        return;
    }
    const auto right_px = canvas.scale_x(logical_right_x);
    const auto height_px = text_height_pixels(canvas, logical_y, font_height_logical);
    const auto text_px = measure_text_pixels_impl(text, height_px, bold);
    const auto px0 = std::max<std::int32_t>(0, right_px - text_px);
    const auto py0 = canvas.scale_y(logical_y);
    draw_text_pixels_impl(canvas, px0, py0, height_px, text, color, bold);
}

}  // namespace kaibench::ui
