#include "test_runner.hpp"

#include "i18n/language.hpp"
#include "i18n/strings.hpp"
#include "ui/font_select.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace {

using namespace kaibench::i18n;
using kaibench::ui::FontSlot;

constexpr Language kAllLanguages[] = {
    Language::En, Language::ZhHans, Language::ZhHant, Language::Ja, Language::Ko,
    Language::Fr, Language::De,     Language::It,     Language::Es, Language::Nl,
    Language::Pt, Language::Ru,     Language::Pl,     Language::Th,
};

static_assert(sizeof(kAllLanguages) / sizeof(kAllLanguages[0]) == kLanguageCount);

std::string placeholders(const std::string& text) {
    std::vector<std::string> found;
    for (std::size_t i = 0; i + 2U < text.size(); ++i) {
        if (text[i] == '{' && text[i + 1U] >= '0' && text[i + 1U] <= '9' && text[i + 2U] == '}') {
            found.push_back(text.substr(i, 3U));
        }
    }
    std::sort(found.begin(), found.end());
    std::string joined;
    for (const auto& token : found) joined += token;
    return joined;
}

KB_TEST(language_codes_pack_like_horizon_and_map_to_ui_languages) {
    KB_EXPECT_EQ(pack_language_code("ja"), LanguageCode{0x616AU});
    KB_EXPECT_EQ(pack_language_code("en-US"), LanguageCode{0x000053552D6E65ULL});
    KB_EXPECT_EQ(pack_language_code(""), LanguageCode{0U});
    KB_EXPECT_EQ(pack_language_code("toolongtag"), LanguageCode{0U});
    KB_EXPECT_EQ(pack_language_code("a b"), LanguageCode{0U});

    struct Case {
        const char* tag;
        Language expected;
    };
    const Case cases[] = {
        {"en-US", Language::En},    {"en-GB", Language::En},    {"ja", Language::Ja},
        {"zh-Hans", Language::ZhHans}, {"zh-CN", Language::ZhHans},
        {"zh-Hant", Language::ZhHant}, {"zh-TW", Language::ZhHant},
        {"ko", Language::Ko},       {"fr", Language::Fr},       {"fr-CA", Language::Fr},
        {"de", Language::De},       {"it", Language::It},       {"es", Language::Es},
        {"es-419", Language::Es},   {"nl", Language::Nl},       {"pt", Language::Pt},
        {"pt-BR", Language::Pt},    {"ru", Language::Ru},       {"pl", Language::Pl},
        {"th", Language::Th},
    };
    for (const auto& c : cases) {
        KB_EXPECT_EQ(language_from_code(pack_language_code(c.tag)), c.expected);
    }
}

KB_TEST(unknown_language_codes_fall_back_to_english) {
    KB_EXPECT_EQ(language_from_code(pack_language_code("sv")), Language::En);
    KB_EXPECT_EQ(language_from_code(pack_language_code("zh")), Language::En);
    KB_EXPECT_EQ(language_from_code(0U), Language::En);
    KB_EXPECT_EQ(language_from_code(0xFFFFFFFFFFFFFFFFULL), Language::En);
}

KB_TEST(every_string_exists_in_every_language_with_matching_placeholders) {
    for (std::size_t i = 0; i < kStringCount; ++i) {
        const auto id = static_cast<Str>(i);
        const std::string english = tr(Language::En, id);
        KB_EXPECT_FALSE(english.empty());
        for (const Language lang : kAllLanguages) {
            const char* text = tr(lang, id);
            if (text == nullptr || text[0] == '\0') {
                throw std::runtime_error("empty string id " + std::to_string(i) + " lang " +
                                         language_tag(lang));
            }
            if (placeholders(text) != placeholders(english)) {
                throw std::runtime_error("placeholder mismatch id " + std::to_string(i) + " lang " +
                                         language_tag(lang));
            }
        }
    }
}

KB_TEST(translations_are_not_copies_of_the_english_text_for_cjk_and_thai) {
    // Page names are the only strings every script translates; CPU and GPU stay as brand terms.
    for (const Language lang : {Language::ZhHans, Language::ZhHant, Language::Ja, Language::Ko,
                                Language::Th}) {
        KB_EXPECT_TRUE(std::string(tr(lang, Str::PageHistory)) != tr(Language::En, Str::PageHistory));
    }
}

KB_TEST(tr_fmt_substitutes_positional_placeholders) {
    set_language(Language::En);
    KB_EXPECT_EQ(tr_fmt(Str::RunWarmup, {"1", "2"}), std::string("Warmup 1/2"));
    KB_EXPECT_EQ(tr_fmt(Str::NoticeSaved, {""}), std::string("Saved: "));
    set_language(Language::Ja);
    KB_EXPECT_EQ(tr_fmt(Str::HintRunSuite, {"CPU"}), std::string("CPUを実行"));
    set_language(Language::En);
}

KB_TEST(font_priority_puts_the_regional_face_first) {
    using kaibench::ui::font_priority;
    KB_EXPECT_EQ(font_priority(Language::ZhHans)[0], FontSlot::ChineseSimplified);
    KB_EXPECT_EQ(font_priority(Language::ZhHant)[0], FontSlot::ChineseTraditional);
    KB_EXPECT_EQ(font_priority(Language::Ko)[0], FontSlot::Korean);
    KB_EXPECT_EQ(font_priority(Language::Ja)[0], FontSlot::Standard);
    KB_EXPECT_EQ(font_priority(Language::En)[0], FontSlot::Standard);
    for (const Language lang : kAllLanguages) {
        auto order = font_priority(lang);
        std::sort(order.begin(), order.end());
        KB_EXPECT_TRUE(std::adjacent_find(order.begin(), order.end()) == order.end());
    }
}

KB_TEST(font_slot_selection_follows_priority_and_glyph_coverage) {
    using kaibench::ui::select_font_slot;
    const auto has_all = [](FontSlot, std::uint32_t) { return true; };
    KB_EXPECT_EQ(select_font_slot(0x4E2DU, Language::ZhHans, has_all), std::optional{FontSlot::ChineseSimplified});
    KB_EXPECT_EQ(select_font_slot(0x4E2DU, Language::ZhHant, has_all), std::optional{FontSlot::ChineseTraditional});
    KB_EXPECT_EQ(select_font_slot(0x4E2DU, Language::Ja, has_all), std::optional{FontSlot::Standard});

    // Only the Thai face covers Thai; Latin letters stay on the Standard face.
    const auto thai_only = [](FontSlot slot, std::uint32_t cp) {
        return slot == FontSlot::Thai ? cp >= 0x0E00U && cp <= 0x0E7FU : cp < 0x0E00U;
    };
    KB_EXPECT_EQ(select_font_slot(0x0E01U, Language::Th, thai_only), std::optional{FontSlot::Thai});
    KB_EXPECT_EQ(select_font_slot('A', Language::Th, thai_only), std::optional{FontSlot::Standard});

    // Hangul that the Korean face lacks falls through to a later face.
    const auto no_korean = [](FontSlot slot, std::uint32_t) { return slot == FontSlot::ChineseSimplified; };
    KB_EXPECT_EQ(select_font_slot(0xAC00U, Language::Ko, no_korean), std::optional{FontSlot::ChineseSimplified});

    const auto none = [](FontSlot, std::uint32_t) { return false; };
    KB_EXPECT_TRUE(!select_font_slot('A', Language::En, none).has_value());
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
