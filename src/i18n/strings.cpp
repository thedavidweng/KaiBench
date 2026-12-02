#include "i18n/strings.hpp"

namespace kaibench::i18n {

namespace {

struct Row {
    const char* text[kLanguageCount];
};

// The macro lists every language by name, so a row with the wrong column count fails to compile.
constexpr Row kRows[] = {
#define KB_STR(id, en, zh_hans, zh_hant, ja, ko, fr, de, it, es, nl, pt, ru, pl, th) \
    {{en, zh_hans, zh_hant, ja, ko, fr, de, it, es, nl, pt, ru, pl, th}},
#include "i18n/string_table.def"
#undef KB_STR
};

static_assert(sizeof(kRows) / sizeof(kRows[0]) == kStringCount);

}  // namespace

const char* tr(Language lang, Str id) noexcept {
    const auto lang_index = static_cast<std::size_t>(lang);
    const auto str_index = static_cast<std::size_t>(id);
    if (str_index >= kStringCount) {
        return "";
    }
    return kRows[str_index].text[lang_index < kLanguageCount ? lang_index : 0U];
}

const char* tr(Str id) noexcept {
    return tr(current_language(), id);
}

std::string tr_fmt(Str id, std::initializer_list<std::string_view> args) {
    const std::string_view tmpl = tr(id);
    std::string out;
    out.reserve(tmpl.size() + 16U);
    for (std::size_t i = 0; i < tmpl.size(); ++i) {
        const bool is_placeholder = tmpl[i] == '{' && i + 2U < tmpl.size() && tmpl[i + 1U] >= '0' &&
                                    tmpl[i + 1U] <= '9' && tmpl[i + 2U] == '}';
        if (!is_placeholder) {
            out.push_back(tmpl[i]);
            continue;
        }
        const auto index = static_cast<std::size_t>(tmpl[i + 1U] - '0');
        if (index < args.size()) {
            out += *(args.begin() + static_cast<std::ptrdiff_t>(index));
        }
        i += 2U;
    }
    return out;
}

}  // namespace kaibench::i18n
