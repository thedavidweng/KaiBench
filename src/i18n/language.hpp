#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace kaibench::i18n {

/// UI languages, matching the set KaiLocale supports (regional variants map onto these).
enum class Language : std::uint8_t {
    En,
    ZhHans,
    ZhHant,
    Ja,
    Ko,
    Fr,
    De,
    It,
    Es,
    Nl,
    Pt,
    Ru,
    Pl,
    Th,
};

inline constexpr std::size_t kLanguageCount = 14U;

/// Packed little-endian ASCII BCP 47 tag as returned by setGetLanguageCode (e.g. "ja" = 0x616A).
using LanguageCode = std::uint64_t;

/// Returns 0 for tags longer than 8 bytes or containing non-printable characters.
constexpr LanguageCode pack_language_code(std::string_view tag) noexcept {
    if (tag.empty() || tag.size() > 8U) {
        return 0U;
    }
    LanguageCode packed = 0U;
    for (std::size_t i = 0; i < tag.size(); ++i) {
        const auto ch = static_cast<unsigned char>(tag[i]);
        if (ch < 0x21U || ch > 0x7EU) {
            return 0U;
        }
        packed |= static_cast<LanguageCode>(ch) << (i * 8U);
    }
    return packed;
}

/// Unpacks a packed little-endian ASCII BCP 47 tag; returns empty for 0, invalid bytes, or
/// non-NUL bytes after a NUL terminator.
[[nodiscard]] std::string unpack_language_code(LanguageCode code);

/// Maps a console language code to a UI language; unknown codes select English.
[[nodiscard]] Language language_from_code(LanguageCode code) noexcept;

/// Canonical BCP 47 tag of a UI language (for example "zh-Hans").
[[nodiscard]] const char* language_tag(Language lang) noexcept;

/// Language used by tr() and the font priority order. Set once at startup, before worker threads run.
[[nodiscard]] Language current_language() noexcept;
void set_language(Language lang) noexcept;

}  // namespace kaibench::i18n
