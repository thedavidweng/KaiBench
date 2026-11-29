#include "ui/font_select.hpp"

namespace kaibench::ui {

namespace {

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
                                         const GlyphCheck& has_glyph) {
    for (const FontSlot slot : font_priority(lang)) {
        if (has_glyph(slot, codepoint)) {
            return slot;
        }
    }
    return std::nullopt;
}

}  // namespace kaibench::ui
