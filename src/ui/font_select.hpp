#pragma once

#include "i18n/language.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>

namespace kaibench::ui {

/// Horizon shared fonts (plGetSharedFontByType) plus an embedded Thai face.
enum class FontSlot : std::uint8_t {
    Standard,
    ChineseSimplified,
    ExtChineseSimplified,
    ChineseTraditional,
    Korean,
    Thai,
};

inline constexpr std::size_t kFontSlotCount = 6U;

/// Slots in the order they are tried for a language; the first slot with the glyph wins.
[[nodiscard]] const std::array<FontSlot, kFontSlotCount>& font_priority(i18n::Language lang) noexcept;

using GlyphCheck = std::function<bool(FontSlot, std::uint32_t)>;

/// First slot in the language's priority order that has the codepoint, or nullopt if none does.
[[nodiscard]] std::optional<FontSlot> select_font_slot(std::uint32_t codepoint,
                                                       i18n::Language lang,
                                                       const GlyphCheck& has_glyph);

}  // namespace kaibench::ui
