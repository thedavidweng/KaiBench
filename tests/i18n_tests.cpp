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

KB_TEST(unpack_language_code_round_trips_and_rejects_invalid_packets) {
    KB_EXPECT_EQ(unpack_language_code(pack_language_code("en")), std::string("en"));
    KB_EXPECT_EQ(unpack_language_code(pack_language_code("en-US")), std::string("en-US"));
    KB_EXPECT_EQ(unpack_language_code(pack_language_code("zh-Hans")), std::string("zh-Hans"));
    KB_EXPECT_EQ(unpack_language_code(pack_language_code("zh-Hant")), std::string("zh-Hant"));
    KB_EXPECT_EQ(unpack_language_code(pack_language_code("ja")), std::string("ja"));
    KB_EXPECT_EQ(language_from_code(pack_language_code("en")), Language::En);

    KB_EXPECT_EQ(unpack_language_code(0U), std::string{});
    // Non-NUL byte after an embedded NUL terminator must be rejected.
    const LanguageCode trailing_garbage =
        static_cast<LanguageCode>('e') | (static_cast<LanguageCode>('n') << 8U) |
        (static_cast<LanguageCode>('x') << 24U);
    KB_EXPECT_EQ(unpack_language_code(trailing_garbage), std::string{});
    // Space (0x20) or DEL (0x7F) or high bit byte must be rejected.
    KB_EXPECT_EQ(unpack_language_code(static_cast<LanguageCode>(' ')), std::string{});
    KB_EXPECT_EQ(unpack_language_code(static_cast<LanguageCode>(0x7FU)), std::string{});
    KB_EXPECT_EQ(unpack_language_code(static_cast<LanguageCode>(0x80U)), std::string{});
}

KB_TEST(out_of_range_language_and_string_enums_fall_back_safely) {
    const auto bad_lang = static_cast<Language>(250U);
    const auto bad_str = static_cast<Str>(60000U);
    KB_EXPECT_EQ(std::string(language_tag(bad_lang)), std::string("en"));
    KB_EXPECT_EQ(std::string(tr(bad_lang, Str::PageOverview)),
                 std::string(tr(Language::En, Str::PageOverview)));
    KB_EXPECT_EQ(std::string(tr(Language::En, bad_str)), std::string{});
}

KB_TEST(strict_utf8_decoding_handles_valid_and_malformed_sequences) {
    using kaibench::ui::next_utf8;
    const std::string sample = "A\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80";
    std::size_t pos = 0U;
    KB_EXPECT_EQ(next_utf8(sample, pos), 0x41U);
    KB_EXPECT_EQ(next_utf8(sample, pos), 0xE9U);
    KB_EXPECT_EQ(next_utf8(sample, pos), 0x4E2DU);
    KB_EXPECT_EQ(next_utf8(sample, pos), 0x1F600U);
    KB_EXPECT_EQ(pos, sample.size());

    // Overlong 2-byte NUL (C0 80), UTF-16 surrogate (ED A0 80), >U+10FFFF (F4 90 80 80), truncated 3-byte.
    const std::string bad_overlong("\xC0\x80", 2U);
    pos = 0U;
    KB_EXPECT_EQ(next_utf8(bad_overlong, pos), 0xFFFDU);
    KB_EXPECT_EQ(pos, 1U);

    const std::string bad_surrogate("\xED\xA0\x80", 3U);
    pos = 0U;
    KB_EXPECT_EQ(next_utf8(bad_surrogate, pos), 0xFFFDU);
    KB_EXPECT_EQ(pos, 1U);

    const std::string bad_high("\xF4\x90\x80\x80", 4U);
    pos = 0U;
    KB_EXPECT_EQ(next_utf8(bad_high, pos), 0xFFFDU);
    KB_EXPECT_EQ(pos, 1U);

    const std::string bad_trunc("\xE4\xB8", 2U);
    pos = 0U;
    KB_EXPECT_EQ(next_utf8(bad_trunc, pos), 0xFFFDU);
    KB_EXPECT_EQ(pos, 1U);
}

KB_TEST(combining_marks_stay_on_active_font_slot_when_covered) {
    using kaibench::ui::is_combining_mark;
    using kaibench::ui::select_font_slot;

    KB_EXPECT_TRUE(is_combining_mark(0x0301U));  // Latin combining acute
    KB_EXPECT_TRUE(is_combining_mark(0x0E34U));  // Thai sara i
    KB_EXPECT_TRUE(is_combining_mark(0x0E48U));  // Thai mai ek
    KB_EXPECT_FALSE(is_combining_mark('A'));
    KB_EXPECT_FALSE(is_combining_mark(0x0E01U));

    // Suppose both Standard and Thai cover Thai combining mark U+0E48, while the base glyph came from Thai.
    const auto both_cover_mark = [](FontSlot slot, std::uint32_t cp) {
        if (cp == 0x0E48U) return slot == FontSlot::Standard || slot == FontSlot::Thai;
        return slot == FontSlot::Thai;
    };
    KB_EXPECT_EQ(select_font_slot(0x0E48U, Language::Th, both_cover_mark, FontSlot::Thai),
                 std::optional{FontSlot::Thai});
    // Without active_slot, Standard comes first in kDefault.
    KB_EXPECT_EQ(select_font_slot(0x0E48U, Language::Th, both_cover_mark),
                 std::optional{FontSlot::Standard});
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
