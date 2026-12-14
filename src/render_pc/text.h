#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <span>
#include <utility>

#include "base/core/layout_32bit.h"
#include "render_pc/draw2d.h"
#include "base/core/checked_index.h"
#include "engine/gfx/engine_text.h"
#include "base/maths/rect.h"
#include "engine/gfx/gpu_handles.h"

// Bitmap fonts and the screen text drawn with them (Nx engine, PC). Text can hold escapes: "\\" (a backslash),
// "\c<d>" colour d of the font's table (0 = the text's own), "\s<d>" special glyph d, "\b<d>" a button (glyph
// from the button font, or the key's name - PartyMod decides which), "\m<d>" a button through the meta button
// map, "\u<d>" (skipped), "\L" (skipped); d is a base-32 digit.
namespace render {

constexpr std::size_t kGlyphMapSize = 256;
constexpr int kGlyphMapEntries = 256; // the same, as an int count (the loops)
constexpr std::size_t kSpecialMapSize = 0x20;
constexpr std::size_t kTextColourCount = 16;
constexpr int kBitsPerTwoBytes = 16;

// One character's image in the font texture.
struct Char {
    float u0, v0, u1, v1; // texture coordinates
    uint16_t w, h;        // size in pixels
    uint16_t baseline;    // from the top of the image
    uint16_t pad;
};
constexpr std::size_t kCharBytes = 0x18;

static_assert(sizeof(Char) == kCharBytes, "layout must match the original");

constexpr std::size_t kTypefaceDataMapOffset = 0xC;
constexpr std::size_t kTypefaceDataSpecialMapOffset = 0x10C;
constexpr std::size_t kTypefaceDataFormatOffset = 0x12C;
constexpr std::size_t kTypefaceDataNextOffset = 0x130;
constexpr std::size_t kTypefaceDataGlyphGapOffset = 0x134;
constexpr std::size_t kTypefaceDataColorsOffset = 0x138;
constexpr std::size_t kTypefaceDataTextureOffset = 0x178;
constexpr std::size_t kTypefaceDataBytes = 0x180;

struct TypefaceData {
    // The fields other code reads and sets.
    [[nodiscard]] uint32_t height() const { return height_; }
    [[nodiscard]] uint32_t base() const { return base_; }
    [[nodiscard]] const std::array<uint8_t, kGlyphMapSize>& map() const { return map_; }
    [[nodiscard]] const std::array<uint8_t, kSpecialMapSize>& special_map() const { return special_map_; }
    [[nodiscard]] int16_t glyph_gap() const { return glyph_gap_; }
    void set_glyph_gap(int16_t value) { glyph_gap_ = value; }
    [[nodiscard]] int16_t blank_gap() const { return blank_gap_; }
    void set_blank_gap(int16_t value) { blank_gap_ = value; }
    std::array<uint32_t, kTextColourCount>& colors() { return colors_; }
    [[nodiscard]] const std::array<uint32_t, kTextColourCount>& colors() const { return colors_; }
    [[nodiscard]] GpuTexture* texture() const { return texture_; }

private:
    uint32_t height_;
    uint32_t base_;
    Char* chars;
    std::array<uint8_t, kGlyphMapSize> map_;           // character -> chars index
    std::array<uint8_t, kSpecialMapSize> special_map_; // special glyph / button -> chars index; [0x1F] is also the default glyph (Load
                                // gives it to the characters and specials the file leaves unmapped)
    uint8_t format;             // the file's character map format (1 or 2, see Load)
    uint8_t pad12d_;
    uint16_t glyph_count_; // NOT ORIGINAL: how many glyphs `chars` holds (the font file's count), for the checked access
    TypefaceData* next;   // the list of loaded fonts (0x00780FD8)
    int16_t glyph_gap_;   // added after every character
    int16_t blank_gap_;   // the width of a space ('I' when loaded)
    std::array<uint32_t, kTextColourCount> colors_;  // "\c1" ... (RGBA as bytes)
    GpuTexture* texture_;  // (A8R8G8B8, managed)
    uint32_t unknown17c_; // passed with the texture to the renderer's texture set (0x004DA730); 0 when loaded

public:

    // The glyph at `index` of `chars` (checked against the glyph count).
    [[nodiscard]] Char& glyph(std::size_t index) const
    {
        return core::at(std::span<Char>(chars, glyph_count_), index);
    }

    // The colour "\c<index>" picks: index 1 is colors[0]; index 0 the word before the table (the two gaps, as the
    // original read it). NOT ORIGINAL: past the table, 0 (the original read on into the texture's fields).
    [[nodiscard]] uint32_t get_color(int index) const
    {
        if (index == 0) {
            return static_cast<uint16_t>(glyph_gap_) | static_cast<uint32_t>(static_cast<uint16_t>(blank_gap_)) << kBitsPerTwoBytes;
        }
        return index > 0 && std::cmp_less_equal(index, colors_.size()) ? core::at(colors_, index - 1) : 0;
    }

    // 0x004CECB0: the size `text` would be drawn at (pixels at scale 1): the width of the whole text
    // (as one line) and the font's height.
    void read_string_param(const char* text, maths::Size* size);

    // 0x004CF0F0: load a font - the file "fonts/<name>.fnt.xbx", or (from_memory) the same data at `name` -
    // into a new font (its texture created on the device), put at the head of the font list. Null if the
    // texture can't be created or locked (what was allocated is then left). cdecl.
    static TypefaceData* read_in(const char* name);
    // 0x004CFA80: take `font` off the font list and free it (not its texture). cdecl.
    static void offload(TypefaceData* font);
    // NOT ORIGINAL (round BATCH14) - every loaded font's sharp page (font_format::kSharpPageMark) made again in blocks
    // of the back buffer's whole display factor when its size has changed since the page was made (a resolution
    // change: called when the device is restored after a reset). The glyphs' texture coordinates are fractions of the
    // page: unchanged.
    static void remagnify_sharp_pages();
private:
    // The original's layout (checked inside the class: the members are private).
    static void check_layout()
    {
        static_assert(core::layout_32bit(offsetof(TypefaceData, map_) == kTypefaceDataMapOffset), "layout must match the original");
        static_assert(core::layout_32bit(offsetof(TypefaceData, special_map_) == kTypefaceDataSpecialMapOffset), "layout must match the original");
        static_assert(core::layout_32bit(offsetof(TypefaceData, format) == kTypefaceDataFormatOffset), "layout must match the original");
        static_assert(core::layout_32bit(offsetof(TypefaceData, next) == kTypefaceDataNextOffset), "layout must match the original");
        static_assert(core::layout_32bit(offsetof(TypefaceData, glyph_gap_) == kTypefaceDataGlyphGapOffset), "layout must match the original");
        static_assert(core::layout_32bit(offsetof(TypefaceData, colors_) == kTypefaceDataColorsOffset), "layout must match the original");
        static_assert(core::layout_32bit(offsetof(TypefaceData, texture_) == kTypefaceDataTextureOffset && sizeof(TypefaceData) == kTypefaceDataBytes),
                      "layout must match the original");
    }
};

// Per-character effects (an array parallel to the text, one record per character).
// (a character's effect: engine_text.h's CharEffect - offset in pixels, scale 16384 = 1, rotation radians * 16384
// about the character's centre)
using TextEffect = CharEffect;

// A vertex of the text's quads (pre-transformed, coloured, textured).
struct TextVertex {
    float x, y, z, rhw;
    uint32_t color; // ARGB
    float u, v;
};
constexpr std::size_t kTextVertexBytes = 0x1C;

static_assert(sizeof(TextVertex) == kTextVertexBytes, "layout must match the original");

constexpr std::size_t kGlyphRunTextOffset = 0x1C;
constexpr std::size_t kGlyphRunAngleOffset = 0x38;
constexpr std::size_t kGlyphRunFixedColorOffset = 0x40;

// A piece of screen text. Virtual (vtable 0x0064A89C): [0] destructor 0x4CFAF0, [1] open_sketch 0x4CEF00
// (vertices go to the start of the buffer), [2] Draw, [3] close_sketch 0x4CEF10 (draws what's in the buffer).
// Constructor 0x4CEED0. Built on the base of things drawn in priority order (vtable 0x0064AD18; constructor
// 0x004DFA70, destructor 0x004DFAA0 - not rewritten yet): +4 the next in the draw list (0x007CC248, by
// priority), +8 set: not put in the list, +0xC the priority; the base constructor also zeroes +0x10 (z).
class GlyphRun final : public OverlayDraw {
public:
    // 0x004CEED0: hidden (not in the draw list), with this priority.
    explicit GlyphRun(float priority) : OverlayDraw(priority, true) {}
    // 0x004CEEF0 (0x004CFAF0 the scalar deleting destructor): the base's (out of the draw list).
    ~GlyphRun() override = default;
    // 0x004CEF00 (vtable slot 1): new vertices go to the start of the buffer.
    void open_sketch() override;
    // 0x004CFD00 (slot 2): the text's quads into the vertex buffer, drawing it whenever it fills or the texture
    // changes (a button glyph).
    void draw() override;
    // 0x004CEF10 (slot 3): draw the vertices in the buffer (quads, as indexed triangles) with the texture font's
    // texture - the button font's after a button glyph - or this text's font's, and empty the buffer.
    void close_sketch() override;

    // The fields other code reads and sets.
    void set_font(TypefaceData* value) { font = value; }
    void set_effects(const TextEffect* value) { effects = value; }
    void set_text(const char* value) { text = value; }
    void set_x(float value) { x = value; }
    [[nodiscard]] float y() const { return y_; }
    void set_y(float value) { y_ = value; }
    void set_xscale(float value) { xscale = value; }
    void set_yscale(float value) { yscale = value; }
    void set_pivot_x(float value) { pivot_x_ = value; }
    void set_pivot_y(float value) { pivot_y_ = value; }
    void set_angle(float value) { angle = value; }
    void set_color(uint32_t value) { color = value; }
    void set_fixed_color(bool value) { fixed_color_ = value; }

private:
    TypefaceData* font{};
    const TextEffect* effects{}; // or null
    const char* text{};
    float x{}, y_{}; // position, in 640x480 screen units
    float xscale{}, yscale{};
    float pivot_x_{}, pivot_y_{}; // what it rotates about, from (x, y)
    float angle{};                // radians
    uint32_t color{};             // RGBA as bytes
    bool fixed_color_{};          // ignore "\c" colours

public:

    // 0x004CFB20: one character of a key name at *pen_x (advanced past it), at line height pen_y - plain, no
    // effects.
    void draw_key_char(char character, float* pen_x, float pen_y);

private:
    // A full vertex store drawn and begun again (draw, draw_key_char).
    void flush_if_full();

    // The original's layout (checked inside the class: the members are private).
    static void check_layout()
    {
        static_assert(core::layout_32bit(offsetof(GlyphRun, text) == kGlyphRunTextOffset), "layout must match the original");
        static_assert(core::layout_32bit(offsetof(GlyphRun, angle) == kGlyphRunAngleOffset), "layout must match the original");
        static_assert(core::layout_32bit(offsetof(GlyphRun, fixed_color_) == kGlyphRunFixedColorOffset), "layout must match the original");
    }
};

} // namespace render
