#include "ui/font.hpp"

#include <switch.h>

#include <stdexcept>
#include <string>

namespace kaibench::ui {

extern const unsigned char kEmbeddedThaiFont[];
extern const std::size_t kEmbeddedThaiFontSize;

namespace {

struct SharedFont {
    FontSlot slot;
    PlSharedFontType type;
    const char* name;
};

constexpr SharedFont kSharedFonts[] = {
    {FontSlot::Standard, PlSharedFontType_Standard, "Standard"},
    {FontSlot::ChineseSimplified, PlSharedFontType_ChineseSimplified, "ChineseSimplified"},
    {FontSlot::ExtChineseSimplified, PlSharedFontType_ExtChineseSimplified, "ExtChineseSimplified"},
    {FontSlot::ChineseTraditional, PlSharedFontType_ChineseTraditional, "ChineseTraditional"},
    {FontSlot::Korean, PlSharedFontType_KO, "Korean"},
};

}  // namespace

// Only the Standard face is required; a missing regional face leaves its slot empty so its
// glyphs fall through the priority order. The pl service stays open for the life of the process: FreeType reads the shared-font
// memory directly, and plExit would unmap it.
FontSet load_platform_fonts() {
    const Result init_rc = plInitialize(PlServiceType_User);
    if (R_FAILED(init_rc)) {
        throw std::runtime_error("plInitialize failed: " + std::to_string(R_DESCRIPTION(init_rc)) +
                                 " (module " + std::to_string(R_MODULE(init_rc)) + ")");
    }
    FontSet set{};
    for (const SharedFont& font : kSharedFonts) {
        PlFontData data{};
        const Result rc = plGetSharedFontByType(&data, font.type);
        const bool loaded = R_SUCCEEDED(rc) && data.address != nullptr && data.size != 0U;
        if (loaded) {
            set[static_cast<std::size_t>(font.slot)] = {data.address, data.size};
        } else if (font.slot == FontSlot::Standard) {
            throw std::runtime_error(std::string("Shared font unavailable: ") + font.name);
        }
    }
    set[static_cast<std::size_t>(FontSlot::Thai)] = {kEmbeddedThaiFont, kEmbeddedThaiFontSize};
    return set;
}

}  // namespace kaibench::ui
