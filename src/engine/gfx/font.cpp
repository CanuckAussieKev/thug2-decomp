// Script-loaded fonts (LoadFont), with PartyMod's button glyph style (engine/gfx/glyphs.h) built in.
// Contains code from PartyMod (MIT, (c) 2024 PARTYMANX) - see THIRD_PARTY_NOTICES.md (PartyMod's changes in it).

#include "base/core/str.h"

#include <cstddef>
#include <cstdint>
#include <new>
#include <array>
#include <string>
#include <gsl/pointers>

#include "engine/gfx/font.h"

#include "base/core/checksums.h"
#include "engine/gfx/glyphs.h"
#include "engine/lists/key_map.h"
#include "engine/script/param_struct.h"
#include "engine/script/context.h"
#include "engine/objects/camera_lookaround.h"
#include "engine/sys/startup_init.h"
#include "base/core/ints.h"
#include "base/core/checked_index.h"
#include "engine/gfx/screen_2d.h"
#include "engine/gfx/render_device.h"
namespace render {

constexpr uint32_t kGlyphAliasCount = 32;
constexpr int kLastDecimalDigit = 9;
constexpr int kHexLetterBase = 10;
constexpr std::size_t kFontColourCount = 16;
constexpr int kByteMask = 0xFF;
constexpr int kBitsPerByte = 8;
constexpr int kShiftCountMask = 31;

namespace {

// The meta button map: for each meta button (0-31) the digit of the button it stands for.

bool& meta_button_map_loaded()
{
    static bool meta_button_map_loaded{};
    return meta_button_map_loaded;
}

// NOT ORIGINAL (round T4GOALS3) - the map use_meta_button_map asked for ("" the game's own).
std::string& own_meta_button_map()
{
    static std::string name;
    return name;
}

// The meta button map read into the glyph alias table (0x0048D7E0's tail): the asked-for map, else the game's own.
void fill_meta_button_map()
{
    const std::string& own = own_meta_button_map();
    script::Array* map = script::fetch_list(own.empty() ? meta_button_map_name() : own.c_str());
    if (!map) {
        return;
    }
    for (uint32_t i = 0; i < kGlyphAliasCount; ++i) {
        const int digit = i < map->extent() ? static_cast<int>(map->fetch_part(i)) : 0;
        core::at(screen_2d().glyph_alias_table(), i) = static_cast<char>(digit > kLastDecimalDigit ? digit + 'a' - kHexLetterBase : digit + '0');
    }
    meta_button_map_loaded() = true;
}

// The loaded font named by this checksum, or null.
Typeface* find_font(uint32_t checksum) { return loaded_font(checksum); } // (round T1GAP5: the name's own, not an alias)
// Load a font file (fonts\<name>.fnt...).
gsl::owner<Typeface*> load_font_file(const char* name) { return device().create_pc_font(name); }

// render::Typeface's setters (the original reaches the font's virtual functions through shared tail jumps:
// 0x004E3F90, 0x004A10A0, 0x00487D50).
void change_spacings(Typeface* font, int glyph_gap, int blank_gap) { font->change_spacings({.glyph_gap_ = glyph_gap, .blank_gap_ = blank_gap}); }
void set_color_table(Typeface* font, uint32_t* colors) { font->change_colors(colors); }
void flag_button_font(Typeface* font, bool button_font) { font->flag_button_font(button_font); }

// Calls to the empty 0x005480A0 (compiled-out debug output).
void debug_font_name(const char* /*name*/) {}
void debug_font_loaded() {}

} // namespace

// PartyMod's GlyphStyle in place of the original's Xbox names (PartyMod patched the two names into the
// original: the PUSHed string at 0x0048D8F8 and the MOVed one at 0x0048D983).
const char* button_font_name()
{
    if (glyph_style() == 1) {
        return "ButtonsPs2";
    }
    if (glyph_style() == 2) {
        return "ButtonsNgc";
    }
    return "ButtonsXbox";
}

const char* meta_button_map_name()
{
    if (glyph_style() == 1) {
        return "meta_button_map_ps2";
    }
    if (glyph_style() == 2) {
        return "meta_button_map_gamecube";
    }
    return "meta_button_map_xbox";
}

// 0x0048D7E0
void load_font(const char* name, int glyph_gap, int blank_gap, uint32_t* colors, bool button_font)
{
    if (find_font(checksums::hash_from_text(name))) {
        // Already loaded: just update it (looked up again for each setter, as the original does).
        change_spacings(find_font(checksums::hash_from_text(name)), glyph_gap, blank_gap);
        if (colors) {
            set_color_table(find_font(checksums::hash_from_text(name)), colors);
        }
        flag_button_font(find_font(checksums::hash_from_text(name)), button_font);
        return;
    }

    auto& slots = screen_2d().font_slots();
    int index = 0;
    while (index < kFontSlots && core::at(slots, index).font) {
        ++index;
    }
    if (index < kFontSlots) {
        FontSlot& slot = core::at(slots, index);
        gsl::owner<Typeface*> font = load_font_file(name); // (the slot's)
        slot.font = font;
        change_spacings(slot.font, glyph_gap, blank_gap);
        if (colors) {
            set_color_table(slot.font, colors);
        }
        flag_button_font(slot.font, button_font);
        // The original copies the name with no length limit, like strcpy.
        text::copy_unbounded(slot.name.data(), name);
        const uint32_t key = checksums::hash_from_text(name);
        screen_2d().font_table().store_entry(key, slot.name.data());
    }
    // (With every slot taken nothing is loaded, but the map below still is.)

    if (meta_button_map_loaded()) {
        return;
    }
    fill_meta_button_map();
}

void use_meta_button_map(const char* name)
{
    own_meta_button_map() = name != nullptr ? name : "";
    if (meta_button_map_loaded()) {
        fill_meta_button_map();
    }
}

// 0x0048D950's colour table, taken out (round T1FONTS: a career's fonts name theirs the same way): up to 16 colours, each an
// array of up to 4 bytes (r g b a: lowest byte first). The original leaves the entries the script doesn't give as stack
// garbage; here they're 0 (`colors` is kFontColourCount entries, cleared by the caller).
void read_color_table(script::Struct* params, uint32_t* colors)
{
    script::Array* table = nullptr;
    if (params->fetch_list("color_tab", &table, 0)) {
        for (uint32_t i = 0; static_cast<int>(i) < static_cast<int>(table->extent()); ++i) {
            if (i >= kFontColourCount) {
                break;
            }
            auto* color = table->array_at(i);
            uint32_t packed = 0;
            for (int j = 0; j < ints::as_signed(color->extent()); ++j) {
                packed |= (color->fetch_part(j) & kByteMask) << ((kBitsPerByte * j) & kShiftCountMask); // (a 5th byte wraps round, as SHL does)
            }
            colors[i] = packed;
        }
    }
}

// 0x0048D950
bool cfunc_load_font(script::Struct* params, script::Context /*context*/)
{
    const bool button_font = params->has_bare_flag("buttons_font");
    const char* name = nullptr; // (the original leaves it unset when the name is missing)
    params->fetch_text(0U, &name, 0);
    if (button_font) {
        name = button_font_name();
    }
    debug_font_name(name);

    float glyph_gap = 0.0F;
    params->fetch_float("char_spacing", &glyph_gap, 0);
    float blank_gap = 0.0F;
    params->fetch_float("space_spacing", &blank_gap, 0);

    std::array<uint32_t, kFontColourCount> colors = {};
    read_color_table(params, colors.data());

    load_font(name, static_cast<int>(glyph_gap), static_cast<int>(blank_gap), colors.data(), button_font);
    debug_font_loaded();
    return true;
}

} // namespace render

namespace render {

// 0x00640B40 (a static initialiser): the loaded fonts' table, 16 buckets.
void construct_font_table() { new (&screen_2d().font_table()) lists::KeyMap(4); }

} // namespace render
