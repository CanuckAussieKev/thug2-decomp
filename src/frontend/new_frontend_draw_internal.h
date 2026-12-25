#pragma once

// NOT ORIGINAL - what new_frontend_draw.cpp's pieces share (the design's colours and sizes, the text styles, the screen
// parts and the helpers more than one piece uses). They were the one file's anonymous namespace; here they are in
// `internal`, and each piece that includes this has a using-directive for them (in the piece, not here: SF.7), so it
// sees them as it saw them there.

#include "frontend/new_frontend_draw.h"
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include "frontend/new_frontend_mirror.h"
#include "frontend/new_frontend_model.h"
#include "frontend/new_frontend_style.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "base/maths/rect.h"
#include "base/maths/vec2.h"

namespace frontend::new_frontend::paint::internal {

constexpr float kBodyLineHeight = 1.5F; // and of the body text

constexpr float kBodyTextSize = 14.0F;

constexpr float kColumnLeft = 48.0F;    // the left edge of the menu column, in design pixels

constexpr float kColumnRight = 1232.0F; // its right edge

constexpr float kDegreesPerHalfTurn = 180.0F;

constexpr float kHalf = 0.5F;

constexpr float kHeadingTextSize = 30.0F;

constexpr float kHintsBottom = 688.0F; // the baseline of the hint bar

constexpr float kLabelTextSize = 13.0F;

constexpr float kNameTextSize = 28.0F;

constexpr float kNoteTextSize = 12.0F;      // text sizes in design pixels

constexpr float kPanelHintsBottom = 692.0F; // the baseline of the hint bar under a panel

constexpr float kRowRight = 1240.0F;        // where a row ends and its hit box with it

constexpr float kRowTiltDegrees = 3.0F;     // the tilt a row starts its entrance at

constexpr float kTabLineHeight = 1.05F;

constexpr float kTextLineHeight = 1.3F; // the line height (times the text size) of the small text

constexpr float kTitleTextSize = 72.0F;

constexpr float kVisibleThreshold = 0.001F; // an ease or fade below this counts as not started (or gone)

// Row entrances: the slide a row makes as it comes in; the main menu's rows and the level list's (and the dialog's,
// which uses them) differ in how far their text sits inside the cut. Rows have no numbers (the user, 2026-12-13); a
// list whose rows carry a marker (the Graphics tab's + / - group heads) keeps a gutter of kRowMarkerWidth for it.
constexpr float kRowSlideDistance = 24.0F;

constexpr float kRowMarkerWidth = 40.0F;

constexpr float kRowCutLeadIn = 6.0F; // how far the cut starts left of the text

constexpr float kLevelRowCutPad = 10.0F;

// The pause screens: how far the game shows through, the clock text, the side titles' lift.
constexpr float kPauseGroundDim = 0.55F;
// (round FEHOME) the front end's level behind its screens (Extras::front_end_backdrop_): dimmed less than a paused game
constexpr float kFrontEndBackdropDim = 0.2F;

// The slanted button (Skate, Open): its padding, the cut's inset, the gap before its arrow; its height is the heading
// text's line plus kButtonVerticalPad; the records start kButtonRecordsGap above it.
constexpr float kButtonCutInset = 10.0F;

constexpr float kButtonPadding = 22.0F;

constexpr float kButtonArrowGap = 10.0F;

constexpr float kPanelStackGap = 14.0F;

constexpr float kKickerGap = 8.0F;

constexpr int kHitChoiceStride = 16;    // a choice's hit id is its row times this plus the choice's number

// Lists: the hit box reaches past the column, the clip around the rows and the rows kept in view.
constexpr float kRowHitOverhang = 20.0F;

constexpr float kListClipAbove = 2.0F;

constexpr float kListClipBelow = 8.0F;

// --- the colours (docs/design/frontend/README.md) ---
constexpr uint32_t kGround = 0xFF0A0A0A;

constexpr uint32_t kPaper = 0xFFF2EFE8;

constexpr uint32_t kMuted = 0xFFB9B5AC;

constexpr uint32_t kMuted2 = 0xFF8E8A82;

constexpr uint32_t kRule = 0xFF3A3A38;

ImU32 get_col(uint32_t argb, float alpha = 1.0F);

uint32_t get_mix(uint32_t a, uint32_t b, float blend);

// --- the surfaces' tiles (round GAMEUI: made in the fonts' atlas - new_frontend_draw_text.cpp build_fonts) ---
enum class Tile : uint8_t { kGrain, kHalftone, kNoise };
constexpr int kTileCount = 3;
struct TileUv {
    ImVec2 uv0{}, uv1{};
    float texels = 0.0F; // (its side; 0: not made)
};
TileUv tile_uv(Tile tile);

// --- text ---

constexpr float kStyleDefaultSize = 14.0F; // a Style's default CSS size, in design px

struct Style {
    Face face = Face::kBody;
    float css = kStyleDefaultSize;     // its CSS size (design px)
    float tracking = 0.0F; // letter-spacing (design px)
    bool upper = false;
    uint32_t colour = kPaper;
    float alpha = 1.0F;
    // (round FONT3) the skin's own typeface whatever the size - never the career's bitmap font. A role whose size
    // changes with its content (the menu items: 64, or 36 past seven rows) keeps one face by it.
    bool skin_face = false;
};

float get_measure(const Style& style, const TickCycle& frame, const char* text);

void draw_text(ImDrawList* dl, const Style& style, const TickCycle& frame, maths::Vec2 at, const char* text);

float datum(const Style& style, const TickCycle& frame, float top, float line_height);

// (round CASSETTE2) A line in a career's own bitmap font (THUG2's .fnt.xbx form, a full path) drawn as its game drew it -
// the source screen's text the new front end puts at the source's places (THPS3's cassette panel): `texel` window px a
// font texel, its capitals' top at `at` (window px), in `colour` (ImGui's), its shadow `shadow` times the font's first
// glyph's size away in `shadow_colour`. Its width (window px; dl null: measured only); 0, nothing drawn, when the font
// can't be read. (paint::release_bitmap_lines frees the fonts' pages.)
struct BitmapLine {
    float texel = 1.0F;
    maths::Vec2 at{};
    uint32_t colour = 0xFFFFFFFFU;
    maths::Vec2 shadow{};
    uint32_t shadow_colour = 0U;
    // (round CASSETTE3) the page's texel colours times this, each channel clamped to 1, before the colour above: a source
    // game's colour that brightens its glyphs (THPS3 modulates by twice the colour - 128 is the glyph's own) - its own
    // page made for each scale drawn
    std::array<float, 3> texel_scale{1.0F, 1.0F, 1.0F};
};
float bitmap_line(ImDrawList* dl, const std::string& path, const BitmapLine& line, const char* text);

std::vector<std::string> get_wrap(const Style& style, const TickCycle& frame, const std::string& text, float width);

// --- shapes ---

// A cut's slant: how far its top edge starts right of the box's left, and its bottom edge ends left of the box's right.
struct Slant {
    float top;
    float bottom;
};

void get_cut(ImDrawList* dl, const maths::Rect& box, Slant slant, ImU32 colour);

void xform(ImDrawList* dl, int start, maths::Vec2 pivot, float radians, maths::Vec2 offset, float scale = 1.0F);

void get_arrow(ImDrawList* dl, maths::Vec2 at, float size, bool left, ImU32 colour, float* advance);

// How a piece of art shows: its pan (0 - 1 across the part the box doesn't cover) and its opacity.
struct ArtLook {
    float pan;
    float alpha;
};

void art_box(ImDrawList* dl, const Art& art, const maths::Rect& box, ArtLook look);

void scrim(ImDrawList* dl, const TickCycle& frame, const Art& art, ArtLook look);

void backdrop(ImDrawList* dl, const TickCycle& frame, const Art& art, float pan);

std::string pad2(int value);

// --- one screen's parts ---

// A horizontal extent in design x: from `left` to `right`.
struct Band {
    float left;
    float right;
};

// A launch's slice through the big name: how far (0: none) and the cut's colour.
struct Slice {
    float amount;
    uint32_t colour;
};

// A colour and an opacity.
struct Ink {
    uint32_t colour{};
    float alpha = 1.0F;
};

constexpr float kSettled = 1000.0F; // (a screen's age past every entrance)

struct Ctx {
    ImDrawList* dl;
    // (views of the caller's data, while the frame is drawn)
    const TickCycle* f;
    const Menu* menu;
    const Extras* extras;
    std::vector<Hit>* hits;
    // (round GAMEUI) Seconds since the screen came up (its parts' entrance - style::entrance; large: settled).
    float opened = kSettled;
    void get_hit(Hit::Kind kind, int index, float x0, float y0, float x1, float y1) const
    {
        if (hits) {
            hits->push_back({.kind = kind, .index = index, .x0 = x0, .y0 = y0, .x1 = x1, .y1 = y1});
        }
    }
};

Style mono12(uint32_t colour, bool tracked = true);

float get_header(Ctx& ctx, maths::Vec2 top_right, const char* left_text, bool back, const char* right_text);

// A list row with the kinetic selection: name, the cut behind the name when selected - all turned and moved by the
// selection's amount `e`. Design numbers: the row's top `top`, its line box `line_h`, the name's left `text_x_`, a
// marker's style, the cut's extents and insets.
struct RowStyle {
    Style name;
    Style marker; // (a row's marker, when it has one: + / -)
    float line_height_{}; // (a multiple of the name's size)
    float row_pad_top_{}; // (above the line box)
    float row_height_{};
    float text_x_{};                 // the name's left
    float cut_left_{};               // the cut's left
    float cut_right_pad_{};          // past the name's right (span padding + 22 / 26)
    float cut_top_{}, cut_bottom_{}; // (fractions of the line box)
    float top_inset_{}, bottom_inset_{};
    float pivot_x_ = kColumnLeft; // (the selection turns about this x - the row's left)
};

// A row's state: how far it is selected (0 - 1: the cut and the turn), its cut's colour, dimmed (not focusable).
struct RowLook {
    float amount;
    uint32_t cut;
    bool dim;
    int order = -1; // (round GAMEUI: its place in the screen's stagger - style::entrance; -1: none)
};

// A row: its label (and a marker before it, when not empty) in the style, its cut as selected.
void get_row(Ctx& ctx, const RowStyle& rs, float top, const char* marker, const char* label, RowLook look);
// (round GAMEUI) The vertices drawn since `start` brought in with the screen as part `order` of its stagger.
void enter_since(Ctx& ctx, int start, int order);
void shift_since(Ctx& ctx, int start, style::Entrance in);

RowStyle main_row_style();

RowStyle level_row_style();

RowStyle with_marker_gutter(RowStyle rs);

float big_name(Ctx& ctx, const std::string& name, float css, Band band, float bottom, Slice cut);

float get_kicker(Ctx& ctx, const std::string& text, maths::Vec2 at, Ink ink);

float get_hints(Ctx& ctx, const std::vector<std::string>& hints, Band band, float bottom,
                std::vector<std::pair<float, float>>* spans = nullptr);

Art art_for(const Extras& extras, const std::string& image);

std::string art_by_id(const Catalogue* data, const std::string& id);

void pause_ground(Ctx& ctx, float window_width, float window_height, float dim = kPauseGroundDim);

// The pause menus' right side's titles: the kicker ("PAUSED - the game's tab"), the big name (the level), their colour;
// `top`: the session records' rule's y less a gap.
struct SideTitle {
    float top;
    std::string kicker;
    std::string name;
    uint32_t colour;
};

SideTitle pause_side(Ctx& ctx, Band band, float bottom);

// A row of tabs: each one's text and colour, and which is selected.
struct TabRow {
    std::span<const std::pair<std::string, uint32_t>> tabs;
    int selected{};
};

float get_tabs(Ctx& ctx, TabRow row, float y);

void get_button(Ctx& ctx, maths::Vec2 at, const char* text, uint32_t colour, bool arrow, Hit::Kind kind, float alpha);

void options_screen(Ctx& ctx, float window_width, float window_height);

void levels_screen(Ctx& ctx, int* visible_rows);

void wipe(ImDrawList* dl, const Menu& menu, maths::Size window);

// --- the surfaces (round GAMEUI - new_frontend_draw_surfaces.cpp: the skin's textures and torn paper) ---
// A tile repeated over `box` (window px) from `origin`, `texel` window px a texel, in `ink` fading to `alpha_right`.
void tiled(ImDrawList* dl, Tile tile, const maths::Rect& box, maths::Vec2 origin, float texel, Ink ink, float alpha_right);
// The list column's grip-tape grit and halftone wash; the whole window's film noise.
void column_surface(ImDrawList* dl, const TickCycle& frame, float alpha);
// A panel's band (window px - the dialogs'): grit over it, the halftone wash in the skin's ink from its right.
void band_surface(Ctx& ctx, const maths::Rect& band);
void noise_layer(Ctx& ctx, float window_width, float window_height);
// A strip with torn ends (window px); the selection's tape (the strip, grit, a sheen).
void torn_strip(ImDrawList* dl, const maths::Rect& box, uint32_t seed, ImU32 colour);
void tape(Ctx& ctx, const maths::Rect& box, uint32_t colour, uint32_t seed);
// A header sticker: its words on torn paper, slapped on at a slight angle; returns its right (design x).
float sticker(Ctx& ctx, const char* text, maths::Vec2 at, float dx, float alpha);
// The skin's accent (the selection, the cuts, the wipe) - every screen's, never a fixed colour.
uint32_t accent();

// Where paragraphs go: from design y `top`, at most `lines` lines, in `colour`.
struct TextBlock {
    float top{};
    int lines{};
    uint32_t colour = kMuted;
    float size = kBodyTextSize; // (the body text's size, design pixels)
};

float paragraphs(Ctx& ctx, const std::vector<std::string>& texts, Band band, TextBlock block);

// (round CAREERUI) A ported career's notes in a side column (`band`), from design y span.x down to span.y at most: the
// skater it is played with (a kicker over the name; none: "") and each note - its label in mono, its words in the body
// face (the accent when done, struck through when struck), a word-less note a group's heading. Returns the y below them.
float career_notes(Ctx& ctx, const std::string& skater, const std::vector<mirror::Note>& notes, Band band,
                   maths::Vec2 span);
// (round CAREERFIX) The design height career_notes takes for `notes` with no skater line (a wide note counted as one line).
float career_notes_height(const std::vector<mirror::Note>& notes);

void dialog_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height);

void message_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height);

void level_models_screen(Ctx& ctx, const mirror::Tracker& tracker);

void tricks_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height, float* scroll);

void skaters_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height);

void stats_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height);

void list_of_items(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height, float* scroll);

void pause_of_items(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height, float* scroll);

void menu_of_items(Ctx& ctx, const mirror::Tracker& tracker, float* scroll);

void keyboard_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height);

void goals_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height, float* scroll);
void competition_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height);
// (round T3CEND2) A ported career's end-of-run statistics or level records (Kind::Records): the tables on the left
// panel, the level's name and the screen's heading on the right, the CONTINUE hint.
void records_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height);

} // namespace frontend::new_frontend::paint::internal
