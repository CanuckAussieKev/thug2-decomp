// NOT ORIGINAL - the new front end's text (ours): colours, the baked faces and their metrics, the fonts built at a
// scale, and the styled text's measuring, wrapping and drawing. See new_frontend_draw.h.

#include "frontend/new_frontend_draw.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <array>
#include <vector>
#include "frontend/new_frontend_model.h"
#include "platform/run_log.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "engine/ui/ui_backend.h"
#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "base/core/parallel_for.h"
#include "base/maths/vec2.h"
#include "base/maths/maths.h"
#include "frontend/new_frontend_draw_internal.h"
#include "formats/byte_stream.h"
#include "formats/font_format.h"

namespace frontend::new_frontend::paint {
// What the source file's anonymous namespace held that its pieces share (new_frontend_draw_internal.h): visible as it
// was. (In each piece, not the header: SF.7.)
using namespace internal;
} // namespace frontend::new_frontend::paint

namespace frontend::new_frontend::paint {
namespace {

// --- layout numbers, in design pixels unless the name says otherwise; grouped by the screen or element they place ---

// Bits and bytes: shifts and masks that take a colour channel or a font file's big-endian field apart.
constexpr int kBitsPerByte = 8;
constexpr int kBitsPerTwoBytes = 16;
constexpr int kBitsPerThreeBytes = 24;
constexpr int kBitsPerWord = 32;
constexpr int kByteMask = 0xFF;
constexpr long kMinFontFileBytes = 12; // a font file smaller than its own header is not one
constexpr long kMaxFontFileMegabytes = 64;
constexpr long kBytesPerKilobyte = 1024;

// Glyph, arrow and art quads: the indices of a quad, how many copies the scrim draws, the shade and arrow edges.
constexpr int kGlyphQuadIndices = 6; // two triangles

// The font file reader: an sfnt's header, its table records and the tags of the tables read (the tags are their four
// letters as a big-endian number), the head table's size and where it keeps the units per em.
constexpr std::size_t kSfntHeaderBytes = 12;
constexpr uint32_t kSfntVersionTrueType = 0x00010000;
constexpr uint32_t kTagTrue = 0x74727565; // true
constexpr uint32_t kTagOtto = 0x4F54544F; // OTTO
constexpr std::size_t kSfntTableRecordBytes = 16;
constexpr std::size_t kHeadTableBytes = 54;
constexpr uint32_t kTagHead = 0x68656164; // head
constexpr uint32_t kTagHhea = 0x68686561; // hhea
constexpr uint32_t kTagOs2 = 0x4F532F32;  // OS/2
constexpr size_t kOs2CapHeightOffset = 88; // (sCapHeight: OS/2 version 2 and later)
constexpr std::size_t kHeadUnitsPerEmOffset = 18;

// The font loader's limits (the ini's condense and bold), and the letterbox bars' threshold.
constexpr float kCondenseMin = 0.5F;
constexpr float kCondenseMax = 1.5F;
constexpr float kBoldMax = 0.1F;

} // namespace
namespace internal {

ImU32 get_col(uint32_t argb, float alpha)
{
    const uint32_t alpha_byte =
        static_cast<uint32_t>(std::clamp(static_cast<float>((argb >> 24) & 0xFF) * alpha, 0.0F, 255.0F));
    return IM_COL32((argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF, alpha_byte);
}

uint32_t get_mix(uint32_t a, uint32_t b, float blend)
{
    blend = std::clamp(blend, 0.0F, 1.0F);
    uint32_t out = 0;
    for (int shift = 0; shift < kBitsPerWord; shift += kBitsPerByte) {
        auto x = static_cast<float>((a >> shift) & kByteMask);
        auto y = static_cast<float>((b >> shift) & kByteMask);
        out |= maths::round_non_negative<uint32_t>(x + ((y - x) * blend)) << shift;
    }
    return out;
}

} // namespace internal
namespace {

// --- the fonts ---

// The sizes baked (CSS px at 1280 x 720): the display face's 120 (the big names: the level select's 112 drawn from
// it), 78 (the main menu), 40 (the levels), 30 (Skate); the mono face's 12 and 13; the body's 14.
constexpr auto kBakes = std::to_array<Bake>({
    {.face = Face::kDisplay, .css = 120.0F},
    {.face = Face::kDisplay, .css = kMainType},
    {.face = Face::kDisplay, .css = kLevelType},
    {.face = Face::kDisplay, .css = 28.0F},
    {.face = Face::kMono, .css = 12.0F},
    {.face = Face::kMono, .css = 13.0F},
    {.face = Face::kBody, .css = 14.0F},
    {.face = Face::kMono, .css = 20.0F},
    {.face = Face::kBody, .css = 48.0F}, // (the restyled keyboard's keys and the text typed)
    // (round FONT3: the menu items' two sizes in the skin's own face - never a career's bitmap font)
    {.face = Face::kDisplay, .css = kMainType, .skin_only = true},
    {.face = Face::kDisplay, .css = kLevelType, .skin_only = true},
});
constexpr int kBakeCount = static_cast<int>(sizeof(kBakes) / sizeof(core::at(kBakes, 0)));

struct FaceLayout {
    std::vector<uint8_t> file; // (kept: the atlas doesn't own it - several sizes share it)
    float ascent = 0.8F, descent = -0.2F;
    float cap_height = 0.7F; // (round UISKATER: a capital's height - a career's bitmap font is sized by it)
    bool ok = false;
};
constexpr float kCapOfAscent = 0.7F; // (a face without OS/2's cap height: its capitals about 0.7 of its ascent)
std::array<FaceLayout, 3>& stored_faces()
{
    static core::NoDestroy<std::array<FaceLayout, 3>> faces;
    return faces.get();
}

struct Baked {
    ImFont* font = nullptr;
    Face face = Face::kBody;
    float em_px_ = 0.0F; // the em in window px it was baked for
    bool skin_only_ = false; // (a bake for skin_face roles)
    bool bitmap_ = false;    // (a career's bitmap glyphs were added to it)
};
// NOT ORIGINAL grouping - new_frontend_draw.cpp's state (were globals). Made on first use, never destroyed
// (new_frontend_draw_state()).
struct NewFrontendDrawState {
    std::array<Baked, kBakeCount> baked_{};
    float scale_ = 0.0F;
    ImFontAtlas* atlas_ = nullptr; // (the atlas the fonts are in: another context's means none built here)
    float condense_ = 1.0F;
    float bold_ = 0.0F;
    float wear_ = 0.0F;
    std::array<int, kTileCount> tile_rects_{-1, -1, -1}; // (the atlas' custom rects of the surfaces' tiles)
    std::array<TileUv, kTileCount> tiles_{};
    std::string bitmaps_; // (round UISKATER: the bitmap fonts built in - built_bitmaps)
};

NewFrontendDrawState& new_frontend_draw_state()
{
    static core::NoDestroy<NewFrontendDrawState> state;
    return state.get();
}

// The display face's glyphs: upper case (the design sets it in capitals), figures, punctuation, the em dash. The
// mono and body faces: ASCII, the em dash, the middle dot, the apostrophe.
constexpr auto kDisplayRanges = std::to_array<ImWchar>({0x0020, 0x0060, 0x00C0, 0x00DE, 0x2014, 0x2014, 0x2019, 0x2019, 0});
constexpr auto kTextRanges = std::to_array<ImWchar>({0x0020, 0x007E, 0x00B7, 0x00B7, 0x00C0, 0x00FF, 0x2014, 0x2014, 0x2019, 0x2019, 0});

bool read_file(const std::string& path, std::vector<uint8_t>* out)
{
    const fs::OwnedStream file = fs::open_stream(path.c_str(), "rb", fs::StreamSharing::kSecure);
    if (!file) {
        return false;
    }
    fs::disk().stream_seek(file.get(), 0, SEEK_END);
    const long size = fs::disk().stream_tell(file.get());
    fs::disk().stream_seek(file.get(), 0, SEEK_SET);
    bool ok = size > kMinFontFileBytes && size < kMaxFontFileMegabytes * kBytesPerKilobyte * kBytesPerKilobyte;
    if (ok) {
        out->resize(static_cast<size_t>(size));
        ok = fs::disk().stream_read(file.get(), out->data(), 1, out->size()) == out->size();
    }
    return ok;
}

uint16_t be16(std::span<const uint8_t> bytes)
{
    return static_cast<uint16_t>(core::at(bytes, 0) << kBitsPerByte | core::at(bytes, 1));
}
uint32_t be32(std::span<const uint8_t> bytes)
{
    return static_cast<uint32_t>(core::at(bytes, 0)) << kBitsPerThreeBytes | core::at(bytes, 1) << kBitsPerTwoBytes |
           core::at(bytes, 2) << kBitsPerByte | core::at(bytes, 3);
}

const Baked* font_for(Face face, float css, bool skin_face = false)
{
    const Baked* best = nullptr;
    for (const Baked& baked : new_frontend_draw_state().baked_) {
        if (!baked.font || baked.face != face) {
            continue;
        }
        // (round FONT3: a skin_face role takes the bakes without bitmap glyphs, the others the bakes made for them)
        if (skin_face ? baked.bitmap_ : baked.skin_only_) {
            continue;
        }
        // (the smallest bake at least as large, else the largest)
        const float baked_css = baked.em_px_ / std::max(new_frontend_draw_state().scale_, 0.01F);
        if (!best) {
            best = &baked;
            continue;
        }
        const float best_css = best->em_px_ / std::max(new_frontend_draw_state().scale_, 0.01F);
        const bool fits = baked_css >= css - 0.5F;
        const bool best_fits = best_css >= css - 0.5F;
        if ((fits && (!best_fits || baked_css < best_css)) || (!fits && !best_fits && baked_css > best_css)) {
            best = &baked;
        }
    }
    if (!best && face != Face::kBody) {
        return font_for(Face::kBody, css, skin_face); // (a face that couldn't load: the body's)
    }
    if (!best && face != Face::kMono) {
        return font_for(Face::kMono, css, skin_face);
    }
    return best;
}

const FaceLayout& data_of(Face face) { return core::at(stored_faces(), static_cast<int>(face)); }

std::string get_upper(const char* text)
{
    std::string upper = text;
    for (char& character : upper) {
        if (character >= 'a' && character <= 'z') {
            character = static_cast<char>(character - 'a' + 'A');
        }
    }
    return upper;
}

// The scale from the baked font to the size asked, and the display face's width.
struct Gauges {
    const Baked* baked;
    float k;        // window px per baked px
    float x_scale_; // (the display face condensed)
    float bold_px_;
};
Gauges metrics_of(const Style& style, const TickCycle& frame)
{
    Gauges gauges = {.baked = font_for(style.face, style.css, style.skin_face), .k = 1.0F, .x_scale_ = 1.0F, .bold_px_ = 0.0F};
    if (gauges.baked) {
        gauges.k = frame.current_s(style.css) / gauges.baked->em_px_;
    }
    if (style.face == Face::kDisplay && gauges.baked && gauges.baked->face == Face::kDisplay) {
        gauges.x_scale_ = new_frontend_draw_state().condense_;
        gauges.bold_px_ = new_frontend_draw_state().bold_ * frame.current_s(style.css);
    }
    return gauges;
}

} // namespace
namespace internal {

// The text's width in window px.
float get_measure(const Style& style, const TickCycle& frame, const char* text)
{
    const Gauges gauges = metrics_of(style, frame);
    if (!gauges.baked) {
        return 0.0F;
    }
    const std::string shown = style.upper ? get_upper(text) : text;
    const char* cursor = shown.c_str();
    const char* end = std::next(cursor, static_cast<std::ptrdiff_t>(shown.size()));
    float width = 0.0F;
    int count = 0;
    while (cursor < end) {
        unsigned int codepoint = 0;
        cursor = std::next(cursor, ImTextCharFromUtf8(&codepoint, cursor, end));
        if (codepoint == 0U) {
            break;
        }
        const ImFontGlyph* glyph = gauges.baked->font->FindGlyph(static_cast<ImWchar>(codepoint));
        if (glyph) {
            width += glyph->AdvanceX * gauges.k * gauges.x_scale_;
        }
        ++count;
    }
    width += (frame.current_s(style.tracking) * static_cast<float>(count)) + gauges.bold_px_;
    return width;
}

// The text starting at window x `at.x` with its baseline at window y `at.y`.
void draw_text(ImDrawList* dl, const Style& style, const TickCycle& frame, maths::Vec2 at, const char* text)
{
    const float x = at.x;
    const float baseline = at.y;
    const Gauges gauges = metrics_of(style, frame);
    if (!gauges.baked) {
        return;
    }
    ImFont* font = gauges.baked->font;
    const std::string shown = style.upper ? get_upper(text) : text;
    const char* end = std::next(shown.c_str(), static_cast<std::ptrdiff_t>(shown.size()));
    const ImU32 colour = get_col(style.colour, style.alpha);
    const float top = baseline - (font->Ascent * gauges.k);
    for (int pass = 0; pass < (gauges.bold_px_ > 0.0F ? 2 : 1); ++pass) {
        float pen = x + ((pass != 0) ? gauges.bold_px_ : 0.0F);
        for (const char* cursor = shown.c_str(); cursor < end;) {
            unsigned int codepoint = 0;
            cursor = std::next(cursor, ImTextCharFromUtf8(&codepoint, cursor, end));
            if (codepoint == 0U) {
                break;
            }
            const ImFontGlyph* glyph = font->FindGlyph(static_cast<ImWchar>(codepoint));
            if (!glyph) {
                continue;
            }
            if (glyph->Visible) {
                const ImVec2 corner_min(pen + (glyph->X0 * gauges.k * gauges.x_scale_), top + (glyph->Y0 * gauges.k));
                const ImVec2 corner_max(pen + (glyph->X1 * gauges.k * gauges.x_scale_), top + (glyph->Y1 * gauges.k));
                dl->PrimReserve(kGlyphQuadIndices, 4);
                dl->PrimRectUV(corner_min, corner_max, ImVec2(glyph->U0, glyph->V0), ImVec2(glyph->U1, glyph->V1),
                               colour);
            }
            pen += (glyph->AdvanceX * gauges.k * gauges.x_scale_) + frame.current_s(style.tracking);
        }
    }
}

// The baseline of a line box at window y `top` for the style at `lineHeight` (a multiple of its size).
float datum(const Style& style, const TickCycle& frame, float top, float line_height)
{
    const Baked* baked = font_for(style.face, style.css, style.skin_face);
    const FaceLayout& data = data_of(baked ? baked->face : style.face);
    return top + frame.current_s(baseline_in_line(data.ascent, data.descent, style.css, line_height));
}

// Words of `text` in lines no wider than `width` (window px).
std::vector<std::string> get_wrap(const Style& style, const TickCycle& frame, const std::string& text, float width)
{
    std::vector<std::string> lines;
    std::string line;
    size_t at = 0;
    while (at < text.size()) {
        const size_t space = text.find(' ', at);
        const std::string word = text.substr(at, space == std::string::npos ? std::string::npos : space - at);
        at = space == std::string::npos ? text.size() : space + 1;
        if (word.empty()) {
            continue;
        }
        std::string tried = line.empty() ? word : line;
        if (!line.empty()) {
            tried.append(" ").append(word);
        }
        if (!line.empty() && get_measure(style, frame, tried.c_str()) > width) {
            lines.push_back(line);
            line = word;
        } else {
            line = tried;
        }
    }
    if (!line.empty()) {
        lines.push_back(line);
    }
    return lines;
}

} // namespace internal

std::optional<FontMetrics> read_font_metrics(std::span<const uint8_t> data)
{
    if (data.size() < kSfntHeaderBytes) {
        return std::nullopt;
    }
    const uint32_t tag = be32(data);
    if (tag != kSfntVersionTrueType && tag != kTagTrue /* true */ && tag != kTagOtto /* OTTO */) {
        return std::nullopt;
    }
    const int tables = be16(data.subspan(4));
    std::span<const uint8_t> head;
    std::span<const uint8_t> hhea;
    std::span<const uint8_t> os2;
    for (int i = 0; i < tables; ++i) {
        const size_t entry = 12 + (static_cast<size_t>(i) * 16);
        if (entry + kSfntTableRecordBytes > data.size()) {
            return std::nullopt;
        }
        const uint32_t name = be32(data.subspan(entry));
        const uint32_t offset = be32(data.subspan(entry + 8));
        if (offset + kHeadTableBytes > data.size()) {
            continue;
        }
        if (name == kTagHead) { // head
            head = data.subspan(offset);
        } else if (name == kTagHhea) { // hhea
            hhea = data.subspan(offset);
        } else if (name == kTagOs2) {
            os2 = data.subspan(offset);
        }
    }
    if (head.empty() || hhea.empty()) {
        return std::nullopt;
    }
    auto units_per_em = static_cast<float>(be16(head.subspan(kHeadUnitsPerEmOffset)));
    if (units_per_em <= 0.0F) {
        return std::nullopt;
    }
    FontMetrics metrics{.ascent = static_cast<float>(static_cast<int16_t>(be16(hhea.subspan(4)))) / units_per_em,
                        .descent = static_cast<float>(static_cast<int16_t>(be16(hhea.subspan(6)))) / units_per_em};
    if (os2.size() >= kOs2CapHeightOffset + 2 && be16(os2) >= 2) {
        metrics.cap_height = static_cast<float>(static_cast<int16_t>(be16(os2.subspan(kOs2CapHeightOffset)))) / units_per_em;
    }
    if (metrics.ascent <= 0.0F) {
        return std::nullopt;
    }
    return metrics;
}

namespace {

// The face's metrics from its file (false, the face's defaults kept, if they can't be read).
bool read_face_metrics(FaceLayout& face)
{
    const std::optional<FontMetrics> metrics = read_font_metrics(face.file);
    if (!metrics) {
        return false;
    }
    face.ascent = metrics->ascent;
    face.descent = metrics->descent;
    face.cap_height = metrics->cap_height > 0.0F ? metrics->cap_height : face.ascent * kCapOfAscent;
    return true;
}

} // namespace

namespace {

// --- a ported career's bitmap fonts (round UISKATER): its game's menu fonts drawn by the new front end ---
// (Drawn in the skin's ink like the faces they stand in for - the user's decision 2026-12-14: the glyphs' own colours
// aren't kept.)

// A bitmap font (formats/font_format.h - the game's own .fnt.xbx, as render_pc/text.cpp reads it): its line height
// and baseline, its page as RGBA (the palette's PS2 alpha doubled), and each character's glyph: its rectangle in the
// page and how far its top is above the baseline.
struct BitmapGlyph {
    unsigned int codepoint = 0;
    font_format::GlyphRect rect;
    int above = 0; // (the glyph's baseline field: its top above the line's baseline)
};
struct BitmapFont {
    int height = 0;
    int width = 0, page_height = 0;
    std::vector<uint32_t> rgba; // (R G B A bytes, little-endian: R lowest)
    std::vector<BitmapGlyph> glyphs;
    int space = 0; // (a space's width: the game's - its 'I''s)
    int cap = 0;   // (a capital's height: its 'H''s, else its 'I''s - it is sized to the face's capitals by it)
    bool sharp = false; // (round FONTFIX: font_format::kSharpPageMark - its texels scaled up as square blocks)
};

std::optional<BitmapFont> read_bitmap_font(const std::string& path)
{
    std::vector<uint8_t> data;
    if (path.empty() || !read_file(path, &data)) {
        return std::nullopt;
    }
    util::ByteReader reader(data.data(), data.size());
    font_format::Header header;
    std::array<font_format::GlyphEntry, font_format::kMaxGlyphs> entries{};
    font_format::Page page;
    if (!font_format::read_header(reader, &header) || header.format != 1 ||
        !font_format::read_glyph_entries(reader, header.glyph_count, entries) ||
        !font_format::read_page(reader, &page)) {
        return std::nullopt;
    }
    const uint32_t size = font_format::texel_count(page);
    const std::span<const uint8_t> page_bytes = reader.rest();
    if (!reader.skip(size + font_format::kPaletteSize)) {
        return std::nullopt;
    }
    std::array<font_format::GlyphRect, font_format::kMaxGlyphs> rects{};
    if (!font_format::read_glyph_rects(reader, header.glyph_count, rects)) {
        return std::nullopt;
    }
    BitmapFont font;
    font.height = static_cast<int>(header.height);
    font.width = static_cast<int>(page.width);
    font.page_height = static_cast<int>(page.height);
    font.sharp = page.sharp;
    const std::span<const uint8_t> palette = page_bytes.subspan(size, font_format::kPaletteSize);
    font.rgba.resize(static_cast<size_t>(font.width) * static_cast<size_t>(font.page_height));
    for (size_t i = 0; i < font.rgba.size(); ++i) {
        const size_t colour = size_t{core::at(page_bytes, i)} * 4U;
        const uint32_t alpha = core::at(palette, colour + 3U);
        const uint32_t doubled = alpha >= 0x80U ? 0xFFU : alpha << 1U;
        core::at(font.rgba, i) = uint32_t{core::at(palette, colour)} | uint32_t{core::at(palette, colour + 1U)} << 8U |
                                 uint32_t{core::at(palette, colour + 2U)} << 16U | doubled << 24U;
    }
    for (int i = 0; i < header.glyph_count; ++i) {
        const int16_t code = font_format::glyph_code(core::at(entries, i));
        const font_format::GlyphRect& rect = core::at(rects, i);
        if (code < 0 || uint32_t{rect.x} + rect.w > page.width || uint32_t{rect.y} + rect.h > page.height) {
            continue; // (a special glyph - the pad's buttons - or a rectangle off the page)
        }
        font.glyphs.push_back({.codepoint = static_cast<unsigned int>(code & 0xFF), .rect = rect,
                               .above = core::at(entries, i).baseline});
        if ((code & 0xFF) == 'I') {
            font.space = rect.w;
            if (font.cap == 0) {
                font.cap = rect.h;
            }
        }
        if ((code & 0xFF) == 'H') {
            font.cap = rect.h;
        }
    }
    return font;
}

// A bitmap glyph's room in the atlas: the bake it is for, the glyph, the scale from the font's pixels to the bake's.
struct BitmapRect {
    int rect = -1;
    int bake = 0;
    const BitmapFont* font = nullptr;
    BitmapGlyph glyph;
    float scale = 1.0F;
};

// The glyph's texels into its room: the page's rectangle resampled (bilinear) to the room's size. A sharp page's
// (round FONTFIX) scaled up as sharp bilinear: each texel a square block, only the blocks' edges blended - a room pixel
// takes its neighbour texel's share only where it straddles the texels' border.
void fill_bitmap_glyph(const BitmapRect& placed, const ImFontAtlasCustomRect& rect, std::span<uint8_t> rgba, int atlas_w)
{
    const BitmapFont& font = *placed.font;
    const font_format::GlyphRect& from = placed.glyph.rect;
    const auto texel = [&](int x, int y) {
        x = std::clamp(x, 0, std::max(0, static_cast<int>(from.w) - 1)) + from.x;
        y = std::clamp(y, 0, std::max(0, static_cast<int>(from.h) - 1)) + from.y;
        return core::at(font.rgba, (static_cast<size_t>(y) * static_cast<size_t>(font.width)) + static_cast<size_t>(x));
    };
    for (int y = 0; y < rect.Height; ++y) {
        for (int x = 0; x < rect.Width; ++x) {
            const float sx = ((static_cast<float>(x) + 0.5F) / placed.scale) - 0.5F;
            const float sy = ((static_cast<float>(y) + 0.5F) / placed.scale) - 0.5F;
            const int x0 = static_cast<int>(std::floor(sx));
            const int y0 = static_cast<int>(std::floor(sy));
            float fx = sx - static_cast<float>(x0);
            float fy = sy - static_cast<float>(y0);
            if (font.sharp && placed.scale > 1.0F) {
                fx = std::clamp(((fx - 0.5F) * placed.scale) + 0.5F, 0.0F, 1.0F);
                fy = std::clamp(((fy - 0.5F) * placed.scale) + 0.5F, 0.0F, 1.0F);
            }
            const std::array<uint32_t, 4> corners = {texel(x0, y0), texel(x0 + 1, y0), texel(x0, y0 + 1),
                                                     texel(x0 + 1, y0 + 1)};
            const size_t at = ((static_cast<size_t>(rect.Y + y) * static_cast<size_t>(atlas_w)) +
                               static_cast<size_t>(rect.X + x)) * 4U;
            float alpha_sum = 0.0F;
            std::array<float, 3> colour{};
            const std::array<float, 4> weights = {(1.0F - fx) * (1.0F - fy), fx * (1.0F - fy), (1.0F - fx) * fy, fx * fy};
            for (size_t c = 0; c < corners.size(); ++c) {
                const float alpha = static_cast<float>(core::at(corners, c) >> 24U) * core::at(weights, c);
                alpha_sum += alpha;
                for (size_t channel = 0; channel < 3; ++channel) {
                    core::at(colour, channel) +=
                        static_cast<float>((core::at(corners, c) >> (8U * channel)) & 0xFFU) * alpha;
                }
            }
            for (size_t channel = 0; channel < 3; ++channel) {
                core::at(rgba, at + channel) =
                    alpha_sum > 0.0F ? static_cast<uint8_t>(std::clamp(core::at(colour, channel) / alpha_sum, 0.0F, 255.0F))
                                     : uint8_t{255};
            }
            core::at(rgba, at + 3U) = static_cast<uint8_t>(std::clamp(alpha_sum, 0.0F, 255.0F));
        }
    }
}

} // namespace

namespace {

// --- the surfaces (round GAMEUI): tiles made here into the fonts' atlas, and the display face's wear ---

constexpr std::array<int, kTileCount> kTileTexels = {128, 64, 128}; // grain, halftone, noise
constexpr int kHalftoneCell = 16;                                    // (texels between two dots)
constexpr float kHalftoneDot = 0.36F;                                // (a dot's radius, in cells)

// An integer hash to 0 - 1 (the textures' randomness: the same every build).
float hash01(uint32_t x, uint32_t y, uint32_t seed)
{
    uint32_t value = (x * 0x8DA6B343U) ^ (y * 0xD8163841U) ^ (seed * 0xCB1AB31FU);
    value ^= value >> 13U;
    value *= 0x5BD1E995U;
    value ^= value >> 15U;
    return static_cast<float>(value & 0xFFFFFFU) / static_cast<float>(0xFFFFFF);
}

// Smooth value noise at (x, y) in cells (bilinear between hashed corners, smoothstepped).
float value_noise(float x, float y, uint32_t seed)
{
    const float fx = std::floor(x);
    const float fy = std::floor(y);
    const auto ix = static_cast<uint32_t>(static_cast<int32_t>(fx));
    const auto iy = static_cast<uint32_t>(static_cast<int32_t>(fy));
    float tx = x - fx;
    float ty = y - fy;
    tx = tx * tx * (3.0F - (2.0F * tx));
    ty = ty * ty * (3.0F - (2.0F * ty));
    const float a = hash01(ix, iy, seed);
    const float b = hash01(ix + 1U, iy, seed);
    const float c = hash01(ix, iy + 1U, seed);
    const float d = hash01(ix + 1U, iy + 1U, seed);
    return a + ((b - a) * tx) + ((c - a) * ty) + ((a - b - c + d) * tx * ty);
}

// A tile's alpha at texel (x, y) (white texels: the drawing colours them). Grain: grip tape's grit - sparse sharp
// specks of a few sizes over a faint mottle; halftone: a staggered grid of round dots, soft-edged; noise: even
// per-texel noise (a film's).
uint8_t tile_alpha(Tile tile, int x, int y)
{
    const auto ux = static_cast<uint32_t>(x);
    const auto uy = static_cast<uint32_t>(y);
    float alpha = 0.0F;
    switch (tile) {
    case Tile::kGrain: {
        const float speck = hash01(ux, uy, 11U);
        const float clump = value_noise(static_cast<float>(x) / 6.0F, static_cast<float>(y) / 6.0F, 12U);
        alpha = speck > 0.93F - (clump * 0.08F) ? 0.55F + (0.45F * hash01(ux, uy, 13U)) : 0.0F;
        alpha = std::max(alpha, 0.12F * value_noise(static_cast<float>(x) / 3.0F, static_cast<float>(y) / 3.0F, 14U));
        break;
    }
    case Tile::kHalftone: {
        const int row = y / kHalftoneCell;
        const float shift = (row % 2 != 0) ? 0.5F : 0.0F;
        const float cx = (static_cast<float>(x) / static_cast<float>(kHalftoneCell)) + shift;
        const float cy = static_cast<float>(y) / static_cast<float>(kHalftoneCell);
        const float dx = cx - std::floor(cx) - 0.5F;
        const float dy = cy - std::floor(cy) - 0.5F;
        const float distance = std::sqrt((dx * dx) + (dy * dy));
        alpha = std::clamp((kHalftoneDot - distance) * static_cast<float>(kHalftoneCell) * 0.9F, 0.0F, 1.0F);
        break;
    }
    case Tile::kNoise:
        alpha = hash01(ux, uy, 21U);
        break;
    }
    return static_cast<uint8_t>(std::clamp(alpha, 0.0F, 1.0F) * 255.0F);
}

// The display face's wear in the atlas: each glyph of the big sizes eaten a little - specks out of the ink and a rough
// edge - from noise in the glyph's own em units (the same marks at every size; each letter its own). `wear` 0 - 1;
// the marks stay small next to the strokes (a deck graphic's print, never a gap that changes a letter).
void wear_glyphs(ImFont* font, float em_px, float wear, std::span<uint8_t> rgba, int width)
{
    if (wear <= 0.0F || font == nullptr) {
        return;
    }
    const auto atlas_w = static_cast<float>(width);
    const auto atlas_h = static_cast<float>(rgba.size() / static_cast<size_t>(width) / 4U);
    // (each glyph has a room of its own in the atlas: spread over the threads - the menu's first frame waits for this)
    const std::span<const ImFontGlyph> glyphs(font->Glyphs.Data, static_cast<std::size_t>(font->Glyphs.Size));
    core::parallel_for(glyphs.size(), [&](std::size_t index) {
        const ImFontGlyph& glyph = core::at(glyphs, index);
        if (glyph.Visible == 0U) {
            return;
        }
        const int x0 = static_cast<int>(glyph.U0 * atlas_w);
        const int y0 = static_cast<int>(glyph.V0 * atlas_h);
        const int x1 = static_cast<int>(glyph.U1 * atlas_w);
        const int y1 = static_cast<int>(glyph.V1 * atlas_h);
        const uint32_t seed = glyph.Codepoint * 31U;
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                uint8_t& alpha_byte = core::at(rgba, ((static_cast<size_t>(y) * static_cast<size_t>(width)) + static_cast<size_t>(x)) * 4U + 3U);
                if (alpha_byte == 0U) {
                    continue;
                }
                const float gx = static_cast<float>(x - x0) / em_px;
                const float gy = static_cast<float>(y - y0) / em_px;
                // (specks: where a fine noise peaks; a coarser one decides where the print is worn at all)
                const float patch = value_noise(gx * 3.0F, gy * 3.0F, seed + 1U);
                const float fine = value_noise(gx * 22.0F, gy * 22.0F, seed + 2U);
                const float speck = std::clamp((fine - (0.80F - (patch * 0.12F * wear))) * 9.0F, 0.0F, 1.0F) * wear;
                // (the edge: alpha's ramp pushed by a fine noise - only where the glyph is partly covered)
                float alpha = static_cast<float>(alpha_byte) / 255.0F;
                const float rough = (value_noise(gx * 40.0F, gy * 40.0F, seed + 3U) - 0.5F) * wear * 0.9F;
                alpha = std::clamp(alpha + (rough * alpha * (1.0F - alpha) * 4.0F), 0.0F, 1.0F);
                alpha *= 1.0F - std::min(0.85F, speck);
                alpha_byte = static_cast<uint8_t>(alpha * 255.0F);
            }
        }
    });
}

} // namespace

namespace {

// (round CASSETTE2) A bitmap font drawn whole from its own page (bitmap_line): the font and its page as a texture, by
// file - read once (a file that can't be read stays empty).
struct PagedFont {
    std::optional<BitmapFont> font;
    uint64_t texture = 0;
};
// (round CASSETTE3: keyed by the file and the texel scale - BitmapLine::texel_scale)
struct PagedKey {
    std::string path;
    std::array<float, 3> scale{};
    bool operator==(const PagedKey&) const = default;
};
std::vector<std::pair<PagedKey, PagedFont>>& paged_fonts()
{
    static core::NoDestroy<std::vector<std::pair<PagedKey, PagedFont>>> fonts;
    return fonts.get();
}
// A texel's channel (0 - 255) times `scale`, held to 255.
uint32_t scaled_channel(uint32_t channel, float scale)
{
    return static_cast<uint32_t>(std::clamp((static_cast<float>(channel) * scale) + 0.5F, 0.0F, 255.0F));
}
const PagedFont& paged_font(const std::string& path, const std::array<float, 3>& scale)
{
    const PagedKey key{.path = path, .scale = scale};
    for (const auto& [file, font] : paged_fonts()) {
        if (file == key) {
            return font;
        }
    }
    PagedFont made;
    made.font = read_bitmap_font(path);
    if (made.font) {
        // (its R G B A texels as the picture's B G R A, each colour channel times its scale)
        std::vector<uint32_t> bgra(made.font->rgba.size());
        for (size_t i = 0; i < bgra.size(); ++i) {
            const uint32_t c = core::at(made.font->rgba, i);
            const uint32_t r = scaled_channel(c & 0xFFU, std::get<0>(scale));
            const uint32_t g = scaled_channel((c >> 8U) & 0xFFU, std::get<1>(scale));
            const uint32_t b = scaled_channel((c >> 16U) & 0xFFU, std::get<2>(scale));
            core::at(bgra, i) = (c & 0xFF000000U) | (r << 16U) | (g << 8U) | b;
        }
        made.texture = ui_backend::create_texture(made.font->width, made.font->page_height, ui_backend::PixelLayout::kBgra32,
                                                  bgra.data(),
                                                  {.row_bytes_ = made.font->width * 4, .rows = made.font->page_height});
    } else {
        get_log("new front end: can't read the font %s", path.c_str());
    }
    paged_fonts().emplace_back(key, std::move(made));
    return paged_fonts().back().second;
}

} // namespace

namespace internal {

float bitmap_line(ImDrawList* dl, const std::string& path, const BitmapLine& line, const char* text)
{
    const PagedFont& paged = paged_font(path, line.texel_scale);
    if (!paged.font || paged.texture == 0U || paged.font->glyphs.empty()) {
        return 0.0F;
    }
    const BitmapFont& font = *paged.font;
    const auto glyph_of = [&font](unsigned int code) -> const BitmapGlyph* {
        for (const BitmapGlyph& glyph : font.glyphs) {
            if (glyph.codepoint == code) {
                return &glyph;
            }
        }
        return nullptr;
    };
    // (THPS3.exe 0x004F8390: the shadow's offset is shadow_off times the font's first glyph's width / height)
    const font_format::GlyphRect& first = font.glyphs.front().rect;
    const float shadow_x = line.shadow.x * static_cast<float>(first.w) * line.texel;
    const float shadow_y = line.shadow.y * static_cast<float>(first.h) * line.texel;
    const float page_w = static_cast<float>(font.width);
    const float page_h = static_cast<float>(font.page_height);
    const float cap = static_cast<float>(font.cap > 0 ? font.cap : font.height);
    float x = 0.0F;
    for (const char* c = text; *c != '\0'; ++c) {
        const auto code = static_cast<unsigned int>(static_cast<unsigned char>(*c));
        const BitmapGlyph* glyph = glyph_of(code);
        if (glyph == nullptr) {
            x += static_cast<float>(font.space + 1) * line.texel; // (a space, or a character it hasn't)
            continue;
        }
        if (dl != nullptr) {
            const float x0 = line.at.x + x;
            const float y0 = line.at.y + ((cap - static_cast<float>(glyph->above)) * line.texel);
            const float w = static_cast<float>(glyph->rect.w) * line.texel;
            const float h = static_cast<float>(glyph->rect.h) * line.texel;
            const ImVec2 uv0(static_cast<float>(glyph->rect.x) / page_w, static_cast<float>(glyph->rect.y) / page_h);
            const ImVec2 uv1(static_cast<float>(glyph->rect.x + glyph->rect.w) / page_w,
                             static_cast<float>(glyph->rect.y + glyph->rect.h) / page_h);
            const auto id = static_cast<ImTextureID>(paged.texture);
            if (shadow_x != 0.0F || shadow_y != 0.0F) {
                dl->AddImage(id, ImVec2(x0 + shadow_x, y0 + shadow_y), ImVec2(x0 + shadow_x + w, y0 + shadow_y + h), uv0,
                             uv1, line.shadow_colour);
            }
            dl->AddImage(id, ImVec2(x0, y0), ImVec2(x0 + w, y0 + h), uv0, uv1, line.colour);
        }
        x += static_cast<float>(glyph->rect.w + 1) * line.texel;
    }
    return x;
}

TileUv tile_uv(Tile tile) { return core::at(new_frontend_draw_state().tiles_, static_cast<int>(tile)); }

} // namespace internal

void release_bitmap_lines()
{
    for (auto& [file, font] : paged_fonts()) {
        if (font.texture != 0U) {
            ui_backend::release_texture(font.texture);
        }
    }
    paged_fonts().clear();
}

float built_wear() { return new_frontend_draw_state().wear_; }

const std::string& built_bitmaps() { return new_frontend_draw_state().bitmaps_; }

void forget_fonts()
{
    new_frontend_draw_state().atlas_ = nullptr;
    new_frontend_draw_state().scale_ = 0.0F;
    new_frontend_draw_state().bitmaps_.clear();
    for (Baked& baked : new_frontend_draw_state().baked_) {
        baked = Baked{};
    }
}

float built_scale()
{
    return ImGui::GetCurrentContext() && ImGui::GetIO().Fonts == new_frontend_draw_state().atlas_
               ? new_frontend_draw_state().scale_
               : 0.0F;
}

bool build_fonts(const FontFiles& files, float scale)
{
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    atlas->Clear();
    for (Baked& baked : new_frontend_draw_state().baked_) {
        baked = Baked{};
    }
    new_frontend_draw_state().condense_ = std::clamp(files.condense, kCondenseMin, kCondenseMax);
    new_frontend_draw_state().bold_ = std::clamp(files.bold, 0.0F, kBoldMax);
    const std::array<const std::string*, 3> paths = {{&files.display, &files.mono, &files.body}};
    bool all = true;
    for (int i = 0; i < 3; ++i) {
        FaceLayout& face = core::at(stored_faces(), i);
        face = FaceLayout{};
        if (core::at(paths, i)->empty() || !read_file(*core::at(paths, i), &face.file) ||
            !read_face_metrics(face)) {
            get_log("new front end: can't read the font %s", core::at(paths, i)->empty() ? "(none)" : core::at(paths, i)->c_str());
            face.file.clear();
            all = false;
            continue;
        }
        face.ok = true;
    }
    for (int i = 0; i < kBakeCount; ++i) {
        FaceLayout& face = core::at(stored_faces(), static_cast<int>(core::at(kBakes, i).face));
        const float em = std::max(4.0F, std::round(core::at(kBakes, i).css * scale));
        if (!face.ok) {
            // (no file for this face: ImGui's own built-in font at the size - the new front end is always drawn, round
            // NEWUI; never the original's look for want of a font)
            ImFontConfig fallback;
            fallback.SizePixels = em;
            text::format_to(fallback.Name, "fe %d %.0f built-in", static_cast<int>(core::at(kBakes, i).face), core::at(kBakes, i).css);
            core::at(new_frontend_draw_state().baked_, i) = {.font = atlas->AddFontDefault(&fallback), .face = core::at(kBakes, i).face, .em_px_ = em, .skin_only_ = core::at(kBakes, i).skin_only};
            continue;
        }
        ImFontConfig config;
        config.FontDataOwnedByAtlas = false;
        const bool big = em > 32.0F;
        config.OversampleH = big ? 1 : 2;
        config.OversampleV = 1;
        config.PixelSnapH = big;
        text::format_to(config.Name, "fe %d %.0f", static_cast<int>(core::at(kBakes, i).face), core::at(kBakes, i).css);
        // (stb_truetype's size is ascent - descent: the em asked for times that)
        const float pixel_height = em * (face.ascent - face.descent);
        ImFont* font =
            atlas->AddFontFromMemoryTTF(face.file.data(), static_cast<int>(face.file.size()), pixel_height, &config,
                                        core::at(kBakes, i).face == Face::kDisplay ? kDisplayRanges.data() : kTextRanges.data());
        core::at(new_frontend_draw_state().baked_, i) = {.font = font, .face = core::at(kBakes, i).face, .em_px_ = em, .skin_only_ = core::at(kBakes, i).skin_only};
    }
    // (round UISKATER: a career's bitmap fonts - each glyph a room of its own in the atlas, added to the display /
    // body bakes after their own glyphs: a character it has is drawn from it, any other from the face. Sized to the
    // bake: its capitals the face's capitals' height, so its words take about the room the face's would)
    const std::array<std::optional<BitmapFont>, 2> bitmaps = {read_bitmap_font(files.display_bitmap),
                                                             read_bitmap_font(files.body_bitmap)};
    for (int which = 0; which < 2; ++which) {
        const std::string& path = which == 0 ? files.display_bitmap : files.body_bitmap;
        if (!path.empty() && !core::at(bitmaps, which)) {
            get_log("new front end: can't read the career's font %s - the face's own", path.c_str());
        }
    }
    std::vector<BitmapRect> bitmap_rects;
    std::string kept_faces; // (round FONT2: the bakes past the bitmap font's largest - logged)
    for (int i = 0; i < kBakeCount; ++i) {
        const Face face = core::at(kBakes, i).face;
        const std::optional<BitmapFont>& bitmap = core::at(bitmaps, face == Face::kDisplay ? 0 : 1);
        ImFont* font = core::at(new_frontend_draw_state().baked_, i).font;
        if (face == Face::kMono || !bitmap || bitmap->height <= 0 || font == nullptr || core::at(kBakes, i).skin_only) {
            continue;
        }
        const FaceLayout& layout = core::at(stored_faces(), static_cast<int>(face));
        // (round FONT2) no bigger than its game drew it: a bake whose capitals (design px, 720 lines) would be taller
        // than the font's capitals at its largest scale on its game's screen keeps the face's own glyphs - the skin's
        // display / body face in the skin's ink. The source scale and screen are the entry's (career_skin.ts).
        const float source_scale = face == Face::kDisplay ? files.display_bitmap_scale : files.body_bitmap_scale;
        if (source_scale > 0.0F && files.bitmap_lines > 0.0F && bitmap->cap > 0) {
            const float largest = static_cast<float>(bitmap->cap) * source_scale * (kDesignHeight / files.bitmap_lines);
            if (core::at(kBakes, i).css * layout.cap_height > largest) {
                kept_faces += text::format(" %s %.0f", face == Face::kDisplay ? "display" : "body", core::at(kBakes, i).css);
                continue;
            }
        }
        core::at(new_frontend_draw_state().baked_, i).bitmap_ = true;
        const float em = core::at(new_frontend_draw_state().baked_, i).em_px_;
        const float k = bitmap->cap > 0 ? em * layout.cap_height / static_cast<float>(bitmap->cap)
                                        : em * (layout.ascent - layout.descent) / static_cast<float>(bitmap->height);
        for (const BitmapGlyph& glyph : bitmap->glyphs) {
            const int w = std::max(1, static_cast<int>(std::ceil(static_cast<float>(glyph.rect.w) * k)));
            const int h = std::max(1, static_cast<int>(std::ceil(static_cast<float>(glyph.rect.h) * k)));
            const int rect = atlas->AddCustomRectFontGlyph(font, static_cast<ImWchar>(glyph.codepoint), w, h,
                                                           static_cast<float>(glyph.rect.w + 1) * k,
                                                           ImVec2(0.0F, -static_cast<float>(glyph.above) * k));
            bitmap_rects.push_back({.rect = rect, .bake = i, .font = &*bitmap, .glyph = glyph, .scale = k});
        }
        if (bitmap->space > 0) {
            // (a space as wide as the game's: an empty texel)
            const int rect = atlas->AddCustomRectFontGlyph(font, static_cast<ImWchar>(' '), 1, 1,
                                                           static_cast<float>(bitmap->space + 1) * k, ImVec2(0.0F, 0.0F));
            bitmap_rects.push_back({.rect = rect, .bake = i, .font = nullptr, .glyph = {}, .scale = k});
        }
    }
    if (!kept_faces.empty()) {
        get_log("new front end: the career's fonts no bigger than their game drew them - the face's own at%s", kept_faces.c_str());
    }
    new_frontend_draw_state().bitmaps_ = files.display_bitmap + "|" + files.body_bitmap;
    // (the surfaces' tiles: room in the atlas, filled once it is built)
    for (int tile = 0; tile < kTileCount; ++tile) {
        core::at(new_frontend_draw_state().tile_rects_, tile) =
            atlas->AddCustomRectRegular(core::at(kTileTexels, tile), core::at(kTileTexels, tile));
    }
    new_frontend_draw_state().scale_ = scale;
    new_frontend_draw_state().atlas_ = atlas;
    new_frontend_draw_state().wear_ = std::clamp(files.wear, 0.0F, 1.0F);
    atlas->Build();
    unsigned char* pixels = nullptr;
    int atlas_w = 0;
    int atlas_h = 0;
    atlas->GetTexDataAsRGBA32(&pixels, &atlas_w, &atlas_h);
    if (pixels != nullptr && atlas_w > 0 && atlas_h > 0) {
        const std::span<uint8_t> rgba(pixels, static_cast<size_t>(atlas_w) * static_cast<size_t>(atlas_h) * 4U);
        for (int tile = 0; tile < kTileCount; ++tile) {
            const ImFontAtlasCustomRect* rect = atlas->GetCustomRectByIndex(core::at(new_frontend_draw_state().tile_rects_, tile));
            if (rect == nullptr || !rect->IsPacked()) {
                continue;
            }
            for (int y = 0; y < rect->Height; ++y) {
                for (int x = 0; x < rect->Width; ++x) {
                    const size_t at = ((static_cast<size_t>(rect->Y + y) * static_cast<size_t>(atlas_w)) + static_cast<size_t>(rect->X + x)) * 4U;
                    core::at(rgba, at) = 255U;
                    core::at(rgba, at + 1) = 255U;
                    core::at(rgba, at + 2) = 255U;
                    core::at(rgba, at + 3) = tile_alpha(static_cast<Tile>(tile), x, y);
                }
            }
            TileUv& uv = core::at(new_frontend_draw_state().tiles_, tile);
            atlas->CalcCustomRectUV(rect, &uv.uv0, &uv.uv1);
            uv.texels = static_cast<float>(rect->Width);
        }
        // (the career's bitmap glyphs: their texels; their tops placed from the line's top - the baseline at the
        // bake's ascent, as ImGui places the face's own)
        for (const BitmapRect& placed : bitmap_rects) {
            const ImFontAtlasCustomRect* rect = atlas->GetCustomRectByIndex(placed.rect);
            if (rect == nullptr || !rect->IsPacked()) {
                continue;
            }
            if (placed.font != nullptr) {
                fill_bitmap_glyph(placed, *rect, rgba, atlas_w);
            } else {
                const size_t at = ((static_cast<size_t>(rect->Y) * static_cast<size_t>(atlas_w)) + static_cast<size_t>(rect->X)) * 4U;
                core::at(rgba, at + 3U) = 0U;
            }
            // (the glyph made of this room: the font's last of its character - the one its lookup finds)
            ImFont* font = core::at(new_frontend_draw_state().baked_, placed.bake).font;
            for (int g = font->Glyphs.Size - 1; g >= 0; --g) {
                ImFontGlyph& glyph = font->Glyphs[g];
                if (glyph.Codepoint == rect->GlyphID) {
                    const float ascent = IM_ROUND(font->Ascent);
                    glyph.Y0 += ascent;
                    glyph.Y1 += ascent;
                    break;
                }
            }
        }
        // (the display face's big sizes worn - the list's and the titles'; the small ones stay clean for reading)
        for (int i = 0; i < kBakeCount; ++i) {
            const Baked& baked = core::at(new_frontend_draw_state().baked_, i);
            if (baked.face == Face::kDisplay && core::at(kBakes, i).css >= kLevelType - 0.5F && core::at(stored_faces(), 0).ok) {
                wear_glyphs(baked.font, baked.em_px_, new_frontend_draw_state().wear_, rgba, atlas_w);
            }
        }
    }
    get_log("new front end: fonts for scale %.2f - atlas %dx%d", scale, atlas->TexWidth, atlas->TexHeight);
    return all;
}

} // namespace frontend::new_frontend::paint
