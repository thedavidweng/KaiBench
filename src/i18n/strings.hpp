#pragma once

#include "i18n/language.hpp"

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>

namespace kaibench::i18n {

enum class Str : std::uint16_t {
#define KB_STR(id, en, zh_hans, zh_hant, ja, ko, fr, de, it, es, nl, pt, ru, pl, th) id,
#include "i18n/string_table.def"
#undef KB_STR
    Count,
};

inline constexpr std::size_t kStringCount = static_cast<std::size_t>(Str::Count);

/// UI string in the current language.
[[nodiscard]] const char* tr(Str id) noexcept;

/// UI string in an explicit language; used by tests.
[[nodiscard]] const char* tr(Language lang, Str id) noexcept;

/// Substitutes {0}, {1}, ... in the current-language string with args.
[[nodiscard]] std::string tr_fmt(Str id, std::initializer_list<std::string_view> args);

}  // namespace kaibench::i18n
