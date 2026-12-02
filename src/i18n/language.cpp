#include "i18n/language.hpp"

#include <atomic>

namespace kaibench::i18n {

namespace {

struct CodeMapping {
    LanguageCode code;
    Language lang;
};

// Switch 2 reports regional variants and the legacy Switch 1 tags zh-CN / zh-TW; none are
// mapped through SetLanguage enum indices, which differ between Switch 1 and Switch 2.
constexpr CodeMapping kMappings[] = {
    {pack_language_code("en"), Language::En},
    {pack_language_code("en-US"), Language::En},
    {pack_language_code("en-GB"), Language::En},
    {pack_language_code("zh-Hans"), Language::ZhHans},
    {pack_language_code("zh-CN"), Language::ZhHans},
    {pack_language_code("zh-Hant"), Language::ZhHant},
    {pack_language_code("zh-TW"), Language::ZhHant},
    {pack_language_code("ja"), Language::Ja},
    {pack_language_code("ko"), Language::Ko},
    {pack_language_code("fr"), Language::Fr},
    {pack_language_code("fr-CA"), Language::Fr},
    {pack_language_code("de"), Language::De},
    {pack_language_code("it"), Language::It},
    {pack_language_code("es"), Language::Es},
    {pack_language_code("es-419"), Language::Es},
    {pack_language_code("nl"), Language::Nl},
    {pack_language_code("pt"), Language::Pt},
    {pack_language_code("pt-BR"), Language::Pt},
    {pack_language_code("ru"), Language::Ru},
    {pack_language_code("pl"), Language::Pl},
    {pack_language_code("th"), Language::Th},
};

constexpr const char* kTags[kLanguageCount] = {
    "en", "zh-Hans", "zh-Hant", "ja", "ko", "fr", "de", "it", "es", "nl", "pt", "ru", "pl", "th",
};

std::atomic<Language> g_language{Language::En};

}  // namespace

std::string unpack_language_code(LanguageCode code) {
    if (code == 0U) {
        return {};
    }
    std::string out;
    out.reserve(8U);
    bool seen_nul = false;
    for (std::size_t i = 0; i < 8U; ++i) {
        const auto byte = static_cast<unsigned char>((code >> (i * 8U)) & 0xFFU);
        if (byte == 0U) {
            seen_nul = true;
            continue;
        }
        if (seen_nul || byte < 0x21U || byte > 0x7EU) {
            return {};
        }
        out.push_back(static_cast<char>(byte));
    }
    return out;
}

Language language_from_code(LanguageCode code) noexcept {
    for (const auto& mapping : kMappings) {
        if (mapping.code == code) {
            return mapping.lang;
        }
    }
    return Language::En;
}

const char* language_tag(Language lang) noexcept {
    const auto index = static_cast<std::size_t>(lang);
    return index < kLanguageCount ? kTags[index] : kTags[0];
}

Language current_language() noexcept {
    return g_language.load(std::memory_order_relaxed);
}

void set_language(Language lang) noexcept {
    g_language.store(lang, std::memory_order_relaxed);
}

}  // namespace kaibench::i18n
