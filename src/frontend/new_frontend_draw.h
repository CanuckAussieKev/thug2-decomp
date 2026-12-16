#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "frontend/new_frontend_model.h"

// NOT ORIGINAL - the new front end's drawing (ours; see new_frontend.h): its fonts in its own ImGui context's atlas and
// its screens through ImGui's background draw list - polygons for the slanted cuts, textured quads for the art, glyphs
// placed one by one (condensed, tracked, turned with the selected row). The current ImGui context must be the new
// front end's, between NewFrame and Render.
namespace frontend::new_frontend::paint {

// The font files (full paths) and how the display face is drawn: `condense` its width (1: as designed - Anton),
// `bold` extra weight (0: none; else drawn twice that fraction of an em apart).
struct FontFiles {
    std::string display, mono, body;
    float condense = 1.0F;
    float bold = 0.0F;
    float wear = 0.0F; // (round GAMEUI: the display face's wear, 0 - 1 - the skin's, new_frontend_style.h)
    // (round UISKATER) A ported career's own menu fonts - its game's bitmap fonts (THUG2's .fnt.xbx form; full paths,
    // "" none): their glyphs drawn in place of the display / body face's own, the face's kept for any character the
    // bitmap font hasn't.
    std::string display_bitmap, body_bitmap;
    // (round FONT2) The largest each was drawn at in its own game: the scale its menus gave it on a screen of
    // `bitmap_lines` lines (0: not known - every size). A bake whose capitals would be taller than the font's were there
    // keeps its face's own glyphs: a bitmap font is never blown up past what its game showed.
    float display_bitmap_scale = 0.0F, body_bitmap_scale = 0.0F;
    float bitmap_lines = 0.0F;
};

// The design's CSS font size (px at 1280 x 720) a font is baked for.
enum class Face : uint8_t { kDisplay, kMono, kBody };
struct Bake {
    Face face;
    float css; // its CSS font-size (design px)
    // (round FONT3) the skin's face only: never given a career's bitmap glyphs - what Style::skin_face roles draw from
    bool skin_only = false;
};

// The fonts for `scale` (window px per design px) built into the current context's atlas (the atlas cleared first).
// False (logged) if a file can't be read - that face is left out and falls back to another.
bool build_fonts(const FontFiles& files, float scale);
float built_scale(); // (0: none built in the current context's atlas)
float built_wear();  // (the display face's wear they were built with)
// (round CASSETTE2) The pages of the bitmap fonts drawn whole (the source screens' text - internal::bitmap_line) freed.
void release_bitmap_lines();
// (the bitmap fonts they were built with: display_bitmap + "|" + body_bitmap)
const std::string& built_bitmaps();
// Forget the fonts built (their atlas is going: a context destroyed).
void forget_fonts();

// A loaded picture (an ImGui texture id and its size in texels; 0: none).
struct Art {
    uint64_t texture = 0;
    float width = 0.0F, height = 0.0F;
    bool bottom_up_ = false; // (its rows bottom first: the game's loading screens - drawn with v from 1 at the top)
};
using ArtLookup = Art (*)(const std::string& image);
// (round CASSETTE3) A sprite's picture, its own alpha kept and its colour channels times the scale (held to 1).
using SpriteLookup = Art (*)(const std::string& image, const std::array<float, 3>& scale);

// What the career keeps for a level (-1: not known - not shown).
struct Highscores {
    int goals = -1;
    int gaps_got_ = -1, gaps_total_ = -1;
};
using RecordsLookup = Highscores (*)(const StageMap& level);

// A place the mouse can point at, in design pixels (the last frame's).
struct Hit {
    // (Item: a list's item / an option row; Tab: a game tab / an option group; Skate: the level select's Skate, the
    // Game options row's Open; Choice: an option's choice - index row * 16 + choice)
    enum class Kind : uint8_t { kItem, kStageMap, kTab, kBack, kSkate, kContinue, kChoice } kind;
    int index;
    float x0, y0, x1, y1;
};

[[nodiscard]] inline bool get_holds(const Hit& hit, float x, float y)
{
    return x >= hit.x0 && x < hit.x1 && y >= hit.y0 && y < hit.y1;
}

// The session in the level (the pause menu's panel; -1: not known - not shown).
struct Session {
    int best_combo_ = -1;
    int gaps = -1, gaps_total_ = -1;
    float seconds = -1.0F;
};

struct Extras {
    std::string skater_name_; // (empty: not shown)
    // The pause menu's: the level's name, its game's tab and colour (0: the house yellow), the session.
    std::string level_name_, level_kicker_;
    uint32_t level_colour_ = 0;
    std::string level_art_; // (round GAMEUI: the level's own picture - the pause column is printed on it; "" none)
    Session session;
    // The options changed this run that are seen after a restart (one per Options::get_specs() entry), a note at the top.
    std::vector<bool> restart_pending_;
    std::string options_note_;
    ArtLookup art = nullptr;
    SpriteLookup sprite = nullptr;
    RecordsLookup records = nullptr;
    bool levels_missing_ = false; // (no levels.json: Free Skate can't open)
    // (a restyled front end menu - Kind::Menu: the levels' data for the items' art, the main menu's Continue level)
    const Catalogue* catalogue = nullptr;
    std::string continue_name_;
    bool show_ini_keys_ = false; // ([frontend] show_ini_keys=1: the options show their ini section and key)
    // (round UISKATER) Where the skater beside the list is seen (window px; new_frontend_skater.h) - the pause
    // screens' dim is cut away around it; `amount` its fade in.
    struct Spot {
        bool on = false;
        float left = 0.0F, top = 0.0F, right = 0.0F, bottom = 0.0F;
        float amount = 0.0F;
    };
    Spot skater_spot_;
    // (round SHOPCAM) The side of the view the first player's skater stands on (front_end_models.h home_skater_side:
    // -1 left, 1 right, 0 not known) - the skater select's panel on the other side.
    int skater_side_ = 0;
    // (round SHOPCAM3, D-116) The side the screen's focus stands on (front_end_models.h focus_side: the object a career's
    // scripts named - THPS4's level select's taxi sign -, else the skater): the career level list keeps it clear.
    int focus_side_ = 0;
    // (round FEHOME) The front end drawn over its level (resident_front_end.h shows_level_behind_screens: THUG2's front
    // end at home in a skate shop) - the level behind every screen but the level select, lightly dimmed.
    bool front_end_backdrop_ = false;
};

// The whole window: the screen the menu shows, the wipe and the launch over it. `hits` gets what the mouse can point
// at; the list's rows that fit (for Menu::set_visible_rows) in `visible_rows`.
void get_screen(const Menu& menu, const TickCycle& frame, float window_width, float window_height, const Extras& extras,
                std::vector<Hit>* hits, int* visible_rows);

} // namespace frontend::new_frontend::paint

namespace frontend::new_frontend::mirror {
class Tracker;
}

namespace frontend::new_frontend::paint {

// Phase 3: an original screen restyled (new_frontend_mirror.h) - a level's pause menu, a dialog box, the skater select
// (the 3D skater left in view), a plain list. `hits`: its rows (Item, the row's index), Back. `scroll`: the list's
// first row shown, kept by the caller (in and out). `extras`: the pause menu's level and session (null: none).
void restyled(const mirror::Tracker& tracker, const TickCycle& frame, float window_width, float window_height,
              std::vector<Hit>* hits, float* scroll, const Extras* extras = nullptr);
// The front end come up before any of its menus has: the screen's ground and the art with id `art_id` full-bleed (the
// main menu's), no rows - so the front end's 3D scene is never seen behind a menu that isn't there yet.
void get_waiting(const TickCycle& frame, float window_width, float window_height, const Extras& extras,
                 const char* art_id);

// --- the layout's numbers (design px; exposed for the self-tests) ---

// A text's line box: the baseline's offset from the box's top for a font of ascent / descent (fractions of an em)
// at `css` px with line-height `lineHeight` (a multiple of the size), as CSS places it (the half-leading above).
float baseline_in_line(float ascent, float descent, float css, float line_height);
// The level select's list: its top for `tab_rows` rows of game tabs, and how many 42-px rows fit down to the bottom.
float level_list_top(int tab_rows);
int level_list_rows(int tab_rows);
// The main menu's row `index`: its top.
float main_row_top(int index);
// The column (the user's 2026-10-25 change: about a third of the screen, the art full-bleed behind it all): its scrim's
// edge, the right of its rules / tabs / rows, the feather past its edge, the left of the words on the right.
constexpr float kColumn = 430.0F;
constexpr float kColumnInner = 400.0F;
constexpr float kScrimFeather = 70.0F;
constexpr float kRight = 470.0F;
// (round UISKATER) The skater's spot beside the list over a level: right of the screen's words, its feet above the
// big name's line - the box its model's is fitted to (height; centred in it).
constexpr float kSkaterSpotLeft = 900.0F;
constexpr float kSkaterSpotRight = 1180.0F;
constexpr float kSkaterSpotTop = 80.0F;
constexpr float kSkaterSpotBottom = 520.0F;
// The list type: the main menu's (the design's 78, smaller for the narrower column) and the level list's (40).
constexpr float kMainType = 64.0F;
constexpr float kLevelType = 36.0F;
constexpr float kMainRowHeight = (kMainType * 0.92F) + 4.0F; // (line-height 0.92, padding 2 + 2)
constexpr float kLevelRowHeight = kLevelType * 1.05F;        // (line-height 1.05)

// A TrueType file's vertical metrics as stb_truetype scales it: hhea's ascender / descender over head's units_per_em
// (descent negative). None if it isn't a font file it can read. (round UISKATER) Its capitals' height too, OS/2's
// sCapHeight over units_per_em (0 when the file has none).
struct FontMetrics {
    float ascent;
    float descent;
    float cap_height = 0.0F;
};
std::optional<FontMetrics> read_font_metrics(std::span<const uint8_t> data);

} // namespace frontend::new_frontend::paint
