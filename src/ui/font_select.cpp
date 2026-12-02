#include "ui/font_select.hpp"

namespace kaibench::ui {

namespace {

constexpr std::uint32_t kReplacementChar = 0xFFFDU;

bool is_continuation(unsigned char b) noexcept {
    return (b & 0xC0U) == 0x80U;
}

using Order = std::array<FontSlot, kFontSlotCount>;

// Han glyphs differ per region, so the shared font for the UI language goes first. Japanese
// uses the Standard face, which carries the Japanese glyph forms.
constexpr Order kDefault{FontSlot::Standard, FontSlot::Thai, FontSlot::ChineseSimplified,
                         FontSlot::ExtChineseSimplified, FontSlot::ChineseTraditional,
                         FontSlot::Korean};
constexpr Order kJapanese{FontSlot::Standard, FontSlot::ChineseSimplified,
                          FontSlot::ExtChineseSimplified, FontSlot::ChineseTraditional,
                          FontSlot::Korean, FontSlot::Thai};
constexpr Order kSimplified{FontSlot::ChineseSimplified, FontSlot::ExtChineseSimplified,
                            FontSlot::Standard, FontSlot::ChineseTraditional, FontSlot::Korean,
                            FontSlot::Thai};
constexpr Order kTraditional{FontSlot::ChineseTraditional, FontSlot::Standard,
                             FontSlot::ChineseSimplified, FontSlot::ExtChineseSimplified,
                             FontSlot::Korean, FontSlot::Thai};
constexpr Order kKorean{FontSlot::Korean, FontSlot::Standard, FontSlot::ChineseSimplified,
                        FontSlot::ExtChineseSimplified, FontSlot::ChineseTraditional,
                        FontSlot::Thai};

}  // namespace

std::uint32_t next_utf8(std::string_view text, std::size_t& pos) noexcept {
    if (pos >= text.size()) {
        return kReplacementChar;
    }
    const auto b0 = static_cast<unsigned char>(text[pos]);
    if (b0 < 0x80U) {
        ++pos;
        return b0;
    }
    if ((b0 & 0xE0U) == 0xC0U) {
        if (pos + 1U < text.size()) {
            const auto b1 = static_cast<unsigned char>(text[pos + 1U]);
            const std::uint32_t cp =
                (static_cast<std::uint32_t>(b0 & 0x1FU) << 6U) | (b1 & 0x3FU);
            if (is_continuation(b1) && cp >= 0x80U) {
                pos += 2U;
                return cp;
            }
        }
        ++pos;
        return kReplacementChar;
    }
    if ((b0 & 0xF0U) == 0xE0U) {
        if (pos + 2U < text.size()) {
            const auto b1 = static_cast<unsigned char>(text[pos + 1U]);
            const auto b2 = static_cast<unsigned char>(text[pos + 2U]);
            const std::uint32_t cp = (static_cast<std::uint32_t>(b0 & 0x0FU) << 12U) |
                                     (static_cast<std::uint32_t>(b1 & 0x3FU) << 6U) |
                                     (b2 & 0x3FU);
            if (is_continuation(b1) && is_continuation(b2) && cp >= 0x800U &&
                !(cp >= 0xD800U && cp <= 0xDFFFU)) {
                pos += 3U;
                return cp;
            }
        }
        ++pos;
        return kReplacementChar;
    }
    if ((b0 & 0xF8U) == 0xF0U) {
        if (pos + 3U < text.size()) {
            const auto b1 = static_cast<unsigned char>(text[pos + 1U]);
            const auto b2 = static_cast<unsigned char>(text[pos + 2U]);
            const auto b3 = static_cast<unsigned char>(text[pos + 3U]);
            const std::uint32_t cp = (static_cast<std::uint32_t>(b0 & 0x07U) << 18U) |
                                     (static_cast<std::uint32_t>(b1 & 0x3FU) << 12U) |
                                     (static_cast<std::uint32_t>(b2 & 0x3FU) << 6U) |
                                     (b3 & 0x3FU);
            if (is_continuation(b1) && is_continuation(b2) && is_continuation(b3) &&
                cp >= 0x10000U && cp <= 0x10FFFFU) {
                pos += 4U;
                return cp;
            }
        }
        ++pos;
        return kReplacementChar;
    }
    ++pos;
    return kReplacementChar;
}

bool is_combining_mark(std::uint32_t codepoint) noexcept {
    return (codepoint >= 0x0300U && codepoint <= 0x036FU) ||
           (codepoint >= 0x0E31U && codepoint <= 0x0E3AU) ||
           (codepoint >= 0x0E47U && codepoint <= 0x0E4EU);
}

const std::array<FontSlot, kFontSlotCount>& font_priority(i18n::Language lang) noexcept {
    switch (lang) {
        case i18n::Language::Ja:
            return kJapanese;
        case i18n::Language::ZhHans:
            return kSimplified;
        case i18n::Language::ZhHant:
            return kTraditional;
        case i18n::Language::Ko:
            return kKorean;
        default:
            return kDefault;
    }
}

std::optional<FontSlot> select_font_slot(std::uint32_t codepoint,
                                         i18n::Language lang,
                                         const GlyphCheck& has_glyph,
                                         std::optional<FontSlot> active_slot) {
    if (active_slot.has_value() && is_combining_mark(codepoint) &&
        has_glyph(*active_slot, codepoint)) {
        return active_slot;
    }
    for (const FontSlot slot : font_priority(lang)) {
        if (has_glyph(slot, codepoint)) {
            return slot;
        }
    }
    return std::nullopt;
}

}  // namespace kaibench::ui
