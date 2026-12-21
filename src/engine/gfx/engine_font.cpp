// The engine's font (Typeface, the base of the PC font) and the loaded fonts' table: see font.h.

#include <cstdint>
#include <cstring>
#include <array>
#include <map>

#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "base/core/checksums.h"
#include "base/core/dbg.h"
#include "base/core/str.h"
#include "engine/gfx/font.h"
#include "engine/lists/key_map.h"
#include "engine/script/param_struct.h"
#include "engine/script/context.h"
#include "engine/gfx/screen_2d.h"
#include "engine/gfx/render_device.h"

namespace render {

// 0x0048D040
void Typeface::offload()
{
    unload_platform();
    unknown4_ = 0;
}

// 0x0048D070
void Typeface::change_spacings(Spacings /*spacings*/) { debug::printf("STUB A DUB DUB"); }

// 0x0048D080 (slots 3 and 4: one body)
void Typeface::change_colors(const uint32_t* /*colors*/) { debug::printf("STUB A DUB DUB"); }
void Typeface::flag_button_font(bool /*buttons*/) { debug::printf("STUB A DUB DUB"); }

// 0x0048D6A0
char button_glyph(char digit) { return core::at(screen_2d().glyph_alias_table(), text::hex_digit_value(digit)); }

// 0x0048D6C0
void unload_font(const char* name)
{
    auto& slots = screen_2d().font_slots();
    int index = 0;
    while (std::strcmp(core::at(slots, index).name.data(), name) != 0) {
        if (++index >= kFontSlots) {
            return;
        }
    }
    const uint32_t key = checksums::hash_from_text(name);
    screen_2d().font_table().erase_entry(key);
    device().unload_pc_font(core::at(slots, index).font);
    core::at(slots, index).font = nullptr;
}

namespace {
// (round T1GAP5) the font aliases: name -> the font drawn for it
std::map<uint32_t, uint32_t>& font_aliases()
{
    static core::NoDestroy<std::map<uint32_t, uint32_t>> aliases;
    return aliases.get();
}
} // namespace

Typeface* loaded_font(uint32_t name)
{
    auto* slot = static_cast<FontSlot*>(screen_2d().font_table().fetch_entry(name));
    return slot ? slot->font : nullptr;
}

// 0x0048D760
Typeface* get_font(uint32_t name)
{
    // Not original (round T1GAP5): an aliased name's font first.
    if (const auto alias = font_aliases().find(name); alias != font_aliases().end()) {
        if (Typeface* font = loaded_font(alias->second)) {
            return font;
        }
    }
    return loaded_font(name);
}

void set_font_alias(uint32_t name, uint32_t font)
{
    if (font == 0U) {
        font_aliases().erase(name);
    } else {
        font_aliases()[name] = font;
    }
}

void clear_font_aliases() { font_aliases().clear(); }

// 0x0048D7B0
bool cfunc_unload_font(script::Struct* params, script::Context /*context*/)
{
    const char* name = nullptr; // (the original leaves it unset when the name is missing)
    params->fetch_text(0U, &name, 0);
    unload_font(name);
    return true;
}

} // namespace render
