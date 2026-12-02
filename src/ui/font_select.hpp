#pragma once

#include "i18n/language.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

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

/// Decodes one UTF-8 codepoint and advances pos; invalid or truncated sequences yield U+FFFD
/// and advance by 1 byte.
[[nodiscard]] std::uint32_t next_utf8(std::string_view text, std::size_t& pos) noexcept;

/// True for Latin and Thai combining marks that should stay on the preceding glyph's font slot.
[[nodiscard]] bool is_combining_mark(std::uint32_t codepoint) noexcept;

/// Slots in the order they are tried for a language; the first slot with the glyph wins.
[[nodiscard]] const std::array<FontSlot, kFontSlotCount>& font_priority(i18n::Language lang) noexcept;

using GlyphCheck = std::function<bool(FontSlot, std::uint32_t)>;

/// First slot in the language's priority order that has the codepoint, or nullopt if none does.
/// Combining marks stay on active_slot when active_slot has the glyph.
[[nodiscard]] std::optional<FontSlot> select_font_slot(
    std::uint32_t codepoint,
    i18n::Language lang,
    const GlyphCheck& has_glyph,
    std::optional<FontSlot> active_slot = std::nullopt);

}  // namespace kaibench::ui
