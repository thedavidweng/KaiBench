#include "ui/font.hpp"

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace kaibench::ui {

extern const unsigned char kEmbeddedLatinFont[];
extern const std::size_t kEmbeddedLatinFontSize;
extern const unsigned char kEmbeddedThaiFont[];
extern const std::size_t kEmbeddedThaiFontSize;

namespace {

// Horizon shared fonts do not exist on the host. Latin, Cyrillic and Thai come from embedded
// subsets; Han and Hangul glyphs come from KAIBENCH_HOST_CJK_FONT when it is set (screenshots
// and local checks only), and render as the Standard face's missing-glyph box otherwise.
const std::vector<unsigned char>& host_cjk_font() {
    static const std::vector<unsigned char> bytes = [] {
        const char* path = std::getenv("KAIBENCH_HOST_CJK_FONT");
        if (path == nullptr || path[0] == '\0') {
            return std::vector<unsigned char>{};
        }
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            throw std::runtime_error(std::string("Cannot read KAIBENCH_HOST_CJK_FONT: ") + path);
        }
        return std::vector<unsigned char>(std::istreambuf_iterator<char>(in), {});
    }();
    return bytes;
}

}  // namespace

FontSet load_platform_fonts() {
    FontSet set{};
    set[static_cast<std::size_t>(FontSlot::Standard)] = {kEmbeddedLatinFont, kEmbeddedLatinFontSize};
    set[static_cast<std::size_t>(FontSlot::Thai)] = {kEmbeddedThaiFont, kEmbeddedThaiFontSize};
    const auto& cjk = host_cjk_font();
    if (!cjk.empty()) {
        for (const FontSlot slot : {FontSlot::ChineseSimplified, FontSlot::ExtChineseSimplified,
                                    FontSlot::ChineseTraditional, FontSlot::Korean}) {
            set[static_cast<std::size_t>(slot)] = {cjk.data(), cjk.size()};
        }
    }
    return set;
}

}  // namespace kaibench::ui
